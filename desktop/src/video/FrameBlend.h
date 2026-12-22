// Whether to cross-fade consecutive emulated frames (port of Video/FrameBlend.swift).
#pragma once

namespace zx {

// When the display refreshes at (nearly) an integer multiple of the content rate, each frame can simply
// be shown for that many refreshes, and blending would only soften motion (60.1 Hz content on a 60 or
// 120 Hz panel). `displayHz` is the nominal refresh rate; 0 = unknown, which blends.
struct FrameBlend {
    // Relative mismatch below which blending stops / above which it resumes (~0.7% with hysteresis).
    static constexpr double kStopBelow = 0.006, kResumeAbove = 0.008;
    static bool shouldBlend(double displayHz, double contentHz, bool wasBlending);
};

}  // namespace zx
