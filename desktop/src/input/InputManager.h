// Merges physical keys, modifier keys, on-screen keyboard clicks and gamepads into one 8x5 matrix +
// Kempston state (or the two NES pads), and sends only the changes to the emulator. Port of Input/InputManager.swift.
// Main thread only.
#pragma once
#include <SDL3/SDL_scancode.h>

#include <functional>
#include <map>

#include "emu/EmuTypes.h"
#include "input/KeyMap.h"
#include "input/NesControls.h"

namespace zx {

class InputManager {
public:
    std::function<void(EmuCommand)> send;
    std::function<void(bool)> onTurbo;                 // Tab held (warp)
    std::function<void(KeyMask)> onMatrixChange;       // for the on-screen keyboard highlight

    void setJoystick(JoystickMode m) { if (m != joystick_) { joystick_ = m; releaseAll(); } }
    JoystickMode joystick() const { return joystick_; }

    // The machine that keys and controllers drive. Held input is released when it changes.
    void setMachine(MachineKind m) { if (m != machine_) { releaseAll(); machine_ = m; } }
    MachineKind machine() const { return machine_; }
    // NES: the second controller drives player 1 and the first player 2.
    void setSwapControllers(bool on) { if (on != swap_) { swap_ = on; sendPads(); } }
    // NES: the keys and gamepad buttons of both players. Held keys are let go when they change.
    void setNesControls(const NesControls& c) { if (c != nes_) { nes_ = c; nesKeys_.clear(); sendPads(); } }

    void keyDown(SDL_Scancode sc, bool repeat);
    void keyUp(SDL_Scancode sc);

    void setVirtualKeys(KeyMask keys) { virtualKeys_ = keys; recompute(); }   // on-screen keyboard
    void setGamepads(const std::vector<PadMask>& pads);                        // one entry per connected pad
    KeyMask virtualKeys() const { return virtualKeys_; }

    void releaseAll();   // focus loss, joystick mode change

private:
    static bool isModifier(SDL_Scancode sc);
    void recompute();   // Spectrum
    void sendPads();    // NES

    JoystickMode joystick_ = JoystickMode::Keyboard;
    std::map<int, KeyCombo> held_;
    bool lshift_ = false, rshift_ = false, lctrl_ = false, rctrl_ = false, lalt_ = false, ralt_ = false;
    KeyMask virtualKeys_ = 0;
    uint8_t gamepad_ = 0;
    KeyMask sentMatrix_ = 0;
    uint8_t sentKempston_ = 0;

    MachineKind machine_ = MachineKind::Spectrum;
    bool swap_ = false;
    NesControls nes_;
    std::set<int> nesKeys_;           // held keys that mean something
    std::vector<PadMask> pads_;
    std::pair<uint8_t, uint8_t> sentPads_{0, 0};
};

}  // namespace zx
