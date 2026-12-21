#include "video/GL.h"

#include <SDL3/SDL.h>

#include "platform/Log.h"

namespace zxgl {

Funcs gl;

bool load() {
    bool ok = true;
#define X(ret, name, args)                                                           \
    gl.name = reinterpret_cast<ret(APIENTRY*) args>(SDL_GL_GetProcAddress("gl" #name)); \
    if (!gl.name) { zx::log("missing GL function gl%s", #name); ok = false; }
    ZX_GL_FUNCS(X)
#undef X
    return ok;
}

}  // namespace zxgl
