#include "emu/SpectrumCore.h"

#include <chrono>

#include "emu/StateCodec.h"
#include "zxmachine.h"

namespace zx {

namespace {
std::string cstr(const char* buf) { return std::string(buf); }

int64_t unixNow() {
    return int64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}
}  // namespace

std::unique_ptr<SpectrumCore> SpectrumCore::create(const Bytes& rom, int sampleRate) {
    if (rom.size() != 16384) return nullptr;
    ZXMachine* m = zx_machine_create(rom.data());
    if (!m) return nullptr;
    zx_machine_set_audio_rate(m, sampleRate);
    return std::unique_ptr<SpectrumCore>(new SpectrumCore(m));
}

SpectrumCore::~SpectrumCore() { zx_machine_free(m_); }

void SpectrumCore::runFrame() { zx_machine_run_frame(m_); }

void SpectrumCore::publish(FrameMailbox& mailbox, double timestamp) {
    if (const uint8_t* fb = zx_machine_framebuffer(m_)) mailbox.publish(fb, timestamp);
}

size_t SpectrumCore::readAudio(float* buf, size_t max) { return zx_machine_audio_read(m_, buf, max); }

void SpectrumCore::handle(EmuCommand& command, CoreContext& ctx) {
    char err[256];
    err[0] = 0;
    std::visit(Overloaded{
        [&](cmd::Reset&) { zx_machine_reset(m_); },
        [&](cmd::Key& c) { zx_machine_key(m_, c.row, c.bit, c.pressed ? 1 : 0); },
        [&](cmd::ReleaseAllKeys&) { zx_machine_release_all_keys(m_); },
        [&](cmd::Kempston& c) { zx_machine_kempston(m_, c.state); },
        [&](cmd::LoadFile& c) {
            int ok = zx_machine_load_file(m_, c.data.data(), c.data.size(), c.name.c_str(), err, sizeof err);
            ++tapeGen_;
            if (c.done) c.done(ok ? std::string() : (err[0] ? cstr(err) : "Could not load " + c.name));
        },
        [&](cmd::InsertDisk& c) {
            ZXBeta* b = zx_machine_beta(m_);
            if (!b) { if (c.done) c.done("The disk interface is not available in this machine build."); return; }
            int ok = zx_beta_insert(b, c.drive, c.data.data(), c.data.size(), c.name.c_str(), err, sizeof err);
            if (c.done) c.done(ok ? std::string() : (err[0] ? cstr(err) : "Could not insert " + c.name));
        },
        [&](cmd::EjectDisk& c) { if (ZXBeta* b = zx_machine_beta(m_)) zx_beta_eject(b, c.drive); },
        [&](cmd::ExportDisk& c) {
            Bytes out;
            if (ZXBeta* b = zx_machine_beta(m_)) {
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
            int ok = zx_machine_load_trdos_rom(m_, c.data.data(), c.data.size());
            if (c.done) c.done(ok != 0);
        },
        [&](cmd::EjectTape&) { zx_machine_eject_tape(m_); ++tapeGen_; },
        [&](cmd::TapePlay&) { if (ZXTape* t = zx_machine_tape(m_)) zx_tape_play(t); },
        [&](cmd::TapeStop&) { if (ZXTape* t = zx_machine_tape(m_)) zx_tape_stop(t); },
        [&](cmd::TapeRewind&) { if (ZXTape* t = zx_machine_tape(m_)) zx_tape_rewind(t); },
        [&](cmd::TapeSeek& c) { if (ZXTape* t = zx_machine_tape(m_)) zx_tape_seek_block(t, c.block); },
        [&](cmd::SetFastLoad& c) { zx_machine_set_fast_load(m_, c.on); },
        [&](cmd::SetAutoTape& c) { zx_machine_set_auto_tape(m_, c.on); },
        [&](cmd::SetAutoLoad& c) { zx_machine_set_auto_load(m_, c.on); },
        [&](cmd::SetTapeSound& c) { zx_machine_set_tape_sound(m_, c.on); },
        [&](cmd::SaveState& c) { if (c.done) c.done(state::save(m_, c.title, unixNow())); },
        [&](cmd::LoadState& c) {
            std::string e, w;
            if (state::load(m_, c.data, e, w)) {
                ++tapeGen_;
                ctx.discontinuity(*this);   // drop queued audio, show the frame even while paused
            }
            if (c.done) c.done(e, w);
        },
        [&](cmd::ExportZ80& c) { if (c.done) c.done(state::z80(m_)); },
        [&](cmd::SetFastSave& c) { zx_machine_set_fast_save(m_, c.on); },
        [&](cmd::SetRecording& c) { zx_machine_tape_record(m_, c.on); },
        [&](cmd::ClearRecorded&) { zx_machine_clear_recorded(m_); },
        [&](cmd::MarkRecordedSaved&) { zx_machine_recorded_mark_saved(m_); },
        [&](cmd::InsertRecordedTape& c) {
            int ok = zx_machine_insert_recorded_tape(m_, err, sizeof err);
            ++tapeGen_;
            if (c.done) c.done(ok ? std::string() : cstr(err));
        },
        [&](cmd::ExportRecorded& c) {
            ZXTapeFormat fmt = c.tzx ? ZX_TAPE_TZX : ZX_TAPE_TAP;
            size_t need = zx_machine_export_recorded(m_, fmt, nullptr, 0, err, sizeof err);
            if (need == 0) { if (c.done) c.done({}, cstr(err)); return; }
            Bytes out(need);
            size_t got = zx_machine_export_recorded(m_, fmt, out.data(), need, err, sizeof err);
            if (c.done) { if (got == need) c.done(std::move(out), {}); else c.done({}, cstr(err)); }
        },
        [&](cmd::InsertTape& c) {
            int ok = zx_machine_insert_tape(m_, c.data.data(), c.data.size(), ZX_TAPE_AUTO, err, sizeof err);
            if (ok) if (ZXTape* t = zx_machine_tape(m_)) zx_tape_seek_block(t, c.block);
            ++tapeGen_;
            if (c.done) c.done(ok ? std::string() : (err[0] ? cstr(err) : "Could not insert " + c.name));
        },
        [&](cmd::StartAutoLoad&) { zx_machine_start_autoload(m_); },
        [](auto&) {},   // for the Emulator or the NES
    }, command);
}

void SpectrumCore::fillStatus(EmuStatus& s, bool force) {
    s.frames = zx_machine_frame_count(m_);
    if (ZXTape* t = zx_machine_tape(m_)) {
        s.tapePresent = true;
        s.tapePlaying = zx_tape_is_playing(t) != 0;
        s.tapeAtEnd = zx_tape_at_end(t) != 0;
        s.tapeBlock = zx_tape_current_block(t);
        s.tapeBlockCount = zx_tape_block_count(t);
        bool changed = lastTape_ != t || int(tapeBlocks_.size()) != s.tapeBlockCount;
        if (changed || force) {
            if (changed) ++tapeGen_;
            lastTape_ = t;
            tapeBlocks_.clear();
            for (int i = 0; i < s.tapeBlockCount; ++i) {
                const char* d = zx_tape_block_desc(t, i);
                tapeBlocks_.push_back(d ? std::string(d) : "Block " + std::to_string(i));
            }
        }
    } else {
        lastTape_ = nullptr;
        if (!tapeBlocks_.empty()) { tapeBlocks_.clear(); ++tapeGen_; }
    }
    s.tapeGeneration = tapeGen_;
    s.tapeBlocks = tapeBlocks_;
    if (ZXBeta* b = zx_machine_beta(m_)) {
        s.betaAvailable = true;
        for (int d = 0; d < 4; ++d) s.hasDisk[d] = zx_beta_has_disk(b, d) != 0;
        int drv = 0;
        if (zx_beta_activity(b, &drv) != 0) s.diskActivity = drv;
    }
    s.recording = zx_machine_tape_recording(m_);
    fillUnsavedStatus(s);
}

// Unsaved disks and recordings: reported even while another machine is active.
void SpectrumCore::fillUnsavedStatus(EmuStatus& s) {
    if (ZXBeta* b = zx_machine_beta(m_))
        for (int d = 0; d < 4; ++d) s.dirty[d] = zx_beta_is_dirty(b, d) != 0;
    s.recordedBlocks = zx_machine_recorded_block_count(m_);
    s.recordedUnsaved = zx_machine_recorded_unsaved(m_);
}

}  // namespace zx
