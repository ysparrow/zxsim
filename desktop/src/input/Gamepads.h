// The state of the SDL gamepads (port of GamepadManager in Input/Gamepad.swift): one entry per pad, in
// the order they were connected. D-pad or left stick (dead zone) = directions.
// Main thread only: handleEvent() for hot-plug, poll() once per frame.
#pragma once
#include <SDL3/SDL.h>

#include <string>
#include <vector>

#include "input/PadButtons.h"

namespace zx {

class Gamepads {
public:
    void open();                          // opens pads already connected (call after SDL_Init)
    void close();
    void handleEvent(const SDL_Event& e); // SDL_EVENT_GAMEPAD_ADDED / REMOVED
    std::vector<PadMask> poll() const;    // what is held now
    std::vector<std::string> names() const;
    int count() const { return int(pads_.size()); }

private:
    void add(SDL_JoystickID id);
    void remove(SDL_JoystickID id);

    struct Pad { SDL_JoystickID id; SDL_Gamepad* pad; };
    std::vector<Pad> pads_;
};

}  // namespace zx
