#include "emu/Emulator.h"

#include <SDL3/SDL.h>

#include <algorithm>

#include "audio/AudioOut.h"
#include "emu/NesCore.h"
#include "emu/SpectrumCore.h"
#include "platform/Log.h"

namespace zx {

namespace {
void sleepSeconds(double s) {
    if (s > 0) SDL_DelayNS(Uint64(s * 1e9));
}
}  // namespace

struct Emulator::RunState {
    std::array<std::unique_ptr<MachineCore>, kMachineCount> cores;   // by MachineKind; may be empty
    bool paused = false;
    bool turbo = false;
    bool hasOffset = false;
    double offset = 0;               // wall - audioTime PLL
    uint64_t audioSamples = 0;
    double fpsWindowStart = nowSeconds();
    int fpsFrames = 0;
    double fps = 0;
    double lastStatus = 0;
    bool audioPaced = false;
};

Emulator::Emulator(Bytes rom, std::string nesSavesDir, AudioRing& ring, FrameMailbox& mailbox, int sampleRate, bool audioAvailable)
    : rom_(std::move(rom)), nesSavesDir_(std::move(nesSavesDir)), ring_(ring), mailbox_(mailbox), sampleRate_(sampleRate),
      audioAvailable_(audioAvailable) {}

Emulator::~Emulator() { stop(); }

void Emulator::start() { thread_ = std::thread([this] { run(); }); }

void Emulator::stop() {
    {
        std::lock_guard<std::mutex> g(cmdLock_);
        stopFlag_ = true;
    }
    if (thread_.joinable()) thread_.join();
}

void Emulator::send(EmuCommand c) {
    std::lock_guard<std::mutex> g(cmdLock_);
    commands_.push_back(std::move(c));
}

EmuStatus Emulator::status() const {
    std::lock_guard<std::mutex> g(statusLock_);
    return status_;
}

// MARK: - Thread

void Emulator::run() {
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    CoreContext ctx(mailbox_, [this] { ring_.clear(); }, nowSeconds);
    RunState st;
    if (!rom_.empty()) {
        st.cores[int(MachineKind::Spectrum)] = SpectrumCore::create(rom_, sampleRate_);
        if (!st.cores[int(MachineKind::Spectrum)]) log("could not create the Spectrum (bad ROM?)");
    }
    st.cores[int(MachineKind::Nes)] = NesCore::create(sampleRate_, BatteryStore(nesSavesDir_), nowSeconds);
    if (!st.cores[int(MachineKind::Nes)]) log("could not create the NES");
    for (auto& core : st.cores)
        if (core && !ctx.active) ctx.active = core.get();

    std::vector<float> scratch(16384);
    double wallNext = nowSeconds();
    const long target = long(kTargetLatency * sampleRate_);

    for (;;) {
        std::vector<EmuCommand> cmds;
        bool stop;
        {
            std::lock_guard<std::mutex> g(cmdLock_);
            cmds.swap(commands_);
            stop = stopFlag_;
        }
        if (stop) break;
        for (auto& c : cmds) handle(c, ctx, st);

        MachineCore* core = ctx.active;
        if (!core || st.paused) {
            publishStatus(ctx, st, false);
            sleepSeconds(0.004);
            wallNext = nowSeconds();
            st.hasOffset = false;
            continue;
        }

        double now = nowSeconds();
        if (st.turbo) {
            runFrame(*core, st, scratch, false, now);
            publishStatus(ctx, st, false);
            sleepSeconds(0.0008);   // ~25x real time ceiling so the UI thread is never starved
            wallNext = nowSeconds();
            st.hasOffset = false;
            continue;
        }

        bool audioAlive = audioAvailable_ && ring_.secondsSinceLastRead() < 0.25;
        if (audioAlive) {
            if (!st.audioPaced) { st.audioPaced = true; st.hasOffset = false; ring_.clear(); }
            int n = 0;
            while (ring_.level() < target && n < 4) {
                runFrame(*core, st, scratch, true, nowSeconds());
                ++n;
            }
            if (n > 1) st.hasOffset = false;   // catching up: timestamps unreliable
            if (n == 0) sleepSeconds(0.0007);
            wallNext = nowSeconds();
        } else {
            st.audioPaced = false;
            if (now >= wallNext) {
                runFrame(*core, st, scratch, false, wallNext);
                wallNext += core->frameSeconds();
                if (wallNext < now - 0.1) wallNext = now;
            } else {
                sleepSeconds(std::min(wallNext - now, 0.002));
            }
        }
        publishStatus(ctx, st, false);
    }
    ctx.active = nullptr;   // the cores go with `st`; the NES writes its battery save then
}

void Emulator::runFrame(MachineCore& core, RunState& st, std::vector<float>& scratch, bool pushAudio, double wall) {
    core.runFrame();
    // Smoothed presentation timestamp: audio time is exact, wall time is jittery;
    // a slow PLL on (wall - audioTime) gives evenly spaced frame stamps.
    double audioTime = double(st.audioSamples) / double(sampleRate_);
    double ts = wall;
    if (pushAudio) {
        double measured = wall - audioTime;
        if (st.hasOffset) st.offset += 0.03 * (measured - st.offset);
        else { st.offset = measured; st.hasOffset = true; }
        ts = st.offset + audioTime;
    }
    core.publish(mailbox_, ts);

    size_t n = core.readAudio(scratch.data(), scratch.size());
    if (pushAudio && n > 0) {
        ring_.write(scratch.data(), n);
        st.audioSamples += n;
    }
    ++st.fpsFrames;
    double t = nowSeconds();
    if (t - st.fpsWindowStart >= 0.5) {
        st.fps = st.fpsFrames / (t - st.fpsWindowStart);
        st.fpsFrames = 0;
        st.fpsWindowStart = t;
    }
}

void Emulator::handle(EmuCommand& command, CoreContext& ctx, RunState& st) {
    if (auto* c = std::get_if<cmd::SetPaused>(&command)) {
        st.paused = c->on;
        ring_.setCountingUnderruns(!st.paused && !st.turbo);
    } else if (auto* t = std::get_if<cmd::SetTurbo>(&command)) {
        st.turbo = t->on;
        ring_.setCountingUnderruns(!st.paused && !st.turbo);
    } else if (auto* a = std::get_if<cmd::Activate>(&command)) {
        MachineCore* core = st.cores[size_t(a->kind)].get();
        if (core && core != ctx.active) {
            ctx.active = core;
            ctx.discontinuity(*core);
        }
    } else if (auto* i = std::get_if<cmd::InstallSpectrum>(&command)) {
        auto& slot = st.cores[size_t(MachineKind::Spectrum)];
        if (!slot) {
            slot = SpectrumCore::create(i->rom, sampleRate_);
            if (!ctx.active) ctx.active = slot.get();
        }
    } else if (auto kind = commandTarget(command)) {
        if (MachineCore* core = st.cores[size_t(*kind)].get()) core->handle(command, ctx);
        else failCommand(command, "That machine is not available.");
    } else if (ctx.active) {
        ctx.active->handle(command, ctx);
    }
    if (ctx.clockReset) { ctx.clockReset = false; st.hasOffset = false; }
    publishStatus(ctx, st, true);
}

void Emulator::publishStatus(CoreContext& ctx, RunState& st, bool force) {
    double now = nowSeconds();
    if (!force && now - st.lastStatus < 0.1) return;
    st.lastStatus = now;
    EmuStatus s;
    s.fps = st.fps; s.paused = st.paused; s.turbo = st.turbo; s.audioPaced = st.audioPaced;
    for (auto& core : st.cores) {
        if (!core) continue;
        core->tick(now);
        if (core.get() != ctx.active) core->fillUnsavedStatus(s);
    }
    if (ctx.active) {
        s.machine = ctx.active->kind();
        ctx.active->fillStatus(s, force);
    }
    s.audioLevel = ring_.level();
    s.underruns = ring_.underrunCount();
    std::lock_guard<std::mutex> g(statusLock_);
    status_ = std::move(s);
}

}  // namespace zx
