#include <imgui.h>

#include <string>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

namespace {
struct Row { const char* key; const char* what; };

const Row kKeys[] = {
    {"Letters, digits, Space, Enter", "same keys"},
    {"Left Shift", "CAPS SHIFT"},
    {"Right Shift, Ctrl, Right Alt", "SYMBOL SHIFT"},
    {"Left Alt", "SYMBOL SHIFT (Kempston arrows: fire; Cursor-joystick arrows: 0 / fire)"},
    {"Backspace", "CAPS + 0 (DELETE)"},
    {"Esc", "CAPS + SPACE (BREAK)"},
    {"Arrow keys", "CAPS + 5/6/7/8, or a joystick (Machine > Joystick / Arrow Keys)"},
    {", . / ; ' - = [ ] \\ `", "shortcuts for the same symbols through SYMBOL SHIFT; with Left Shift the shifted ones (< > ? : \" _ + { } | ~)"},
    {"Tab (hold)", "warp speed while held"},
};

const Row kShortcuts[] = {
    {"F1", "this window"},
    {"F2 / F3", "Quick save / quick load"},
    {"F5", "Reset"},
    {"F6", "Tape Play / Stop"},
    {"F7", "Tape Rewind"},
    {"F9", "Pause"},
    {"F10", "Show / hide the menu bar"},
    {"F11, Alt+Enter", "Full screen"},
    {"F12", "Turbo (toggle)"},
    {"Ctrl+Alt+O", "Open file"},
    {"F8", "Spectrum keyboard"},
    {"Ctrl+Alt+D", "Display Settings window"},
    {"Ctrl+Alt+L", "Tape block list"},
    {"Ctrl+Alt+S / Ctrl+Alt+T", "Save State As / States window"},
    {"Ctrl+Alt+E", "Export snapshot (.z80)"},
};

void table(const char* id, const Row* rows, int n) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit)) return;
    ImGui::TableSetupColumn("Key");
    ImGui::TableSetupColumn("Effect", ImGuiTableColumnFlags_WidthStretch);
    for (int i = 0; i < n; ++i) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(rows[i].key);
        ImGui::TableNextColumn();
        ImGui::TextWrapped("%s", rows[i].what);
    }
    ImGui::EndTable();
}

std::string nesKeys(const NesControls& c, int player) {
    std::string s;
    for (NesButton b : NesControlsEditor::kOrder)
        if (auto k = c.key({player, b})) s += (s.empty() ? "" : ", ") + std::string(nesButtonTitle(b)) + " = " + keyName(*k);
    return s.empty() ? "no keys" : s;
}
}  // namespace

void drawKeyboardHelp(App& app) {
    if (!app.showKeyboardHelp) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 42, ImGui::GetFontSize() * 30), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Keyboard Mapping", &app.showKeyboardHelp)) {
        ImGui::TextWrapped("The PC keyboard is mapped by physical key position, as on the Spectrum. Symbols are typed "
                           "with SYMBOL SHIFT and the key that shows the symbol (for example \" = SYMBOL SHIFT+P).");
        ImGui::SeparatorText("Spectrum keys");
        table("keys", kKeys, int(sizeof kKeys / sizeof kKeys[0]));
        ImGui::SeparatorText("NES controllers");
        ImGui::TextWrapped("Player 1: %s.", nesKeys(app.prefs.nesControls, 0).c_str());
        ImGui::TextWrapped("Player 2: %s.", nesKeys(app.prefs.nesControls, 1).c_str());
        ImGui::TextWrapped("Machine > NES Controls changes the keys and gamepad buttons of both players. The first gamepad is "
                           "player 1, the second player 2 (Machine > Swap Controllers exchanges them). F5 is the reset button; "
                           "Machine > Power Cycle switches off and on.");
        ImGui::SeparatorText("Shortcuts");
        table("shortcuts", kShortcuts, int(sizeof kShortcuts / sizeof kShortcuts[0]));
    }
    ImGui::End();
}

}  // namespace zx::ui
