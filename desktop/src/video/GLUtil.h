// Small RAII helpers over the GL loader: shader programs, textures, render targets, the
// full-screen triangle. Used by every display pipeline (raw now, CRT in Phase 2).
#pragma once
#include <string>
#include <vector>

#include "video/GL.h"

namespace zx {

class ShaderProgram {
public:
    ShaderProgram() = default;
    ~ShaderProgram() { reset(); }
    ShaderProgram(const ShaderProgram&) = delete;
    ShaderProgram& operator=(const ShaderProgram&) = delete;

    // `source` has no #version line; it is compiled twice with VERTEX_SHADER / FRAGMENT_SHADER defined.
    // `defines` are extra "#define NAME value" lines (use them to pick one program out of a shared file).
    bool build(const std::string& source, const std::string& defines, std::string& error);
    void reset();
    void use() const { gl.UseProgram(id_); }
    GLint uniform(const char* name) const { return gl.GetUniformLocation(id_, name); }
    GLuint id() const { return id_; }
    explicit operator bool() const { return id_ != 0; }

private:
    GLuint id_ = 0;
};

class Texture2D {
public:
    Texture2D() = default;
    ~Texture2D() { reset(); }
    Texture2D(const Texture2D&) = delete;
    Texture2D& operator=(const Texture2D&) = delete;

    // Allocates storage (data may be null). filter: GL_NEAREST / GL_LINEAR.
    void create(int w, int h, GLint internalFormat, GLenum format, GLenum type, GLint filter,
                const void* data = nullptr);
    void reset();
    GLuint id() const { return id_; }
    int width() const { return w_; }
    int height() const { return h_; }

private:
    GLuint id_ = 0;
    int w_ = 0, h_ = 0;
};

// A texture + FBO pair, for the offscreen passes of Phase 2.
class RenderTarget {
public:
    RenderTarget() = default;
    ~RenderTarget() { reset(); }
    RenderTarget(const RenderTarget&) = delete;
    RenderTarget& operator=(const RenderTarget&) = delete;

    bool create(int w, int h, GLint internalFormat, GLenum format, GLenum type, GLint filter);
    void reset();
    void bind() const;   // binds the FBO and sets the viewport
    GLuint texture() const { return tex_.id(); }

private:
    Texture2D tex_;
    GLuint fbo_ = 0;
};

// Empty VAO + glDrawArrays(GL_TRIANGLES, 0, 3): the vertex shader builds the triangle from gl_VertexID.
class FullscreenTriangle {
public:
    void init();
    void shutdown();
    void draw() const;
    void drawStrip(int vertices) const;   // GL_TRIANGLE_STRIP with the same empty VAO

private:
    GLuint vao_ = 0;
};

}  // namespace zx
