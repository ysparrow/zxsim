#include "emu/Emulator.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstring>

#include "audio/AudioOut.h"
#include "platform/Log.h"
#include "emu/StateCodec.h"
extern "C" {
#include "zxmachine.h"
}

namespace zx {

namespace {
template <class... Ts> struct Overloaded : Ts... { using Ts::operator()...; };
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

std::string cstr(const char* buf) { return std::string(buf); }

void sleepSeconds(double s) {
    if (s > 0) SDL_DelayNS(Uint64(s * 1e9));
}
}  // namespace

struct Emulator::RunState {
    bool paused = false;
    bool turbo = false;
    int tapeGen = 0;
    std::vector<std::string> tapeBlocks;
    const ZXTape* lastTape = nullptr;
    bool hasOffset = false;
    double offset = 0;               // wall - audioTime PLL
    uint64_t audioSamples = 0;
    double fpsWindowStart = nowSeconds();
    int fpsFrames = 0;
    double fps = 0;
    double lastStatus = 0;
    bool audioPaced = false;
};

Emulator::Emulator(Bytes rom, AudioRing& ring, FrameMailbox& mailbox, int sampleRate, bool audioAvailable)
    : rom_(std::move(rom)), ring_(ring), mailbox_(mailbox), sampleRate_(sampleRate), audioAvailable_(audioAvailable) {}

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
    if (rom_.size() != 16384) { log("bad ROM size"); return; }
    ZXMachine* m = zx_machine_create(rom_.data());
    if (!m) { log("zx_machine_create failed"); return; }
    zx_machine_set_audio_rate(m, sampleRate_);
    RunState st;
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
        for (auto& c : cmds) handle(c, m, st);

        if (st.paused) {
            publishStatus(m, st, false);
            sleepSeconds(0.004);
            wallNext = nowSeconds();
            st.hasOffset = false;
            continue;
        }

        double now = nowSeconds();
        if (st.turbo) {
            runFrame(m, st, scratch, false, now);
            publishStatus(m, st, false);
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
                runFrame(m, st, scratch, true, nowSeconds());
                ++n;
            }
            if (n > 1) st.hasOffset = false;   // catching up: timestamps unreliable
            if (n == 0) sleepSeconds(0.0007);
            wallNext = nowSeconds();
        } else {
            st.audioPaced = false;
            if (now >= wallNext) {
                runFrame(m, st, scratch, false, wallNext);
                wallNext += kFrameSeconds;
                if (wallNext < now - 0.1) wallNext = now;
            } else {
                sleepSeconds(std::min(wallNext - now, 0.002));
            }
        }
        publishStatus(m, st, false);
    }
    zx_machine_free(m);
}

void Emulator::runFrame(ZXMachine* m, RunState& st, std::vector<float>& scratch, bool pushAudio, double wall) {
    zx_machine_run_frame(m);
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
    if (const uint8_t* fb = zx_machine_framebuffer(m)) mailbox_.publish(fb, ts);

    size_t n = zx_machine_audio_read(m, scratch.data(), scratch.size());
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

// Complete .zxstate with a framebuffer thumbnail.
static Bytes saveStateBytes(ZXMachine* m, const std::string& title) {
    // Includes the framebuffer thumbnail (emu/StateCodec.cpp).
    return state::save(m, title, int64_t(std::chrono::duration_cast<std::chrono::seconds>(
                                              std::chrono::system_clock::now().time_since_epoch()).count()));
}

static Bytes z80Bytes(ZXMachine* m) {
    size_t n = zx_machine_save_z80(m, nullptr, 0);
    if (n == 0) return {};
    Bytes buf(n);
    return zx_machine_save_z80(m, buf.data(), n) == n ? buf : Bytes{};
}

void Emulator::handle(EmuCommand& command, ZXMachine* m, RunState& st) {
    char err[256];
    err[0] = 0;
    std::visit(Overloaded{
        [&](cmd::Reset&) { zx_machine_reset(m); },
        [&](cmd::SetPaused& c) { st.paused = c.on; ring_.setCountingUnderruns(!c.on && !st.turbo); },
        [&](cmd::SetTurbo& c) { st.turbo = c.on; ring_.setCountingUnderruns(!c.on && !st.paused); },
        [&](cmd::Key& c) { zx_machine_key(m, c.row, c.bit, c.pressed ? 1 : 0); },
        [&](cmd::ReleaseAllKeys&) { zx_machine_release_all_keys(m); },
        [&](cmd::Kempston& c) { zx_machine_kempston(m, c.state); },
        [&](cmd::LoadFile& c) {
            int ok = zx_machine_load_file(m, c.data.data(), c.data.size(), c.name.c_str(), err, sizeof err);
            ++st.tapeGen;
            if (c.done) c.done(ok ? std::string() : (err[0] ? cstr(err) : "Could not load " + c.name));
        },
        [&](cmd::InsertDisk& c) {
            ZXBeta* b = zx_machine_beta(m);
            if (!b) { if (c.done) c.done("The disk interface is not available in this machine build."); return; }
            int ok = zx_beta_insert(b, c.drive, c.data.data(), c.data.size(), c.name.c_str(), err, sizeof err);
            if (c.done) c.done(ok ? std::string() : (err[0] ? cstr(err) : "Could not insert " + c.name));
        },
        [&](cmd::EjectDisk& c) { if (ZXBeta* b = zx_machine_beta(m)) zx_beta_eject(b, c.drive); },
        [&](cmd::ExportDisk& c) {
            Bytes out;
            if (ZXBeta* b = zx_machine_beta(m)) {
                size_t need = zx_beta_export_trd(b, c.drive, nullptr, 0);
                if (need) {
                    out.resize(need);
                    size_t got = zx_beta_export_trd(b, c.drive, out.data(), need);
                    out.resize(got);
                }
            }
            if (c.done) c.done(std::move(out));
        },
        [&](cmd::LoadTRDOSROM& c) {
            int ok = zx_machine_load_trdos_rom(m, c.data.data(), c.data.size());
            if (c.done) c.done(ok != 0);
        },
        [&](cmd::EjectTape&) { zx_machine_eject_tape(m); ++st.tapeGen; },
        [&](cmd::TapePlay&) { if (ZXTape* t = zx_machine_tape(m)) zx_tape_play(t); },
        [&](cmd::TapeStop&) { if (ZXTape* t = zx_machine_tape(m)) zx_tape_stop(t); },
        [&](cmd::TapeRewind&) { if (ZXTape* t = zx_machine_tape(m)) zx_tape_rewind(t); },
        [&](cmd::TapeSeek& c) { if (ZXTape* t = zx_machine_tape(m)) zx_tape_seek_block(t, c.block); },
        [&](cmd::SetFastLoad& c) { zx_machine_set_fast_load(m, c.on); },
        [&](cmd::SetAutoTape& c) { zx_machine_set_auto_tape(m, c.on); },
        [&](cmd::SetAutoLoad& c) { zx_machine_set_auto_load(m, c.on); },
        [&](cmd::SetTapeSound& c) { zx_machine_set_tape_sound(m, c.on); },
        [&](cmd::SaveState& c) { Bytes b = saveStateBytes(m, c.title); if (c.done) c.done(std::move(b)); },
        [&](cmd::LoadState& c) {
            int ok = zx_machine_load_state(m, c.data.data(), c.data.size(), err, sizeof err);
            std::string e, w;
            if (!ok) e = err[0] ? cstr(err) : "The state could not be loaded.";
            else {
                if (err[0]) w = cstr(err);
                ++st.tapeGen;
                ring_.clear();             // the audio queued for the old machine
                st.hasOffset = false;
                if (const uint8_t* fb = zx_machine_framebuffer(m)) mailbox_.publish(fb, nowSeconds());   // shows even while paused
            }
            if (c.done) c.done(e, w);
        },
        [&](cmd::ExportZ80& c) { Bytes b = z80Bytes(m); if (c.done) c.done(std::move(b)); },
        [&](cmd::SetFastSave& c) { zx_machine_set_fast_save(m, c.on); },
        [&](cmd::SetRecording& c) { zx_machine_tape_record(m, c.on); },
        [&](cmd::ClearRecorded&) { zx_machine_clear_recorded(m); },
        [&](cmd::MarkRecordedSaved&) { zx_machine_recorded_mark_saved(m); },
        [&](cmd::InsertRecordedTape& c) {
            int ok = zx_machine_insert_recorded_tape(m, err, sizeof err);
            ++st.tapeGen;
            if (c.done) c.done(ok ? std::string() : cstr(err));
        },
        [&](cmd::ExportRecorded& c) {
            ZXTapeFormat fmt = c.tzx ? ZX_TAPE_TZX : ZX_TAPE_TAP;
            size_t need = zx_machine_export_recorded(m, fmt, nullptr, 0, err, sizeof err);
            if (need == 0) { if (c.done) c.done({}, cstr(err)); return; }
            Bytes out(need);
            size_t got = zx_machine_export_recorded(m, fmt, out.data(), need, err, sizeof err);
            if (c.done) { if (got == need) c.done(std::move(out), {}); else c.done({}, cstr(err)); }
        },
        [&](cmd::InsertTape& c) {
            int ok = zx_machine_insert_tape(m, c.data.data(), c.data.size(), ZX_TAPE_AUTO, err, sizeof err);
            if (ok) if (ZXTape* t = zx_machine_tape(m)) zx_tape_seek_block(t, c.block);
            ++st.tapeGen;
            if (c.done) c.done(ok ? std::string() : (err[0] ? cstr(err) : "Could not insert " + c.name));
        },
        [&](cmd::StartAutoLoad&) { zx_machine_start_autoload(m); },
    }, command);
    publishStatus(m, st, true);
}

void Emulator::publishStatus(ZXMachine* m, RunState& st, bool force) {
    double now = nowSeconds();
    if (!force && now - st.lastStatus < 0.1) return;
    st.lastStatus = now;
    EmuStatus s;
    s.fps = st.fps; s.paused = st.paused; s.turbo = st.turbo; s.audioPaced = st.audioPaced;
    s.frames = zx_machine_frame_count(m);
    if (ZXTape* t = zx_machine_tape(m)) {
        s.tapePresent = true;
        s.tapePlaying = zx_tape_is_playing(t) != 0;
        s.tapeAtEnd = zx_tape_at_end(t) != 0;
        s.tapeBlock = zx_tape_current_block(t);
        s.tapeBlockCount = zx_tape_block_count(t);
        bool changed = st.lastTape != t || int(st.tapeBlocks.size()) != s.tapeBlockCount;
        if (changed || force) {
            if (changed) ++st.tapeGen;
            st.lastTape = t;
            st.tapeBlocks.clear();
            for (int i = 0; i < s.tapeBlockCount; ++i) {
                const char* d = zx_tape_block_desc(t, i);
                st.tapeBlocks.push_back(d ? std::string(d) : "Block " + std::to_string(i));
            }
        }
    } else {
        st.lastTape = nullptr;
        if (!st.tapeBlocks.empty()) { st.tapeBlocks.clear(); ++st.tapeGen; }
    }
    s.tapeGeneration = st.tapeGen;
    s.tapeBlocks = st.tapeBlocks;
    if (ZXBeta* b = zx_machine_beta(m)) {
        s.betaAvailable = true;
        for (int d = 0; d < 4; ++d) {
            s.hasDisk[d] = zx_beta_has_disk(b, d) != 0;
            s.dirty[d] = zx_beta_is_dirty(b, d) != 0;
        }
        int drv = 0;
        if (zx_beta_activity(b, &drv) != 0) s.diskActivity = drv;
    }
    s.audioLevel = ring_.level();
    s.underruns = ring_.underrunCount();
    s.recordedBlocks = zx_machine_recorded_block_count(m);
    s.recordedUnsaved = zx_machine_recorded_unsaved(m);
    s.recording = zx_machine_tape_recording(m);
    std::lock_guard<std::mutex> g(statusLock_);
    status_ = std::move(s);
}

}  // namespace zx
