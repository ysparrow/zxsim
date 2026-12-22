// CPU side of the NES composite decoder (PASS_NES_FRAME in shaders/crt.glsl): everything that is constant
// for a region and a pair of bandwidths. Port of Video/NESComposite.swift. No GL.
//
// The PPU's signal has 12 samples per colour subcarrier cycle and a dot lasts `samplesPerDot` of them.
// Every output pixel (two per dot) filters the samples around its centre.
//
// Flat areas must decode to exactly the palette colour, which is the mean of the signal (and of the
// signal times the two subcarrier references) over one cycle. So each kernel is a Gaussian corrected
// until the weights of every residue class (sample index mod 12) add up to 1/12: its response is exactly
// 1 at DC and exactly 0 at the subcarrier and all its harmonics.
#pragma once
#include <vector>

#include "emu/FrameMailbox.h"

namespace zx::nescomposite {

constexpr int kCycle = 12;
constexpr int kMaxTaps = 96;    // longest kernel (must match crt.glsl)
constexpr int kMaxRadius = 36;
// Floats in the parameter block: header, 12 (cos, sin) pairs, three kernels.
constexpr int kParamCount = 8 + 24 + 3 * kMaxTaps;
constexpr int kPixels = 512;    // NES_PALETTE_SIZE
// The signal table is a kPixels x kTableRows image: one row per phase, then the mean (luma) of every pixel.
constexpr int kTableRows = kCycle + 1;

bool isPal(int region);         // PAL or Dendy
double sampleRate(int region);  // signal samples per second: 12 times the colour subcarrier
std::vector<float> signalTable(int region);

struct Kernels {
    // Kernel radius in samples and length (NTSC: 2r, offsets +-0.5, 1.5...; PAL: 2r+1, integer offsets).
    int radius = 0, count = 0;
    std::vector<float> lumaPlain;     // luma low-pass without the subcarrier notch (for the colours' mean levels)
    std::vector<float> lumaNotched;   // luma low-pass with the notch (for the signal)
    std::vector<float> chroma;
};
Kernels kernels(int region, float lumaMHz, float chromaMHz);

// The parameter block of the pass.
std::vector<float> parameters(const Kernels& k, const FrameFormat& format, const FrameSignalPhase& phase, float dotCrawl);

}  // namespace zx::nescomposite
