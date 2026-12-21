// ZXSim desktop entry point (SDL3 + Dear ImGui + OpenGL 3.3 core).
#include <SDL3/SDL_main.h>

#include "app/App.h"

int main(int argc, char** argv) {
    zx::App app;
    return app.run(argc, argv);
}
