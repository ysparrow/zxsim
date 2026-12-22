// Save states in the app (port of App/StateManager.swift): quick save / load, Save State As, .z80 export,
// loading .zxstate files, auto-save on quit + resume, and the state-related test hooks
// (ZXSIM_STATES_DIR, ZXSIM_QUICKSAVE_AFTER, ZXSIM_QUICKLOAD_AFTER, ZXSIM_STATES_SNAPSHOT[_AFTER],
// ZXSIM_AUTOSAVE, ZXSIM_AUTORESUME). All machine access goes through the emulation thread's queue.
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>

#include "app/App.h"
#include "platform/Log.h"
#include "platform/Paths.h"
#include "settings/Settings.h"

namespace zx {

namespace {

int64_t nowUnix() {
    return int64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

double envNum(const char* name) {
    std::string v = getEnv(name);
    if (v.empty()) return -1;
    char* end = nullptr;
    double d = std::strtod(v.c_str(), &end);
    return end == v.c_str() ? -1 : d;
}

std::string nativeSeparators(std::string s) {
#ifdef _WIN32
    for (char& c : s) if (c == '/') c = '\\';
#endif
    return s;
}

std::string withExtension(std::string path, const std::string& ext) {
    if (paths::fileName(path).find('.') == std::string::npos) path += "." + ext;
    return path;
}

// Save-dialog plumbing: the callback may run on another thread, so it only posts to the UI thread.
struct SaveDialogCtx {
    App* app;
    std::function<void(const std::string&)> onPath;
    std::string defaultLocation;   // must outlive the dialog
};

void SDLCALL onSaveChosen(void* ud, const char* const* list, int /*filter*/) {
    std::unique_ptr<SaveDialogCtx> ctx(static_cast<SaveDialogCtx*>(ud));
    if (!list || !list[0]) return;
    std::string path = list[0];
    App* app = ctx->app;
    app->post([ctx = std::shared_ptr<SaveDialogCtx>(std::move(ctx)), path] { ctx->onPath(path); });
}

}  // namespace

bool App::autoSaveEnabled() const { return prefs.autoSaveOnQuit || !getEnv("ZXSIM_AUTOSAVE").empty(); }

void App::toast(const std::string& text) {
    toastText = text;
    toastTime = nowSeconds();
}

void App::programOpened(const std::string& fileName) {
    program = StateStore::programName(fileName);
}

void App::stateInit() {
    store_ = StateStore::standard(paths::prefDir());
    hasQuick_ = store_.hasQuickState();
    hookQuickSave_ = envNum("ZXSIM_QUICKSAVE_AFTER");
    hookQuickLoad_ = envNum("ZXSIM_QUICKLOAD_AFTER");
    hookStatesPath_ = getEnv("ZXSIM_STATES_SNAPSHOT");
    hookStatesSnap_ = hookStatesPath_.empty() ? -1 : std::max(0.0, envNum("ZXSIM_STATES_SNAPSHOT_AFTER") < 0 ? 3.0 : envNum("ZXSIM_STATES_SNAPSHOT_AFTER"));
}

void App::stateTick(double now) {
    if (now - lastQuickCheck_ >= 1.0) {   // cheap: file names only
        lastQuickCheck_ = now;
        hasQuick_ = store_.hasQuickState();
    }
    const double t = now - startTime_;
    if (hookQuickSave_ >= 0 && t >= hookQuickSave_) { hookQuickSave_ = -1; quickSave(); }
    if (hookQuickLoad_ >= 0 && t >= hookQuickLoad_) { hookQuickLoad_ = -1; quickLoad(); }
    if (hookStatesSnap_ >= 0 && t >= hookStatesSnap_) {
        hookStatesSnap_ = -1;
        showStates = true;
        statesReload = true;
        snapshotPath_ = hookStatesPath_;   // with the UI drawn, once the window has had a few frames
        snapshotUI_ = true;
        snapshotDone_ = false;
        snapshotAt_ = t + 0.7;
    }
}

// ---- commands (File menu) ------------------------------------------------------------------

void App::quickSave() { saveStateTo(store_.quickPath(program), "State saved"); }

void App::quickLoad() {
    auto e = store_.quickLoadTarget(program);
    if (!e) { toast("No quick save yet (F2)"); return; }
    loadState(e->path, "State loaded");
}

void App::saveStateAs() {
    store_.ensureDirectory();
    auto* ctx = new SaveDialogCtx{this, nullptr, nativeSeparators(store_.directory() + "/" + store_.suggestedName(program, nowUnix()))};
    ctx->onPath = [this](const std::string& p) { saveStateTo(withExtension(p, state::kExtension), "State saved"); };
    static const SDL_DialogFileFilter filters[] = {{"ZXSim states", "zxstate"}, {"All files", "*"}};
    SDL_ShowSaveFileDialog(onSaveChosen, ctx, window_, filters, 2, ctx->defaultLocation.c_str());
}

void App::exportSnapshot() {
    auto* ctx = new SaveDialogCtx{this, nullptr, StateStore::sanitize(program.empty() ? "Spectrum" : program) + ".z80"};
    ctx->onPath = [this](const std::string& p) {
        const std::string path = withExtension(p, "z80");
        emulator_->send(cmd::ExportZ80{[this, path](Bytes data) {
            post([this, path, data = std::move(data)] {
                if (data.empty()) { showMessage("Could not export the snapshot", "The machine produced no data."); return; }
                if (!paths::writeFile(path, data.data(), data.size())) { showMessage("Could not export the snapshot", "Could not write " + path); return; }
                toast("Snapshot exported");
            });
        }});
    };
    static const SDL_DialogFileFilter filters[] = {{"Z80 snapshots", "z80"}, {"All files", "*"}};
    SDL_ShowSaveFileDialog(onSaveChosen, ctx, window_, filters, 2, ctx->defaultLocation.c_str());
}

void App::saveStateTo(const std::string& path, const std::string& message) {
    emulator_->send(cmd::SaveState{program.empty() ? "Spectrum" : program, [this, path, message](Bytes data) {
        post([this, path, message, data = std::move(data)] {
            if (data.empty()) { showMessage("Could not save the state", "The machine produced no data."); return; }
            std::string err = StateStore::write(data, path);
            if (!err.empty()) { showMessage("Could not save the state", err); return; }
            toast(message);
            hasQuick_ = store_.hasQuickState();
            statesReload = true;
        });
    }});
}

// Loads a .zxstate file (menu, browser, Open, drag and drop, command line).
void App::loadState(const std::string& path, const std::string& message) {
    Bytes data;
    if (!paths::readFile(path, data)) { showMessage("Could not read file", path); return; }
    auto summary = state::summary(data);
    const std::string name = paths::fileName(path);
    const std::string title = summary ? summary->title : std::string();
    emulator_->send(cmd::LoadState{std::move(data), [this, path, name, title, message](std::string err, std::string warn) {
        post([this, path, name, title, message, err, warn] {
            if (!err.empty()) { showMessage("Could not load " + name, err); return; }
            if (!title.empty()) program = title;
            std::string dir = store_.directory();
            std::string parent = path.substr(0, path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\"));
            auto norm = [](std::string s) { for (char& c : s) if (c == '\\') c = '/'; while (s.size() > 1 && s.back() == '/') s.pop_back(); return s; };
            if (norm(parent) != norm(dir)) { addRecent(recent, path); saveRecent(recent); }
            toast(message);
            if (!warn.empty()) showMessage("State loaded with a warning", warn);
        });
    }});
}

// ---- auto-save on quit / resume -----------------------------------------------------------------

// Saves the running program for the next launch (called while quitting); waits for the emulation thread.
void App::autoSaveOnQuit() {
    if (!emulator_ || !autoSaveEnabled() || program.empty()) return;
    auto prom = std::make_shared<std::promise<Bytes>>();
    auto fut = prom->get_future();
    emulator_->send(cmd::SaveState{program, [prom](Bytes data) { prom->set_value(std::move(data)); }});
    if (fut.wait_for(std::chrono::seconds(2)) != std::future_status::ready) return;
    Bytes data = fut.get();
    if (data.empty()) return;
    std::string err = StateStore::write(data, store_.autosavePath());
    if (!err.empty()) log("auto-save failed: %s", err.c_str());
}

// At launch: asks whether to resume the state auto-saved on the last quit.
void App::offerResume() {
    if (!autoSaveEnabled()) return;
    auto e = store_.entry(store_.autosavePath());
    if (!e) return;
    const std::string path = e->path;
    if (!getEnv("ZXSIM_AUTORESUME").empty()) { loadState(path, "Resumed"); return; }
    char when[64] = "";
    std::time_t t = std::time_t(e->date);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    std::strftime(when, sizeof when, "%d %b %Y %H:%M", &tmv);
    const std::string title = e->summary.title.empty() ? "your last session" : e->summary.title;
    confirm("Resume " + title + "?", std::string("ZXSim saved your game when you quit on ") + when + ".", "Resume",
            [this, path] { loadState(path, "Resumed"); }, "Start Fresh");
}

}  // namespace zx
