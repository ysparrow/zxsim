// One emulated machine as the Emulator drives it (port of Emu/MachineCore.swift). Every member is
// used on the emulation thread only. No SDL / GUI.
#pragma once
#include <functional>

#include "emu/EmuTypes.h"
#include "emu/FrameMailbox.h"

namespace zx {

class MachineCore;

// What a core may do to the Emulator while handling a command.
class CoreContext {
public:
    CoreContext(FrameMailbox& mailbox, std::function<void()> dropAudio, std::function<double()> clock)
        : mailbox_(mailbox), dropAudio_(std::move(dropAudio)), clock_(std::move(clock)) {}

    MachineCore* active = nullptr;
    bool clockReset = false;        // set by discontinuity(): restart the timestamp PLL

    // The picture and sound of `core` jumped (state loaded, machine switched): drop the queued audio,
    // restart the timestamp PLL and show its frame at once. No effect unless it is active.
    void discontinuity(MachineCore& core);

private:
    FrameMailbox& mailbox_;
    std::function<void()> dropAudio_;
    std::function<double()> clock_;
};

class MachineCore {
public:
    virtual ~MachineCore() = default;
    virtual MachineKind kind() const = 0;
    // Duration of one frame, for wall-clock pacing.
    virtual double frameSeconds() const = 0;
    virtual void runFrame() = 0;
    // Publishes the current framebuffer.
    virtual void publish(FrameMailbox& mailbox, double timestamp) = 0;
    // Takes the audio produced so far; returns the number of samples.
    virtual size_t readAudio(float* buf, size_t max) = 0;
    // A command for this machine (see commandTarget()); it may not be the active one.
    virtual void handle(EmuCommand& c, CoreContext& ctx) = 0;
    // Status while this is the active machine.
    virtual void fillStatus(EmuStatus& s, bool force) = 0;
    // Unsaved data, reported while another machine is active (quit warnings depend on it).
    virtual void fillUnsavedStatus(EmuStatus& s) = 0;
    // Called several times a second on every core, active or not, paused or not.
    virtual void tick(double /*now*/) {}
};

inline void CoreContext::discontinuity(MachineCore& core) {
    if (&core != active) return;
    if (dropAudio_) dropAudio_();
    clockReset = true;
    core.publish(mailbox_, clock_());
}

}  // namespace zx
