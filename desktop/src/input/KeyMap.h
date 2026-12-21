// SDL scancodes (physical key positions) -> 8x5 Spectrum matrix. Port of Input/KeyMap.swift.
#pragma once
#include <SDL3/SDL_scancode.h>

#include <cstdint>

#include "settings/Settings.h"

namespace zx {

// A set of matrix keys as a bit mask: bit (row*8 + bit).
using KeyMask = uint64_t;

struct MatrixKey {
    int row, bit;
    constexpr KeyMask mask() const { return KeyMask(1) << (row * 8 + bit); }
};

namespace key {
constexpr MatrixKey caps{0, 0}, sym{7, 1}, space{7, 0}, enter{6, 0};
constexpr MatrixKey z{0, 1}, x{0, 2}, c{0, 3}, v{0, 4};
constexpr MatrixKey a{1, 0}, s{1, 1}, d{1, 2}, f{1, 3}, g{1, 4};
constexpr MatrixKey q{2, 0}, w{2, 1}, e{2, 2}, r{2, 3}, t{2, 4};
constexpr MatrixKey k1{3, 0}, k2{3, 1}, k3{3, 2}, k4{3, 3}, k5{3, 4};
constexpr MatrixKey k0{4, 0}, k9{4, 1}, k8{4, 2}, k7{4, 3}, k6{4, 4};
constexpr MatrixKey p{5, 0}, o{5, 1}, i{5, 2}, u{5, 3}, y{5, 4};
constexpr MatrixKey l{6, 1}, k{6, 2}, j{6, 3}, h{6, 4};
constexpr MatrixKey m{7, 2}, n{7, 3}, b{7, 4};
}  // namespace key

// What a physical key press produces: matrix keys pressed together, plus Kempston bits.
struct KeyCombo {
    KeyMask keys = 0;
    uint8_t kempston = 0;
    bool suppressCaps = false;   // release CAPS SHIFT while held (Left Shift was used to type a symbol)
};

namespace KeyMap {
// Kempston bits: 0 R, 1 L, 2 D, 3 U, 4 fire
constexpr uint8_t kRight = 1, kLeft = 2, kDown = 4, kUp = 8, kFire = 16;

// Returns false when the key has no Spectrum meaning. `shift` = Left Shift (CAPS SHIFT) is down.
bool combo(SDL_Scancode sc, bool shift, JoystickMode joystick, KeyCombo& out);
}  // namespace KeyMap

}  // namespace zx
