#include "video/NesComposite.h"

#include <algorithm>
#include <cmath>

#include "nesmachine.h"

namespace zx::nescomposite {

namespace {

constexpr double kPi = 3.14159265358979323846;
// Decoder hue rotation, the same as in colour.c (nes_palette_rgb); the tests compare the two.
constexpr double kHueDegrees = -8.0;

// Gaussian standard deviation in samples of a low-pass with its -3 dB point at `mhz`.
double sigma(float mhz, int region) {
    return std::sqrt(std::log(2.0)) / (2 * kPi * std::max(double(mhz), 0.05) * 1e6) * sampleRate(region);
}

std::vector<float> toFloat(const std::vector<double>& v) {
    std::vector<float> out(v.size());
    std::transform(v.begin(), v.end(), out.begin(), [](double x) { return float(x); });
    return out;
}

}  // namespace

bool isPal(int region) { return region == NES_REGION_PAL || region == NES_REGION_DENDY; }
double sampleRate(int region) { return isPal(region) ? 12 * 4433618.75 : 12 * 3579545.0; }

std::vector<float> signalTable(int region) {
    static_assert(kPixels == NES_PALETTE_SIZE, "palette size");
    const NESRegion r = NESRegion(std::max(region, 1));
    std::vector<float> t(size_t(kPixels) * kTableRows);
    for (int pixel = 0; pixel < kPixels; ++pixel) {
        float sum = 0;
        for (int p = 0; p < kCycle; ++p) {
            const float s = nes_signal_sample(uint16_t(pixel), p, r);
            t[size_t(p) * kPixels + pixel] = s;
            sum += s;
        }
        t[size_t(kCycle) * kPixels + pixel] = sum / float(kCycle);
    }
    return t;
}

Kernels kernels(int region, float lumaMHz, float chromaMHz) {
    const double sl = sigma(lumaMHz, region), sc = sigma(chromaMHz, region);
    Kernels k;
    // At least 12: the correction window spans two cycles.
    k.radius = std::min(kMaxRadius, std::max(kCycle, int(std::ceil(2.8 * std::max(sl, sc)))));
    // Offsets of the taps from the output pixel's centre: NTSC centres fall on a sample boundary
    // (half-integer offsets), PAL centres in the middle of a sample.
    const bool pal = isPal(region);
    k.count = 2 * k.radius + (pal ? 1 : 0);
    auto offset = [&](int j) { return double(j - k.radius) + (pal ? 0 : 0.5); };
    auto gauss = [&](double s) {
        std::vector<double> g(size_t(k.count));
        double total = 0;
        for (int j = 0; j < k.count; ++j) total += g[size_t(j)] = std::exp(-offset(j) * offset(j) / (2 * s * s));
        for (double& x : g) x /= total;
        return g;
    };
    // Spreads each residue class's error over a cos^2 window two cycles wide (whose own residue classes
    // each add up to 1).
    auto notched = [&](std::vector<double> g) {
        double sums[kCycle] = {};
        for (int j = 0; j < k.count; ++j) sums[j % kCycle] += g[size_t(j)];
        for (int j = 0; j < k.count; ++j) {
            const double d = offset(j), c = std::cos(kPi * d / (2 * kCycle));
            const double w = std::abs(d) < kCycle ? c * c : 0;
            g[size_t(j)] += w * (1.0 / kCycle - sums[j % kCycle]);
        }
        return g;
    };
    const std::vector<double> luma = gauss(sl);
    k.lumaPlain = toFloat(luma);
    k.lumaNotched = toFloat(notched(luma));
    k.chroma = toFloat(notched(gauss(sc)));
    return k;
}

std::vector<float> parameters(const Kernels& k, const FrameFormat& format, const FrameSignalPhase& phase, float dotCrawl) {
    std::vector<float> out(kParamCount);
    out[0] = float(phase.phase);
    out[1] = float(format.phasePerLine);
    out[2] = float(format.samplesPerDot);
    out[3] = isPal(format.nesRegion) ? 1.0f : 0.0f;
    out[4] = phase.firstLineOdd ? 1.0f : 0.0f;
    out[5] = float(k.count);
    out[6] = float(k.radius);
    out[7] = dotCrawl;
    // Demodulation reference at each sample phase, scaled so that the mean of signal x reference over a
    // cycle is the U (cos) and V (sin) of colour.c.
    for (int p = 0; p < kCycle; ++p) {
        const double a = -(double(p) - 0.5) * kPi / 6 + kHueDegrees * kPi / 180;
        out[size_t(8 + 2 * p)] = float(2 * std::cos(a));
        out[size_t(9 + 2 * p)] = float(2 * std::sin(a));
    }
    int at = 32;
    for (const std::vector<float>* list : {&k.lumaPlain, &k.lumaNotched, &k.chroma}) {
        std::copy(list->begin(), list->end(), out.begin() + at);
        at += kMaxTaps;
    }
    return out;
}

}  // namespace zx::nescomposite
