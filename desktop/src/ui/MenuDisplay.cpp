// Display menu: presets, display profiles, Window Size, Full Screen, skins,
// glare / aspect / blending / overscan,
// status overlay, Settings. Profile and preset logic lives in app/DisplayModel.cpp.
#include <imgui.h>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

void drawDisplayMenu(App& app) {
    if (!ImGui::BeginMenu("Display")) return;
    DisplayModel& d = app.display;
    const DisplayLook look = d.currentLook();
    const DisplayProfile* active = d.lib.active();

    // Built-in presets (read-only), then the user's profiles.
    for (Preset p : {Preset::Raw, Preset::Sharp, Preset::Pal, Preset::Worn})
        if (ImGui::MenuItem(d.title(p), nullptr, !active && d.crt.preset == p)) d.selectBuiltIn(p);
    if (!d.lib.profiles.empty()) {
        ImGui::Separator();
        for (const DisplayProfile& p : d.lib.profiles) {
            ImGui::PushID(p.id.c_str());
            if (ImGui::MenuItem(d.lib.title(p, look).c_str(), nullptr, p.id == d.lib.activeId)) d.selectProfile(p.id);
            ImGui::PopID();
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Save as Profile...")) d.beginSaveAs();
    if (active) {
        const std::string upd = "Update Profile \"" + active->name + "\"";
        if (ImGui::MenuItem(upd.c_str(), nullptr, false, d.modified())) d.updateActive();
        if (ImGui::MenuItem("Revert to Stored Profile", nullptr, false, d.modified())) d.revertActive();
    }
    if (ImGui::MenuItem("Manage Profiles...")) d.showManager = true;
    ImGui::Separator();

    if (ImGui::BeginMenu("Window Size")) {
        for (int s = 1; s <= 6; ++s) {
            char label[16];
            SDL_snprintf(label, sizeof label, "%dx", s);
            if (ImGui::MenuItem(label, nullptr, app.prefs.windowScale == s)) app.setWindowScale(s);
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Full Screen", shortcutText(Action::Fullscreen), app.fullscreen())) runAction(app, Action::Fullscreen);
    ImGui::Separator();
    bool changed = false;
    if (ImGui::BeginMenu("Skin")) {
        const Skin* current = findSkin(app.prefs.skin);
        if (ImGui::MenuItem("None", nullptr, !current)) { app.prefs.skin.clear(); changed = true; }
        ImGui::Separator();
        for (const Skin& s : allSkins())
            if (ImGui::MenuItem(skinTitle(s).c_str(), nullptr, current == &s)) { app.prefs.skin = s.id; changed = true; }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    changed |= ImGui::MenuItem("Screen Glare", nullptr, &app.prefs.glare);
    if (ImGui::MenuItem("Crop Overscan (NES)", nullptr, app.nes() && d.cropsOverscan(), app.nes())) d.toggleCropOverscan();
    changed |= ImGui::MenuItem(app.nes() ? "Aspect Correction (TV pixel shape)" : "Aspect Correction (PAL pixel shape)", nullptr, &app.prefs.aspectCorrection);
    changed |= ImGui::MenuItem("Blend Frames to Display Rate", nullptr, &app.prefs.frameBlending);
    changed |= ImGui::MenuItem("Show Status Overlay", nullptr, &app.prefs.showStatus);
    if (changed) app.commitPrefs();
    if (ImGui::MenuItem("Show Menu Bar", shortcutText(Action::ToggleMenu), app.menuVisible)) runAction(app, Action::ToggleMenu);
    ImGui::Separator();
    if (ImGui::MenuItem("Settings...", shortcutText(Action::DisplaySettings), d.showSettings)) runAction(app, Action::DisplaySettings);
    ImGui::EndMenu();
}

}  // namespace zx::ui
