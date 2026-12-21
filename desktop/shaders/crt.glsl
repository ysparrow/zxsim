// crt.glsl - ZXSim CRT pipeline (port of Sources/ZXSim/Resources/CRT.metal).
// One file, four programs: ShaderProgram::build() is called with PASS_FRAME / PASS_BLEND /
// PASS_BLUR / PASS_DISPLAY defined (the #version line and VERTEX_SHADER/FRAGMENT_SHADER come from the loader).
//
//   PASS_FRAME   (once per emulated frame, 352x296, RGBA16F linear light)
//                palette -> PAL composite model (YUV low-pass at the 7 MHz pixel clock, optional
//                delay-line chroma averaging) -> linear light -> phosphor persistence.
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

// Must match Renderer makeUniforms() (32 floats, same order as Renderer.swift / CRT.metal).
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
    float srcW;          // 29
    float srcH;          // 30
    float glare;         // 31  1 = bright pixels widen the beam (halation)
};

out vec4 o_color;

#ifdef PASS_FRAME
uniform usampler2D u_idx;   // 352x296 R8UI palette indices
uniform sampler2D u_prev;   // previous persisted frame (RGBA16F, linear light)
uniform vec4 u_pal[16];     // sRGB palette

vec3 rgb2yuv(vec3 c) {
    float y = dot(c, vec3(0.299, 0.587, 0.114));
    return vec3(y, 0.492 * (c.b - y), 0.877 * (c.r - y));
}
vec3 yuv2rgb(vec3 c) {
    return vec3(c.x + 1.13983 * c.z,
                c.x - 0.39465 * c.y - 0.58060 * c.z,
                c.x + 2.03211 * c.y);
}
vec3 palAt(ivec2 q) { return u_pal[texelFetch(u_idx, q, 0).r & 15u].rgb; }

void main() {
    ivec2 sz = textureSize(u_idx, 0);
    int W = sz.x, H = sz.y;
    ivec2 p = clamp(ivec2(gl_FragCoord.xy), ivec2(0), ivec2(W - 1, H - 1));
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
    vec3 lin = pow(rgb, vec3(crtGamma)) * brightness;   // linear light
    // Phosphor persistence in linear light (emitted light adds).
    vec3 old = texelFetch(u_prev, p, 0).rgb;
    o_color = vec4(phosphorDecay > 0.0 ? mix(lin, old, phosphorDecay) : lin, 1.0);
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
    vec2 sp = suv * srcSize;      // source-pixel coordinates, pixel centres at +0.5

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
    int x0 = int(floor(sp.x));
    vec3 col = vec3(0.0), plain = vec3(0.0);
    for (int k = -1; k <= 1; k++) {
        int L = clamp(line0 + k, 0, H - 1);
        float dy = fy - float(k);
        float wyTri = max(0.0, 1.0 - abs(dy));
        vec3 aBeam = vec3(0.0), aPlain = vec3(0.0);
        float sumWx = 0.0;
        for (int xi = -2; xi <= 2; xi++) {
            int X = clamp(x0 + xi, 0, W - 1);
            float dx = sp.x - (float(x0 + xi) + 0.5);
            vec3 t = texelFetch(u_img, ivec2(X, L), 0).rgb;
            float lum = max(max(t.r, t.g), t.b);
            float b = pow(lum, 0.45);                        // perceptual brightness
            // With glare on, bright lines/spots widen and spill onto dark neighbours (halation).
            float bw = glare > 0.5 ? b : 0.5;
            float sy = mix(beamMin, beamMax, bw);
            float sx = max(hSpot * (1.0 + 0.6 * bw * glare), 0.05);
            float wx = exp(-dx * dx / (2.0 * sx * sx));
            float wyBeam = exp(-dy * dy / (2.0 * sy * sy)) * (0.4 / sy);   // energy-conserving
            aBeam += t * wx * wyBeam;
            aPlain += t * wx * wyTri;
            sumWx += wx;
        }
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
    if (bloom > 0.0) col += texture(u_bloom, suv).rgb * bloom;

    o_color = vec4(srgbEncode(max(col, 0.0) * edge), 1.0);
}
#endif

#endif  // FRAGMENT_SHADER
