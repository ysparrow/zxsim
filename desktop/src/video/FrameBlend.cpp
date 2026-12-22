#include "video/FrameBlend.h"

#include <cmath>

namespace zx {

bool FrameBlend::shouldBlend(double displayHz, double contentHz, bool wasBlending) {
    if (!(displayHz > 0 && contentHz > 0)) return true;
    const double ratio = displayHz / contentHz, n = std::round(ratio);
    if (n < 1) return true;
    return std::abs(ratio - n) / n > (wasBlending ? kStopBelow : kResumeAbove);
}

}  // namespace zx
