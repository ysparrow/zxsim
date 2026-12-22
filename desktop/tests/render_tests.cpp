// The renderer with a real OpenGL 3.3 context in a hidden window (ports of NESCompositeTests,
// RendererFormatTests and the drawing part of SkinTests). Skipped, with a message, where there is no
// display or no OpenGL 3.3.
#include <doctest/doctest.h>

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <memory>

#include "emu/NesSupport.h"
#include "nesmachine.h"
#include "platform/Paths.h"
#include "video/GL.h"
#include "video/NesComposite.h"
#include "video/Renderer.h"

using namespace zx;

namespace {

constexpr int NTSC = 1, PAL = 2, DENDY = 3;
constexpr int kW = 1024, kH = 685;

struct Context {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    bool ok = false;
    Context() {
        SDL_SetMainReady();
        if (!SDL_Init(SDL_INIT_VIDEO)) { MESSAGE("skipped: no video driver: " << SDL_GetError()); return; }
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifdef __APPLE__
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif
        window = SDL_CreateWindow("ZXSim tests", kW, kH, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        if (window) gl = SDL_GL_CreateContext(window);
        ok = gl && zxgl::load();
        if (!ok) MESSAGE("skipped: no OpenGL 3.3: " << SDL_GetError());
    }
};
Context& context() { static Context c; return c; }

// A renderer on its own mailbox; draws into an offscreen target through readPixels() of the window.
struct Bench {
    FrameMailbox mailbox;
    Renderer r{mailbox};
    Bench() { REQUIRE(r.init()); REQUIRE_MESSAGE(r.crtAvailable(), r.shaderStatus()); }
    ~Bench() { r.shutdown(); CHECK(zxgl::gl.GetError() == GL_NO_ERROR); }
};
#define NEED_GL() do { if (!context().ok) return; } while (0)

using RGB = std::array<float, 3>;
struct Picture {   // decoded, as sRGB-like values (CRT gamma 2.2 undone)
    std::vector<float> rgba;
    bool finite = true;
    RGB at(int x, int y) const {
        RGB c;
        for (int i = 0; i < 3; ++i) c[size_t(i)] = std::pow(std::max(rgba[size_t((y * 512 + x) * 4 + i)], 0.0f), 1 / 2.2f);
        return c;
    }
};
float maxDiff(const RGB& a, const RGB& b) {
    return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
}
// U and V of a colour that did not clip (colour.c: R = Y + 1.140 V, B = Y + 2.032 U, G = Y - .395 U - .581 V).
std::pair<float, float> uv(const RGB& c) {
    const float a = 0.395f / 2.032f, b = 0.581f / 1.140f;
    const float y = (c[1] + a * c[2] + b * c[0]) / (1 + a + b);
    return {(c[2] - y) / 2.032f, (c[0] - y) / 1.140f};
}

FrameFormat format(int region) {
    FrameFormat f = FrameFormat::nesNtsc();
    if (region != NTSC) { f.nesRegion = region; f.samplesPerDot = 10; f.phasePerLine = 2; f.pixelAspect = 1.3862f; }
    return f;
}
std::vector<uint16_t> frame(const std::function<int(int, int)>& pixel) {
    std::vector<uint16_t> p(256 * 240);
    for (int y = 0; y < 240; ++y) for (int x = 0; x < 256; ++x) p[size_t(y * 256 + x)] = uint16_t(pixel(x, y));
    return p;
}
CRTSettings settings(const std::function<void(CRTSettings&)>& change = nullptr) {
    CRTSettings s = CRTSettings::make(Preset::Pal, MachineKind::Nes);
    s.brightness = 1; s.crtGamma = 2.2f; s.saturation = 1; s.phosphorDecay = 0;
    if (change) change(s);
    return s;
}
Picture decode(Bench& b, const std::vector<uint16_t>& px, int region, int phase = 0, bool odd = false) {
    IDisplayPipeline::Decoded d;
    REQUIRE(b.r.decodeFrame(px.data(), format(region), {phase, odd}, d));
    REQUIRE(d.width == 512);
    REQUIRE(d.height == 240);
    Picture p{std::move(d.rgba)};
    for (float v : p.rgba) p.finite = p.finite && std::isfinite(v);
    return p;
}
RGB palette(int region, int i) { const auto& t = nesPalette(region); return {t[size_t(i * 3)], t[size_t(i * 3 + 1)], t[size_t(i * 3 + 2)]}; }

struct Shot {
    std::vector<uint8_t> rgba;
    int at(float x, float y, int c) const { return rgba[(size_t(y) * kW + size_t(x)) * 4 + size_t(c)]; }
};
Shot draw(Bench& b) {
    Shot s;
    b.r.draw(kW, kH, 0);
    REQUIRE(b.r.readPixels(kW, kH, s.rgba));
    return s;
}

}  // namespace

TEST_CASE("NES flat fields match the palette") {
    NEED_GL();
    Bench b;
    for (auto [region, delay] : {std::pair{NTSC, 0.7f}, {PAL, 0.0f}, {PAL, 0.7f}, {PAL, 1.0f}, {DENDY, 0.7f}}) {
        // Exact for every delay-line setting: flat colour has no line-to-line (Hanover) bars.
        b.r.setCrt(settings([d = delay](CRTSettings& s) { s.delayLine = d; }));
        float worst = 0;
        for (int emphasis = 0; emphasis < 8; ++emphasis) {
            // 64 bands of 3 lines; the delay line makes a band's first line depend on the band above.
            const auto px = frame([&](int, int y) { return y < 192 ? emphasis << 6 | y / 3 : 0x0F; });
            for (auto [phase, odd] : {std::pair{0, false}, {5, true}}) {
                const Picture p = decode(b, px, region, phase, odd);
                CHECK(p.finite);
                for (int colour = 0; colour < 64; ++colour)
                    for (int y : {colour * 3 + 1, colour * 3 + 2})
                        for (int x : {0, 1, 2, 100, 101, 102, 103, 104, 105, 255, 510, 511})
                            worst = std::max(worst, maxDiff(p.at(x, y), palette(region, emphasis << 6 | colour)));
            }
        }
        MESSAGE("region " << region << ", delay line " << delay << ": largest error " << worst * 255 << " / 255");
        CHECK(worst * 255 < 1.5f);
    }
}

TEST_CASE("NES flat fields do not depend on bandwidth or crawl; without composite the palette is used") {
    NEED_GL();
    Bench b;
    const auto flat = frame([](int, int) { return 0x16; });
    struct V { float luma, chroma, crawl; };
    for (V v : {V{1.5f, 0.3f, 1}, V{7, 4, 1}, V{7, 0.3f, 0}}) {
        b.r.setCrt(settings([&](CRTSettings& s) { s.lumaBandwidthMHz = v.luma; s.chromaBandwidthMHz = v.chroma; s.dotCrawl = v.crawl; }));
        const Picture p = decode(b, flat, NTSC, 4);
        float worst = 0;
        for (int x = 0; x < 512; ++x) worst = std::max(worst, maxDiff(p.at(x, 100), palette(NTSC, 0x16)));
        CHECK(worst * 255 < 1.5f);
    }
    b.r.setCrt(settings([](CRTSettings& s) { s.palEnabled = false; }));
    const Picture p = decode(b, frame([](int x, int) { return x & 1 ? 0x2A : 0x16; }), NTSC, 7);
    float worst = 0;
    for (int x = 0; x < 512; ++x) worst = std::max(worst, maxDiff(p.at(x, 50), palette(NTSC, x / 2 & 1 ? 0x2A : 0x16)));
    CHECK(worst * 255 < 1);
}

// Alternating columns of two greys are a 2.7 MHz luma signal, close enough to the NTSC subcarrier (3.6 MHz)
// to be taken for colour: a hue that turns once every six dots, with the amplitude of the signal's
// fundamental times the chroma filter at the difference.
TEST_CASE("alternating columns become colour") {
    NEED_GL();
    Bench b;
    b.r.setCrt(settings());
    const auto px = frame([](int x, int) { return x & 1 ? 0x10 : 0x00; });
    const auto table = nescomposite::signalTable(NTSC);
    const float low = table[12 * 512 + 0x00], high = table[12 * 512 + 0x10];
    const double pi = 3.14159265358979;
    double re = 0, im = 0, hr = 0, hi = 0;
    for (int n = 0; n < 16; ++n) {
        const double v = n < 8 ? low : high, a = -2 * pi * n / 16;
        re += v * std::cos(a) / 16; im += v * std::sin(a) / 16;
    }
    const auto k = nescomposite::kernels(NTSC, b.r.crt.lumaBandwidthMHz, b.r.crt.chromaBandwidthMHz);
    for (int j = 0; j < k.count; ++j) {
        const double a = 2 * pi * (j - k.radius + 0.5) / 48;
        hr += k.chroma[size_t(j)] * std::cos(a); hi += k.chroma[size_t(j)] * std::sin(a);
    }
    const double expected = 2 * std::hypot(re, im) * std::hypot(hr, hi);
    CHECK(expected > 0.08);
    const Picture p = decode(b, px, NTSC, 0), q = decode(b, px, NTSC, 4);
    for (int x = 100; x < 124; ++x) {
        const auto c = uv(p.at(x, 60));
        CHECK(std::abs(std::hypot(c.first, c.second) - expected) < 0.012);
    }
    const auto c0 = uv(p.at(100, 60)), c6 = uv(p.at(106, 60)), c12 = uv(p.at(112, 60));
    CHECK(std::abs(c0.first - c12.first) < 0.01f);  CHECK(std::abs(c0.second - c12.second) < 0.01f);
    CHECK(std::abs(c0.first + c6.first) < 0.02f);   CHECK(std::abs(c0.second + c6.second) < 0.02f);
    CHECK(maxDiff(p.at(100, 60), q.at(100, 60)) > 0.05f);   // the colour follows the phase
}

TEST_CASE("dot crawl at vertical edges; the PAL delay line smooths cross colour") {
    NEED_GL();
    Bench b;
    const auto edge = frame([](int x, int) { return x < 128 ? 0x16 : 0x30; });
    auto spread = [&](float crawl, int from, int to) {
        b.r.setCrt(settings([&](CRTSettings& s) { s.saturation = 0; s.dotCrawl = crawl; }));
        const Picture shots[3] = {decode(b, edge, NTSC, 0), decode(b, edge, NTSC, 4), decode(b, edge, NTSC, 8)};
        float worst = 0;
        for (int x = from; x < to; ++x) for (int y = 100; y < 103; ++y)
            for (const Picture& s : shots) worst = std::max(worst, maxDiff(s.at(x, y), shots[0].at(x, 100)));
        return worst;
    };
    CHECK(spread(0, 236, 276) < 0.003f);
    CHECK(spread(0.5f, 236, 276) > 0.03f);
    CHECK(spread(1, 236, 276) > spread(0.5f, 236, 276));
    CHECK(spread(1, 40, 200) < 0.003f);                     // flat areas do not crawl

    const auto fine = frame([](int x, int) { return x & 1 ? 0x10 : 0x00; });
    auto bars = [&](float delay) {
        b.r.setCrt(settings([&](CRTSettings& s) { s.delayLine = delay; }));
        const Picture p = decode(b, fine, PAL);
        float sum = 0;
        for (int x = 100; x < 200; ++x) for (int y = 50; y < 80; ++y) {
            const auto a = uv(p.at(x, y)), c = uv(p.at(x, y + 1));
            sum += std::hypot(a.first - c.first, a.second - c.second);
        }
        return sum / 3000;
    };
    const float without = bars(0), with = bars(1);
    CHECK(without > 0.02f);
    CHECK(with < 0.85f * without);
}

TEST_CASE("noise stays finite with every preset; the Spectrum does not depend on NES settings") {
    NEED_GL();
    Bench b;
    uint32_t seed = 1;
    const auto noise = frame([&](int, int) { seed = seed * 1103515245u + 12345u; return int(seed >> 16 & 511); });
    for (int region : {NTSC, PAL})
        for (Preset p : {Preset::Raw, Preset::Sharp, Preset::Pal, Preset::Worn}) {
            b.r.setCrt(CRTSettings::make(p, MachineKind::Nes));
            CHECK(decode(b, noise, region, 3, true).finite);
        }
    std::vector<uint8_t> px(352 * 296);
    for (size_t i = 0; i < px.size(); ++i) px[i] = uint8_t(i % 16);
    IDisplayPipeline::Decoded d[2];
    for (int i = 0; i < 2; ++i) {
        CRTSettings s = CRTSettings::make(Preset::Pal);
        s.dotCrawl = float(i);
        b.r.setCrt(s);
        REQUIRE(b.r.decodeFrame(px.data(), FrameFormat::spectrum(), {}, d[i]));
    }
    CHECK(d[0].width == 352);
    CHECK(d[0].rgba == d[1].rgba);
}

TEST_CASE("frames of both machines are drawn, one after the other") {
    NEED_GL();
    Bench b;
    // Level 2 with emphasis bits: an index above 255, so both bytes and the whole palette matter.
    const auto nes = frame([](int, int) { return 0x1E1; });
    const std::vector<uint8_t> zx(352 * 296, 15);           // bright white
    double t = 1;
    for (Preset p : {Preset::Raw, Preset::Sharp, Preset::Pal}) {
        CAPTURE(int(p));
        b.r.cropLines[size_t(MachineKind::Nes)] = p == Preset::Pal ? 8 : 0;
        b.r.setCrt(CRTSettings::make(p, MachineKind::Nes));
        b.mailbox.publish(nes.data(), FrameFormat::nesNtsc(), {}, t++);
        CHECK(draw(b).at(kW / 2, kH / 2, 1) > 76);
        b.r.setCrt(CRTSettings::make(p));
        b.mailbox.publish(zx.data(), t++);
        const Shot s = draw(b);
        CHECK(s.at(kW / 2, kH / 2, 1) > 150);
        CHECK(s.at(0, 0, 1) < 25);                          // outside the picture
    }
}

TEST_CASE("cropping hides the first and last lines") {
    NEED_GL();
    Bench b;
    b.r.setCrt(CRTSettings::make(Preset::Raw, MachineKind::Nes));
    const auto px = frame([](int, int y) { return y < 8 || y >= 232 ? 0x20 : 0x0F; });   // white bars that a TV cuts off
    b.mailbox.publish(px.data(), FrameFormat::nesNtsc(), {}, 1);
    for (int crop : {0, 8}) {
        CAPTURE(crop);
        b.r.cropLines[size_t(MachineKind::Nes)] = crop;
        const Shot s = draw(b);
        const Rect r = b.r.displayRect(kW, kH);
        CHECK(r.w / r.h == doctest::Approx(256 * (8.0 / 7) / (240 - 2 * crop)).epsilon(0.001));
        CHECK((s.at(kW / 2, r.y + 3, 1) > 200) == (crop == 0));
        CHECK((s.at(kW / 2, r.y + r.h - 4, 1) > 200) == (crop == 0));
    }
}

TEST_CASE("the skin is drawn around the picture") {
    NEED_GL();
    Bench b;
    const std::vector<uint8_t> px(352 * 296, 15);
    const Skin* skin = findSkin("orange-portable");
    REQUIRE(skin);
    b.r.setSkin(skin->id);
    double t = 1;
    for (Preset p : {Preset::Raw, Preset::Pal}) {
        CAPTURE(int(p));
        b.r.setCrt(CRTSettings::make(p));
        b.mailbox.publish(px.data(), t++);
        const Shot s = draw(b);
        const Skin::Layout l = skin->layout({float(kW), float(kH)});
        CHECK(s.at(l.glass.x + l.glass.w / 2, l.glass.y + l.glass.h / 2, 1) > 76);
        const float x = l.frame.x + l.frame.w / 2, y = l.frame.y + l.frame.h * 0.02f;
        CHECK(s.at(x, y, 0) > 153);                         // orange, right way up
        CHECK(s.at(x, y, 2) < 102);
        CHECK(s.at(0, 0, 0) < 13);                          // outside the rounded corner
    }
    const Rect framed = b.r.displayRect(kW, kH);
    b.r.setSkin("hologram");                                // unknown: no frame
    CHECK(b.r.displayRect(kW, kH).w > framed.w);
}
