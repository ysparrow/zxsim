#include <imgui.h>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

// Shows the first queued message as a modal popup (OK, or Cancel / action for confirmations).
void drawMessages(App& app) {
    if (app.messages.empty()) return;
    App::Message& m = app.messages.front();
    const char* id = "##message";
    if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(ImGui::GetFontSize() * 18, 0), ImVec2(ImGui::GetFontSize() * 40, 1e4f));
    if (ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextUnformatted(m.title.c_str());
        ImGui::Separator();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 38);
        ImGui::TextWrapped("%s", m.text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        bool close = false;
        std::function<void()> action;
        if (m.onOk) {
            if (ImGui::Button(m.cancelLabel.empty() ? "Cancel" : m.cancelLabel.c_str(), ImVec2(ImGui::GetFontSize() * (m.cancelLabel.empty() ? 7 : 10), 0))) close = true;
            ImGui::SameLine();
            if (ImGui::Button(m.okLabel.c_str(), ImVec2(ImGui::GetFontSize() * 9, 0))) { close = true; action = m.onOk; }
        } else if (ImGui::Button("OK", ImVec2(ImGui::GetFontSize() * 7, 0))) {
            close = true;
        }
        if (close) {
            ImGui::CloseCurrentPopup();
            app.messages.erase(app.messages.begin());
        }
        ImGui::EndPopup();
        if (action) action();
    }
}

}  // namespace zx::ui
