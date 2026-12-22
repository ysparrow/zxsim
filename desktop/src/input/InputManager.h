// Merges physical keys, modifier keys, on-screen keyboard clicks and gamepads into one 8x5 matrix +
// Kempston state, and sends only the changes to the emulator. Port of Input/InputManager.swift.
// Main thread only.
#pragma once
#include <SDL3/SDL_scancode.h>

#include <functional>
#include <map>

#include "emu/Emulator.h"
#include "input/KeyMap.h"

namespace zx {

class InputManager {
public:
    std::function<void(EmuCommand)> send;
    std::function<void(bool)> onTurbo;                 // Tab held (warp)
    std::function<void(KeyMask)> onMatrixChange;       // for the on-screen keyboard highlight

    void setJoystick(JoystickMode m) { if (m != joystick_) { joystick_ = m; releaseAll(); } }
    JoystickMode joystick() const { return joystick_; }

    void keyDown(SDL_Scancode sc, bool repeat);
    void keyUp(SDL_Scancode sc);

    void setVirtualKeys(KeyMask keys) { virtualKeys_ = keys; recompute(); }   // on-screen keyboard (Phase 3)
    void setGamepad(uint8_t kempston) { gamepad_ = kempston; recompute(); }    // SDL_Gamepad (Phase 3)
    KeyMask virtualKeys() const { return virtualKeys_; }

    void releaseAll();   // focus loss, joystick mode change

private:
    static bool isModifier(SDL_Scancode sc);
    void recompute();

    JoystickMode joystick_ = JoystickMode::Keyboard;
    std::map<int, KeyCombo> held_;
    bool lshift_ = false, rshift_ = false, lctrl_ = false, rctrl_ = false, lalt_ = false, ralt_ = false;
    KeyMask virtualKeys_ = 0;
    uint8_t gamepad_ = 0;
    KeyMask sentMatrix_ = 0;
    uint8_t sentKempston_ = 0;
};

}  // namespace zx
