// File menu. Disk, tape and .z80 items are the Spectrum's and grey while the NES is active.
#include <imgui.h>

#include "app/App.h"
#include "platform/Paths.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawFileMenu(App& app) {
    if (!ImGui::BeginMenu("File")) return;
    if (ImGui::MenuItem("Open...", shortcutText(Action::Open))) runAction(app, Action::Open);
    if (ImGui::BeginMenu("Open Recent", !app.recent.empty())) {
        std::string pick;
        for (const std::string& f : app.recent) {
            std::string label = paths::fileName(f);
            ImGui::PushID(f.c_str());
            if (ImGui::MenuItem(label.c_str())) pick = f;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.c_str());
            ImGui::PopID();
        }
        if (!pick.empty()) app.openFile(pick);
        ImGui::Separator();
        if (ImGui::MenuItem("Clear Menu")) app.clearRecent();
        ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Save State", shortcutText(Action::QuickSave), false, app.canSave())) runAction(app, Action::QuickSave);
    if (ImGui::MenuItem("Load State", shortcutText(Action::QuickLoad), false, app.hasQuickState())) runAction(app, Action::QuickLoad);
    if (ImGui::MenuItem("Save State As...", shortcutText(Action::SaveStateAs), false, app.canSave())) runAction(app, Action::SaveStateAs);
    if (ImGui::MenuItem("States...", shortcutText(Action::StatesWindow), app.showStates)) runAction(app, Action::StatesWindow);
    if (ImGui::MenuItem("Export Snapshot (.z80)...", shortcutText(Action::ExportSnapshot), false, !app.nes())) runAction(app, Action::ExportSnapshot);
    if (ImGui::MenuItem("Auto-Save on Quit and Offer to Resume", nullptr, app.prefs.autoSaveOnQuit)) {
        app.prefs.autoSaveOnQuit = !app.prefs.autoSaveOnQuit;
        app.commitPrefs();
    }
    ImGui::Separator();
    drawDiskMenuItems(app);
    ImGui::Separator();
    if (ImGui::MenuItem("Eject Tape", nullptr, false, !app.nes() && app.status.tapePresent)) app.ejectTape();
    ImGui::Separator();
    if (ImGui::MenuItem("Exit", "Alt+F4")) app.requestQuit();
    ImGui::EndMenu();
}

}  // namespace zx::ui
