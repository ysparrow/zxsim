#include <imgui.h>

#include <algorithm>
#include <string>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

static std::string recordingText(const EmuStatus& s) {
    int n = s.recordedBlocks;
    if (n == 0 && s.recording == 0) return {};
    std::string blocks = n == 1 ? "1 block" : std::to_string(n) + " blocks";
    switch (s.recording) {
        case 1: return "* REC " + blocks;
        case 2: return "* REC " + blocks + " (saving)";
        default: return "REC " + blocks + (s.recordedUnsaved > 0 ? " (unsaved)" : "");
    }
}

void drawStatusOverlay(App& app, float topY) {
    if (!app.prefs.showStatus) return;
    const EmuStatus& st = app.status;
    char buf[64];
    std::string line;
    const bool nes = app.nes();
    if (nes) line = st.nes.hasCartridge ? st.nes.gameName + " | NES " + nesRegionTitle(st.nes.region) + " | " : "NES (no cartridge) | ";
    SDL_snprintf(buf, sizeof buf, "%.1f fps", st.fps);
    line += buf;
    if (st.turbo) line += " | TURBO";
    if (st.paused) line += " | PAUSED";
    if (!nes && st.tapePresent) {
        SDL_snprintf(buf, sizeof buf, " | TAPE %s %d/%d", st.tapePlaying ? "PLAY" : "STOP",
                     std::min(st.tapeBlock + 1, std::max(st.tapeBlockCount, 1)), st.tapeBlockCount);
        line += buf;
    }
    std::string rec = nes ? "" : recordingText(st);
    if (!rec.empty()) line += " | " + rec;
    std::string disks;
    for (int d = 0; d < 4 && !nes; ++d) {
        if (!st.hasDisk[d]) continue;
        disks += "[";
        disks += char('A' + d);
        disks += st.diskActivity == d ? "*]" : "]";
    }
    if (!disks.empty()) line += " | DISK " + disks;
    if (nes && st.nes.hasCartridge) line += " | mapper " + std::to_string(st.nes.mapper);
    if (app.audioStarted()) {
        int ms = int(1000.0 * double(st.audioLevel) / double(app.audioSampleRate()));
        SDL_snprintf(buf, sizeof buf, " | audio %dms%s", ms, "");
        line += buf;
        if (st.underruns > 0) { SDL_snprintf(buf, sizeof buf, " u%d", st.underruns); line += buf; }
    } else {
        line += " | no audio";
    }
    SDL_snprintf(buf, sizeof buf, " | disp %.0fHz", app.displayFPS());
    line += buf;

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    ImGui::SetNextWindowPos(ImVec2(6, topY + 6));
    ImGui::SetNextWindowBgAlpha(0.55f);
    if (ImGui::Begin("##status", nullptr, flags)) ImGui::TextUnformatted(line.c_str());
    ImGui::End();
}

}  // namespace zx::ui
