// crt.glsl - ZXSim CRT pipeline (port of Sources/ZXSim/Resources/CRT.metal).
// One file, several programs: ShaderProgram::build() is called with PASS_FRAME / PASS_NES_FRAME /
// PASS_BLEND / PASS_BLUR / PASS_DISPLAY defined (the #version line and VERTEX_SHADER/FRAGMENT_SHADER come from the loader).
//
//   PASS_FRAME   (once per emulated frame, RGBA16F linear light; 352x296 for the Spectrum. The
//                processed image may be `hScale` times wider than the source.)
//                palette -> PAL composite model (YUV low-pass at the 7 MHz pixel clock, optional
//                delay-line chroma averaging) -> linear light -> phosphor persistence.
//   PASS_NES_FRAME  the same for the NES (512x240, two pixels per dot): a decoder of the PPU's
//                composite signal (see video/NesComposite.h).
//   PASS_BLEND   (per display refresh) mix of two consecutive persisted frames by emulated-frame timing.
//   PASS_BLUR    separable Gaussian at half resolution for bloom / halation.
//   PASS_DISPLAY (per display refresh, framebuffer resolution) barrel curvature, Gaussian beam,
//                horizontal spot, jitter, shadow mask / grille, bloom, vignette, noise, hum bar.
//                The default framebuffer is not sRGB-converted, so the result is sRGB-encoded here
//                (the Metal drawable did this in hardware).
//
// Texture space: row 0 of every texture is the top picture row (the same order as the index texture).
// Offscreen passes therefore write texel (x,y) from gl_FragCoord.xy directly; only the display pass
// flips y to get a top-left pixel origin like Metal's [[position]].

#ifdef VERTEX_SHADER
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
#endif

#ifdef FRAGMENT_SHADER

// Must match Renderer makeUniforms() (36 floats, same order as Renderer.swift / CRT.metal).
layout(std140) uniform Uniforms {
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
    float hRadius;       // 34  horizontal beam loop radius, processed pixels (WIDE_BEAM)
    float indexMask;     // 35  palette size - 1
};

out vec4 o_color;

#if defined(PASS_FRAME) || defined(PASS_NES_FRAME)
// Common end of the frame passes: CRT gamma, brightness and phosphor persistence in linear light
// (emitted light adds) against the previous persisted frame.
vec4 finishFrame(vec3 rgb, vec3 old) {
    vec3 lin = pow(rgb, vec3(crtGamma)) * brightness;   // linear light
    return vec4(phosphorDecay > 0.0 ? mix(lin, old, phosphorDecay) : lin, 1.0);
}
#endif

#ifdef PASS_FRAME
uniform usampler2D u_idx;   // palette indices
uniform sampler2D u_prev;   // previous persisted frame (RGBA16F, linear light)
uniform sampler2D u_pal;    // sRGB palette, one row

vec3 rgb2yuv(vec3 c) {
    float y = dot(c, vec3(0.299, 0.587, 0.114));
    return vec3(y, 0.492 * (c.b - y), 0.877 * (c.r - y));
}
vec3 yuv2rgb(vec3 c) {
    return vec3(c.x + 1.13983 * c.z,
                c.x - 0.39465 * c.y - 0.58060 * c.z,
                c.x + 2.03211 * c.y);
}
vec3 palAt(ivec2 q) { return texelFetch(u_pal, ivec2(int(texelFetch(u_idx, q, 0).r & uint(indexMask)), 0), 0).rgb; }

void main() {
    ivec2 sz = textureSize(u_idx, 0);
    int W = sz.x, H = sz.y;
    // `op` is the output (processed) pixel, `p` the source pixel under it.
    ivec2 op = clamp(ivec2(gl_FragCoord.xy), ivec2(0), ivec2(textureSize(u_prev, 0).x - 1, H - 1));
    ivec2 p = ivec2(op.x / max(int(hScale), 1), op.y);
    vec3 yuv;
    if (palEnabled > 0.5) {
        // One pixel = one sample of the 7 MHz pixel clock; luma and chroma are separate Gaussian low-pass filters.
        float sc = max(sigmaC, 0.05), sl = max(sigmaL, 0.05);
        int R = min(10, int(ceil(3.0 * max(sc, sl))));
        float yAcc = 0.0, wy = 0.0, wc = 0.0;
        vec2 c0 = vec2(0.0), c1 = vec2(0.0);
        bool useDL = delayLine > 0.001 && p.y > 0;
        for (int i = -R; i <= R; i++) {
            int x = clamp(p.x + i, 0, W - 1);
            float d2 = float(i * i);
            float gL = exp(-d2 / (2.0 * sl * sl));
            float gC = exp(-d2 / (2.0 * sc * sc));
            vec3 a = rgb2yuv(palAt(ivec2(x, p.y)));
            yAcc += a.x * gL; wy += gL;
            c0 += a.yz * gC;  wc += gC;
            if (useDL) {
                vec3 b = rgb2yuv(palAt(ivec2(x, p.y - 1)));
                c1 += b.yz * gC;
            }
        }
        vec2 c = c0 / wc;
        // PAL delay line: chroma of this line averaged with the previous line.
        if (useDL) c = mix(c, 0.5 * (c + c1 / wc), delayLine);
        yuv = vec3(yAcc / wy, c * saturation);
    } else {
        vec3 a = rgb2yuv(palAt(p));
        yuv = vec3(a.x, a.yz * saturation);
    }
    vec3 rgb = clamp(yuv2rgb(yuv), 0.0, 1.0);
    o_color = finishFrame(rgb, texelFetch(u_prev, op, 0).rgb);
}
#endif

#ifdef PASS_NES_FRAME
// Composite signal decoder of the NES. Must match video/NesComposite.cpp.
uniform usampler2D u_idx;    // 256x240 R16UI: colour (6 bits), emphasis (3 bits)
uniform sampler2D u_prev;    // previous persisted frame (two pixels per dot)
uniform sampler2D u_pal;     // sRGB palette, 512x1
uniform sampler2D u_table;   // 512x13: the signal of every pixel at 12 phases, then its mean
// [0] phase of dot (0,0) in 1/12 cycles, phase per line, samples per dot, PAL (V switch, delay line)
// [1] line 0 is an odd (-V) line, kernel length, radius (first tap = centre - radius), dot crawl
//     (0: no subcarrier in luma ... 1: the signal through the notch)
// [2] (2cos, 2sin) of the reference at each phase, two phases per vector
// [8], [32], [56] kernels: luma plain, luma notched, chroma; 96 weights each
layout(std140) uniform NesParams { vec4 np[80]; };
const int kTaps = 96;

float weight(int base, int j) { return np[base + (j >> 2)][j & 3]; }
vec2 reference(int p) { vec4 v = np[2 + (p >> 1)]; return (p & 1) == 0 ? v.xy : v.zw; }
int pixelAt(int x, int y, int W) { return int(texelFetch(u_idx, ivec2(clamp(x, 0, W - 1), y), 0).r & 511u); }
float signalAt(int pixel, int row) { return texelFetch(u_table, ivec2(pixel, row), 0).r; }

int wrap12(int n) { int p = n % 12; return p < 0 ? p + 12 : p; }

void main() {
    ivec2 sz = textureSize(u_idx, 0);
    int W = sz.x, H = sz.y;
    ivec2 op = clamp(ivec2(gl_FragCoord.xy), ivec2(0), ivec2(textureSize(u_prev, 0).x - 1, H - 1));
    int x = op.x / 2, y = op.y;
    vec3 old = texelFetch(u_prev, op, 0).rgb;

    if (palEnabled < 0.5) {                          // RGB monitor: the palette as it is
        vec3 c = texelFetch(u_pal, ivec2(pixelAt(x, y, W), 0), 0).rgb;
        float l = dot(c, vec3(0.299, 0.587, 0.114));
        o_color = finishFrame(clamp(l + (c - l) * saturation, 0.0, 1.0), old);
        return;
    }

    int spd = int(np[0].z), count = min(int(np[1].y), kTaps);
    bool isPal = np[0].w > 0.5;
    // On a PAL odd line the colour generator runs mirrored about the U axis (13 - p), signal and reference
    // alike, so flat colours are unchanged while everything that is not flat chroma changes sign in V,
    // as on a real set.
    bool odd = isPal && ((int(np[1].x) + y) & 1) != 0;
    bool useDL = isPal && delayLine > 0.001 && y > 0;
    // First sample of the window (sample i of the line covers [i, i+1)).
    int first = ((2 * op.x + 1) * spd) / 4 - int(np[1].z);
    int perLine = int(np[0].y);
    int lineStart = int(np[0].x) + y * perLine;

    // Walk the window dot by dot; outside the picture the edge dot goes on.
    int dotX = (first + 1024 * spd) / spd - 1024;
    int inDot = first - dotX * spd;
    int c0 = pixelAt(dotX, y, W);
    int c1 = useDL ? pixelAt(dotX, y - 1, W) : c0;
    float mean0 = signalAt(c0, 12);
    int p0 = wrap12(lineStart + first);
    int p1 = wrap12(lineStart - perLine + first);

    float yPlain = 0.0, yNotched = 0.0;
    vec2 uv0 = vec2(0.0), uv1 = vec2(0.0);
    for (int j = 0; j < count; j++) {
        int q = odd ? (13 - p0) % 12 : p0;
        float v = signalAt(c0, q), wc = weight(56, j);
        yPlain += weight(8, j) * mean0;
        yNotched += weight(32, j) * v;
        uv0 += wc * v * reference(q);
        if (useDL) {
            int q1 = odd ? p1 : (13 - p1) % 12;      // the line above has the other parity
            uv1 += wc * signalAt(c1, q1) * reference(q1);
            p1 = p1 == 11 ? 0 : p1 + 1;
        }
        p0 = p0 == 11 ? 0 : p0 + 1;
        if (++inDot == spd) {
            inDot = 0;
            dotX++;
            c0 = pixelAt(dotX, y, W);
            mean0 = signalAt(c0, 12);
            if (useDL) c1 = pixelAt(dotX, y - 1, W);
        }
    }
    vec2 uv = useDL ? mix(uv0, 0.5 * (uv0 + uv1), delayLine) : uv0;
    uv *= saturation;
    float luma = mix(yPlain, yNotched, np[1].w);
    // The matrix of colour.c.
    vec3 rgb = vec3(luma + 1.140 * uv.y,
                    luma - 0.395 * uv.x - 0.581 * uv.y,
                    luma + 2.032 * uv.x);
    o_color = finishFrame(clamp(rgb, 0.0, 1.0), old);
}
#endif

#ifdef PASS_BLEND
uniform sampler2D u_a;
uniform sampler2D u_b;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    o_color = vec4(mix(texelFetch(u_a, p, 0).rgb, texelFetch(u_b, p, 0).rgb, blendAlpha), 1.0);
}
#endif

#ifdef PASS_BLUR
uniform sampler2D u_src;    // bilinear
uniform vec4 u_dir;         // xy = uv step, zw = 1 / target size
void main() {
    vec2 uv = gl_FragCoord.xy * u_dir.zw;
    const float w[5] = float[5](0.2270270270, 0.1945945946, 0.1216216216, 0.0540540541, 0.0162162162);
    vec3 acc = texture(u_src, uv).rgb * w[0];
    for (int i = 1; i < 5; i++) {
        vec2 o = u_dir.xy * float(i);
        acc += texture(u_src, uv + o).rgb * w[i];
        acc += texture(u_src, uv - o).rgb * w[i];
    }
    o_color = vec4(acc, 1.0);
}
#endif

#ifdef PASS_DISPLAY
uniform sampler2D u_img;    // blended frame, read with texelFetch
uniform sampler2D u_bloom;  // bilinear (or the 1x1 black texture)
uniform float u_fbH;        // framebuffer height (gl_FragCoord has its origin at the bottom)

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

vec3 stripeWeights(float t) {
    // t in [0,1): position inside an RGB triad. Per-channel coverage, scaled so the average over the triad is 1.
    vec3 w;
    for (int k = 0; k < 3; k++) {
        float centre = (float(k) + 0.5) / 3.0;
        float d = abs(fract(t - centre + 0.5) - 0.5);
        w[k] = 1.0 - smoothstep(0.10, 0.23, d);
    }
    return w * 3.0;
}

vec3 srgbEncode(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, c * 12.92, lessThanEqual(c, vec3(0.0031308)));
}

void main() {
    vec2 pix = vec2(gl_FragCoord.x, u_fbH - gl_FragCoord.y);   // top-left origin, as Metal's [[position]]
    vec2 rectO = vec2(rectX, rectY), rectS = vec2(rectW, rectH);
    vec2 uv = (pix - rectO) / rectS;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) { o_color = vec4(0.0, 0.0, 0.0, 1.0); return; }

    // Barrel distortion + rounded corners.
    vec2 c = uv * 2.0 - 1.0;
    vec2 cs = c * vec2(1.0 + curvature * c.y * c.y, 1.0 + curvature * c.x * c.x);
    float r = clamp(corner, 0.0, 0.45);
    vec2 q = max(abs(cs) - (1.0 - r), 0.0);
    float sd = length(q) - r;
    float aa = 3.0 / min(rectS.x, rectS.y);
    float edge = 1.0 - smoothstep(-aa, 0.0, sd);
    if (edge <= 0.0) { o_color = vec4(0.0, 0.0, 0.0, 1.0); return; }

    vec2 suv = cs * 0.5 + 0.5;
    vec2 srcSize = vec2(srcW, srcH);
    // source-pixel coordinates, pixel centres at +0.5 (cropped lines are outside)
    vec2 sp = suv * vec2(srcW, srcH - 2.0 * cropY) + vec2(0.0, cropY);

    // Worn-TV horizontal jitter: per-scanline displacement + slow wobble.
    if (jitter > 0.0) {
        float lineY = floor(sp.y);
        float jr = hash12(vec2(lineY, floor(time * 25.0)));
        sp.x += (jr - 0.5) * jitter * (jr > 0.5 ? 1.5 : 0.4);
        sp.x += jitter * 0.5 * sin(sp.y * 0.06 + time * 1.3) * sin(time * 0.37);
    }

    int W = int(srcSize.x), H = int(srcSize.y);
    int line0 = int(floor(sp.y));
    float fy = sp.y - (float(line0) + 0.5);
    // Horizontally the beam is evaluated in processed pixels.
    float px = sp.x * hScale;
    int PW = W * int(hScale);
    int x0 = int(floor(px));
    vec3 col = vec3(0.0), plain = vec3(0.0);
    for (int k = -1; k <= 1; k++) {
        int L = clamp(line0 + k, 0, H - 1);
        float dy = fy - float(k);
        float wyTri = max(0.0, 1.0 - abs(dy));
        vec3 aBeam = vec3(0.0), aPlain = vec3(0.0);
        float sumWx = 0.0;
#ifdef WIDE_BEAM
        // Processed images wider than the source (the NES). The same beam, but cheap enough for large
        // windows: the profile's size comes once per line, from the brightness under the pixel, not from
        // every texel; and the farther neighbouring line, which only reaches here with the tail of its
        // profile, gets three taps.
        float pc = clamp(px - 0.5, 0.0, float(PW - 1));
        int i0 = int(pc);
        vec3 under = mix(texelFetch(u_img, ivec2(i0, L), 0).rgb, texelFetch(u_img, ivec2(min(i0 + 1, PW - 1), L), 0).rgb, fract(pc));
        float bw = glare > 0.5 ? pow(max(max(under.r, under.g), under.b), 0.45) : 0.5;
        float sy = mix(beamMin, beamMax, bw);
        float sx = max(hSpot * (1.0 + 0.6 * bw * glare), 0.05) * hScale;
        float fall = -0.5 / (sx * sx);
        int Rk = k != 0 && (k < 0) == (fy > 0.0) ? 1 : int(hRadius);
        for (int xi = -Rk; xi <= Rk; xi++) {
            float dx = px - (float(x0 + xi) + 0.5);
            float wx = exp(dx * dx * fall);
            aPlain += texelFetch(u_img, ivec2(clamp(x0 + xi, 0, PW - 1), L), 0).rgb * wx;
            sumWx += wx;
        }
        aBeam = aPlain * (exp(-dy * dy / (2.0 * sy * sy)) * (0.4 / sy));
        aPlain *= wyTri;
#else
        for (int xi = -2; xi <= 2; xi++) {
            int X = clamp(x0 + xi, 0, PW - 1);
            float dx = px - (float(x0 + xi) + 0.5);
            vec3 t = texelFetch(u_img, ivec2(X, L), 0).rgb;
            float lum = max(max(t.r, t.g), t.b);
            float b = pow(lum, 0.45);                        // perceptual brightness
            // With glare on, bright lines/spots widen and spill onto dark neighbours (halation).
            float bw = glare > 0.5 ? b : 0.5;
            float sy = mix(beamMin, beamMax, bw);
            float sx = max(hSpot * (1.0 + 0.6 * bw * glare), 0.05) * hScale;   // hSpot is in source pixels
            float wx = exp(-dx * dx / (2.0 * sx * sx));
            float wyBeam = exp(-dy * dy / (2.0 * sy * sy)) * (0.4 / sy);   // energy-conserving
            aBeam += t * wx * wyBeam;
            aPlain += t * wx * wyTri;
            sumWx += wx;
        }
#endif
        sumWx = max(sumWx, 1e-4);
        col += aBeam / sumWx;
        plain += aPlain / sumWx;
    }
    col = mix(plain, col, scanlines);

    // Vignette + hum bar + noise
    col *= 1.0 - vignette * smoothstep(0.35, 1.25, length(cs));
    if (hum > 0.0) {
        float band = sin(6.2831853 * (suv.y * 1.0 - time * 0.12));
        col *= 1.0 + hum * 0.35 * band;
    }
    if (noise > 0.0) {
        float n = hash12(pix + vec2(fract(time) * 173.0, fract(time * 3.1) * 91.0)) - 0.5;
        col += n * noise * 0.35 * (0.25 + col);
    }

    // Shadow mask / aperture grille in framebuffer pixels.
    vec3 m = vec3(1.0);
    if (maskType > 0.5 && maskStrength > 0.0) {
        vec2 mp = (pix - rectO) / max(maskScale, 0.25);
        vec3 w;
        if (maskType < 1.5) {
            w = stripeWeights(fract(mp.x / 3.0));
        } else {
            float row = floor(mp.y / 3.0);
            float xs = mp.x + mod(row, 2.0) * 1.5;
            w = stripeWeights(fract(xs / 3.0));
            float gy = fract(mp.y / 3.0);
            float gap = smoothstep(0.0, 0.2, gy) * (1.0 - smoothstep(0.78, 0.98, gy));
            w *= gap * 1.25;
        }
        m = mix(vec3(1.0), w, maskStrength);
    }
    col = col * m;

    // Bloom / halation is added after the mask (glass haze isn't masked).
    if (bloom > 0.0) {
        vec2 buv = cropY > 0.0 ? vec2(suv.x, (suv.y * (srcH - 2.0 * cropY) + cropY) / srcH) : suv;
        col += texture(u_bloom, buv).rgb * bloom;
    }

    o_color = vec4(srgbEncode(max(col, 0.0) * edge), 1.0);
}
#endif

#endif  // FRAGMENT_SHADER
