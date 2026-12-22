#include "input/KeyMap.h"

#include <cstddef>

namespace zx {
namespace KeyMap {

namespace {
struct Entry { SDL_Scancode sc; MatrixKey k; };

const Entry kPlain[] = {
    {SDL_SCANCODE_A, key::a}, {SDL_SCANCODE_B, key::b}, {SDL_SCANCODE_C, key::c}, {SDL_SCANCODE_D, key::d},
    {SDL_SCANCODE_E, key::e}, {SDL_SCANCODE_F, key::f}, {SDL_SCANCODE_G, key::g}, {SDL_SCANCODE_H, key::h},
    {SDL_SCANCODE_I, key::i}, {SDL_SCANCODE_J, key::j}, {SDL_SCANCODE_K, key::k}, {SDL_SCANCODE_L, key::l},
    {SDL_SCANCODE_M, key::m}, {SDL_SCANCODE_N, key::n}, {SDL_SCANCODE_O, key::o}, {SDL_SCANCODE_P, key::p},
    {SDL_SCANCODE_Q, key::q}, {SDL_SCANCODE_R, key::r}, {SDL_SCANCODE_S, key::s}, {SDL_SCANCODE_T, key::t},
    {SDL_SCANCODE_U, key::u}, {SDL_SCANCODE_V, key::v}, {SDL_SCANCODE_W, key::w}, {SDL_SCANCODE_X, key::x},
    {SDL_SCANCODE_Y, key::y}, {SDL_SCANCODE_Z, key::z},
    {SDL_SCANCODE_1, key::k1}, {SDL_SCANCODE_2, key::k2}, {SDL_SCANCODE_3, key::k3}, {SDL_SCANCODE_4, key::k4},
    {SDL_SCANCODE_5, key::k5}, {SDL_SCANCODE_6, key::k6}, {SDL_SCANCODE_7, key::k7}, {SDL_SCANCODE_8, key::k8},
    {SDL_SCANCODE_9, key::k9}, {SDL_SCANCODE_0, key::k0},
    {SDL_SCANCODE_SPACE, key::space}, {SDL_SCANCODE_RETURN, key::enter}, {SDL_SCANCODE_KP_ENTER, key::enter},
    {SDL_SCANCODE_KP_0, key::k0}, {SDL_SCANCODE_KP_1, key::k1}, {SDL_SCANCODE_KP_2, key::k2},
    {SDL_SCANCODE_KP_3, key::k3}, {SDL_SCANCODE_KP_4, key::k4}, {SDL_SCANCODE_KP_5, key::k5},
    {SDL_SCANCODE_KP_6, key::k6}, {SDL_SCANCODE_KP_7, key::k7}, {SDL_SCANCODE_KP_8, key::k8},
    {SDL_SCANCODE_KP_9, key::k9},
};

struct Punct { SDL_Scancode sc; MatrixKey plain; MatrixKey shifted; bool hasShifted; };

// Punctuation (US layout key positions): (unshifted, shifted), both typed through SYMBOL SHIFT.
const Punct kPunct[] = {
    {SDL_SCANCODE_COMMA, key::n, key::r, true},          // ,  <
    {SDL_SCANCODE_PERIOD, key::m, key::t, true},         // .  >
    {SDL_SCANCODE_SLASH, key::v, key::c, true},          // /  ?
    {SDL_SCANCODE_SEMICOLON, key::o, key::z, true},      // ;  :
    {SDL_SCANCODE_APOSTROPHE, key::k7, key::p, true},    // '  "
    {SDL_SCANCODE_MINUS, key::j, key::k0, true},         // -  _
    {SDL_SCANCODE_EQUALS, key::l, key::k, true},         // =  +
    {SDL_SCANCODE_LEFTBRACKET, key::y, key::f, true},    // [  {
    {SDL_SCANCODE_RIGHTBRACKET, key::u, key::g, true},   // ]  }
    {SDL_SCANCODE_BACKSLASH, key::d, key::s, true},      // \  |
    {SDL_SCANCODE_GRAVE, key::a, key::a, true},          // `  ~   (~ is SYM+A; ` shares it)
};
}  // namespace

bool combo(SDL_Scancode sc, bool shift, JoystickMode joystick, KeyCombo& out) {
    out = KeyCombo{};
    for (const Entry& e : kPlain)
        if (e.sc == sc) { out.keys = e.k.mask(); return true; }

    switch (sc) {
        case SDL_SCANCODE_BACKSPACE: out.keys = key::caps.mask() | key::k0.mask(); return true;
        case SDL_SCANCODE_ESCAPE: out.keys = key::caps.mask() | key::space.mask(); return true;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_UP: case SDL_SCANCODE_DOWN: {
            uint8_t kemp; MatrixKey cursor;
            switch (sc) {
                case SDL_SCANCODE_LEFT: kemp = kLeft; cursor = key::k5; break;
                case SDL_SCANCODE_RIGHT: kemp = kRight; cursor = key::k8; break;
                case SDL_SCANCODE_UP: kemp = kUp; cursor = key::k7; break;
                default: kemp = kDown; cursor = key::k6; break;
            }
            switch (joystick) {
                case JoystickMode::Keyboard: out.keys = key::caps.mask() | cursor.mask(); return true;
                case JoystickMode::Cursor: out.keys = cursor.mask(); out.suppressCaps = true; return true;
                case JoystickMode::Kempston: out.kempston = kemp; return true;
            }
            return false;
        }
        default: break;
    }
    for (const Punct& p : kPunct) {
        if (p.sc != sc) continue;
        if (shift) {
            if (sc == SDL_SCANCODE_GRAVE) { out.keys = key::sym.mask() | key::a.mask(); out.suppressCaps = true; return true; }
            if (p.hasShifted) { out.keys = key::sym.mask() | p.shifted.mask(); out.suppressCaps = true; return true; }
        }
        if (sc == SDL_SCANCODE_GRAVE) return false;
        out.keys = key::sym.mask() | p.plain.mask();
        out.suppressCaps = shift;
        return true;
    }
    return false;
}

}  // namespace KeyMap
}  // namespace zx
