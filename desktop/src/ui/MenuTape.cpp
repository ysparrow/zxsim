// Tape menu (port of the Tape menu in AppDelegate.swift).
#include <imgui.h>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawTapeMenu(App& app) {
    if (!ImGui::BeginMenu("Tape")) return;
    const bool zx = !app.nes();   // the NES has no tapes
    const bool has = zx && app.status.tapePresent;
    const bool rec = zx && app.status.recordedBlocks > 0;
    if (ImGui::MenuItem(app.status.tapePlaying ? "Stop" : "Play", shortcutText(Action::TapePlayStop), false, has))
        runAction(app, Action::TapePlayStop);
    if (ImGui::MenuItem("Rewind", shortcutText(Action::TapeRewind), false, has)) runAction(app, Action::TapeRewind);
    if (ImGui::MenuItem("Block List...", shortcutText(Action::TapeBlocks), app.showTapeBlocks, zx))
        runAction(app, Action::TapeBlocks);
    ImGui::Separator();
    if (ImGui::MenuItem("Record Tape Output (custom savers)", nullptr, app.recordArmed, zx)) app.toggleRecording();
    if (ImGui::MenuItem("Save Recorded Tape As...", nullptr, false, rec)) app.saveRecordedTape();
    if (ImGui::MenuItem("Append to Current Tape File...", nullptr, false, rec && !app.tapeFile.empty()))
        app.appendToCurrentTape();
    if (ImGui::MenuItem("Insert Recorded Tape for Loading", nullptr, false, rec)) app.insertRecordedTape();
    if (ImGui::MenuItem("Clear Recorded Tape", nullptr, false, rec)) app.confirmClearRecorded();
    ImGui::Separator();
    if (ImGui::MenuItem("Eject Tape", nullptr, false, has)) app.ejectTape();
    ImGui::EndMenu();
}

}  // namespace zx::ui
