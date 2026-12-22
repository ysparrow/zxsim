// App actions for tape recording, disks, TR-DOS ROM, save dialogs, window geometry memory.
// (Port of the corresponding parts of AppModel.swift / AppDelegate.swift.)
#include <algorithm>
#include <cstring>

#include "app/App.h"
#include "platform/Log.h"
#include "platform/Paths.h"
#include "settings/WindowState.h"

namespace zx {

namespace {
const char kTzxSig[] = "ZXTape!\x1A";
}

// Appends exported recorded blocks to a .tap/.tzx file on disk. For .tzx the exported image carries
// its own 10-byte header which the existing file already has, so it is skipped (checks the signature).
bool appendToTapeFile(const std::string& path, const Bytes& exported, bool tzx, std::string& err) {
    Bytes file;
    if (!paths::readFile(path, file)) { err = "Could not read " + paths::fileName(path) + "."; return false; }
    size_t skip = 0;
    if (tzx) {
        if (file.size() < 10 || std::memcmp(file.data(), kTzxSig, 8) != 0) {
            err = paths::fileName(path) + " is not a valid .tzx file.";
            return false;
        }
        if (exported.size() < 10) { err = "The recorded tape is empty."; return false; }
        skip = 10;
    }
    file.insert(file.end(), exported.begin() + skip, exported.end());
    if (!paths::writeFile(path, file.data(), file.size())) { err = "Could not write " + paths::fileName(path) + "."; return false; }
    return true;
}

namespace {
struct DialogCtx {
    App* app;
    std::function<void(std::string, int)> cb;
};

void SDLCALL onDialogDone(void* ud, const char* const* list, int filter) {
    auto* ctx = static_cast<DialogCtx*>(ud);
    if (list && list[0]) {
        std::string path = list[0];
        ctx->app->post([cb = std::move(ctx->cb), path, filter] { cb(path, filter); });
    }
    delete ctx;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Dialogs

void App::saveDialog(const std::string& defaultName, std::function<void(std::string, int)> cb, bool tapeFilters) {
    static const SDL_DialogFileFilter tape[] = {
        {".tap: standard blocks only (most compatible)", "tap"},
        {".tzx: everything (turbo and custom savers)", "tzx"},
    };
    static const SDL_DialogFileFilter disk[] = {{"TR-DOS disk image (.trd)", "trd"}};
    dialogDefault_ = defaultName;
    auto* ctx = new DialogCtx{this, std::move(cb)};
    SDL_ShowSaveFileDialog(onDialogDone, ctx, window_, tapeFilters ? tape : disk, tapeFilters ? 2 : 1,
                           dialogDefault_.c_str());
}

// ---------------------------------------------------------------------------------------------
// Tape recording

void App::toggleRecording() {
    recordArmed = !recordArmed;
    emulator_->send(cmd::SetRecording{recordArmed});
}

void App::confirmClearRecorded() {
    if (status.recordedUnsaved > 0) {
        confirm("Clear " + std::to_string(status.recordedBlocks) + " recorded block(s)?",
                std::to_string(status.recordedUnsaved) + " of them have not been saved.", "Clear",
                [this] { emulator_->send(cmd::ClearRecorded{}); });
        return;
    }
    emulator_->send(cmd::ClearRecorded{});
}

void App::insertRecordedTape() {
    emulator_->send(cmd::InsertRecordedTape{[this](std::string err) {
        post([this, err] {
            if (!err.empty()) showMessage("Could not insert the recorded tape", err);
            else tapeFile.clear();
        });
    }});
}

void App::tapeSeek(int block) { emulator_->send(cmd::TapeSeek{block}); }

void App::saveRecordedTape() {
    if (status.recordedBlocks <= 0) {
        showMessage("Nothing recorded",
                    "SAVE something on the Spectrum first, or arm Tape > Record Tape Output for programs with their own saver.");
        return;
    }
    saveDialog("Recorded.tap", [this](std::string path, int filter) {
        const std::string ext = paths::extensionLower(path);
        if (ext != "tap" && ext != "tzx") path += (filter == 1 ? ".tzx" : ".tap");
        const bool tzx = paths::extensionLower(path) == "tzx";
        emulator_->send(cmd::ExportRecorded{tzx, [this, path](Bytes data, std::string err) {
            post([this, path, data = std::move(data), err] {
                if (data.empty()) { showMessage("Could not save the recorded tape", err.empty() ? "Unknown error" : err); return; }
                if (!paths::writeFile(path, data.data(), data.size())) { showMessage("Could not save", path); return; }
                emulator_->send(cmd::MarkRecordedSaved{});
            });
        }});
    }, true);
}

void App::appendToCurrentTape() {
    if (status.recordedBlocks <= 0) { showMessage("Nothing recorded", "There are no recorded blocks to append."); return; }
    if (tapeFile.empty()) {
        showMessage("No tape file", "Open a .tap or .tzx file first; recorded blocks can only be appended to those.");
        return;
    }
    const std::string path = tapeFile;
    const std::string name = paths::fileName(path);
    confirm("Append " + std::to_string(status.recordedBlocks) + " recorded block(s) to " + name + "?",
            "The file on disk will be modified. The recorded blocks are then removed from the recorder and the extended "
            "tape is inserted, positioned at the first new block.",
            "Append", [this, path, name] {
        const bool tzx = paths::extensionLower(path) == "tzx";
        const int firstNew = status.tapeBlockCount;
        emulator_->send(cmd::ExportRecorded{tzx, [this, path, name, tzx, firstNew](Bytes data, std::string err) {
            post([this, path, name, tzx, firstNew, data = std::move(data), err] {
                if (data.empty()) { showMessage("Could not append", err.empty() ? "Unknown error" : err); return; }
                std::string e;
                if (!appendToTapeFile(path, data, tzx, e)) { showMessage("Could not append to " + name, e); return; }
                emulator_->send(cmd::ClearRecorded{});
                Bytes whole;
                if (paths::readFile(path, whole))
                    emulator_->send(cmd::InsertTape{std::move(whole), name, firstNew, [this](std::string err2) {
                        if (!err2.empty()) post([this, err2] { showMessage("Appended, but could not reinsert the tape", err2); });
                    }});
            });
        }});
    });
}

// ---------------------------------------------------------------------------------------------
// Disks

void App::insertDisk(int drive, const std::string& path) {
    if (drive < 0 || drive > 3) return;
    Bytes data;
    const std::string name = paths::fileName(path);
    if (!paths::readFile(path, data)) { showMessage("Could not read file", path); return; }
    emulator_->send(cmd::InsertDisk{drive, std::move(data), name, [this, drive, path, name](std::string err) {
        post([this, drive, path, name, err] {
            if (!err.empty()) { showMessage("Could not insert " + name, err); return; }
            diskFile[drive] = path;
            addRecent(recent, path);
            saveRecent(recent);
            if (!trdosLoaded_)
                showMessage("TR-DOS ROM not loaded",
                            "The disk is inserted, but it cannot be used without the TR-DOS ROM. Use File > Load TR-DOS ROM...");
        });
    }});
}

void App::chooseDisk(int drive) {
    struct Ctx { App* app; int drive; };
    static const SDL_DialogFileFilter filters[] = {{"TR-DOS disk images", "trd;scl"}, {"All files", "*"}};
    auto* ctx = new Ctx{this, drive};
    SDL_ShowOpenFileDialog([](void* ud, const char* const* list, int) {
        auto* c = static_cast<Ctx*>(ud);
        if (list && list[0]) {
            std::string p = list[0];
            c->app->post([c = *c, p] { c.app->insertDisk(c.drive, p); });
        }
        delete c;
    }, ctx, window_, filters, 2, nullptr, false);
}

void App::ejectDisk(int drive) {
    if (drive < 0 || drive > 3) return;
    auto doEject = [this, drive] { emulator_->send(cmd::EjectDisk{drive}); diskFile[drive].clear(); };
    if (status.dirty[drive])
        confirm(std::string("Disk ") + char('A' + drive) + " has unsaved changes", "Eject it and lose the changes?",
                "Eject", doEject);
    else
        doEject();
}

void App::saveDisk(int drive) {
    if (drive < 0 || drive > 3) return;
    const char letter = char('A' + drive);
    emulator_->send(cmd::ExportDisk{drive, [this, drive, letter](Bytes data) {
        post([this, drive, letter, data = std::move(data)] {
            if (data.empty()) { showMessage("Nothing to save", std::string("Drive ") + letter + " is empty."); return; }
            std::string base = diskFile[drive].empty() ? "disk" : paths::fileName(diskFile[drive]);
            size_t dot = base.find_last_of('.');
            if (dot != std::string::npos && dot > 0) base = base.substr(0, dot);
            saveDialog(base + ".trd", [this, drive, data](std::string path, int) {
                if (paths::extensionLower(path).empty()) path += ".trd";
                if (!paths::writeFile(path, data.data(), data.size())) { showMessage("Could not save", path); return; }
                diskFile[drive] = path;
            }, false);
        });
    }});
}

void App::loadTRDOS(const Bytes& data) {
    emulator_->send(cmd::LoadTRDOSROM{data, [this](bool ok) {
        post([this, ok] {
            trdosLoaded_ = ok;
            if (!ok) { log("TR-DOS ROM rejected by machine"); showMessage("TR-DOS ROM rejected", "The machine did not accept this file as a TR-DOS ROM."); }
        });
    }});
}

// The one next to the program or in the data folder.
void App::loadStoredTRDOS() {
    auto trdos = paths::findRom("trdos.rom");
    if (!trdos) return;
    emulator_->send(cmd::LoadTRDOSROM{std::move(*trdos), [this](bool ok) {
        post([this, ok] { trdosLoaded_ = ok; if (!ok) log("TR-DOS ROM rejected by machine"); });
    }});
}

void App::chooseTRDOSROM() {
    static const SDL_DialogFileFilter filters[] = {{"ROM images", "rom;bin"}, {"All files", "*"}};
    SDL_ShowOpenFileDialog([](void* ud, const char* const* list, int) {
        auto* app = static_cast<App*>(ud);
        if (!list || !list[0]) return;
        std::string p = list[0];
        app->post([app, p] {
            Bytes data;
            if (!paths::readFile(p, data)) { app->showMessage("Could not read file", p); return; }
            std::string err = paths::storeRom("trdos.rom", data);
            if (!err.empty()) { app->showMessage("Not a 16K ROM image", err); return; }
            app->loadTRDOS(data);
        });
    }, this, window_, filters, 2, nullptr, false);
}

void App::clearRecent() {
    recent.clear();
    saveRecent(recent);
}

void App::noteOpened(const std::string& path) {
    const std::string ext = paths::extensionLower(path);
    if (ext == "tap" || ext == "tzx") tapeFile = path;
    else if (ext == "wav" || ext == "zip") tapeFile.clear();
    else if (ext == "trd" || ext == "scl") {
        diskFile[0] = path;
        if (!trdosLoaded_)
            showMessage("TR-DOS ROM not loaded",
                        "The disk is inserted, but it cannot be used without the TR-DOS ROM. Use File > Load TR-DOS ROM...");
    }
}

// ---------------------------------------------------------------------------------------------
// Window geometry memory (<pref dir>/window.json)

void App::restoreWindowState() {
    WindowState ws = loadWindowState();
    // Test hooks must see the deterministic default geometry.
    const bool hooks = !getEnv("ZXSIM_SNAPSHOT").empty() || !getEnv("ZXSIM_EXIT_AFTER").empty();
    if (hooks && getEnv("ZXSIM_RESTORE_WINDOW").empty()) ws.valid = false;
    if (ws.valid) {
        // Only when the title bar area lands on a connected display.
        int n = 0;
        SDL_DisplayID* ids = SDL_GetDisplays(&n);
        bool visible = false;
        SDL_Rect usable{0, 0, 0, 0};
        for (int i = 0; ids && i < n && !visible; ++i) {
            SDL_Rect r;
            if (!SDL_GetDisplayUsableBounds(ids[i], &r)) continue;
            const int px = ws.x + ws.w / 2, py = ws.y + 12;
            if (px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h) { visible = true; usable = r; }
        }
        SDL_free(ids);
        if (visible) {
            ws.w = std::min(ws.w, usable.w);
            ws.h = std::min(ws.h, usable.h);
            SDL_SetWindowSize(window_, ws.w, ws.h);
            SDL_SetWindowPosition(window_, ws.x, ws.y);
            log("window restored to %d,%d %dx%d", ws.x, ws.y, ws.w, ws.h);
            return;
        }
        log("saved window position is off screen: centering");
    }
    SDL_SetWindowPosition(window_, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
}

void App::saveWindowStateNow() {
    if (!window_) return;
    if (!getEnv("ZXSIM_SNAPSHOT").empty() || !getEnv("ZXSIM_EXIT_AFTER").empty()) {
        if (getEnv("ZXSIM_RESTORE_WINDOW").empty()) return;
    }
    const SDL_WindowFlags f = SDL_GetWindowFlags(window_);
    if (f & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED)) return;
    WindowState ws;
    SDL_GetWindowPosition(window_, &ws.x, &ws.y);
    SDL_GetWindowSize(window_, &ws.w, &ws.h);
    ws.valid = true;
    saveWindowState(ws);
}

}  // namespace zx
