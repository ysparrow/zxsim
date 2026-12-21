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
uniform usampler2D u_idx;   // 352x296 R8UI palette indices, row 0 = top of the picture
uniform vec4 u_rect;        // picture rectangle in framebuffer pixels, origin top-left: x, y, w, h
uniform vec2 u_src;         // source size (352, 296)
uniform float u_fbH;        // framebuffer height (gl_FragCoord has its origin at the bottom)
uniform vec4 u_pal[16];     // sRGB palette (the default framebuffer is not sRGB-converted)
out vec4 o_color;

void main() {
    vec2 frag = vec2(gl_FragCoord.x, u_fbH - gl_FragCoord.y);
    vec2 uv = (frag - u_rect.xy) / u_rect.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) {
        o_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    ivec2 p = ivec2(uv * u_src);
    o_color = vec4(u_pal[texelFetch(u_idx, p, 0).r & 15u].rgb, 1.0);
}
#endif
