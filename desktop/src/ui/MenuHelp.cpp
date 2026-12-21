#include <imgui.h>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawHelpMenu(App& app) {
    if (!ImGui::BeginMenu("Help")) return;
    if (ImGui::MenuItem("Keyboard Mapping", shortcutText(Action::HelpKeyboard), app.showKeyboardHelp))
        runAction(app, Action::HelpKeyboard);
    ImGui::EndMenu();
}

}  // namespace zx::ui
