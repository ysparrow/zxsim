import Foundation

/// Whether to cross-fade consecutive emulated frames. When the display refreshes at (nearly) an
/// integer multiple of the content rate, each frame can simply be shown for that many refreshes,
/// and blending would only soften motion (60.1 Hz content on a 60 or 120 Hz panel).
enum FrameBlend {
    /// Relative mismatch below which blending stops / above which it resumes (~0.7% with hysteresis).
    static let stopBelow = 0.006, resumeAbove = 0.008

    static func shouldBlend(displayHz: Double, contentHz: Double, wasBlending: Bool) -> Bool {
        guard displayHz > 0, contentHz > 0 else { return true }
        let ratio = displayHz / contentHz
        let n = ratio.rounded()
        guard n >= 1 else { return true }
        let mismatch = abs(ratio - n) / n
        return mismatch > (wasBlending ? stopBelow : resumeAbove)
    }
}
