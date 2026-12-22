#include "input/Gamepads.h"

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

std::vector<PadMask> Gamepads::poll() const {
    static const struct { SDL_GamepadButton button; PadMask mask; } kButtons[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, pad::south}, {SDL_GAMEPAD_BUTTON_EAST, pad::east},
        {SDL_GAMEPAD_BUTTON_WEST, pad::west}, {SDL_GAMEPAD_BUTTON_NORTH, pad::north},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, pad::leftShoulder}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, pad::rightShoulder},
        {SDL_GAMEPAD_BUTTON_START, pad::menu}, {SDL_GAMEPAD_BUTTON_BACK, pad::options},
    };
    std::vector<PadMask> out;
    for (const Pad& p : pads_) {
        SDL_Gamepad* g = p.pad;
        PadMask s = 0;
        auto btn = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(g, b); };
        int ax = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
        int ay = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);   // positive = down in SDL
        const bool right = btn(SDL_GAMEPAD_BUTTON_DPAD_RIGHT), left = btn(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        const bool up = btn(SDL_GAMEPAD_BUTTON_DPAD_UP), down = btn(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        if (right || (!left && ax > kDeadZone)) s |= pad::right;
        if (left || (!right && ax < -kDeadZone)) s |= pad::left;
        if (up || (!down && ay < -kDeadZone)) s |= pad::up;
        if (down || (!up && ay > kDeadZone)) s |= pad::down;
        for (const auto& b : kButtons)
            if (btn(b.button)) s |= b.mask;
        if (SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kDeadZone) s |= pad::leftTrigger;
        if (SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > kDeadZone) s |= pad::rightTrigger;
        out.push_back(s);
    }
    return out;
}

std::vector<std::string> Gamepads::names() const {
    std::vector<std::string> out;
    for (const Pad& p : pads_) {
        const char* n = SDL_GetGamepadName(p.pad);
        out.push_back(n ? n : "Gamepad");
    }
    return out;
}

}  // namespace zx
