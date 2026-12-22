// Commands to and status from the emulation thread (port of EmuCommand / EmuStatus in
// Emu/Emulator.swift). No SDL / GUI.
//
// Adding a feature: add a struct to the `cmd` namespace + to the EmuCommand variant, and handle it in
// SpectrumCore::handle() / NesCore::handle() (or in Emulator::handle() if it is about the emulator
// itself; then list it in commandTarget()). Completion callbacks run ON THE EMULATION THREAD:
// marshal to the UI with App::post().
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "emu/MachineKind.h"
#include "emu/NesSupport.h"

namespace zx {

// What the UI needs to know about the NES, whether or not it is the active machine.
struct NesStatus {
    bool hasCartridge = false;
    std::string gameName;
    uint32_t crc32 = 0;
    int mapper = 0;
    NesRegionChoice region = NesRegionChoice::Ntsc;           // in use, never Auto
    NesRegionChoice detectedRegion = NesRegionChoice::Ntsc;
    NesRegionChoice regionChoice = NesRegionChoice::Auto;
    float pixelAspect = 8.0f / 7.0f;
    bool hasBattery = false;
    bool batteryDirty = false;      // battery RAM has changed and is not yet in its file
    std::string saveError;          // the last failure to write a battery save ("" = none) ...
    int saveErrorCount = 0;         // ... and how many there have been
};

struct EmuStatus {
    MachineKind machine = MachineKind::Spectrum;   // the active one
    double fps = 0;
    uint64_t frames = 0;
    bool paused = false;
    bool turbo = false;
    bool audioPaced = false;
    bool tapePresent = false;
    bool tapePlaying = false;
    bool tapeAtEnd = false;
    int tapeBlock = 0;
    int tapeBlockCount = 0;
    int tapeGeneration = 0;
    std::vector<std::string> tapeBlocks;
    bool hasDisk[4] = {false, false, false, false};
    bool dirty[4] = {false, false, false, false};
    int diskActivity = -1;   // drive index or -1
    bool betaAvailable = false;
    long audioLevel = 0;     // samples queued in the audio ring
    int underruns = 0;
    // Tape recording (SAVE)
    int recordedBlocks = 0;
    int recordedUnsaved = 0;
    int recording = 0;       // 0 idle, 1 armed by the user, 2 recording a ROM SAVE
    NesStatus nes;
};

// The result of loading a cartridge or a state.
struct NesLoadResult {
    std::string error;       // empty = ok
    std::string warning;     // something the user should know although the load worked
};

// Mirrors the Swift `EmuCommand` enum case by case.
namespace cmd {
// The emulator itself / the active machine
struct Activate { MachineKind kind; };          // makes another machine the active one; the others do not run
struct Reset {};                                // the active machine
struct SetPaused { bool on; };
struct SetTurbo { bool on; };
struct InstallSpectrum { Bytes rom; };          // creates the Spectrum when the app started without its ROM
// Spectrum
struct Key { int row, bit; bool pressed; };
struct ReleaseAllKeys {};
struct Kempston { uint8_t state; };
struct LoadFile { Bytes data; std::string name; std::function<void(std::string err)> done; };   // err empty = ok
struct InsertDisk { int drive; Bytes data; std::string name; std::function<void(std::string err)> done; };
struct EjectDisk { int drive; };
struct ExportDisk { int drive; std::function<void(Bytes data)> done; };                          // empty = nothing
struct LoadTRDOSROM { Bytes data; std::function<void(bool ok)> done; };
struct EjectTape {};
struct TapePlay {};
struct TapeStop {};
struct TapeRewind {};
struct TapeSeek { int block; };
struct SetFastLoad { bool on; };
struct SetAutoTape { bool on; };
struct SetAutoLoad { bool on; };
struct SetTapeSound { bool on; };
// Save states: a complete .zxstate, its restore, and a standard .z80 export.
struct SaveState { std::string title; std::function<void(Bytes data)> done; };
struct LoadState { Bytes data; std::function<void(std::string err, std::string warning)> done; };
struct ExportZ80 { std::function<void(Bytes data)> done; };
struct SetFastSave { bool on; };
struct SetRecording { bool on; };
struct ClearRecorded {};
struct MarkRecordedSaved {};
struct InsertRecordedTape { std::function<void(std::string err)> done; };
struct ExportRecorded { bool tzx; std::function<void(Bytes data, std::string err)> done; };
struct InsertTape { Bytes data; std::string name; int block; std::function<void(std::string err)> done; };
struct StartAutoLoad {};                        // desktop only: reset + type LOAD "" now
// NES (emu/NesCore.cpp)
struct NesLoad { NesCartridge rom; std::function<void(NesLoadResult)> done; };   // a failure leaves the machine as it was
struct NesPads { uint8_t p1, p2; };
struct NesSetRegion { NesRegionChoice region; };
struct NesPower {};
struct NesSaveState { std::string title; std::function<void(Bytes data)> done; };
// `rom`: the state's game when another one is running.
struct NesLoadState { Bytes data; std::optional<NesCartridge> rom; std::function<void(NesLoadResult)> done; };
struct NesFetchBattery { std::function<void(Bytes data)> done; };                 // empty = no battery
struct NesFlushBattery { std::function<void(std::string err)> done; };            // writes unsaved battery RAM now
}  // namespace cmd

using EmuCommand = std::variant<
    cmd::Activate, cmd::Reset, cmd::SetPaused, cmd::SetTurbo, cmd::InstallSpectrum,
    cmd::Key, cmd::ReleaseAllKeys, cmd::Kempston, cmd::LoadFile,
    cmd::InsertDisk, cmd::EjectDisk, cmd::ExportDisk, cmd::LoadTRDOSROM, cmd::EjectTape, cmd::TapePlay,
    cmd::TapeStop, cmd::TapeRewind, cmd::TapeSeek, cmd::SetFastLoad, cmd::SetAutoTape, cmd::SetAutoLoad,
    cmd::SetTapeSound, cmd::SaveState, cmd::LoadState, cmd::ExportZ80, cmd::SetFastSave, cmd::SetRecording,
    cmd::ClearRecorded, cmd::MarkRecordedSaved, cmd::InsertRecordedTape, cmd::ExportRecorded, cmd::InsertTape,
    cmd::StartAutoLoad,
    cmd::NesLoad, cmd::NesPads, cmd::NesSetRegion, cmd::NesPower, cmd::NesSaveState, cmd::NesLoadState,
    cmd::NesFetchBattery, cmd::NesFlushBattery>;

template <class... Ts> struct Overloaded : Ts... { using Ts::operator()...; };
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

// The machine a command belongs to; it is delivered there even when that machine is not active.
// Nothing: the command is for the active machine or for the Emulator itself.
std::optional<MachineKind> commandTarget(const EmuCommand& c);
// Calls the completion of a command whose machine does not exist, so no caller waits forever.
void failCommand(EmuCommand& c, const std::string& message);

}  // namespace zx
