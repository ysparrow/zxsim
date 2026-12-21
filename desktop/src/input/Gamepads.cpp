#include "input/Gamepads.h"

#include "input/KeyMap.h"
#include "platform/Log.h"

namespace zx {

namespace {
constexpr int kDeadZone = 16384;   // half of the axis range, like the Swift 0.5 threshold
}

void Gamepads::open() {
    int n = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n; ++i) add(ids[i]);
    SDL_free(ids);
}

void Gamepads::close() {
    for (Pad& p : pads_) SDL_CloseGamepad(p.pad);
    pads_.clear();
}

void Gamepads::add(SDL_JoystickID id) {
    for (const Pad& p : pads_)
        if (p.id == id) return;
    SDL_Gamepad* g = SDL_OpenGamepad(id);
    if (!g) { log("gamepad open failed: %s", SDL_GetError()); return; }
    pads_.push_back({id, g});
    const char* name = SDL_GetGamepadName(g);
    log("gamepad connected: %s", name ? name : "unknown");
}

void Gamepads::remove(SDL_JoystickID id) {
    for (size_t i = 0; i < pads_.size(); ++i) {
        if (pads_[i].id != id) continue;
        SDL_CloseGamepad(pads_[i].pad);
        pads_.erase(pads_.begin() + i);
        log("gamepad disconnected");
        return;
    }
}

void Gamepads::handleEvent(const SDL_Event& e) {
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) add(e.gdevice.which);
    else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) remove(e.gdevice.which);
}

uint8_t Gamepads::poll() const {
    uint8_t s = 0;
    for (const Pad& p : pads_) {
        SDL_Gamepad* g = p.pad;
        auto btn = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(g, b); };
        int ax = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
        int ay = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);   // positive = down in SDL
        const bool right = btn(SDL_GAMEPAD_BUTTON_DPAD_RIGHT), left = btn(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        const bool up = btn(SDL_GAMEPAD_BUTTON_DPAD_UP), down = btn(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        if (right || (!left && ax > kDeadZone)) s |= KeyMap::kRight;
        if (left || (!right && ax < -kDeadZone)) s |= KeyMap::kLeft;
        if (up || (!down && ay < -kDeadZone)) s |= KeyMap::kUp;
        if (down || (!up && ay > kDeadZone)) s |= KeyMap::kDown;
        if (btn(SDL_GAMEPAD_BUTTON_SOUTH) || btn(SDL_GAMEPAD_BUTTON_EAST) || btn(SDL_GAMEPAD_BUTTON_WEST) ||
            btn(SDL_GAMEPAD_BUTTON_NORTH) || btn(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ||
            btn(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) || SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > kDeadZone)
            s |= KeyMap::kFire;
    }
    return s;
}

}  // namespace zx
