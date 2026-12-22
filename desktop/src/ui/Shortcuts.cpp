#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

namespace {
struct Shortcut {
    SDL_Scancode sc;
    SDL_Keymod mods;   // required Ctrl/Alt state (Shift is ignored: Left Shift is CAPS SHIFT)
    Action action;
    const char* text;
};

constexpr SDL_Keymod kCtrl = SDL_KMOD_CTRL, kAlt = SDL_KMOD_ALT, kNone = 0;

const Shortcut kShortcuts[] = {
    {SDL_SCANCODE_F1, kNone, Action::HelpKeyboard, "F1"},
    {SDL_SCANCODE_F2, kNone, Action::QuickSave, "F2"},
    {SDL_SCANCODE_F3, kNone, Action::QuickLoad, "F3"},
    {SDL_SCANCODE_F5, kNone, Action::Reset, "F5"},
    {SDL_SCANCODE_F6, kNone, Action::TapePlayStop, "F6"},
    {SDL_SCANCODE_F7, kNone, Action::TapeRewind, "F7"},
    {SDL_SCANCODE_F8, kNone, Action::SpectrumKeyboard, "F8"},
    {SDL_SCANCODE_F9, kNone, Action::Pause, "F9"},
    {SDL_SCANCODE_F10, kNone, Action::ToggleMenu, "F10"},
    {SDL_SCANCODE_F11, kNone, Action::Fullscreen, "F11"},
    {SDL_SCANCODE_F12, kNone, Action::Turbo, "F12"},
    {SDL_SCANCODE_RETURN, kAlt, Action::Fullscreen, "Alt+Enter"},
    {SDL_SCANCODE_KP_ENTER, kAlt, Action::Fullscreen, "Alt+Enter"},
    {SDL_SCANCODE_O, SDL_Keymod(kCtrl | kAlt), Action::Open, "Ctrl+Alt+O"},
    {SDL_SCANCODE_D, SDL_Keymod(kCtrl | kAlt), Action::DisplaySettings, "Ctrl+Alt+D"},
    {SDL_SCANCODE_L, SDL_Keymod(kCtrl | kAlt), Action::TapeBlocks, "Ctrl+Alt+L"},
    {SDL_SCANCODE_S, SDL_Keymod(kCtrl | kAlt), Action::SaveStateAs, "Ctrl+Alt+S"},
    {SDL_SCANCODE_T, SDL_Keymod(kCtrl | kAlt), Action::StatesWindow, "Ctrl+Alt+T"},
    {SDL_SCANCODE_E, SDL_Keymod(kCtrl | kAlt), Action::ExportSnapshot, "Ctrl+Alt+E"},
};
}  // namespace

std::string keyName(int scancode) {
    const SDL_Scancode sc = SDL_Scancode(scancode);
    // What the key types in the user's layout; the key's own name when that is no plain character.
    const SDL_Keycode k = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    if (k > 0x20 && k < 0x7F) return SDL_GetKeyName(k);
    const char* n = SDL_GetScancodeName(sc);
    return n && *n ? n : "key " + std::to_string(scancode);
}

const char* shortcutText(Action a) {
    for (const Shortcut& s : kShortcuts)
        if (s.action == a) return s.text;   // first entry wins ("F11" before "Alt+Enter")
    return "";
}

static bool spectrumOnly(Action a) {
    switch (a) {
        case Action::TapePlayStop: case Action::TapeRewind: case Action::SpectrumKeyboard:
        case Action::TapeBlocks: case Action::ExportSnapshot: return true;
        default: return false;
    }
}

void runAction(App& app, Action a) {
    if (app.nes() && spectrumOnly(a)) return;
    switch (a) {
        case Action::HelpKeyboard: app.showKeyboardHelp = !app.showKeyboardHelp; break;
        case Action::Reset: app.reset(); break;
        case Action::TapePlayStop: app.tapePlayStop(); break;
        case Action::TapeRewind: app.tapeRewind(); break;
        case Action::Pause: app.setPaused(!app.paused()); break;
        case Action::ToggleMenu: app.menuVisible = !app.menuVisible; break;
        case Action::Fullscreen: app.toggleFullscreen(); break;
        case Action::Turbo: app.toggleTurbo(); break;
        case Action::Open: app.openFileDialog(); break;
        case Action::DisplaySettings: app.display.showSettings = !app.display.showSettings; break;
        case Action::TapeBlocks: app.showTapeBlocks = !app.showTapeBlocks; break;
        case Action::SpectrumKeyboard: app.showSpectrumKeyboard = !app.showSpectrumKeyboard; break;
        case Action::QuickSave: app.quickSave(); break;
        case Action::QuickLoad: if (app.hasQuickState()) app.quickLoad(); else app.toast("No quick save yet (F2)"); break;
        case Action::SaveStateAs: app.saveStateAs(); break;
        case Action::ExportSnapshot: app.exportSnapshot(); break;
        case Action::StatesWindow: app.showStates = !app.showStates; app.statesReload = true; break;
    }
}

bool handleShortcut(App& app, const SDL_KeyboardEvent& e) {
    SDL_Keymod held = SDL_Keymod(e.mod & (kCtrl | kAlt));
    for (const Shortcut& s : kShortcuts) {
        if (s.sc != e.scancode || (held & s.mods) != s.mods) continue;
        if (!e.repeat) runAction(app, s.action);
        return true;
    }
    return false;
}

}  // namespace zx::ui
