/*
 * colour.c - the 2C02 composite output and its decoding to RGB.
 *
 * The PPU produces a square wave between two voltages; its phase (in 12ths of
 * the colour subcarrier cycle) is the hue. Voltages from nesdev "NTSC video".
 */
#include <math.h>
#include "nesmachine.h"

#define V_BLACK 0.312f
#define V_WHITE 1.100f
#define ATTENUATION 0.746f
/* Decoder settings that give the familiar NTSC palette. */
#define HUE_DEGREES (-8.0)
#define SATURATION 1.0

static const float volts_low[4] = { 0.228f, 0.312f, 0.552f, 0.880f };
static const float volts_high[4] = { 0.616f, 0.840f, 1.100f, 1.100f };

static float normalise(float v) { return (v - V_BLACK) / (V_WHITE - V_BLACK); }

void nes_signal_levels(NESSignalLevels *out)
{
    for (int i = 0; i < 4; i++) {
        out->low[i] = normalise(volts_low[i]);
        out->high[i] = normalise(volts_high[i]);
    }
    out->attenuation = ATTENUATION;
}

static int in_phase(int hue, int phase) { return (hue + phase) % 12 < 6; }

float nes_signal_sample(uint16_t pixel, int phase, NESRegion region)
{
    const int hue = pixel & 0x0F, level = (pixel >> 4) & 3;
    int emphasis = (pixel >> 6) & 7;
    if (region == NES_REGION_PAL || region == NES_REGION_DENDY)
        emphasis = (emphasis & 4) | ((emphasis & 1) << 1) | ((emphasis >> 1) & 1);
    phase %= 12;
    if (phase < 0) phase += 12;

    if (hue >= 14) return 0.0f;
    const int high = hue == 0 || (hue < 13 && in_phase(hue, phase));
    float s = normalise(high ? volts_high[level] : volts_low[level]);
    if (((emphasis & 1) && in_phase(0x0C, phase)) || ((emphasis & 2) && in_phase(0x04, phase)) ||
        ((emphasis & 4) && in_phase(0x08, phase)))
        s *= ATTENUATION;
    return s;
}

static float clamp01(double v) { return (float)(v < 0 ? 0 : v > 1 ? 1 : v); }

void nes_palette_rgb(NESRegion region, float *rgb)
{
    const double pi = 3.14159265358979323846;
    for (int pixel = 0; pixel < NES_PALETTE_SIZE; pixel++) {
        double y = 0, u = 0, v = 0;
        for (int p = 0; p < 12; p++) {
            const double s = nes_signal_sample((uint16_t)pixel, p, region);
            /* The U axis is opposite the colour burst (hue 8). */
            const double a = -(p - 0.5) * pi / 6 + HUE_DEGREES * pi / 180;
            y += s;
            u += s * cos(a);
            v += s * sin(a);
        }
        y /= 12;
        u *= SATURATION * 2 / 12;
        v *= SATURATION * 2 / 12;
        rgb[pixel * 3 + 0] = clamp01(y + 1.140 * v);
        rgb[pixel * 3 + 1] = clamp01(y - 0.395 * u - 0.581 * v);
        rgb[pixel * 3 + 2] = clamp01(y + 2.032 * u);
    }
}
