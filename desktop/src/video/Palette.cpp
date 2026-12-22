#include "video/Palette.h"

namespace zx {

void paletteTable(PaletteKind kind, float out[64]) {
    const float normal = kind == PaletteKind::Ideal ? 215.0f / 255.0f : 205.0f / 255.0f;
    const float bright = 1.0f;
    for (int i = 0; i < 16; ++i) {
        float b = float(i & 1), r = float((i >> 1) & 1), g = float((i >> 2) & 1);
        float level = (i & 8) ? bright : normal;
        float* o = out + i * 4;
        if (i == 8) { o[0] = o[1] = o[2] = 0; o[3] = 1; continue; }   // bright black = black
        float k = 1.0f;
        if (kind == PaletteKind::Ula && (i & 7) != 0) k = (i & 8) ? 1.0f : 0.97f;
        o[0] = r * level * k; o[1] = g * level * k; o[2] = b * level * k; o[3] = 1;
    }
}

}  // namespace zx
