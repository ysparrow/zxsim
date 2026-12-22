// Remembered window geometry (<pref dir>/window.json): position and size in window points.
// Kept apart from AppPrefs so the Swift-compatible prefs.json is unchanged.
#pragma once

namespace zx {

struct WindowState {
    bool valid = false;
    int x = 0, y = 0, w = 0, h = 0;
};

WindowState loadWindowState();
void saveWindowState(const WindowState& s);

}  // namespace zx
