// SDL gamepads -> Kempston bits (port of Input/Gamepad.swift). Several pads are OR'ed together.
// D-pad or left stick (dead zone) = directions; A/B/X/Y, shoulders or right trigger = fire.
// Main thread only: handleEvent() for hot-plug, poll() once per frame.
#pragma once
#include <SDL3/SDL.h>

#include <cstdint>
#include <vector>

namespace zx {

class Gamepads {
public:
    void open();                          // opens pads already connected (call after SDL_Init)
    void close();
    void handleEvent(const SDL_Event& e); // SDL_EVENT_GAMEPAD_ADDED / REMOVED
    uint8_t poll() const;                 // current OR'ed Kempston state
    int count() const { return int(pads_.size()); }

private:
    void add(SDL_JoystickID id);
    void remove(SDL_JoystickID id);

    struct Pad { SDL_JoystickID id; SDL_Gamepad* pad; };
    std::vector<Pad> pads_;
};

}  // namespace zx
