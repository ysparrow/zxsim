// What is held on one game controller, independent of the machine it drives (port of PadButtons in
// Input/Gamepad.swift). The bit values are stored in the preferences: do not renumber.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace zx {

using PadMask = uint16_t;

namespace pad {
// D-pad or left stick.
constexpr PadMask up = 1 << 0, down = 1 << 1, left = 1 << 2, right = 1 << 3;
// Face buttons by position.
constexpr PadMask south = 1 << 4, east = 1 << 5, west = 1 << 6, north = 1 << 7;
constexpr PadMask leftShoulder = 1 << 8, rightShoulder = 1 << 9, leftTrigger = 1 << 10, rightTrigger = 1 << 11;
constexpr PadMask menu = 1 << 12, options = 1 << 13;
constexpr PadMask all = (1 << 14) - 1;

struct Named { PadMask button; const char* name; };
// The buttons one by one, with Xbox / PlayStation names. The left stick counts as the D-pad.
const std::vector<Named>& named();
std::string name(PadMask buttons);   // "A / Cross or Y / Triangle"

// The Kempston port: all pads together; face buttons, shoulders and the right trigger are fire.
uint8_t kempston(const std::vector<PadMask>& pads);
}  // namespace pad

}  // namespace zx
