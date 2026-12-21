// Persistent settings. Field names match the Swift Codable types (Sources/ZXSim/Settings/Settings.swift)
// so the JSON can be shared. CRTSettings / presets / display profiles are added in Phase 2/3 (see docs).
#pragma once
#include <string>
#include <vector>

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
    bool autoSaveOnQuit = false;

    bool operator==(const AppPrefs& o) const;
    bool operator!=(const AppPrefs& o) const { return !(*this == o); }
};

// Loads <pref dir>/prefs.json (missing file or keys keep their defaults).
AppPrefs loadPrefs();
bool savePrefs(const AppPrefs& p);

// Recently opened files, newest first (<pref dir>/recent.json).
std::vector<std::string> loadRecent();
void saveRecent(const std::vector<std::string>& files);
void addRecent(std::vector<std::string>& files, const std::string& path, size_t maxCount = 10);

}  // namespace zx
