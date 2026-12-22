// ImGui user interface. One function per menu (MenuFile.cpp, MenuMachine.cpp, MenuTape.cpp,
// MenuDisplay.cpp, MenuHelp.cpp) so features can be added without touching the others.
// Phase 2 adds: SettingsPanel.cpp (+ Display menu presets). Phase 3 adds: StatesWindow, TapeBlockWindow,
// KeyboardOverlay, ProfileManager, disk items in the File menu, recording items in the Tape menu.
#pragma once
#include <SDL3/SDL.h>

#include <string>

namespace zx {
class App;
struct Skin;

namespace ui {

// Everything an action can do; menus and keyboard shortcuts both go through runAction().
enum class Action {
    HelpKeyboard, QuickSave, QuickLoad, Reset, TapePlayStop, TapeRewind, SpectrumKeyboard,
    Pause, ToggleMenu, Fullscreen, Turbo, Open, TapeBlocks, DisplaySettings,
    SaveStateAs, StatesWindow, ExportSnapshot,
};

void runAction(App& app, Action a);   // does nothing for a Spectrum action while the NES is active
// The name of a key as printed on the user's keyboard ("Z", "Left Shift", "Keypad 0").
std::string keyName(int scancode);
// The title of a skin, or its id in words if the font lacks the letters (no Cyrillic font on the system).
std::string skinTitle(const Skin& s);
// "F5", "Alt+Enter", ... for menu items ("" if none).
const char* shortcutText(Action a);
// Handles function-key / Alt+Enter style shortcuts on key down. Returns true if consumed.
bool handleShortcut(App& app, const SDL_KeyboardEvent& e);

void drawMainMenuBar(App& app);   // calls the five menus below
void drawFileMenu(App& app);
void drawMachineMenu(App& app);
void drawTapeMenu(App& app);
void drawDisplayMenu(App& app);
void drawHelpMenu(App& app);

void drawDiskMenuItems(App& app);             // File menu disk items (MenuDisks.cpp)
void drawKeyboardHelp(App& app);              // Help > Keyboard Mapping window
void drawSettingsPanel(App& app);            // Display > Settings window (SettingsPanel.cpp)
void drawProfileManager(App& app);           // Manage Profiles window (ProfileManager.cpp)
void drawProfileDialogs(App& app);           // profile name / import-conflict modals (ProfileManager.cpp)
void drawTapeBlockWindow(App& app);            // Tape > Block List (TapeBlockWindow.cpp)
void drawSpectrumKeyboard(App& app);          // F8 on-screen keyboard (KeyboardOverlay.cpp)
void drawNesControls(App& app);               // Machine > NES Controls (NesControlsWindow.cpp)
void drawStatusOverlay(App& app, float topY); // fps / tape / disk / audio / REC line over the picture
void drawMessages(App& app);                  // error / confirm modals queued with App::showMessage / confirm
void drawStatesWindow(App& app);             // File > States... (ui/StatesWindow.cpp)
void drawToast(App& app);                    // "State saved" over the picture (ui/Toast.cpp)

}  // namespace ui
}  // namespace zx
