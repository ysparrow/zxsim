// Disk items of the File menu (Insert / Save As / Eject per drive, Load TR-DOS ROM). Called from
// drawFileMenu(); kept in its own file so the File menu stays small.
#include <imgui.h>

#include <string>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawDiskMenuItems(App& app) {
    const EmuStatus& st = app.status;
    const bool beta = !app.nes() && st.betaAvailable;
    if (ImGui::BeginMenu("Insert Disk", beta)) {
        for (int d = 0; d < 4; ++d) {
            std::string label = std::string("Insert Disk into Drive ") + char('A' + d) + "...";
            if (ImGui::MenuItem(label.c_str())) app.chooseDisk(d);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Save Disk As (TRD)", beta)) {
        for (int d = 0; d < 4; ++d) {
            std::string label = std::string("Save Drive ") + char('A' + d) + " As..." + (st.dirty[d] ? "  (modified)" : "");
            if (ImGui::MenuItem(label.c_str(), nullptr, false, st.hasDisk[d])) app.saveDisk(d);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Eject Disk", beta)) {
        for (int d = 0; d < 4; ++d) {
            std::string label = std::string("Eject Drive ") + char('A' + d);
            if (ImGui::MenuItem(label.c_str(), nullptr, false, st.hasDisk[d])) app.ejectDisk(d);
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Load TR-DOS ROM...", nullptr, false, beta)) app.chooseTRDOSROM();
    if (!app.nes() && !app.trdosLoaded()) {
        ImGui::BeginDisabled();
        ImGui::TextUnformatted("  TR-DOS ROM not loaded: disks cannot be used yet");
        ImGui::EndDisabled();
    }
}

}  // namespace zx::ui
