// How keys and game controllers map to the two NES pads (port of Input/NESInput.swift). Pure
// functions of physical keys (SDL scancodes) and pad buttons.
#pragma once
#include <nlohmann/json_fwd.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "input/PadButtons.h"

namespace zx {

// The buttons of a NES pad, in the order of its bits (NES_PAD_A is bit 0).
enum class NesButton : int { A = 0, B, Select, Start, Up, Down, Left, Right };
constexpr uint8_t nesBit(NesButton b) { return uint8_t(1u << int(b)); }
const char* nesButtonTitle(NesButton b);

// What the user chose for the two players: keyboard keys and gamepad buttons.
// A key belongs to one button of one player; a gamepad button to one button of each player.
class NesControls {
public:
    // A button of a player (0 or 1).
    struct Slot {
        int player;
        NesButton button;
        bool operator==(const Slot& o) const { return player == o.player && button == o.button; }
    };

    NesControls();   // the standard controls: player 2 has no keys, both have every pad button

    // Tab is warp speed, Esc cancels a redefinition, the function keys are shortcuts, the Windows /
    // Super key belongs to the desktop, and Caps Lock does not report being held like other keys.
    static bool isUsable(int scancode);

    std::optional<int> key(Slot s) const;
    PadMask pad(Slot s) const { return pads_[index(s)]; }
    std::optional<Slot> slotOfKey(int scancode) const;

    // What the held keys press for each player.
    std::pair<uint8_t, uint8_t> buttons(const std::set<int>& keys) const;
    uint8_t buttons(PadMask held, int player) const;

    // Gives the slot a key. A slot that had it takes the old key (or none) and is returned.
    std::optional<Slot> assignKey(int scancode, Slot s);
    // Gives the slot one gamepad button in place of what it had. If that leaves another button of the
    // same player with nothing, it takes what the slot had and is returned.
    std::optional<Slot> assignPad(PadMask button, Slot s);

    bool operator==(const NesControls& o) const { return keys_ == o.keys_ && pads_ == o.pads_; }
    bool operator!=(const NesControls& o) const { return !(*this == o); }

    // {"scancodes": [16 ints, -1 = none], "pads": [16 masks]}. The pads are those of the Mac app; its
    // key codes are not SDL's, hence the other name. Anything unusable gives the standard controls.
    nlohmann::json toJson() const;
    static NesControls fromJson(const nlohmann::json& j);

private:
    static constexpr int kNone = -1;
    static size_t index(Slot s) { return size_t(s.player * 8 + int(s.button)); }
    static Slot slotAt(size_t i) { return {int(i / 8), NesButton(int(i % 8))}; }
    std::array<int, 16> keys_;
    std::array<PadMask, 16> pads_;
};

namespace nesinput {
// A real pad cannot press opposite directions; some games break if it does.
uint8_t filterOpposites(uint8_t s);
// Which player each connected gamepad drives: the first player 1 and the second player 2, the other
// way round with `swapped`. Further ones do nothing (-1).
int playerOfPad(size_t index, bool swapped);
// The state of the two controller ports: each player's keys and gamepad together.
std::pair<uint8_t, uint8_t> ports(const std::set<int>& keys, const std::vector<PadMask>& pads, bool swapped,
                                  const NesControls& controls);
}  // namespace nesinput

}  // namespace zx
