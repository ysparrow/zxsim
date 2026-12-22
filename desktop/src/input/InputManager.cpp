#include "input/InputManager.h"

namespace zx {

bool InputManager::isModifier(SDL_Scancode sc) {
    return sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT || sc == SDL_SCANCODE_LCTRL ||
           sc == SDL_SCANCODE_RCTRL || sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT;
}

void InputManager::keyDown(SDL_Scancode sc, bool repeat) {
    if (sc == SDL_SCANCODE_TAB) { if (!repeat && onTurbo) onTurbo(true); return; }
    if (repeat) return;
    if (machine_ == MachineKind::Nes) {
        if (nes_.slotOfKey(sc)) { nesKeys_.insert(sc); sendPads(); }
        return;
    }
    switch (sc) {
        case SDL_SCANCODE_LSHIFT: lshift_ = true; recompute(); return;
        case SDL_SCANCODE_RSHIFT: rshift_ = true; recompute(); return;
        case SDL_SCANCODE_LCTRL: lctrl_ = true; recompute(); return;
        case SDL_SCANCODE_RCTRL: rctrl_ = true; recompute(); return;
        case SDL_SCANCODE_LALT: lalt_ = true; recompute(); return;
        case SDL_SCANCODE_RALT: ralt_ = true; recompute(); return;
        default: break;
    }
    // Only Left Shift (CAPS SHIFT) selects the shifted punctuation; Right Shift is SYMBOL SHIFT.
    KeyCombo c;
    if (KeyMap::combo(sc, lshift_, joystick_, c)) {
        held_[int(sc)] = c;
        recompute();
    }
}

void InputManager::keyUp(SDL_Scancode sc) {
    if (sc == SDL_SCANCODE_TAB) { if (onTurbo) onTurbo(false); return; }
    if (machine_ == MachineKind::Nes) {
        if (nesKeys_.erase(sc)) sendPads();
        return;
    }
    switch (sc) {
        case SDL_SCANCODE_LSHIFT: lshift_ = false; recompute(); return;
        case SDL_SCANCODE_RSHIFT: rshift_ = false; recompute(); return;
        case SDL_SCANCODE_LCTRL: lctrl_ = false; recompute(); return;
        case SDL_SCANCODE_RCTRL: rctrl_ = false; recompute(); return;
        case SDL_SCANCODE_LALT: lalt_ = false; recompute(); return;
        case SDL_SCANCODE_RALT: ralt_ = false; recompute(); return;
        default: break;
    }
    if (held_.erase(int(sc))) recompute();
}

void InputManager::setGamepads(const std::vector<PadMask>& pads) {
    pads_ = pads;
    gamepad_ = pad::kempston(pads);
    if (machine_ == MachineKind::Nes) sendPads(); else recompute();
}

void InputManager::sendPads() {
    if (machine_ != MachineKind::Nes) return;
    const auto p = nesinput::ports(nesKeys_, pads_, swap_, nes_);
    if (p == sentPads_) return;
    sentPads_ = p;
    if (send) send(cmd::NesPads{p.first, p.second});
}

void InputManager::releaseAll() {
    held_.clear();
    lshift_ = rshift_ = lctrl_ = rctrl_ = lalt_ = ralt_ = false;
    virtualKeys_ = 0;
    gamepad_ = 0;
    nesKeys_.clear();
    pads_.clear();
    if (onTurbo) onTurbo(false);
    if (machine_ == MachineKind::Nes) {
        sentPads_ = {0, 0};
        if (send) send(cmd::NesPads{0, 0});
        return;
    }
    sentMatrix_ = 0;
    sentKempston_ = 0;
    if (send) { send(cmd::ReleaseAllKeys{}); send(cmd::Kempston{0}); }
    if (onMatrixChange) onMatrixChange(0);
}

void InputManager::recompute() {
    if (machine_ != MachineKind::Spectrum) return;
    KeyMask matrix = 0;
    uint8_t kemp = gamepad_;
    bool suppressCaps = false;
    for (const auto& kv : held_) {
        matrix |= kv.second.keys;
        kemp |= kv.second.kempston;
        suppressCaps = suppressCaps || kv.second.suppressCaps;
    }
    if (rshift_ || lctrl_ || rctrl_ || ralt_) matrix |= key::sym.mask();
    if (lalt_) {
        switch (joystick_) {
            case JoystickMode::Keyboard: matrix |= key::sym.mask(); break;
            case JoystickMode::Kempston: kemp |= KeyMap::kFire; break;
            case JoystickMode::Cursor: matrix |= key::k0.mask(); break;
        }
    }
    if (lshift_) matrix |= key::caps.mask();
    if (suppressCaps) matrix &= ~key::caps.mask();
    matrix |= virtualKeys_;

    if (send) {
        KeyMask changed = matrix ^ sentMatrix_;
        for (int b = 0; b < 64 && changed; ++b) {
            KeyMask bit = KeyMask(1) << b;
            if (!(changed & bit)) continue;
            changed &= ~bit;
            send(cmd::Key{b / 8, b % 8, (matrix & bit) != 0});
        }
        if (kemp != sentKempston_) send(cmd::Kempston{kemp});
    }
    if (matrix != sentMatrix_) {
        sentMatrix_ = matrix;
        if (onMatrixChange) onMatrixChange(matrix);
    }
    sentKempston_ = kemp;
}

}  // namespace zx
