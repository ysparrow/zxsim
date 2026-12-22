#include "input/NesControls.h"

#include <SDL3/SDL_scancode.h>

#include <nlohmann/json.hpp>

namespace zx {

using nlohmann::json;

const char* nesButtonTitle(NesButton b) {
    static const char* const t[] = {"A", "B", "Select", "Start", "Up", "Down", "Left", "Right"};
    return t[int(b)];
}

NesControls::NesControls() {
    keys_ = {SDL_SCANCODE_X, SDL_SCANCODE_Z, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_RETURN,
             SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
             kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone};
    const PadMask one[8] = {pad::south | pad::north, pad::west | pad::east, pad::options, pad::menu,
                            pad::up, pad::down, pad::left, pad::right};
    for (size_t i = 0; i < 16; ++i) pads_[i] = one[i % 8];
}

bool NesControls::isUsable(int sc) {
    if (sc <= SDL_SCANCODE_UNKNOWN || sc >= SDL_SCANCODE_COUNT) return false;
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return false;
    return sc != SDL_SCANCODE_TAB && sc != SDL_SCANCODE_ESCAPE && sc != SDL_SCANCODE_CAPSLOCK &&
           sc != SDL_SCANCODE_LGUI && sc != SDL_SCANCODE_RGUI;
}

std::optional<int> NesControls::key(Slot s) const {
    const int k = keys_[index(s)];
    return k == kNone ? std::nullopt : std::optional<int>(k);
}

std::optional<NesControls::Slot> NesControls::slotOfKey(int sc) const {
    for (size_t i = 0; i < keys_.size(); ++i)
        if (sc != kNone && keys_[i] == sc) return slotAt(i);
    return std::nullopt;
}

std::pair<uint8_t, uint8_t> NesControls::buttons(const std::set<int>& keys) const {
    uint8_t r[2] = {0, 0};
    for (int k : keys)
        if (auto s = slotOfKey(k)) r[s->player] |= nesBit(s->button);
    return {r[0], r[1]};
}

uint8_t NesControls::buttons(PadMask held, int player) const {
    uint8_t r = 0;
    for (int b = 0; b < 8; ++b)
        if (held & pad({player, NesButton(b)})) r |= nesBit(NesButton(b));
    return r;
}

std::optional<NesControls::Slot> NesControls::assignKey(int sc, Slot s) {
    if (!isUsable(sc)) return std::nullopt;
    auto other = slotOfKey(sc);
    if (other && *other == s) other.reset();
    if (other) keys_[index(*other)] = keys_[index(s)];
    keys_[index(s)] = sc;
    return other;
}

static int bitCount(unsigned v) {
    int n = 0;
    for (; v; v &= v - 1) ++n;
    return n;
}

std::optional<NesControls::Slot> NesControls::assignPad(PadMask button, Slot s) {
    if (bitCount(button) != 1 || !(button & pad::all)) return std::nullopt;
    const PadMask old = pads_[index(s)];
    pads_[index(s)] = button;
    for (int b = 0; b < 8; ++b) {
        const Slot o{s.player, NesButton(b)};
        PadMask& p = pads_[index(o)];
        if (o == s || !(p & button)) continue;
        p = PadMask(p & ~button);
        if (p) return std::nullopt;
        p = old;
        return o;
    }
    return std::nullopt;
}

json NesControls::toJson() const { return {{"scancodes", keys_}, {"pads", pads_}}; }

NesControls NesControls::fromJson(const json& j) {
    NesControls c;
    if (!j.is_object()) return c;
    auto ints = [&](const char* name, std::array<int, 16>& out) {
        auto it = j.find(name);
        if (it == j.end() || !it->is_array() || it->size() != out.size()) return false;
        for (size_t i = 0; i < out.size(); ++i) {
            const json& e = (*it)[i];
            if (!e.is_number_integer()) return false;
            const int64_t v = e.get<int64_t>();
            if (v < -1 || v > 0xFFFF) return false;
            out[i] = int(v);
        }
        return true;
    };
    std::array<int, 16> v;
    if (ints("scancodes", v)) {
        bool ok = true;
        std::set<int> used;
        for (int k : v)
            if (k != kNone) ok = ok && isUsable(k) && used.insert(k).second;
        if (ok) c.keys_ = v;
    }
    if (ints("pads", v)) {
        bool ok = true;
        for (int player = 0; player < 2; ++player) {
            int seen = 0;
            for (int b = 0; b < 8; ++b) {
                const int p = v[size_t(player * 8 + b)];
                ok = ok && p > 0 && (p & ~int(pad::all)) == 0 && (p & seen) == 0;
                seen |= p;
            }
        }
        if (ok) for (size_t i = 0; i < 16; ++i) c.pads_[i] = PadMask(v[i]);
    }
    return c;
}

namespace nesinput {

uint8_t filterOpposites(uint8_t s) {
    const uint8_t ud = nesBit(NesButton::Up) | nesBit(NesButton::Down), lr = nesBit(NesButton::Left) | nesBit(NesButton::Right);
    if ((s & ud) == ud) s = uint8_t(s & ~ud);
    if ((s & lr) == lr) s = uint8_t(s & ~lr);
    return s;
}

int playerOfPad(size_t i, bool swapped) { return i < 2 ? (swapped ? 1 - int(i) : int(i)) : -1; }

std::pair<uint8_t, uint8_t> ports(const std::set<int>& keys, const std::vector<PadMask>& pads, bool swapped,
                                  const NesControls& controls) {
    auto p = controls.buttons(keys);
    for (size_t i = 0; i < pads.size(); ++i) {
        const int player = playerOfPad(i, swapped);
        if (player == 0) p.first |= controls.buttons(pads[i], 0);
        if (player == 1) p.second |= controls.buttons(pads[i], 1);
    }
    return {filterOpposites(p.first), filterOpposites(p.second)};
}

}  // namespace nesinput

}  // namespace zx
