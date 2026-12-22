// Minimal OpenGL 3.3 core loader (functions resolved through SDL_GL_GetProcAddress).
// Usage: call zxgl::load() once after the context is current, then gl.Xxx(...) (no "gl" prefix).
// Add new entry points to GL_FUNCS below.
#pragma once
#include <SDL3/SDL_opengl.h>

namespace zxgl {

// X(return type, name without "gl", (args))
#define ZX_GL_FUNCS(X)                                                                                     \
    X(void, Viewport, (GLint x, GLint y, GLsizei w, GLsizei h))                                           \
    X(void, Scissor, (GLint x, GLint y, GLsizei w, GLsizei h))                                            \
    X(void, Enable, (GLenum cap))                                                                         \
    X(void, Disable, (GLenum cap))                                                                        \
    X(void, Clear, (GLbitfield mask))                                                                     \
    X(void, ClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a))                                     \
    X(void, BlendFunc, (GLenum s, GLenum d))                                                              \
    X(void, PixelStorei, (GLenum pname, GLint param))                                                     \
    X(void, ReadPixels, (GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void* data))    \
    X(void, ReadBuffer, (GLenum src))                                                                     \
    X(const GLubyte*, GetString, (GLenum name))                                                           \
    X(GLenum, GetError, (void))                                                                           \
    X(void, GetIntegerv, (GLenum pname, GLint* data))                                                     \
    X(void, GenTextures, (GLsizei n, GLuint* tex))                                                        \
    X(void, DeleteTextures, (GLsizei n, const GLuint* tex))                                               \
    X(void, BindTexture, (GLenum target, GLuint tex))                                                     \
    X(void, ActiveTexture, (GLenum unit))                                                                 \
    X(void, TexImage2D, (GLenum t, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint border,           \
                         GLenum fmt, GLenum type, const void* data))                                      \
    X(void, TexSubImage2D, (GLenum t, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt,    \
                            GLenum type, const void* data))                                               \
    X(void, TexParameteri, (GLenum t, GLenum pname, GLint param))                                         \
    X(void, GenerateMipmap, (GLenum target))                                                              \
    X(void, GenFramebuffers, (GLsizei n, GLuint* fbo))                                                    \
    X(void, DeleteFramebuffers, (GLsizei n, const GLuint* fbo))                                           \
    X(void, BindFramebuffer, (GLenum target, GLuint fbo))                                                 \
    X(void, FramebufferTexture2D, (GLenum target, GLenum att, GLenum textarget, GLuint tex, GLint level)) \
    X(GLenum, CheckFramebufferStatus, (GLenum target))                                                    \
    X(void, GenVertexArrays, (GLsizei n, GLuint* arrays))                                                 \
    X(void, DeleteVertexArrays, (GLsizei n, const GLuint* arrays))                                        \
    X(void, BindVertexArray, (GLuint array))                                                              \
    X(void, GenBuffers, (GLsizei n, GLuint* buffers))                                                     \
    X(void, DeleteBuffers, (GLsizei n, const GLuint* buffers))                                            \
    X(void, BindBuffer, (GLenum target, GLuint buffer))                                                   \
    X(void, BindBufferBase, (GLenum target, GLuint index, GLuint buffer))                                 \
    X(void, BufferData, (GLenum target, GLsizeiptr size, const void* data, GLenum usage))                 \
    X(void, BufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size, const void* data))           \
    X(GLuint, GetUniformBlockIndex, (GLuint program, const GLchar* name))                                 \
    X(void, UniformBlockBinding, (GLuint program, GLuint index, GLuint binding))                          \
    X(void, DrawArrays, (GLenum mode, GLint first, GLsizei count))                                        \
    X(GLuint, CreateShader, (GLenum type))                                                                \
    X(void, ShaderSource, (GLuint s, GLsizei count, const GLchar* const* str, const GLint* len))          \
    X(void, CompileShader, (GLuint s))                                                                    \
    X(void, GetShaderiv, (GLuint s, GLenum pname, GLint* p))                                              \
    X(void, GetShaderInfoLog, (GLuint s, GLsizei max, GLsizei* len, GLchar* log))                         \
    X(void, DeleteShader, (GLuint s))                                                                     \
    X(GLuint, CreateProgram, (void))                                                                      \
    X(void, AttachShader, (GLuint p, GLuint s))                                                           \
    X(void, LinkProgram, (GLuint p))                                                                      \
    X(void, GetProgramiv, (GLuint p, GLenum pname, GLint* v))                                             \
    X(void, GetProgramInfoLog, (GLuint p, GLsizei max, GLsizei* len, GLchar* log))                        \
    X(void, DeleteProgram, (GLuint p))                                                                    \
    X(void, UseProgram, (GLuint p))                                                                       \
    X(GLint, GetUniformLocation, (GLuint p, const GLchar* name))                                          \
    X(void, Uniform1i, (GLint loc, GLint v))                                                              \
    X(void, Uniform1ui, (GLint loc, GLuint v))                                                            \
    X(void, Uniform1f, (GLint loc, GLfloat v))                                                            \
    X(void, Uniform2f, (GLint loc, GLfloat a, GLfloat b))                                                 \
    X(void, Uniform4f, (GLint loc, GLfloat a, GLfloat b, GLfloat c, GLfloat d))                           \
    X(void, Uniform4fv, (GLint loc, GLsizei count, const GLfloat* v))                                     \
    X(void, Uniform1fv, (GLint loc, GLsizei count, const GLfloat* v))

struct Funcs {
#define X(ret, name, args) ret(APIENTRY* name) args = nullptr;
    ZX_GL_FUNCS(X)
#undef X
};

extern Funcs gl;

// Resolves all entry points; returns false (and logs) if any is missing.
bool load();

}  // namespace zxgl

using zxgl::gl;
