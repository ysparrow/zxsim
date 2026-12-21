// Display state: the CRT settings, the display-profile library and the profile actions
// (port of AppModel.settings + AppModel+Profiles.swift). Owned by App (`app.display`); the ImGui
// windows (ui/SettingsPanel.cpp, ui/ProfileManager.cpp) and the Display menu call into it.
#pragma once
#include <string>

#include "settings/DisplayProfiles.h"

namespace zx {

class App;

class DisplayModel {
public:
    explicit DisplayModel(App& app) : app_(app) {}

    CRTSettings crt = CRTSettings::make(Preset::Pal);   // current settings (label Preset::Custom once edited)
    DisplayProfileLibrary lib;
    bool showSettings = false;      // Display Settings window
    bool showManager = false;       // Manage Profiles window
    bool suppressPersist = false;   // ZXSIM_PRESET test hook: nothing is written to disk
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

    void load();                // crt.json + profiles.json (called before the renderer is used)
    void flush(bool force);     // write dirty files (when no mouse button is down, or forced)
    void pushToRenderer();      // renderer settings + palette
    void test_preset(const std::string& key);   // ZXSIM_PRESET hook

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
    App& app_;
    bool dirty_ = false;
};

}  // namespace zx
