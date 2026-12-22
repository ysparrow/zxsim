// CRT.metal - ZXSim CRT pipeline (compiled at runtime by Renderer.swift).
//
// Passes
//   frame_fs   (once per emulated frame, RGBA16F linear light; 352x296 for the
//              Spectrum. The processed image may be `hScale` times wider than
//              the source.)
//              palette -> PAL composite model (YUV low-pass at the 7 MHz pixel
//              clock, optional delay-line chroma averaging) -> linear light
//              -> phosphor persistence against the previous frame.
//   nes_frame_fs  the same for the NES (512x240, two pixels per dot): a
//              decoder of the PPU's composite signal (see NESComposite.swift).
//   blend_fs   (per display refresh) mix of two consecutive persisted frames
//              by emulated-frame timing (judder-free 50 Hz on 60/120 Hz panels).
//   blur_fs    separable Gaussian at half resolution for bloom / halation.
//   display_fs (per display refresh, drawable resolution) barrel curvature,
//              Gaussian beam profile whose width grows with brightness, horizontal
//              beam spot, jitter, shadow mask / aperture grille, bloom, vignette,
//              noise, hum bar. Output is linear light; the sRGB drawable encodes.

#include <metal_stdlib>
using namespace metal;

// Must match Renderer.makeUniforms() (36 floats, same order).
struct Uniforms {
    float palEnabled;    // 0
    float sigmaC;        // 1  chroma low-pass sigma, pixels
    float sigmaL;        // 2  luma low-pass sigma, pixels
    float delayLine;     // 3
    float phosphorDecay; // 4
    float crtGamma;      // 5
    float saturation;    // 6
    float brightness;    // 7
    float scanlines;     // 8
    float beamMin;       // 9
    float beamMax;       // 10
    float hSpot;         // 11
    float maskType;      // 12
    float maskStrength;  // 13
    float maskScale;     // 14
    float bloom;         // 15
    float curvature;     // 16
    float corner;        // 17
    float vignette;      // 18
    float noise;         // 19
    float jitter;        // 20
    float hum;           // 21
    float time;          // 22
    float blendAlpha;    // 23
    float rectX;         // 24
    float rectY;         // 25
    float rectW;         // 26
    float rectH;         // 27
    float bloomRadius;   // 28
    float srcW;          // 29  source pixels (before hScale)
    float srcH;          // 30
    float glare;         // 31  1 = bright pixels widen the beam (halation)
    float hScale;        // 32  processed width / source width
    float cropY;         // 33  source lines hidden at the top and at the bottom
    float hRadius;       // 34  horizontal beam loop radius, processed pixels
    float indexMask;     // 35  palette size - 1
};

struct VOut { float4 pos [[position]]; };

// display_fs is compiled twice. A processed image wider than the source needs a
// wider beam loop (u.hRadius); for the Spectrum the radius stays a compile-time
// 2, since a run-time loop bound changes the generated floating-point code.
constant bool kWideBeam [[function_constant(0)]];

vertex VOut fs_vs(uint vid [[vertex_id]]) {
    float2 p = float2(float((vid << 1) & 2u), float(vid & 2u));
    VOut o;
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

// ---- PAL colour space -------------------------------------------------------
inline float3 rgb2yuv(float3 c) {
    float y = dot(c, float3(0.299, 0.587, 0.114));
    return float3(y, 0.492 * (c.b - y), 0.877 * (c.r - y));
}
inline float3 yuv2rgb(float3 c) {
    return float3(c.x + 1.13983 * c.z,
                  c.x - 0.39465 * c.y - 0.58060 * c.z,
                  c.x + 2.03211 * c.y);
}

// Common end of the frame passes: CRT gamma, brightness and phosphor persistence in
// linear light (emitted light adds) against the previous persisted frame.
inline float4 finishFrame(float3 rgb, constant Uniforms& u, float3 old) {
    float3 lin = pow(rgb, float3(u.crtGamma)) * u.brightness;   // linear light
    return float4(u.phosphorDecay > 0.0 ? mix(lin, old, u.phosphorDecay) : lin, 1.0);
}

// ---- Pass 1: palette + PAL composite + phosphor -------------------------------
fragment float4 frame_fs(VOut in [[stage_in]],
                         texture2d<uint, access::read> idx [[texture(0)]],
                         texture2d<float, access::read> prev [[texture(1)]],
                         constant Uniforms& u [[buffer(0)]],
                         constant float4* pal [[buffer(1)]])
{
    int W = int(idx.get_width()), H = int(idx.get_height());
    // `op` is the output (processed) pixel, `p` the source pixel under it.
    int2 op = clamp(int2(in.pos.xy), int2(0), int2(int(prev.get_width()) - 1, H - 1));
    int2 p = int2(op.x / max(int(u.hScale), 1), op.y);
    uint mask = uint(u.indexMask);
    float3 yuv;
    if (u.palEnabled > 0.5) {
        // One pixel = one sample of the 7 MHz pixel clock. Luma and chroma are
        // separate Gaussian low-pass filters; sigma (in pixels) was derived on
        // the CPU from the -3 dB bandwidths.
        float sc = max(u.sigmaC, 0.05), sl = max(u.sigmaL, 0.05);
        int R = min(10, int(ceil(3.0 * max(sc, sl))));
        float yAcc = 0.0, wy = 0.0, wc = 0.0;
        float2 c0 = float2(0.0), c1 = float2(0.0);
        bool useDL = u.delayLine > 0.001 && p.y > 0;
        for (int i = -R; i <= R; i++) {
            int x = clamp(p.x + i, 0, W - 1);
            float d2 = float(i * i);
            float gl = exp(-d2 / (2.0 * sl * sl));
            float gc = exp(-d2 / (2.0 * sc * sc));
            float3 a = rgb2yuv(pal[idx.read(uint2(x, p.y)).r & mask].rgb);
            yAcc += a.x * gl; wy += gl;
            c0 += a.yz * gc;  wc += gc;
            if (useDL) {
                float3 b = rgb2yuv(pal[idx.read(uint2(x, p.y - 1)).r & mask].rgb);
                c1 += b.yz * gc;
            }
        }
        float2 c = c0 / wc;
        // PAL delay line: chroma of this line averaged with the previous line
        // (the V switch makes the phase errors cancel; vertically this is a blur).
        if (useDL) c = mix(c, 0.5 * (c + c1 / wc), u.delayLine);
        yuv = float3(yAcc / wy, c * u.saturation);
    } else {
        float3 a = rgb2yuv(pal[idx.read(uint2(p)).r & mask].rgb);
        yuv = float3(a.x, a.yz * u.saturation);
    }
    float3 rgb = clamp(yuv2rgb(yuv), 0.0, 1.0);
    return finishFrame(rgb, u, prev.read(uint2(op)).rgb);
}

// ---- Pass 1 (NES): composite signal decoder -----------------------------------
// Must match NESComposite.swift.
constant int kNESTaps = 96;
struct NESParams {
    float phase;        // subcarrier phase of dot (0,0), 1/12 cycles
    float phasePerLine;
    float spd;          // samples per dot
    float pal;          // 1: V switch on odd lines, delay line
    float firstOdd;     // line 0 is an odd (-V) line
    float count;        // kernel length
    float radius;       // first tap = centre - radius
    float dotCrawl;     // 0: no subcarrier in luma ... 1: the signal through the notch
    float ref[24];      // (2cos, 2sin) of the reference at each phase
    float lumaPlain[kNESTaps];
    float lumaNotched[kNESTaps];
    float chroma[kNESTaps];
};

// Phase of sample `n` of a line. On a PAL odd line the colour generator runs mirrored
// about the U axis (13 - p), signal and reference alike, so flat colours are unchanged
// while everything that is not flat chroma changes sign in V, as on a real set.
inline int nesPhase(int n, bool mirrored) {
    int p = n % 12;
    if (p < 0) p += 12;
    return mirrored ? (13 - p) % 12 : p;
}

fragment float4 nes_frame_fs(VOut in [[stage_in]],
                             texture2d<ushort, access::read> idx [[texture(0)]],
                             texture2d<float, access::read> prev [[texture(1)]],
                             constant Uniforms& u [[buffer(0)]],
                             constant float4* pal [[buffer(1)]],
                             constant float* table [[buffer(2)]],     // 512x12 samples, 512 means
                             constant NESParams& s [[buffer(3)]])
{
    int W = int(idx.get_width()), H = int(idx.get_height());
    int2 op = clamp(int2(in.pos.xy), int2(0), int2(int(prev.get_width()) - 1, H - 1));
    int x = op.x / 2, y = op.y;
    float3 old = prev.read(uint2(op)).rgb;

    if (u.palEnabled < 0.5) {                        // RGB monitor: the palette as it is
        float3 c = pal[idx.read(uint2(x, y)).r & 511].rgb;
        float luma = dot(c, float3(0.299, 0.587, 0.114));
        return finishFrame(clamp(luma + (c - luma) * u.saturation, 0.0, 1.0), u, old);
    }

    int spd = int(s.spd), count = min(int(s.count), kNESTaps);
    bool isPal = s.pal > 0.5;
    bool odd = isPal && ((int(s.firstOdd) + y) & 1) != 0;
    bool delayLine = isPal && u.delayLine > 0.001 && y > 0;
    // First sample of the window (sample i of the line covers [i, i+1)).
    int first = ((2 * op.x + 1) * spd) / 4 - int(s.radius);
    int lineStart = int(s.phase) + y * int(s.phasePerLine);

    // Walk the window dot by dot; outside the picture the edge dot goes on.
    int dotX = (first + 1024 * spd) / spd - 1024;
    int inDot = first - dotX * spd;
    ushort c0 = idx.read(uint2(clamp(dotX, 0, W - 1), y)).r & 511;
    ushort c1 = delayLine ? ushort(idx.read(uint2(clamp(dotX, 0, W - 1), y - 1)).r & 511) : c0;
    int p0 = nesPhase(lineStart + first, false);
    int p1 = nesPhase(lineStart - int(s.phasePerLine) + first, false);

    float yPlain = 0.0, yNotched = 0.0;
    float2 uv0 = float2(0.0), uv1 = float2(0.0);
    constant float* mean = table + 512 * 12;
    for (int j = 0; j < count; j++) {
        int q = odd ? (13 - p0) % 12 : p0;
        float v = table[int(c0) * 12 + q];
        yPlain += s.lumaPlain[j] * mean[c0];
        yNotched += s.lumaNotched[j] * v;
        uv0 += s.chroma[j] * v * float2(s.ref[2 * q], s.ref[2 * q + 1]);
        if (delayLine) {
            int q1 = odd ? p1 : (13 - p1) % 12;      // the line above has the other parity
            uv1 += s.chroma[j] * table[int(c1) * 12 + q1] * float2(s.ref[2 * q1], s.ref[2 * q1 + 1]);
            p1 = p1 == 11 ? 0 : p1 + 1;
        }
        p0 = p0 == 11 ? 0 : p0 + 1;
        if (++inDot == spd) {
            inDot = 0;
            dotX++;
            c0 = idx.read(uint2(clamp(dotX, 0, W - 1), y)).r & 511;
            if (delayLine) c1 = idx.read(uint2(clamp(dotX, 0, W - 1), y - 1)).r & 511;
        }
    }
    float2 uv = delayLine ? mix(uv0, 0.5 * (uv0 + uv1), u.delayLine) : uv0;
    uv *= u.saturation;
    float luma = mix(yPlain, yNotched, s.dotCrawl);
    // The matrix of colour.c.
    float3 rgb = float3(luma + 1.140 * uv.y,
                        luma - 0.395 * uv.x - 0.581 * uv.y,
                        luma + 2.032 * uv.x);
    return finishFrame(clamp(rgb, 0.0, 1.0), u, old);
}

// ---- Pass 2: temporal blend of two frames -------------------------------------
fragment float4 blend_fs(VOut in [[stage_in]],
                         texture2d<float, access::read> a [[texture(0)]],
                         texture2d<float, access::read> b [[texture(1)]],
                         constant Uniforms& u [[buffer(0)]])
{
    uint2 p = uint2(in.pos.xy);
    return float4(mix(a.read(p).rgb, b.read(p).rgb, u.blendAlpha), 1.0);
}

// ---- Pass 3: bloom blur (dir.xy = uv step, dir.zw = 1/targetSize) ----------------
fragment float4 blur_fs(VOut in [[stage_in]],
                        texture2d<float> src [[texture(0)]],
                        constant float4& dir [[buffer(0)]])
{
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    float2 uv = in.pos.xy * dir.zw;
    constexpr float w[5] = {0.2270270270, 0.1945945946, 0.1216216216, 0.0540540541, 0.0162162162};
    float3 acc = src.sample(s, uv).rgb * w[0];
    for (int i = 1; i < 5; i++) {
        float2 o = dir.xy * float(i);
        acc += src.sample(s, uv + o).rgb * w[i];
        acc += src.sample(s, uv - o).rgb * w[i];
    }
    return float4(acc, 1.0);
}

// ---- Pass 4: beam, mask, curvature, bloom, vignette ----------------------------
inline float hash12(float2 p) {
    float3 p3 = fract(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

inline float3 stripeWeights(float t) {
    // t in [0,1): position inside an RGB triad. Returns per-channel coverage,
    // scaled so that the average over the triad is 1.
    float3 w;
    for (int k = 0; k < 3; k++) {
        float centre = (float(k) + 0.5) / 3.0;
        float d = abs(fract(t - centre + 0.5) - 0.5);
        w[k] = 1.0 - smoothstep(0.10, 0.23, d);
    }
    return w * 3.0;
}

fragment float4 display_fs(VOut in [[stage_in]],
                           texture2d<float, access::read> img [[texture(0)]],
                           texture2d<float> bloomTex [[texture(1)]],
                           constant Uniforms& u [[buffer(0)]])
{
    constexpr sampler lin(filter::linear, address::clamp_to_edge);
    float2 pix = in.pos.xy;
    float2 rectO = float2(u.rectX, u.rectY), rectS = float2(u.rectW, u.rectH);
    float2 uv = (pix - rectO) / rectS;
    if (any(uv < 0.0) || any(uv > 1.0)) return float4(0.0, 0.0, 0.0, 1.0);

    // Barrel distortion + rounded corners.
    float2 c = uv * 2.0 - 1.0;
    float2 cs = c * float2(1.0 + u.curvature * c.y * c.y, 1.0 + u.curvature * c.x * c.x);
    float r = clamp(u.corner, 0.0, 0.45);
    float2 q = max(abs(cs) - (1.0 - r), 0.0);
    float sd = length(q) - r;
    float aa = 3.0 / min(rectS.x, rectS.y);
    float edge = 1.0 - smoothstep(-aa, 0.0, sd);
    if (edge <= 0.0) return float4(0.0, 0.0, 0.0, 1.0);

    float2 suv = cs * 0.5 + 0.5;
    float2 srcSize = float2(u.srcW, u.srcH);
    // source-pixel coordinates, pixel centres at +0.5 (cropped lines are outside)
    float2 sp = suv * float2(u.srcW, u.srcH - 2.0 * u.cropY) + float2(0.0, u.cropY);

    // Worn-TV horizontal jitter: per-scanline displacement + slow wobble.
    if (u.jitter > 0.0) {
        float line = floor(sp.y);
        float jr = hash12(float2(line, floor(u.time * 25.0)));
        sp.x += (jr - 0.5) * u.jitter * (jr > 0.5 ? 1.5 : 0.4);
        sp.x += u.jitter * 0.5 * sin(sp.y * 0.06 + u.time * 1.3) * sin(u.time * 0.37);
    }

    int W = int(srcSize.x), H = int(srcSize.y);
    int line0 = int(floor(sp.y));
    float fy = sp.y - (float(line0) + 0.5);
    // Horizontally the beam is evaluated in processed pixels.
    float px = sp.x * u.hScale;
    int PW = W * int(u.hScale);
    const int R = 2;                     // the wide beam has its own, u.hRadius
    int x0 = int(floor(px));
    float3 col = float3(0.0), plain = float3(0.0);
    for (int k = -1; k <= 1; k++) {
        int L = clamp(line0 + k, 0, H - 1);
        float dy = fy - float(k);
        float wyTri = max(0.0, 1.0 - abs(dy));
        float3 aBeam = float3(0.0), aPlain = float3(0.0);
        float sumWx = 0.0;
        if (kWideBeam) {
            // Processed images wider than the source (the NES). The same beam, but cheap
            // enough for large windows: the profile's size comes once per line, from the
            // brightness under the pixel, not from every texel; and the farther neighbouring
            // line, which only reaches here with the tail of its profile, gets three taps.
            float pc = clamp(px - 0.5, 0.0, float(PW - 1));
            int i0 = int(pc);
            float3 c = mix(img.read(uint2(i0, L)).rgb, img.read(uint2(min(i0 + 1, PW - 1), L)).rgb, fract(pc));
            float bw = u.glare > 0.5 ? pow(max(max(c.r, c.g), c.b), 0.45) : 0.5;
            float sy = mix(u.beamMin, u.beamMax, bw);
            float sx = max(u.hSpot * (1.0 + 0.6 * bw * u.glare), 0.05) * u.hScale;
            float fall = -0.5 / (sx * sx);
            int Rk = k != 0 && (k < 0) == (fy > 0.0) ? 1 : int(u.hRadius);
            for (int xi = -Rk; xi <= Rk; xi++) {
                float dx = px - (float(x0 + xi) + 0.5);
                float wx = exp(dx * dx * fall);
                aPlain += img.read(uint2(clamp(x0 + xi, 0, PW - 1), L)).rgb * wx;
                sumWx += wx;
            }
            aBeam = aPlain * (exp(-dy * dy / (2.0 * sy * sy)) * (0.4 / sy));
            aPlain *= wyTri;
        } else {
            for (int xi = -R; xi <= R; xi++) {
                int X = clamp(x0 + xi, 0, PW - 1);
                float dx = px - (float(x0 + xi) + 0.5);
                float3 t = img.read(uint2(X, L)).rgb;
                float lum = max(max(t.r, t.g), t.b);
                float b = pow(lum, 0.45);                        // perceptual brightness
                // With glare on, bright lines/spots widen and spill onto dark
                // neighbours (halation); off, every pixel gets the same profile.
                float bw = u.glare > 0.5 ? b : 0.5;
                float sy = mix(u.beamMin, u.beamMax, bw);
                // hSpot is in source pixels.
                float sx = max(u.hSpot * (1.0 + 0.6 * bw * u.glare), 0.05) * u.hScale;
                float wx = exp(-dx * dx / (2.0 * sx * sx));
                float wyBeam = exp(-dy * dy / (2.0 * sy * sy)) * (0.4 / sy);   // energy-conserving
                aBeam += t * wx * wyBeam;
                aPlain += t * wx * wyTri;
                sumWx += wx;
            }
        }
        sumWx = max(sumWx, 1e-4);
        col += aBeam / sumWx;
        plain += aPlain / sumWx;
    }
    col = mix(plain, col, u.scanlines);

    // Vignette + hum bar + noise
    col *= 1.0 - u.vignette * smoothstep(0.35, 1.25, length(cs));
    if (u.hum > 0.0) {
        float band = sin(6.2831853 * (suv.y * 1.0 - u.time * 0.12));
        col *= 1.0 + u.hum * 0.35 * band;
    }
    if (u.noise > 0.0) {
        float n = hash12(pix + float2(fract(u.time) * 173.0, fract(u.time * 3.1) * 91.0)) - 0.5;
        col += n * u.noise * 0.35 * (0.25 + col);
    }

    // Shadow mask / aperture grille in drawable pixels.
    float3 m = float3(1.0);
    if (u.maskType > 0.5 && u.maskStrength > 0.0) {
        float2 mp = (pix - rectO) / max(u.maskScale, 0.25);
        float3 w;
        if (u.maskType < 1.5) {
            w = stripeWeights(fract(mp.x / 3.0));
        } else {
            float row = floor(mp.y / 3.0);
            float xs = mp.x + fmod(row, 2.0) * 1.5;
            w = stripeWeights(fract(xs / 3.0));
            float gy = fract(mp.y / 3.0);
            float gap = smoothstep(0.0, 0.2, gy) * (1.0 - smoothstep(0.78, 0.98, gy));
            w *= gap * 1.25;
        }
        m = mix(float3(1.0), w, u.maskStrength);
    }
    col = col * m;

    // Bloom / halation is added after the mask (glass haze isn't masked).
    if (u.bloom > 0.0) {
        float2 buv = u.cropY > 0.0 ? float2(suv.x, (suv.y * (u.srcH - 2.0 * u.cropY) + u.cropY) / u.srcH) : suv;
        col += bloomTex.sample(lin, buv).rgb * u.bloom;
    }

    return float4(max(col, 0.0) * edge, 1.0);
}
