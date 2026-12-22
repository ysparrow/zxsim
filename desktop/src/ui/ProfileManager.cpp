// Display profile dialogs: the "Manage Profiles" window (port of UI/ProfileManager.swift) and the
// modal prompts shared with the Display menu / settings window (name entry, import conflict).
#include <imgui.h>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawProfileManager(App& app) {
    DisplayModel& d = app.display;
    if (!d.showManager) return;
    const float fs = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(fs * 26, fs * 20), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(fs * 6, fs * 8), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Manage Profiles", &d.showManager)) {
        if (!d.lib.find(d.selectedId)) d.selectedId = d.lib.profiles.empty() ? "" : d.lib.profiles.front().id;
        const DisplayLook look = d.currentLook();
        const float footer = ImGui::GetFrameHeightWithSpacing() * 2 + fs * 5.5f;
        if (ImGui::BeginChild("##list", ImVec2(0, -footer), ImGuiChildFlags_Borders)) {
            if (d.lib.profiles.empty())
                ImGui::TextWrapped("No profiles yet. Choose \"Save as Profile...\" to keep the current display settings under a name.");
            for (const DisplayProfile& p : d.lib.profiles) {
                std::string t = d.lib.title(p, look);
                if (p.id == d.lib.activeId) t += "  (active)";
                ImGui::PushID(p.id.c_str());
                if (ImGui::Selectable(t.c_str(), p.id == d.selectedId, ImGuiSelectableFlags_AllowDoubleClick)) {
                    d.selectedId = p.id;
                    if (ImGui::IsMouseDoubleClicked(0)) d.beginRename(p.id);
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        const bool has = d.lib.find(d.selectedId) != nullptr;
        ImGui::BeginDisabled(!has);
        if (ImGui::Button("Rename...")) d.beginRename(d.selectedId);
        ImGui::SameLine();
        if (ImGui::Button("Delete...")) d.deleteProfile(d.selectedId);
        ImGui::SameLine();
        if (ImGui::Button("Export...")) d.exportProfile(d.selectedId);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Import...")) d.importProfile();
        ImGui::BeginDisabled(!has);
        if (ImGui::Button("Update from Current Settings")) d.updateProfile(d.selectedId);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Done")) d.showManager = false;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Profiles store every Display Settings slider plus Screen Glare, Aspect Correction, Frame Blending and the Skin. "
                           "\"Update from Current Settings\" and \"Export...\" use the selected profile.");
        ImGui::PopStyleColor();
    }
    ImGui::End();
}

// Modal prompts (name entry, import conflict). Called every frame from App::drawUI().
void drawProfileDialogs(App& app) {
    DisplayModel& d = app.display;
    const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    const float fs = ImGui::GetFontSize();

    if (d.prompt.open) {
        const char* id = "##profileName";
        if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
        ImGui::SetNextWindowPos(c, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(fs * 24, 0), ImVec2(fs * 40, 1e4f));
        if (ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            DisplayModel::Prompt& p = d.prompt;
            if (!p.replaceId.empty()) {
                ImGui::Text("Replace the profile \"%s\"?", p.message.c_str());
                ImGui::Separator();
                ImGui::PushTextWrapPos(fs * 30);
                ImGui::TextWrapped("A profile with this name already exists. Replacing it stores the current display settings in it.");
                ImGui::PopTextWrapPos();
                ImGui::Spacing();
                if (ImGui::Button("Cancel", ImVec2(fs * 7, 0))) { p.replaceId.clear(); p.message = "Choose a different name."; }
                ImGui::SameLine();
                if (ImGui::Button("Replace", ImVec2(fs * 7, 0))) { d.confirmReplace(); ImGui::CloseCurrentPopup(); }
            } else {
                ImGui::TextUnformatted(p.rename ? "Rename Profile" : "Save as Profile");
                ImGui::Separator();
                ImGui::PushTextWrapPos(fs * 30);
                ImGui::TextWrapped("%s", p.message.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                ImGui::SetNextItemWidth(fs * 24);
                const bool enter = ImGui::InputTextWithHint("##name", "Profile name", p.buf, sizeof p.buf, ImGuiInputTextFlags_EnterReturnsTrue);
                ImGui::Spacing();
                bool cancel = ImGui::Button("Cancel", ImVec2(fs * 7, 0));
                ImGui::SameLine();
                if (ImGui::Button(p.rename ? "Rename" : "Save", ImVec2(fs * 7, 0)) || enter) d.submitPrompt();
                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) cancel = true;
                if (cancel) p.open = false;
                if (!p.open) ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    if (d.conflict.open) {
        const char* id = "##profileConflict";
        if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
        ImGui::SetNextWindowPos(c, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(fs * 24, 0), ImVec2(fs * 40, 1e4f));
        if (ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
            DisplayModel::Conflict& k = d.conflict;
            ImGui::Text("A profile named \"%s\" already exists", DisplayProfileLibrary::normalize(k.file.name).c_str());
            ImGui::Separator();
            ImGui::PushTextWrapPos(fs * 32);
            ImGui::TextWrapped("Replace it with the imported one, or keep both (the imported one becomes \"%s\")?", k.altName.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            int choice = -1;
            if (ImGui::Button("Keep Both", ImVec2(fs * 8, 0))) choice = 1;
            ImGui::SameLine();
            if (ImGui::Button("Replace", ImVec2(fs * 8, 0))) choice = 2;
            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(fs * 8, 0))) choice = 0;
            if (choice >= 0) {
                k.open = false;
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
                if (choice > 0) d.addImported(k.file, choice);
                return;
            }
            ImGui::EndPopup();
        }
    }
}

}  // namespace zx::ui
