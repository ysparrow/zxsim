// Display state: the CRT settings, the looks of the two machines, the display-profile library and the
// profile actions (port of AppModel.settings + AppModel+Looks.swift + AppModel+Profiles.swift). Owned by App (`app.display`); the ImGui
// windows (ui/SettingsPanel.cpp, ui/ProfileManager.cpp) and the Display menu call into it.
#pragma once
#include <optional>
#include <string>

#include "settings/DisplayProfiles.h"
#include "settings/MachineDisplay.h"

namespace zx {

class App;

class DisplayModel {
public:
    explicit DisplayModel(App& app) : app_(app) {}

    CRTSettings crt = CRTSettings::make(Preset::Pal);   // current settings (label Preset::Custom once edited)
    DisplayProfileLibrary lib;
    bool showSettings = false;      // Display Settings window
    bool showManager = false;       // Manage Profiles window
    bool suppressPersist = false;   // ZXSIM_PRESET / _SKIN / _SCALE test hooks: nothing is written to disk
    int glareOverride = -1;         // ZXSIM_GLARE test hook (0/1), not persisted

    // Name prompt (Save as Profile / Rename), drawn by ui::drawProfileDialogs().
    struct Prompt {
        bool open = false, rename = false;
        std::string id;           // profile being renamed
        char buf[128] = {};
        std::string message;      // hint or error under the text field
        std::string replaceId;    // non-empty: asking to replace this profile (Save as)
    } prompt;
    // Import with an existing name: replace / keep both / cancel.
    struct Conflict {
        bool open = false;
        DisplayProfileFile file;
        std::string existingId, altName;
    } conflict;
    std::string selectedId;   // selection in the Manage Profiles list

    // The machine whose look is live: `crt`, lib.activeId and the display options in App::prefs.
    MachineKind machine() const { return machine_; }
    // Puts the live look aside and takes the other machine's.
    void swapLook(MachineKind kind);
    bool palRegion() const { return palRegion_; }     // the NES's region: preset titles, default crop
    void setPalRegion(bool pal) { palRegion_ = pal; }
    int cropLines(MachineKind kind) const;             // source lines hidden at the top and at the bottom
    bool cropsOverscan() const { return cropLines(MachineKind::Nes) > 0; }
    void toggleCropOverscan();                         // offered while the NES is active
    const char* title(Preset p) const { return presetTitle(p, machine_, palRegion_); }
    void savePrefs();                                  // prefs.json and the NES's display options

    void load();                // the files of both machines (called before the renderer is used)
    void flush(bool force);     // write dirty files (when no mouse button is down, or forced)
    void pushToRenderer();      // renderer settings + palette
    void test_preset(const std::string& key);   // ZXSIM_PRESET hook, for both machines
    void test_skin(const std::string& id);      // ZXSIM_SKIN hook, for both machines

    DisplayLook currentLook() const;
    bool modified() const { return lib.isModified(currentLook()); }

    // Settings edited by the window (a slider, the palette, the mask, PAL): label becomes Custom.
    void edited();
    void selectBuiltIn(Preset p);
    void detach();                         // keep the settings, leave the active profile ("Custom")
    void selectProfile(const std::string& id);
    void revertActive();
    void updateProfile(const std::string& id);
    void updateActive();

    void beginSaveAs();
    void beginRename(const std::string& id);
    void submitPrompt();                   // OK pressed in the prompt
    void confirmReplace();                 // "Replace" pressed after a duplicate name
    void deleteProfile(const std::string& id);
    void exportProfile(const std::string& id);
    void importProfile();
    void addImported(const DisplayProfileFile& f, int choice);   // 0 = ask / default, 1 = keep both, 2 = replace
    static std::string fileNameFor(const std::string& name);

    void markDirty() { dirty_ = true; }

private:
    void apply(const DisplayLook& look);
    MachineDisplay liveLook() const;
    ActiveProfiles activeProfiles() const;
    App& app_;
    bool dirty_ = false;
    MachineKind machine_ = MachineKind::Spectrum;
    MachineDisplay other_ = MachineDisplay::nesDefault();   // the look of the machine that is not live
    std::optional<bool> crop_;
    bool palRegion_ = false;
    std::optional<Preset> forcedPreset_;
};

}  // namespace zx
