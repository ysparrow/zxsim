// Persistent settings. Field names match the Swift Codable types (Sources/ZXSim/Settings/Settings.swift)
// so the JSON can be shared. The CRT settings, the looks per machine and the display profiles are in
// CrtSettings.h, MachineDisplay.h and DisplayProfiles.h.
#pragma once
#include <string>
#include <vector>

#include "input/NesControls.h"

namespace zx {

enum class JoystickMode : int { Keyboard = 0, Kempston = 1, Cursor = 2 };
enum class PaletteKind : int { Ideal = 0, Ula = 1 };

const char* joystickTitle(JoystickMode m);

struct AppPrefs {
    int windowScale = 2;
    bool aspectCorrection = true;
    bool frameBlending = true;
    bool showStatus = true;
    bool fastLoad = true;
    bool fastSave = true;       // SAVE completed by a ROM trap and recorded at once
    bool autoTape = true;
    bool autoLoadTape = true;   // opening a tape resets to BASIC and types LOAD ""
    bool tapeSound = false;
    bool muted = false;
    JoystickMode joystick = JoystickMode::Keyboard;
    bool glare = true;
    std::string skin;           // id of the television drawn around the picture (see Skin.h); "": none
    bool autoSaveOnQuit = false;
    bool swapControllers = false;   // NES: exchange the two game controllers (player 1 and 2)
    NesControls nesControls;        // NES: keyboard keys and gamepad buttons of both players

    bool operator==(const AppPrefs& o) const;
    bool operator!=(const AppPrefs& o) const { return !(*this == o); }
};

// Loads <pref dir>/prefs.json (missing file or keys keep their defaults).
AppPrefs loadPrefs();
bool savePrefs(const AppPrefs& p);
std::string prefsToText(const AppPrefs& p);
AppPrefs prefsFromText(const std::string& text);

// Recently opened files, newest first (<pref dir>/recent.json).
std::vector<std::string> loadRecent();
void saveRecent(const std::vector<std::string>& files);
void addRecent(std::vector<std::string>& files, const std::string& path, size_t maxCount = 10);

}  // namespace zx
