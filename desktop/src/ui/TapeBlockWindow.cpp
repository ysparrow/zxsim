// Tape block list window (port of UI/TapeBlockWindow.swift). Lists the blocks of the inserted tape,
// highlights the current one, double-click seeks. Content comes from EmuStatus.tapeBlocks, which the
// emulator rebuilds whenever tapeGeneration changes.
#include <imgui.h>

#include <string>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawTapeBlockWindow(App& app) {
    if (!app.showTapeBlocks) return;
    const EmuStatus& s = app.status;
    const float fs = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(fs * 30, fs * 24), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(fs * 3, fs * 6), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Tape Blocks", &app.showTapeBlocks)) { ImGui::End(); return; }

    static int lastGen = -1, lastCurrent = -1;
    const int count = int(s.tapeBlocks.size());
    if (s.tapePresent)
        ImGui::Text("%d blocks - %s, current block %d. Double-click to seek.", count,
                    s.tapePlaying ? "playing" : "stopped", s.tapeBlock + 1);
    else
        ImGui::TextUnformatted("No tape inserted (File > Open...)");

    const bool newList = lastGen != s.tapeGeneration;
    const bool moved = lastCurrent != s.tapeBlock;
    lastGen = s.tapeGeneration;
    lastCurrent = s.tapeBlock;

    if (ImGui::BeginTable("##blocks", 2, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV,
                          ImVec2(0, 0))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, fs * 3);
        ImGui::TableSetupColumn("Block", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (int i = 0; i < count; ++i) {
            const bool cur = s.tapePresent && i == s.tapeBlock;
            ImGui::TableNextRow();
            if (cur) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, ImGui::GetColorU32(ImVec4(0.2f, 0.45f, 0.85f, 0.45f)));
            ImGui::TableSetColumnIndex(0);
            ImGui::Text("%d", i + 1);
            ImGui::TableSetColumnIndex(1);
            ImGui::PushID(i);
            if (ImGui::Selectable(s.tapeBlocks[i].c_str(), false,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick) &&
                ImGui::IsMouseDoubleClicked(0))
                app.tapeSeek(i);
            ImGui::PopID();
            if (cur && (moved || newList)) ImGui::SetScrollHereY(0.5f);
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

}  // namespace zx::ui
