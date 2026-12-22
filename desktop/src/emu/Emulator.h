// Owns the machines and the emulation thread (port of Emu/Emulator.swift). The cores (SpectrumCore,
// NesCore) are created and touched ONLY on that thread; everything else goes through the command
// queue (emu/EmuTypes.h).
#pragma once
#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "emu/EmuTypes.h"
#include "emu/FrameMailbox.h"

namespace zx {

class AudioRing;
class CoreContext;
class MachineCore;

class Emulator {
public:
    // Target audio buffer fill (seconds): a frame runs whenever the ring drops below this,
    // which locks frame production to the audio clock.
    static constexpr double kTargetLatency = 0.035;

    // `rom` is the Spectrum's; without it (empty) there is no Spectrum until cmd::InstallSpectrum.
    Emulator(Bytes rom, std::string nesSavesDir, AudioRing& ring, FrameMailbox& mailbox, int sampleRate, bool audioAvailable);
    ~Emulator();

    void start();
    void stop();   // joins the thread

    void send(EmuCommand c);
    EmuStatus status() const;

private:
    struct RunState;
    void run();
    void runFrame(MachineCore& core, RunState& st, std::vector<float>& scratch, bool pushAudio, double wall);
    void handle(EmuCommand& c, CoreContext& ctx, RunState& st);
    void publishStatus(CoreContext& ctx, RunState& st, bool force);

    Bytes rom_;
    std::string nesSavesDir_;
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
