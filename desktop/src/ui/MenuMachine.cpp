// Machine menu: which machine runs, the NES's region and controllers, reset / pause / turbo, the
// Spectrum's tape options and joystick.
#include <imgui.h>

#include <string>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawMachineMenu(App& app) {
    if (!ImGui::BeginMenu("Machine")) return;
    const bool nes = app.nes();
    const NesStatus& n = app.status.nes;
    if (ImGui::MenuItem("ZX Spectrum 48K", nullptr, !nes)) app.switchMachine(MachineKind::Spectrum);
    if (ImGui::MenuItem("NES / Famicom", nullptr, nes)) app.switchMachine(MachineKind::Nes);
    if (ImGui::BeginMenu("NES Region", nes)) {
        for (NesRegionChoice r : kNesRegionChoices) {
            std::string label = nesRegionTitle(r);
            if (r == NesRegionChoice::Auto && n.hasCartridge) label += std::string(" (detected: ") + nesRegionTitle(n.detectedRegion) + ")";
            if (ImGui::MenuItem(label.c_str(), nullptr, n.regionChoice == r)) app.setNesRegion(r);
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("NES Controls...", nullptr, app.showNesControls)) app.openNesControls();
    if (ImGui::MenuItem("Swap Controllers", nullptr, &app.prefs.swapControllers, nes)) app.commitPrefs();
    ImGui::Separator();

    if (ImGui::MenuItem("Reset", shortcutText(Action::Reset), false, !nes || n.hasCartridge)) runAction(app, Action::Reset);
    if (ImGui::MenuItem("Power Cycle", nullptr, false, nes && n.hasCartridge)) app.powerCycle();
    bool paused = app.paused();
    if (ImGui::MenuItem("Pause", shortcutText(Action::Pause), &paused)) runAction(app, Action::Pause);
    bool turbo = app.turbo();
    if (ImGui::MenuItem("Turbo", shortcutText(Action::Turbo), &turbo)) runAction(app, Action::Turbo);
    if (ImGui::MenuItem("Mute", nullptr, &app.prefs.muted)) app.commitPrefs();
    ImGui::Separator();

    // The Spectrum's.
    bool changed = false;
    ImGui::BeginDisabled(nes);
    changed |= ImGui::MenuItem("Fast Load", nullptr, &app.prefs.fastLoad);
    changed |= ImGui::MenuItem("Fast Save", nullptr, &app.prefs.fastSave);
    changed |= ImGui::MenuItem("Auto Tape Start", nullptr, &app.prefs.autoTape);
    changed |= ImGui::MenuItem("Auto-Type LOAD \"\" on Open", nullptr, &app.prefs.autoLoadTape);
    changed |= ImGui::MenuItem("Tape Sound", nullptr, &app.prefs.tapeSound);
    if (changed) app.commitPrefs();
    if (ImGui::MenuItem("Type LOAD \"\" Now")) app.startAutoLoad();
    ImGui::EndDisabled();
    ImGui::Separator();

    if (ImGui::MenuItem("Show Spectrum Keyboard", shortcutText(Action::SpectrumKeyboard), app.showSpectrumKeyboard, !nes))
        runAction(app, Action::SpectrumKeyboard);
    if (ImGui::BeginMenu("Joystick / Arrow Keys", !nes)) {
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
