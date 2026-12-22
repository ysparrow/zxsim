// Display Settings window (port of UI/SettingsPanel.swift): preset / profile selector, profile
// buttons and a slider for every CRT parameter. Moving a control marks the preset "Custom" (or the
// active profile as modified).
#include <imgui.h>

#include <algorithm>

#include "app/App.h"
#include "ui/Ui.h"

namespace zx::ui {

namespace {

bool slider(DisplayModel& d, const char* title, float CRTSettings::*field, const char* fmt = "%.2f") {
    const CrtLimit* l = crtLimit(field);
    float v = d.crt.*field;
    if (ImGui::SliderFloat(title, &v, l->lo, l->hi, fmt, ImGuiSliderFlags_AlwaysClamp)) {
        d.crt.*field = v;
        d.edited();
        return true;
    }
    return false;
}

void presetCombo(DisplayModel& d) {
    const DisplayLook look = d.currentLook();
    const DisplayProfile* active = d.lib.active();
    const std::string current = active ? d.lib.title(*active, look) : std::string(d.title(d.crt.preset));
    if (!ImGui::BeginCombo("Preset", current.c_str())) return;
    for (Preset p : {Preset::Raw, Preset::Sharp, Preset::Pal, Preset::Worn}) {
        if (ImGui::Selectable(d.title(p), !active && d.crt.preset == p)) d.selectBuiltIn(p);
    }
    if (!d.lib.profiles.empty()) {
        ImGui::Separator();
        for (const DisplayProfile& p : d.lib.profiles) {
            ImGui::PushID(p.id.c_str());
            if (ImGui::Selectable(d.lib.title(p, look).c_str(), p.id == d.lib.activeId)) d.selectProfile(p.id);
            ImGui::PopID();
        }
    }
    ImGui::Separator();
    if (ImGui::Selectable(presetTitle(Preset::Custom), !active && d.crt.preset == Preset::Custom)) d.detach();
    ImGui::EndCombo();
}

void section(const char* t) { ImGui::SeparatorText(t); }

}  // namespace

void drawSettingsPanel(App& app) {
    DisplayModel& d = app.display;
    if (!d.showSettings) return;
    const float fs = ImGui::GetFontSize();
    const float vh = ImGui::GetMainViewport()->Size.y;
    ImGui::SetNextWindowSize(ImVec2(fs * 28, std::min(fs * 40, vh - fs * 4)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(fs * 2, fs * 3), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Display Settings", &d.showSettings)) {
        ImGui::PushItemWidth(-fs * 12);
        presetCombo(d);
        const bool modified = d.modified();
        if (ImGui::Button("Save as Profile...")) d.beginSaveAs();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Store the current display settings as a named profile");
        ImGui::SameLine();
        ImGui::BeginDisabled(!modified);
        if (ImGui::Button("Update")) d.updateActive();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Store the current settings in the active profile");
        ImGui::SameLine();
        if (ImGui::Button("Revert")) d.revertActive();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Discard changes and go back to the stored profile");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Manage...")) d.showManager = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Rename, delete, update, import and export profiles");
        ImGui::Spacing();

        const Skin* skin = findSkin(app.prefs.skin);
        if (ImGui::BeginCombo("Skin", skin ? skinTitle(*skin).c_str() : "None")) {
            if (ImGui::Selectable("None", !skin)) { app.prefs.skin.clear(); app.commitPrefs(); }
            for (const Skin& s : allSkins())
                if (ImGui::Selectable(skinTitle(s).c_str(), skin == &s)) { app.prefs.skin = s.id; app.commitPrefs(); }
            ImGui::EndCombo();
        }
        // The NES's palette comes from its signal.
        const bool nes = d.machine() == MachineKind::Nes;
        if (!nes && ImGui::BeginCombo("Palette", paletteTitle(d.crt.palette))) {
            for (PaletteKind k : {PaletteKind::Ideal, PaletteKind::Ula})
                if (ImGui::Selectable(paletteTitle(k), d.crt.palette == k) && d.crt.palette != k) { d.crt.palette = k; d.edited(); }
            ImGui::EndCombo();
        }
        if (ImGui::Checkbox(nes ? "Composite video signal" : "PAL composite chroma model", &d.crt.palEnabled)) d.edited();

        ImGui::BeginChild("##sliders", ImVec2(0, 0), ImGuiChildFlags_None);
        ImGui::PushItemWidth(-fs * 12);
        section(nes ? "Composite signal" : "PAL signal");
        slider(d, "Chroma bandwidth (MHz)", &CRTSettings::chromaBandwidthMHz);
        slider(d, "Luma bandwidth (MHz)", &CRTSettings::lumaBandwidthMHz);
        ImGui::BeginDisabled(nes && !d.palRegion());   // NTSC sets have no delay line
        slider(d, "Delay-line averaging", &CRTSettings::delayLine);
        ImGui::EndDisabled();
        if (nes) slider(d, "Dot crawl", &CRTSettings::dotCrawl);
        slider(d, "Saturation", &CRTSettings::saturation);
        section("Phosphor");
        slider(d, "Persistence", &CRTSettings::phosphorDecay);
        section("Beam");
        slider(d, "Scanline strength", &CRTSettings::scanlines);
        slider(d, "Beam width (dark)", &CRTSettings::beamMin);
        slider(d, "Beam width (bright)", &CRTSettings::beamMax);
        slider(d, "Horizontal spot", &CRTSettings::hSpot);
        section("Mask & glow");
        if (ImGui::BeginCombo("Mask type", maskTitle(d.crt.maskType))) {
            for (MaskType m : {MaskType::None, MaskType::Grille, MaskType::Shadow})
                if (ImGui::Selectable(maskTitle(m), d.crt.maskType == m) && d.crt.maskType != m) { d.crt.maskType = m; d.edited(); }
            ImGui::EndCombo();
        }
        slider(d, "Mask strength", &CRTSettings::maskStrength);
        slider(d, "Mask scale (px)", &CRTSettings::maskScale, "%.1f");
        slider(d, "Bloom", &CRTSettings::bloom);
        slider(d, "Bloom radius", &CRTSettings::bloomRadius);
        section("Geometry");
        slider(d, "Curvature", &CRTSettings::curvature);
        slider(d, "Corner radius", &CRTSettings::corner);
        slider(d, "Vignette", &CRTSettings::vignette);
        section("Worn TV");
        slider(d, "Noise", &CRTSettings::noise);
        slider(d, "Line jitter", &CRTSettings::jitter);
        slider(d, "Hum bar", &CRTSettings::hum);
        section("Tone");
        slider(d, "CRT gamma", &CRTSettings::crtGamma);
        slider(d, "Brightness", &CRTSettings::brightness);
        ImGui::PopItemWidth();
        ImGui::EndChild();
        ImGui::PopItemWidth();
    }
    ImGui::End();
}

}  // namespace zx::ui
