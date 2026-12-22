#include "video/GLUtil.h"

#include "platform/Log.h"

namespace zx {

static GLuint compile(GLenum type, const std::string& src, std::string& error) {
    GLuint s = gl.CreateShader(type);
    const GLchar* p = src.c_str();
    gl.ShaderSource(s, 1, &p, nullptr);
    gl.CompileShader(s);
    GLint ok = 0;
    gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[2048];
        GLsizei n = 0;
        gl.GetShaderInfoLog(s, sizeof buf, &n, buf);
        error += std::string(type == GL_VERTEX_SHADER ? "vertex: " : "fragment: ") + buf + "\n";
        gl.DeleteShader(s);
        return 0;
    }
    return s;
}

bool ShaderProgram::build(const std::string& source, const std::string& defines, std::string& error) {
    reset();
    const std::string head = "#version 330 core\n" + defines + "\n";
    GLuint vs = compile(GL_VERTEX_SHADER, head + "#define VERTEX_SHADER 1\n" + source, error);
    GLuint fs = compile(GL_FRAGMENT_SHADER, head + "#define FRAGMENT_SHADER 1\n" + source, error);
    if (!vs || !fs) {
        if (vs) gl.DeleteShader(vs);
        if (fs) gl.DeleteShader(fs);
        return false;
    }
    GLuint p = gl.CreateProgram();
    gl.AttachShader(p, vs);
    gl.AttachShader(p, fs);
    gl.LinkProgram(p);
    gl.DeleteShader(vs);
    gl.DeleteShader(fs);
    GLint ok = 0;
    gl.GetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[2048];
        GLsizei n = 0;
        gl.GetProgramInfoLog(p, sizeof buf, &n, buf);
        error += std::string("link: ") + buf + "\n";
        gl.DeleteProgram(p);
        return false;
    }
    id_ = p;
    return true;
}

void ShaderProgram::reset() {
    if (id_) gl.DeleteProgram(id_);
    id_ = 0;
}

void Texture2D::create(int w, int h, GLint internalFormat, GLenum format, GLenum type, GLint filter, const void* data) {
    reset();
    w_ = w; h_ = h;
    gl.GenTextures(1, &id_);
    gl.BindTexture(GL_TEXTURE_2D, id_);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.TexImage2D(GL_TEXTURE_2D, 0, internalFormat, w, h, 0, format, type, data);
}

void Texture2D::reset() {
    if (id_) gl.DeleteTextures(1, &id_);
    id_ = 0;
}

bool RenderTarget::create(int w, int h, GLint internalFormat, GLenum format, GLenum type, GLint filter) {
    reset();
    tex_.create(w, h, internalFormat, format, type, filter);
    gl.GenFramebuffers(1, &fbo_);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo_);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_.id(), 0);
    bool ok = gl.CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) { log("framebuffer %dx%d incomplete", w, h); reset(); }
    return ok;
}

void RenderTarget::reset() {
    if (fbo_) gl.DeleteFramebuffers(1, &fbo_);
    fbo_ = 0;
    tex_.reset();
}

void RenderTarget::bind() const {
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo_);
    gl.Viewport(0, 0, tex_.width(), tex_.height());
}

void FullscreenTriangle::init() { gl.GenVertexArrays(1, &vao_); }
void FullscreenTriangle::shutdown() {
    if (vao_) gl.DeleteVertexArrays(1, &vao_);
    vao_ = 0;
}
void FullscreenTriangle::draw() const {
    gl.BindVertexArray(vao_);
    gl.DrawArrays(GL_TRIANGLES, 0, 3);
}
void FullscreenTriangle::drawStrip(int vertices) const {
    gl.BindVertexArray(vao_);
    gl.DrawArrays(GL_TRIANGLE_STRIP, 0, vertices);
}

}  // namespace zx
