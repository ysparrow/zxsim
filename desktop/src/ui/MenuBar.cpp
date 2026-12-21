#include <imgui.h>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawMainMenuBar(App& app) {
    if (!ImGui::BeginMainMenuBar()) return;
    drawFileMenu(app);
    drawMachineMenu(app);
    drawTapeMenu(app);
    drawDisplayMenu(app);
    drawHelpMenu(app);
    ImGui::EndMainMenuBar();
}

}  // namespace zx::ui
