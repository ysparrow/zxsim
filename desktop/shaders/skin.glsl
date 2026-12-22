// The skin: an image with premultiplied alpha over the finished picture (raw or CRT).
#ifdef VERTEX_SHADER
uniform vec4 u_frame;   // x, y, width, height of the frame as fractions of the framebuffer, origin top-left
out vec2 v_uv;
void main() {
    vec2 uv = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));   // triangle strip of 4
    vec2 p = u_frame.xy + uv * u_frame.zw;
    gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
    v_uv = uv;
}
#endif

#ifdef FRAGMENT_SHADER
uniform sampler2D u_skin;   // trilinear, row 0 = top
in vec2 v_uv;
out vec4 o_color;
void main() { o_color = texture(u_skin, v_uv); }
#endif
