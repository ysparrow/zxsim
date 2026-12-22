// Machine > NES Controls (the views of UI/NESControlsWindow.swift): click a field, press the key or
// gamepad button it should have. The logic is in input/NesControlsEditor.cpp; keys and gamepads reach it
// from App::handleEvent() and App::tick().
#include <imgui.h>

#include <algorithm>
#include <string>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

static std::string gamepadLine(const App& app) {
    const std::vector<std::string> names = app.gamepadNames();
    if (names.empty()) return "No gamepad is connected.";
    std::string s = "Gamepads: ";
    for (size_t i = 0; i < names.size(); ++i) {
        const int p = nesinput::playerOfPad(i, app.prefs.swapControllers);
        s += (i ? ";  " : "") + names[i] + ": " + (p < 0 ? "not used" : "player " + std::to_string(p + 1));
    }
    return s + ".  Machine > Swap Controllers exchanges them.";
}

void drawNesControls(App& app) {
    using E = NesControlsEditor;
    E& ed = app.nesEditor;
    if (!app.showNesControls) { if (ed.waiting()) ed.stop(); return; }
    const float fs = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(fs * 0.5f, fs * 2.5f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(std::min(fs * 46, ImGui::GetMainViewport()->WorkSize.x - fs), 0));
    if (ImGui::Begin("NES Controls", &app.showNesControls, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse)) {
        struct Column { int player; E::Device device; const char* title; };
        static const Column columns[] = {{0, E::Device::Keyboard, "Player 1 keyboard"}, {0, E::Device::Gamepad, "Player 1 gamepad"},
                                         {1, E::Device::Keyboard, "Player 2 keyboard"}, {1, E::Device::Gamepad, "Player 2 gamepad"}};
        if (ImGui::BeginTable("##grid", 5, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, fs * 3.5f);
            for (const Column& c : columns)   // the gamepad names are longer
                ImGui::TableSetupColumn(c.title, ImGuiTableColumnFlags_WidthStretch, c.device == E::Device::Gamepad ? 1.6f : 1.0f);
            ImGui::TableHeadersRow();
            for (NesButton b : E::kOrder) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(nesButtonTitle(b));
                for (const Column& c : columns) {
                    ImGui::TableNextColumn();
                    const E::Field f{c.device, {c.player, b}};
                    const bool waiting = ed.waiting() == f;
                    if (waiting) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    // The text can change on a click, the ID must not.
                    const std::string label = ed.title(f) + "###" + c.title + nesButtonTitle(b);
                    if (ImGui::Button(label.c_str(), ImVec2(-1, 0))) ed.click(f);
                    if (ImGui::CalcTextSize(ed.title(f).c_str()).x > ImGui::GetItemRectSize().x) ImGui::SetItemTooltip("%s", ed.title(f).c_str());
                    if (waiting) ImGui::PopStyleColor();
                }
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            for (const Column& c : columns) {
                ImGui::TableNextColumn();
                const std::string label = std::string("Set All...##") + c.title;
                if (ImGui::Button(label.c_str(), ImVec2(-1, 0))) ed.setAll(c.player, c.device);
            }
            ImGui::EndTable();
        }
        ImGui::Spacing();
        const float y = ImGui::GetCursorPosY();
        ImGui::TextWrapped("%s", ed.hint().c_str());
        ImGui::SetCursorPosY(y + ImGui::GetTextLineHeightWithSpacing() * 2);   // room for two lines
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", gamepadLine(app).c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        if (ImGui::Button("Use Defaults")) ed.useDefaults();
        if (ed.waiting() && !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) ed.stop();
    }
    ImGui::End();
}

}  // namespace zx::ui
