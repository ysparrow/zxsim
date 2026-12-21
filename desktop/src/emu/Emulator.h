// Owns the ZXMachine and the emulation thread (port of Emu/Emulator.swift). The machine pointer
// is touched ONLY from that thread; everything else goes through the command queue.
//
// Adding a feature: add a struct to the `cmd` namespace + to the EmuCommand variant, handle it in
// Emulator::handle() (Emulator.cpp), and expose a helper on App. Completion callbacks run ON THE
// EMULATION THREAD: marshal to the UI with App::post().
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "emu/FrameMailbox.h"

struct ZXMachine;
struct ZXTape;

namespace zx {

class AudioRing;

using Bytes = std::vector<uint8_t>;

struct EmuStatus {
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
};

// Mirrors the Swift `EmuCommand` enum case by case.
namespace cmd {
struct Reset {};
struct SetPaused { bool on; };
struct SetTurbo { bool on; };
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
// Extra (not in the Swift enum yet): reset + type LOAD "" now.
struct StartAutoLoad {};
}  // namespace cmd

using EmuCommand = std::variant<
    cmd::Reset, cmd::SetPaused, cmd::SetTurbo, cmd::Key, cmd::ReleaseAllKeys, cmd::Kempston, cmd::LoadFile,
    cmd::InsertDisk, cmd::EjectDisk, cmd::ExportDisk, cmd::LoadTRDOSROM, cmd::EjectTape, cmd::TapePlay,
    cmd::TapeStop, cmd::TapeRewind, cmd::TapeSeek, cmd::SetFastLoad, cmd::SetAutoTape, cmd::SetAutoLoad,
    cmd::SetTapeSound, cmd::SaveState, cmd::LoadState, cmd::ExportZ80, cmd::SetFastSave, cmd::SetRecording,
    cmd::ClearRecorded, cmd::MarkRecordedSaved, cmd::InsertRecordedTape, cmd::ExportRecorded, cmd::InsertTape,
    cmd::StartAutoLoad>;

class Emulator {
public:
    // Target audio buffer fill (seconds): a frame runs whenever the ring drops below this,
    // which locks frame production to the audio clock.
    static constexpr double kTargetLatency = 0.035;
    static constexpr double kFrameSeconds = 69888.0 / 3500000.0;   // 1/50.08 s

    Emulator(Bytes rom, AudioRing& ring, FrameMailbox& mailbox, int sampleRate, bool audioAvailable);
    ~Emulator();

    void start();
    void stop();   // joins the thread

    void send(EmuCommand c);
    EmuStatus status() const;

private:
    struct RunState;
    void run();
    void runFrame(ZXMachine* m, RunState& st, std::vector<float>& scratch, bool pushAudio, double wall);
    void handle(EmuCommand& c, ZXMachine* m, RunState& st);
    void publishStatus(ZXMachine* m, RunState& st, bool force);

    Bytes rom_;
    AudioRing& ring_;
    FrameMailbox& mailbox_;
    int sampleRate_;
    bool audioAvailable_;

    std::mutex cmdLock_;
    std::vector<EmuCommand> commands_;
    bool stopFlag_ = false;
    mutable std::mutex statusLock_;
    EmuStatus status_;
    std::thread thread_;
};

}  // namespace zx
