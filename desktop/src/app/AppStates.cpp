// Save states in the app (port of App/StateManager.swift): quick save / load, Save State As, .z80 export,
// loading
// state files of both machines, auto-save on quit + resume, and the state-related test hooks
// (ZXSIM_STATES_DIR, ZXSIM_QUICKSAVE_AFTER, ZXSIM_QUICKLOAD_AFTER, ZXSIM_STATES_SNAPSHOT[_AFTER],
// ZXSIM_AUTOSAVE, ZXSIM_AUTORESUME). All machine access goes through the emulation thread's queue.
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <utility>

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
    hasQuick_ = store_.hasQuickState(machine_);
    hookQuickSave_ = envNum("ZXSIM_QUICKSAVE_AFTER");
    hookQuickLoad_ = envNum("ZXSIM_QUICKLOAD_AFTER");
    hookStatesPath_ = getEnv("ZXSIM_STATES_SNAPSHOT");
    hookStatesSnap_ = hookStatesPath_.empty() ? -1 : std::max(0.0, envNum("ZXSIM_STATES_SNAPSHOT_AFTER") < 0 ? 3.0 : envNum("ZXSIM_STATES_SNAPSHOT_AFTER"));
}

void App::stateTick(double now) {
    if (now - lastQuickCheck_ >= 1.0) {   // cheap: file names only
        lastQuickCheck_ = now;
        hasQuick_ = store_.hasQuickState(machine_);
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

std::string App::programOf(MachineKind machine) const {
    if (machine == MachineKind::Spectrum) return program;
    const NesStatus n = emulator_->status().nes;
    return n.hasCartridge ? n.gameName : "";
}

void App::quickSave() {
    if (canSave()) saveStateTo(store_.quickPath(programOf(machine_), machine_), machine_, "State saved");
}

void App::quickLoad() {
    auto e = store_.quickLoadTarget(programOf(machine_), machine_);
    if (!e) { toast("No quick save yet (F2)"); return; }
    loadState(e->path, "State loaded");
}

void App::saveStateAs() {
    if (!canSave()) return;
    const MachineKind m = machine_;
    store_.ensureDirectory();
    auto* ctx = new SaveDialogCtx{this, nullptr, nativeSeparators(store_.directory() + "/" + store_.suggestedName(programOf(m), nowUnix(), m))};
    ctx->onPath = [this, m](const std::string& p) {
        // The type decides which machine loads it, so it is always there (names may contain dots).
        const bool named = state::machineOfFile(p) == m;
        saveStateTo(named ? p : p + "." + state::extensionFor(m), m, "State saved");
    };
    static const SDL_DialogFileFilter zxFilters[] = {{"ZXSim states", "zxstate"}, {"All files", "*"}};
    static const SDL_DialogFileFilter nesFilters[] = {{"ZXSim NES states", "nesstate"}, {"All files", "*"}};
    SDL_ShowSaveFileDialog(onSaveChosen, ctx, window_, m == MachineKind::Nes ? nesFilters : zxFilters, 2, ctx->defaultLocation.c_str());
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

void App::saveStateTo(const std::string& path, MachineKind machine, const std::string& message) {
    auto done = [this, path, machine, message](Bytes data) {
        post([this, path, machine, message, data = std::move(data)] {
            if (data.empty()) {
                showMessage("Could not save the state", machine == MachineKind::Nes ? "The NES core could not produce a saved state."
                                                                                    : "The machine produced no data.");
                return;
            }
            std::string err = StateStore::write(data, path);
            if (!err.empty()) { showMessage("Could not save the state", err); return; }
            toast(message);
            hasQuick_ = store_.hasQuickState(machine_);
            statesReload = true;
        });
    };
    if (machine == MachineKind::Nes) emulator_->send(cmd::NesSaveState{programOf(machine), done});
    else emulator_->send(cmd::SaveState{program.empty() ? "Spectrum" : program, done});
}

// Loads a saved state of either machine (menu, browser, Open, drag and drop, command line).
void App::loadState(const std::string& path, const std::string& message) {
    if (state::machineOfFile(path) == MachineKind::Nes) { loadNesState(path, message); return; }
    Bytes data;
    if (!paths::readFile(path, data)) { showMessage("Could not read file", path); return; }
    auto summary = state::summary(data);
    const std::string name = paths::fileName(path);
    const std::string title = summary ? summary->title : std::string();
    if (!ensureSpectrum()) return;
    emulator_->send(cmd::LoadState{std::move(data), [this, path, name, title, message](std::string err, std::string warn) {
        post([this, path, name, title, message, err, warn] {
            if (!err.empty()) { showMessage("Could not load " + name, err); return; }
            switchMachine(MachineKind::Spectrum);
            if (!title.empty()) program = title;
            stateLoaded(path, message, warn);
        });
    }});
}

void App::stateLoaded(const std::string& path, const std::string& message, const std::string& warning) {
    const std::string dir = store_.directory();
    const size_t slash = path.find_last_of("/\\");
    const std::string parent = path.substr(0, slash == std::string::npos ? 0 : slash);
    auto norm = [](std::string s) { for (char& c : s) if (c == '\\') c = '/'; while (s.size() > 1 && s.back() == '/') s.pop_back(); return s; };
    if (norm(parent) != norm(dir)) { addRecent(recent, path); saveRecent(recent); }
    toast(message);
    if (!warning.empty()) showMessage("State loaded with a warning", warning);
}

// A NES state only names its game: the running one, the indexed file, or the user is asked for it.
void App::loadNesState(const std::string& path, const std::string& message) {
    Bytes data;
    if (!paths::readFile(path, data)) { showMessage("Could not read file", path); return; }
    std::string problem;
    auto summary = state::nesSummary(data, &problem);
    if (!summary) { showMessage("Could not load " + paths::fileName(path), problem); return; }
    const NesStatus running = emulator_->status().nes;
    if (running.hasCartridge && running.crc32 == summary->romCRC) { sendNesState(path, message, std::nullopt, summary->romCRC); return; }
    if (auto found = nesLibrary_.cartridge(summary->romCRC)) sendNesState(path, message, std::move(found), summary->romCRC);
    else locateNesRom(path, message, summary->romCRC, summary->romName, false);
}

void App::sendNesState(const std::string& path, const std::string& message, std::optional<NesLibrary::Found> rom, uint32_t crc) {
    Bytes data;
    if (!paths::readFile(path, data)) { showMessage("Could not read file", path); return; }
    const std::string romPath = rom ? rom->path : "";
    std::optional<NesCartridge> cart;
    if (rom) cart = std::move(rom->cartridge);
    emulator_->send(cmd::NesLoadState{std::move(data), std::move(cart), [this, path, message, romPath, crc](NesLoadResult r) {
        post([this, path, message, romPath, crc, r] {
            if (!r.error.empty()) { showMessage("Could not load " + paths::fileName(path), r.error); return; }
            if (!romPath.empty()) nesLibrary_.record(crc, romPath);
            switchMachine(MachineKind::Nes);
            stateLoaded(path, message, r.warning);
        });
    }});
}

// Asks for the ROM of a state until one with the right contents is chosen.
void App::locateNesRom(const std::string& path, const std::string& message, uint32_t crc, const std::string& romName, bool again) {
    char hex[16];
    SDL_snprintf(hex, sizeof hex, "%08x", unsigned(crc));
    confirm(again ? "Not the game of this state" : "Locate the game of this saved state",
            (again ? "That file is not the ROM the state was saved with (" : "The state needs the ROM it was saved with (") + romName +
                ", CRC " + hex + ").",
            "Choose File...", [=] {
        struct Ctx { App* app; std::function<void(const std::string&)> cb; };
        static const SDL_DialogFileFilter filters[] = {{"NES ROMs", "nes;zip"}, {"All files", "*"}};
        auto* ctx = new Ctx{this, [=](const std::string& file) {
            FileRoute r = routeFile(file);
            std::optional<NesRomInfo> info;
            if (r.kind == FileRoute::NesRom) info = nesRomInfo(r.cartridge.data, r.cartridge.name);
            if (!info || info->crc32 != crc) { locateNesRom(path, message, crc, romName, true); return; }
            r.cartridge.region = nesLibrary_.region(crc);
            sendNesState(path, message, NesLibrary::Found{std::move(r.cartridge), file}, crc);
        }};
        SDL_ShowOpenFileDialog([](void* ud, const char* const* list, int) {
            std::unique_ptr<Ctx> c(static_cast<Ctx*>(ud));
            if (!list || !list[0]) return;
            c->app->post([cb = c->cb, file = std::string(list[0])] { cb(file); });
        }, ctx, window_, filters, 2, nullptr, false);
    });
}

// ---- auto-save on quit / resume -----------------------------------------------------------------

// Saves the running programs for the next launch (called while quitting); waits for the emulation thread.
void App::autoSaveOnQuit() {
    if (!emulator_ || !autoSaveEnabled()) return;
    // The active machine last: the file written last is the one offered at the next launch.
    const MachineKind other = nes() ? MachineKind::Spectrum : MachineKind::Nes;
    for (MachineKind m : {other, machine_}) {
        const std::string name = programOf(m);
        if (name.empty()) continue;
        auto prom = std::make_shared<std::promise<Bytes>>();
        auto fut = prom->get_future();
        auto done = [prom](Bytes data) { prom->set_value(std::move(data)); };
        if (m == MachineKind::Nes) emulator_->send(cmd::NesSaveState{name, done});
        else emulator_->send(cmd::SaveState{name, done});
        if (fut.wait_for(std::chrono::seconds(2)) != std::future_status::ready) continue;
        Bytes data = fut.get();
        if (data.empty()) continue;
        std::string err = StateStore::write(data, store_.autosavePath(m));
        if (!err.empty()) log("auto-save failed: %s", err.c_str());
    }
}

// At launch: asks whether to resume the state auto-saved on the last quit.
void App::offerResume() {
    if (!autoSaveEnabled()) return;
    auto e = store_.newestAutosave();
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
