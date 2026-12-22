// Raw pixels: palette lookup + nearest sampling. Compiled twice by ShaderProgram::build with
// VERTEX_SHADER / FRAGMENT_SHADER defined (the #version line is prepended by the loader).
#ifdef VERTEX_SHADER
void main() {
    // Full-screen triangle from gl_VertexID.
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
#endif

#ifdef FRAGMENT_SHADER
uniform usampler2D u_idx;   // palette indices (R8UI or R16UI), row 0 = top of the picture
uniform vec4 u_rect;        // picture rectangle in framebuffer pixels, origin top-left: x, y, w, h
uniform vec2 u_src;         // source size
uniform float u_cropY;      // source lines hidden at the top and at the bottom
uniform uint u_mask;        // palette size - 1
uniform float u_fbH;        // framebuffer height (gl_FragCoord has its origin at the bottom)
uniform sampler2D u_pal;      // sRGB palette, one row (the default framebuffer is not sRGB-converted)
out vec4 o_color;

void main() {
    vec2 frag = vec2(gl_FragCoord.x, u_fbH - gl_FragCoord.y);
    vec2 uv = (frag - u_rect.xy) / u_rect.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) {
        o_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    ivec2 p = ivec2(uv * vec2(u_src.x, u_src.y - 2.0 * u_cropY) + vec2(0.0, u_cropY));
    int i = int(texelFetch(u_idx, p, 0).r & u_mask);
    o_color = vec4(texelFetch(u_pal, ivec2(i, 0), 0).rgb, 1.0);
}
#endif
