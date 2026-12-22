// "States..." browser (port of UI/StatesWindow.swift): saved states with a thumbnail, program name,
// contents and date, newest first. Double-click or Enter loads, Delete moves to the Recycle Bin / trash.
#include <imgui.h>

#include <algorithm>
#include <ctime>
#include <map>

#include "app/App.h"
#include "platform/FileOps.h"
#include "platform/Paths.h"
#include "stb_image.h"
#include "ui/Ui.h"
#include "video/GL.h"

namespace zx::ui {

namespace {

struct Thumb {
    GLuint tex = 0;
    int w = 0, h = 0;
};

struct Cache {
    std::vector<StateEntry> entries;
    std::map<std::string, Thumb> thumbs;
    int selected = -1;
    std::string selectedPath;
    bool wasOpen = false;
};
Cache g;

void freeThumbs() {
    for (auto& kv : g.thumbs)
        if (kv.second.tex) gl.DeleteTextures(1, &kv.second.tex);
    g.thumbs.clear();
}

const Thumb* thumbFor(const StateEntry& e) {
    auto it = g.thumbs.find(e.path);
    if (it != g.thumbs.end()) return it->second.tex ? &it->second : nullptr;
    Thumb t;
    if (!e.summary.thumbnail.empty()) {
        int w = 0, h = 0, n = 0;
        stbi_uc* px = stbi_load_from_memory(e.summary.thumbnail.data(), int(e.summary.thumbnail.size()), &w, &h, &n, 4);
        if (px) {
            gl.GenTextures(1, &t.tex);
            gl.BindTexture(GL_TEXTURE_2D, t.tex);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
            gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
            t.w = w;
            t.h = h;
            stbi_image_free(px);
        }
    }
    auto& slot = g.thumbs[e.path] = t;
    return slot.tex ? &slot : nullptr;
}

void reload(App& app) {
    freeThumbs();
    g.entries = app.stateStore().entries();
    g.selected = -1;
    for (size_t i = 0; i < g.entries.size(); ++i)
        if (g.entries[i].path == g.selectedPath) g.selected = int(i);
    if (g.selected < 0) g.selectedPath.clear();
    app.statesReload = false;
}

std::string dateText(int64_t t) {
    char buf[48];
    std::time_t tt = std::time_t(t);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &tt);
#else
    localtime_r(&tt, &tmv);
#endif
    std::strftime(buf, sizeof buf, "%d %b %Y %H:%M", &tmv);
    return buf;
}

// "12 min emulated" from the frame counter.
std::string played(const StateSummary& state) {
    int s = int(double(state.frames) / (state.machine == MachineKind::Nes ? 60.1 : 50.08));
    return s < 90 ? std::to_string(s) + " s emulated" : std::to_string(s / 60) + " min emulated";
}

std::string baseName(const std::string& path) {
    std::string n = paths::fileName(path);
    size_t d = n.find_last_of('.');
    return d == std::string::npos ? n : n.substr(0, d);
}

void select(int i) {
    g.selected = i;
    g.selectedPath = i >= 0 && i < int(g.entries.size()) ? g.entries[size_t(i)].path : std::string();
}

}  // namespace

void drawStatesWindow(App& app) {
    if (!app.showStates) {
        if (g.wasOpen) { freeThumbs(); g.wasOpen = false; }
        app.statesFocused = false;
        return;
    }
    const bool opening = !g.wasOpen;
    g.wasOpen = true;
    if (opening || app.statesReload) reload(app);

    const float fs = ImGui::GetFontSize();
    const ImVec2 area = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowPos(ImVec2(fs * 0.5f, fs * 2.5f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(std::min(fs * 47, area.x - fs), std::min(fs * 30, area.y - fs * 3)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(fs * 28, fs * 14), ImVec2(1e5f, 1e5f));
    if (opening) ImGui::SetNextWindowFocus();
    bool open = true;
    if (!ImGui::Begin("Saved States", &open)) {
        ImGui::End();
        app.statesFocused = false;
        if (!open) app.showStates = false;
        return;
    }
    app.statesFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    const int count = int(g.entries.size());
    int loadIdx = -1, trashIdx = -1;

    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("##list", ImVec2(0, -footer), ImGuiChildFlags_None)) {
        if (count == 0) {
            const char* msg = "No saved states yet.\nFile > Save State (F2) keeps the current game;\nSave State As... stores a named copy.";
            ImVec2 avail = ImGui::GetContentRegionAvail();
            ImVec2 ts = ImGui::CalcTextSize(msg);
            ImGui::SetCursorPos(ImVec2(std::max(0.0f, (avail.x - ts.x) * 0.5f), std::max(0.0f, (avail.y - ts.y) * 0.5f)));
            ImGui::TextDisabled("%s", msg);
        } else if (ImGui::BeginTable("##states", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY |
                                                       ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Program", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Machine", ImGuiTableColumnFlags_WidthFixed, fs * 5.5f);
            ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, fs * 6.5f);
            ImGui::TableSetupColumn("Saved", ImGuiTableColumnFlags_WidthFixed, fs * 10.5f);
            ImGui::TableHeadersRow();
            const float thumbH = fs * 4.4f, thumbW = thumbH * 352.0f / 296.0f;
            const float rowH = thumbH + 6.0f;
            ImGuiListClipper clip;
            clip.Begin(count, rowH);
            while (clip.Step()) {
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                    const StateEntry& e = g.entries[size_t(i)];
                    ImGui::TableNextRow(0, rowH);
                    ImGui::TableSetColumnIndex(0);
                    ImGui::PushID(i);
                    const ImVec2 rowPos = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##row", g.selected == i,
                                          ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick |
                                              ImGuiSelectableFlags_AllowOverlap,
                                          ImVec2(0, rowH))) {
                        select(i);
                        if (ImGui::IsMouseDoubleClicked(0)) loadIdx = i;
                    }
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImVec2 t0(rowPos.x + 2, rowPos.y + 3), t1(t0.x + thumbW, t0.y + thumbH);
                    dl->AddRectFilled(t0, t1, IM_COL32(0, 0, 0, 255));
                    if (const Thumb* th = thumbFor(e))
{   // letterboxed: the machines' pictures differ in shape
                        const float par = e.summary.machine == MachineKind::Nes ? 8.0f / 7.0f : 1.0f;
                        const float k = std::min(thumbW / (float(th->w) * par), thumbH / float(th->h));
                        const float w = float(th->w) * par * k, h = float(th->h) * k;
                        const ImVec2 o(t0.x + (thumbW - w) * 0.5f, t0.y + (thumbH - h) * 0.5f);
                        dl->AddImage(ImTextureID(uintptr_t(th->tex)), o, ImVec2(o.x + w, o.y + h));
                    }
                    dl->AddRect(t0, t1, ImGui::GetColorU32(ImGuiCol_Border));
                    const std::string title = e.summary.title.empty() ? baseName(e.path) : e.summary.title;
                    const std::string c = e.contents();
                    const bool nes = e.summary.machine == MachineKind::Nes;
                    const std::string detail = c.empty() && !nes ? paths::fileName(e.path) : (c.empty() ? c : c + " | ") + played(e.summary);
                    const float tx = t1.x + fs * 0.7f;
                    const float mid = rowPos.y + rowH * 0.5f;
                    dl->PushClipRect(ImVec2(tx, rowPos.y), ImVec2(rowPos.x + ImGui::GetContentRegionAvail().x, rowPos.y + rowH), true);
                    dl->AddText(ImVec2(tx, mid - ImGui::GetTextLineHeight() - 1), ImGui::GetColorU32(ImGuiCol_Text), title.c_str());
                    dl->AddText(ImVec2(tx, mid + 2), ImGui::GetColorU32(ImGuiCol_TextDisabled), detail.c_str());
                    dl->PopClipRect();
                    ImGui::TableSetColumnIndex(1);
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowH - ImGui::GetTextLineHeight()) * 0.5f - 2);
                    ImGui::TextDisabled("%s", e.summary.machine == MachineKind::Nes ? "NES" : "Spectrum");
                    ImGui::TableSetColumnIndex(2);
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowH - ImGui::GetTextLineHeight()) * 0.5f - 2);
                    ImGui::TextDisabled("%s", e.kindName());
                    ImGui::TableSetColumnIndex(3);
                    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (rowH - ImGui::GetTextLineHeight()) * 0.5f - 2);
                    ImGui::TextDisabled("%s", dateText(e.date).c_str());
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();

    const bool has = g.selected >= 0 && g.selected < count;
    if (!has) ImGui::BeginDisabled();
    if (ImGui::Button("Load")) loadIdx = g.selected;
    ImGui::SameLine();
    if (ImGui::Button("Move to Recycle Bin")) trashIdx = g.selected;
    ImGui::SameLine();
#ifdef _WIN32
    const char* showLabel = "Show in Explorer";
#else
    const char* showLabel = "Show in File Manager";
#endif
    if (ImGui::Button(showLabel) && has) paths::showInFileManager(g.entries[size_t(g.selected)].path);
    if (!has) ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) app.statesReload = true;

    // Keyboard: Up/Down select, Enter loads, Delete trashes, Esc closes.
    if (app.statesFocused && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && count > 0) select(std::min(count - 1, g.selected + 1));
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && count > 0) select(std::max(0, g.selected - 1));
        if (has && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) loadIdx = g.selected;
        if (has && ImGui::IsKeyPressed(ImGuiKey_Delete)) trashIdx = g.selected;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) open = false;
    }
    ImGui::End();
    if (!open) app.showStates = false;

    if (loadIdx >= 0 && loadIdx < count) app.loadState(g.entries[size_t(loadIdx)].path);
    if (trashIdx >= 0 && trashIdx < count) {
        std::string err = paths::moveToTrash(g.entries[size_t(trashIdx)].path);
        if (!err.empty()) app.showMessage("Could not move the state to the Recycle Bin", err);
        app.statesReload = true;
    }
}

}  // namespace zx::ui
