#include "input/PadButtons.h"

#include "input/KeyMap.h"

namespace zx::pad {

const std::vector<Named>& named() {
    static const std::vector<Named> v = {
        {up, "D-pad Up"}, {down, "D-pad Down"}, {left, "D-pad Left"}, {right, "D-pad Right"},
        {south, "A / Cross"}, {east, "B / Circle"}, {west, "X / Square"}, {north, "Y / Triangle"},
        {leftShoulder, "LB / L1"}, {rightShoulder, "RB / R1"}, {leftTrigger, "LT / L2"}, {rightTrigger, "RT / R2"},
        {menu, "Menu"}, {options, "Options"},
    };
    return v;
}

std::string name(PadMask buttons) {
    std::string s;
    for (const Named& n : named())
        if (buttons & n.button) s += (s.empty() ? "" : " or ") + std::string(n.name);
    return s;
}

uint8_t kempston(const std::vector<PadMask>& pads) {
    PadMask b = 0;
    for (PadMask p : pads) b |= p;
    uint8_t s = 0;
    if (b & right) s |= KeyMap::kRight;
    if (b & left) s |= KeyMap::kLeft;
    if (b & down) s |= KeyMap::kDown;
    if (b & up) s |= KeyMap::kUp;
    if (b & (south | east | west | north | leftShoulder | rightShoulder | rightTrigger)) s |= KeyMap::kFire;
    return s;
}

}  // namespace zx::pad
