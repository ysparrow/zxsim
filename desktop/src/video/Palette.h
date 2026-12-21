#pragma once
#include "settings/Settings.h"

namespace zx {
// 16 RGBA entries (64 floats), indexed as in zxmachine.h (bit0 B, bit1 R, bit2 G, bit3 bright). sRGB values.
void paletteTable(PaletteKind kind, float out[64]);
}  // namespace zx
