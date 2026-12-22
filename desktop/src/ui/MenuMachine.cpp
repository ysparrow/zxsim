// Machine menu. Phase 3 adds: Show Spectrum Keyboard, Quick Save / Quick Load, gamepad options.
#include <imgui.h>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawMachineMenu(App& app) {
    if (!ImGui::BeginMenu("Machine")) return;
    if (ImGui::MenuItem("Reset", shortcutText(Action::Reset))) runAction(app, Action::Reset);
    bool paused = app.paused();
    if (ImGui::MenuItem("Pause", shortcutText(Action::Pause), &paused)) runAction(app, Action::Pause);
    bool turbo = app.turbo();
    if (ImGui::MenuItem("Turbo", shortcutText(Action::Turbo), &turbo)) runAction(app, Action::Turbo);
    if (ImGui::MenuItem("Mute", nullptr, &app.prefs.muted)) app.commitPrefs();
    ImGui::Separator();

    bool changed = false;
    changed |= ImGui::MenuItem("Fast Load", nullptr, &app.prefs.fastLoad);
    changed |= ImGui::MenuItem("Fast Save", nullptr, &app.prefs.fastSave);
    changed |= ImGui::MenuItem("Auto Tape Start", nullptr, &app.prefs.autoTape);
    changed |= ImGui::MenuItem("Auto-Type LOAD \"\" on Open", nullptr, &app.prefs.autoLoadTape);
    changed |= ImGui::MenuItem("Tape Sound", nullptr, &app.prefs.tapeSound);
    if (changed) app.commitPrefs();
    if (ImGui::MenuItem("Type LOAD \"\" Now")) app.startAutoLoad();
    ImGui::Separator();

    if (ImGui::MenuItem("Show Spectrum Keyboard", shortcutText(Action::SpectrumKeyboard), app.showSpectrumKeyboard))
        runAction(app, Action::SpectrumKeyboard);
    if (ImGui::BeginMenu("Joystick / Arrow Keys")) {
        for (JoystickMode m : {JoystickMode::Keyboard, JoystickMode::Kempston, JoystickMode::Cursor}) {
            if (ImGui::MenuItem(joystickTitle(m), nullptr, app.prefs.joystick == m)) {
                app.prefs.joystick = m;
                app.commitPrefs();
            }
        }
        ImGui::Separator();
        ImGui::BeginDisabled();
        ImGui::Text("Gamepads connected: %d (D-pad or left stick; face buttons fire)", app.gamepadCount());
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }
    ImGui::EndMenu();
}

}  // namespace zx::ui
