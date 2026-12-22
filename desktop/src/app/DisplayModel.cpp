#include "app/DisplayModel.h"

#include <cstdio>
#include <SDL3/SDL.h>
#include <imgui.h>

#include <cstring>
#include <memory>

#include "app/App.h"
#include "platform/Log.h"
#include "platform/Paths.h"

namespace zx {

DisplayLook DisplayModel::currentLook() const {
    return DisplayLook(crt, app_.prefs.glare, app_.prefs.aspectCorrection, app_.prefs.frameBlending, app_.prefs.skin);
}

// ---- One look per machine -----------------------------------------------------------------------

MachineDisplay DisplayModel::liveLook() const {
    MachineDisplay d;
    d.crt = crt;
    d.glare = app_.prefs.glare;
    d.aspectCorrection = app_.prefs.aspectCorrection;
    d.frameBlending = app_.prefs.frameBlending;
    d.skin = app_.prefs.skin;
    d.activeProfile = lib.activeId;
    d.cropOverscan = crop_;
    return d;
}

ActiveProfiles DisplayModel::activeProfiles() const {
    if (machine_ == MachineKind::Nes) return {other_.activeProfile, lib.activeId};
    return {lib.activeId, other_.activeProfile};
}

void DisplayModel::swapLook(MachineKind kind) {
    if (kind == machine_) return;
    flush(true);   // pending changes belong to the look being left
    MachineDisplay in = other_;
    if (forcedPreset_) { in.crt = CRTSettings::make(*forcedPreset_, kind); in.activeProfile.clear(); }
    other_ = liveLook();
    machine_ = kind;
    app_.prefs.glare = in.glare;
    app_.prefs.aspectCorrection = in.aspectCorrection;
    app_.prefs.frameBlending = in.frameBlending;
    app_.prefs.skin = in.skin;
    crt = in.crt;
    lib.activeId = lib.find(in.activeProfile) ? in.activeProfile : "";
    pushToRenderer();
    app_.commitPrefs();
}

int DisplayModel::cropLines(MachineKind kind) const {
    return kind == MachineKind::Nes ? MachineDisplay::cropLines(crop_, palRegion_) : 0;
}

void DisplayModel::toggleCropOverscan() {
    if (machine_ != MachineKind::Nes) return;
    crop_ = !cropsOverscan();
    savePrefs();
}

void DisplayModel::savePrefs() {
    if (suppressPersist) return;
    zx::savePrefs(sharedPrefs(app_.prefs, machine_, other_));
    if (machine_ == MachineKind::Nes) saveNesDisplayOptions(liveLook());
}

void DisplayModel::load() {
    bool found = false;
    CRTSettings s = loadCrt(found);
    if (found) crt = s;
    ActiveProfiles active;
    lib = loadProfiles(active);
    lib.activeId = lib.find(active.spectrum) ? active.spectrum : "";
    other_ = loadNesDisplay();
    other_.activeProfile = active.nes;
    crop_ = other_.cropOverscan;
    showSettings = !getEnv("ZXSIM_SETTINGS").empty();   // test hooks: open the windows at start
    showManager = !getEnv("ZXSIM_MANAGER").empty();
}

void DisplayModel::flush(bool force) {
    if (!dirty_) return;
    if (!force && ImGui::GetCurrentContext() && ImGui::IsAnyMouseDown()) return;   // not while a slider is dragged
    dirty_ = false;
    if (suppressPersist) return;
    saveCrt(crt, machine_);
    saveProfiles(lib, activeProfiles());
}

void DisplayModel::pushToRenderer() { app_.renderer().setCrt(crt); }

void DisplayModel::test_preset(const std::string& key) {
    Preset p;
    if (!presetFromKey(key, p)) return;
    suppressPersist = true;
    forcedPreset_ = p;
    lib.activeId.clear();
    crt = CRTSettings::make(p, machine_);
}

void DisplayModel::test_skin(const std::string& id) {
    suppressPersist = true;
    app_.prefs.skin = other_.skin = id;
}

// ---- Applying -----------------------------------------------------------------------------------

void DisplayModel::edited() {
    crt.preset = Preset::Custom;
    crt = crt.sanitized();
    pushToRenderer();
    markDirty();
}

void DisplayModel::selectBuiltIn(Preset p) {
    lib.activeId.clear();
    crt = CRTSettings::make(p, machine_);
    pushToRenderer();
    markDirty();
}

void DisplayModel::detach() {
    lib.activeId.clear();
    crt.preset = Preset::Custom;
    pushToRenderer();
    markDirty();
}

void DisplayModel::apply(const DisplayLook& look) {
    app_.prefs.glare = look.glare;
    app_.prefs.aspectCorrection = look.aspectCorrection;
    app_.prefs.frameBlending = look.frameBlending;
    app_.prefs.skin = look.skin;
    crt = look.crt;
    pushToRenderer();
    app_.commitPrefs();
    markDirty();
}

void DisplayModel::selectProfile(const std::string& id) {
    const DisplayProfile* p = lib.find(id);
    if (!p) return;
    const DisplayLook look = p->look;
    apply(look);
    lib.activeId = id;
}

void DisplayModel::revertActive() {
    if (!lib.activeId.empty()) selectProfile(lib.activeId);
}

void DisplayModel::updateProfile(const std::string& id) {
    lib.update(id, currentLook());
    lib.activeId = id;   // the settings now equal this profile
    markDirty();
}

void DisplayModel::updateActive() {
    if (!lib.activeId.empty()) updateProfile(lib.activeId);
}

// ---- Saving / managing --------------------------------------------------------------------------

static void setBuf(char* buf, size_t n, const std::string& s) { std::snprintf(buf, n, "%s", s.c_str()); }

void DisplayModel::beginSaveAs() {
    prompt = Prompt();
    prompt.open = true;
    const DisplayProfile* a = lib.active();
    setBuf(prompt.buf, sizeof prompt.buf, a ? a->name : "");
    prompt.message = "Saves the current display settings (CRT sliders, Screen Glare, Aspect Correction, Frame Blending and Skin) under a name.";
}

void DisplayModel::beginRename(const std::string& id) {
    const DisplayProfile* p = lib.find(id);
    if (!p) return;
    prompt = Prompt();
    prompt.open = true;
    prompt.rename = true;
    prompt.id = id;
    setBuf(prompt.buf, sizeof prompt.buf, p->name);
    prompt.message = "Enter a new name.";
}

void DisplayModel::submitPrompt() {
    auto v = lib.validate(prompt.buf, prompt.rename ? prompt.id : "");
    if (v.error == DisplayProfileLibrary::NameError::None) {
        if (prompt.rename) lib.rename(prompt.id, v.name);
        else lib.add(v.name, currentLook());
        prompt.open = false;
        markDirty();
    } else if (v.error == DisplayProfileLibrary::NameError::Duplicate && !prompt.rename) {
        prompt.replaceId = v.duplicateId;   // the prompt window asks "Replace the profile ...?"
        prompt.message = v.name;
    } else {
        prompt.message = DisplayProfileLibrary::message(v.error);
    }
}

void DisplayModel::confirmReplace() {
    lib.update(prompt.replaceId, currentLook());
    lib.activeId = prompt.replaceId;
    prompt.open = false;
    prompt.replaceId.clear();
    markDirty();
}

void DisplayModel::deleteProfile(const std::string& id) {
    const DisplayProfile* p = lib.find(id);
    if (!p) return;
    app_.confirm("Delete the profile \"" + p->name + "\"?",
                 "This cannot be undone. The current display settings stay as they are.", "Delete", [this, id] {
                     lib.remove(id);
                     if (other_.activeProfile == id) other_.activeProfile.clear();
                     if (selectedId == id) selectedId.clear();
                     markDirty();
                 });
}

std::string DisplayModel::fileNameFor(const std::string& name) {
    std::string s;
    for (unsigned char c : name) s += (c == '/' || c == ':' || c == '\\' || c < 0x20) ? '-' : char(c);
    s = DisplayProfileLibrary::normalize(s);
    return s.empty() ? "Profile" : s;
}

namespace {
struct ExportCtx { App* app; std::string text; };
struct ImportCtx { App* app; DisplayModel* model; };

const SDL_DialogFileFilter kJsonFilter[] = {{"Display profile (.json)", "json"}, {"All files", "*"}};

void SDLCALL onExportChosen(void* ud, const char* const* list, int /*filter*/) {
    std::unique_ptr<ExportCtx> c(static_cast<ExportCtx*>(ud));
    if (!list || !list[0]) return;
    std::string path = list[0];
    c->app->post([app = c->app, path, text = std::move(c->text)] {
        if (!paths::writeFile(path, text.data(), text.size())) app->showMessage("Could not export the profile", path);
    });
}

void SDLCALL onImportChosen(void* ud, const char* const* list, int /*filter*/) {
    std::unique_ptr<ImportCtx> c(static_cast<ImportCtx*>(ud));
    if (!list || !list[0]) return;
    std::string path = list[0];
    c->app->post([c = *c, path] {
        paths::Bytes b;
        if (!paths::readFile(path, b)) { c.app->showMessage("Could not read the file", path); return; }
        DisplayProfileFile f;
        std::string err = DisplayProfileFile::decode(std::string(b.begin(), b.end()), f);
        if (!err.empty()) { c.app->showMessage("Could not import the profile", err); return; }
        c.model->addImported(f, 0);
    });
}
}  // namespace

void DisplayModel::exportProfile(const std::string& id) {
    const DisplayProfile* p = lib.find(id);
    if (!p) return;
    DisplayProfileFile f;
    f.name = p->name;
    f.look = p->look;
    auto* c = new ExportCtx{&app_, f.encoded()};
    const std::string name = fileNameFor(p->name) + ".json";
    SDL_ShowSaveFileDialog(onExportChosen, c, app_.window(), kJsonFilter, 2, name.c_str());
}

void DisplayModel::importProfile() {
    SDL_ShowOpenFileDialog(onImportChosen, new ImportCtx{&app_, this}, app_.window(), kJsonFilter, 2, nullptr, false);
}

void DisplayModel::addImported(const DisplayProfileFile& file, int choice) {
    const std::string wanted = DisplayProfileLibrary::normalize(file.name);
    auto v = lib.validate(wanted);
    if (v.error == DisplayProfileLibrary::NameError::Duplicate) {
        const std::string alt = lib.uniqueName(wanted);
        if (choice == 0) {   // ask
            conflict = Conflict();
            conflict.open = true;
            conflict.file = file;
            conflict.existingId = v.duplicateId;
            conflict.altName = alt;
            return;
        }
        if (choice == 1) {   // keep both
            std::string was = lib.activeId;
            selectedId = lib.add(alt, file.look).id;
            lib.activeId = was;
        } else {             // replace
            lib.update(v.duplicateId, file.look);
            selectedId = v.duplicateId;
        }
    } else {
        // Free, empty, too long or reserved: derive a valid free name.
        std::string was = lib.activeId;
        selectedId = lib.add(lib.uniqueName(wanted), file.look).id;
        lib.activeId = was;
    }
    markDirty();
}

}  // namespace zx
