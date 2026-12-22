// The two machines in the app (port of App/AppModel+Machines.swift): switching, the Spectrum's ROM,
// opening files for each of them, the NES's settings and battery saves.
#include <chrono>
#include <future>
#include <memory>

#include "app/App.h"
#include "platform/Log.h"
#include "platform/Paths.h"

namespace zx {

namespace {

// Blocking "choose a ROM" dialog (also used before the window exists).
bool chooseRomFile(SDL_Window* window, Bytes& out) {
    struct Result { bool done = false; std::string path; } res;
    SDL_ShowOpenFileDialog([](void* ud, const char* const* list, int) {
        auto* r = static_cast<Result*>(ud);
        if (list && list[0]) r->path = list[0];
        r->done = true;
    }, &res, window, nullptr, 0, nullptr, false);
    while (!res.done) { SDL_PumpEvents(); SDL_Delay(20); }
    return !res.path.empty() && paths::readFile(res.path, out);
}

}  // namespace

App::RomChoice App::promptSpectrumRom(bool atLaunch, Bytes& rom) {
    std::string msg = "The ZX Spectrum needs the 16 KB 48K ROM image (48.rom). Choose the file; it will be copied to " + paths::prefDir();
    if (atLaunch) msg += "\n\nThe NES needs no ROM image: choose \"NES Only\" to start without the Spectrum.";
    enum { kCancel, kChoose, kNesOnly };
    SDL_MessageBoxButtonData buttons[3];
    int n = 0;
    buttons[n++] = {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, kChoose, "Choose File..."};
    if (atLaunch) buttons[n++] = {0, kNesOnly, "NES Only"};
    buttons[n++] = {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, kCancel, atLaunch ? "Quit" : "Cancel"};
    SDL_MessageBoxData mb{};
    mb.flags = SDL_MESSAGEBOX_WARNING;
    mb.window = window_;
    mb.title = "48K ROM not found";
    mb.message = msg.c_str();
    mb.numbuttons = n;
    mb.buttons = buttons;
    int pressed = kCancel;
    if (!SDL_ShowMessageBox(&mb, &pressed)) return RomChoice::Cancel;
    if (pressed == kNesOnly) return RomChoice::NesOnly;
    Bytes data;
    if (pressed != kChoose || !chooseRomFile(window_, data)) return RomChoice::Cancel;
    std::string err = paths::storeRom("48.rom", data);
    if (!err.empty()) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Not a 16K ROM image", err.c_str(), window_);
        if (data.size() != 16384) return RomChoice::Cancel;
        log("%s", err.c_str());   // stored copy failed but the ROM itself is fine
    }
    rom = std::move(data);
    return RomChoice::Rom;
}

bool App::ensureSpectrum() {
    if (spectrumAvailable_) return true;
    Bytes rom;
    if (auto found = paths::findRom("48.rom")) rom = std::move(*found);
    else if (promptSpectrumRom(false, rom) != RomChoice::Rom) return false;
    emulator_->send(cmd::InstallSpectrum{std::move(rom)});
    spectrumAvailable_ = true;
    sendSpectrumPrefs();
    loadStoredTRDOS();
    return true;
}

void App::sendSpectrumPrefs() {
    emulator_->send(cmd::SetFastLoad{prefs.fastLoad});
    emulator_->send(cmd::SetFastSave{prefs.fastSave});
    emulator_->send(cmd::SetAutoTape{prefs.autoTape});
    emulator_->send(cmd::SetAutoLoad{prefs.autoLoadTape});
    emulator_->send(cmd::SetTapeSound{prefs.tapeSound});
}

// Makes a machine the active one; the other stays paused in memory.
bool App::switchMachine(MachineKind kind) {
    if (kind == MachineKind::Spectrum && !ensureSpectrum()) return false;
    if (kind == machine_) return true;
    input_.setMachine(kind);   // releases everything held on the machine being left
    machine_ = kind;
    display.swapLook(kind);
    if (nes()) showSpectrumKeyboard = false;
    emulator_->send(cmd::Activate{kind});
    status = emulator_->status();
    hasQuick_ = store_.hasQuickState(kind);
    updateGeometry();
    return true;
}

// ---- opening files --------------------------------------------------------------------------------

// Loads a cartridge; the running machine only changes when that succeeds.
void App::openNes(const std::string& path, NesCartridge rom) {
    const auto info = nesRomInfo(rom.data, rom.name);
    if (info) rom.region = nesLibrary_.region(info->crc32);
    emulator_->send(cmd::NesLoad{std::move(rom), [this, path, info](NesLoadResult r) {
        post([this, path, info, r] {
            if (!r.error.empty()) { showMessage("Could not open " + paths::fileName(path), r.error); return; }
            if (info) nesLibrary_.record(info->crc32, path);
            switchMachine(MachineKind::Nes);
            addRecent(recent, path);
            saveRecent(recent);
            if (!r.warning.empty()) showMessage("Saved game not loaded", r.warning);
        });
    }});
}

void App::openSpectrum(const std::string& path) {
    const std::string name = paths::fileName(path);
    Bytes data;
    if (!paths::readFile(path, data)) { showMessage("Could not read file", path); return; }
    // Do not ask for the Spectrum ROM for an archive that holds nothing for it.
    if (!spectrumAvailable_ && paths::extensionLower(path) == "zip" &&
        !zipEntry(data, {"tzx", "tap", "trd", "scl", "z80", "sna", "wav"})) {
        showMessage("Could not open " + name, "No supported file inside the ZIP");
        return;
    }
    if (!ensureSpectrum()) return;
    emulator_->send(cmd::LoadFile{std::move(data), name, [this, name, path](std::string err) {
        post([this, name, path, err] {
            if (!err.empty()) { showMessage("Could not open " + name, err); return; }
            switchMachine(MachineKind::Spectrum);
            programOpened(name);
            addRecent(recent, path);
            noteOpened(path);
            saveRecent(recent);
        });
    }});
}

// ---- the NES ----------------------------------------------------------------------------------------

void App::setNesRegion(NesRegionChoice r) {
    const NesStatus n = emulator_->status().nes;
    if (n.hasCartridge) nesLibrary_.setRegion(n.crc32, r);
    emulator_->send(cmd::NesSetRegion{r});
}

void App::powerCycle() { emulator_->send(cmd::NesPower{}); }

void App::openNesControls() {
    nesEditor.controls = prefs.nesControls;
    nesEditor.stop();
    showNesControls = true;
}

// Writes unsaved battery RAM and waits for the emulation thread (quitting).
std::string App::flushNesBattery() {
    if (!emulator_) return {};
    auto prom = std::make_shared<std::promise<std::string>>();
    auto fut = prom->get_future();
    emulator_->send(cmd::NesFlushBattery{[prom](std::string err) { prom->set_value(std::move(err)); }});
    if (fut.wait_for(std::chrono::seconds(3)) != std::future_status::ready) return "The emulation thread did not answer.";
    return fut.get();
}

}  // namespace zx
