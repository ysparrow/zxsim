#include "emu/NesCore.h"

#include <chrono>

#include "nesmachine.h"

namespace zx {

namespace {

NESRegion cRegion(NesRegionChoice r) { return NESRegion(int(r)); }

std::string leaf(const std::string& path) { return path.substr(path.find_last_of("/\\") + 1); }

// Both return an error message or empty.
std::string loadRom(NESMachine* m, const NesCartridge& rom) {
    char err[256] = "";
    if (nes_machine_load_rom(m, rom.data.data(), rom.data.size(), rom.name.c_str(), cRegion(rom.region), err, sizeof err))
        return {};
    return err[0] ? err : "Could not load " + rom.name;
}

std::string restore(NESMachine* m, const Bytes& data) {
    char err[256] = "";
    if (nes_machine_load_state(m, data.data(), data.size(), err, sizeof err)) return {};
    return err[0] ? err : "The state could not be loaded.";
}

}  // namespace

std::unique_ptr<NesCore> NesCore::create(int sampleRate, BatteryStore store, std::function<double()> clock) {
    NESMachine* m = nes_machine_create();
    if (!m) return nullptr;
    nes_machine_set_audio_rate(m, sampleRate);
    return std::unique_ptr<NesCore>(new NesCore(m, sampleRate, std::move(store), std::move(clock)));
}

NesCore::~NesCore() {
    flush();
    nes_machine_free(m_);
}

double NesCore::frameSeconds() const { return nes_region_frame_seconds(nes_machine_region(m_)); }

void NesCore::runFrame() {
    nes_machine_run_frame(m_);
    if (nes_machine_battery_dirty(m_, 1)) noteChange(clock_());
}

void NesCore::publish(FrameMailbox& mailbox, double timestamp) {
    const uint16_t* fb = nes_machine_framebuffer(m_);
    if (!fb) return;
    NESFrameInfo i{};
    nes_machine_frame_info(m_, &i);
    FrameFormat f = FrameFormat::nesNtsc();
    f.pixelAspect = float(i.pixel_aspect);
    f.frameSeconds = nes_region_frame_seconds(i.region);
    f.nesRegion = int(i.region);
    f.samplesPerDot = i.samples_per_dot;
    f.phasePerLine = i.phase_per_line;
    mailbox.publish(fb, f, {i.phase, i.first_line_odd != 0}, timestamp);
}

size_t NesCore::readAudio(float* buf, size_t max) { return nes_machine_audio_read(m_, buf, max); }

void NesCore::handle(EmuCommand& command, CoreContext& ctx) {
    std::visit(Overloaded{
        [&](cmd::Reset&) { nes_machine_reset(m_); },
        [&](cmd::NesPower&) {
            flush();
            nes_machine_power(m_);
            ctx.discontinuity(*this);
        },
        [&](cmd::NesPads& c) {
            nes_machine_set_pad(m_, 0, c.p1);
            nes_machine_set_pad(m_, 1, c.p2);
        },
        [&](cmd::NesSetRegion& c) {
            flush();
            choice_ = c.region;
            nes_machine_set_region(m_, cRegion(c.region));
            ctx.discontinuity(*this);
        },
        [&](cmd::NesLoad& c) {
            NesLoadResult r = load(c.rom);
            if (r.error.empty()) ctx.discontinuity(*this);
            if (c.done) c.done(std::move(r));
        },
        [&](cmd::NesSaveState& c) {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            Bytes b = saveState(c.title, int64_t(std::chrono::duration_cast<std::chrono::seconds>(now).count()));
            if (c.done) c.done(std::move(b));
        },
        [&](cmd::NesLoadState& c) {
            NesLoadResult r = loadState(c.data, c.rom);
            if (r.error.empty()) ctx.discontinuity(*this);
            if (c.done) c.done(std::move(r));
        },
        [&](cmd::NesFetchBattery& c) { if (c.done) c.done(batteryData()); },
        [&](cmd::NesFlushBattery& c) {
            flush();
            if (c.done) c.done(firstChange_ ? saveError_ : std::string());
        },
        [](auto&) {},   // for the Emulator or the Spectrum
    }, command);
}

// ---- cartridge ----------------------------------------------------------------------------------

// Takes over the cartridge just loaded into the machine and puts its battery save in.
std::string NesCore::adopt(const NesCartridge& rom) {
    choice_ = rom.region;
    NESCartInfo cart{};
    hasCart_ = nes_machine_cart_info(m_, &cart) != 0;
    crc_ = cart.crc32;
    mapper_ = cart.mapper;
    detected_ = hasCart_ ? NesRegionChoice(int(cart.region)) : NesRegionChoice::Ntsc;
    gameName_ = nesGameName(hasCart_ ? std::string(cart.name) : rom.name);
    savePath_.clear();
    saved_.clear();
    firstChange_.reset();
    saveError_.clear();

    const size_t size = nes_machine_battery_size(m_);
    if (size == 0 || !hasCart_) return {};
    const std::string path = store_.path(gameName_, crc_);
    std::string warning;
    BatteryStore::Loaded l = store_.load(path, size);
    switch (l.kind) {
        case BatteryStore::Loaded::None: savePath_ = path; break;
        case BatteryStore::Loaded::Data:
            nes_machine_battery_write(m_, l.data.data(), l.data.size());
            savePath_ = path;
            break;
        case BatteryStore::Loaded::WrongSize:
            savePath_ = path;
            warning = "The saved game was " + std::to_string(l.actualSize) + " bytes, but this cartridge has " +
                      std::to_string(size) + " bytes of save memory. It was renamed to " + leaf(l.movedTo) +
                      " and the game starts with empty save memory.";
            break;
        case BatteryStore::Loaded::Unusable:
            warning = "The saved game " + leaf(path) + " cannot be used (" + l.reason +
                      "). It is left untouched, and this session's progress will not be written to it.";
            break;
    }
    saved_ = batteryData();
    nes_machine_battery_dirty(m_, 1);
    return warning;
}

NesLoadResult NesCore::load(const NesCartridge& rom) {
    flush();   // the game being left
    std::string error = loadRom(m_, rom);
    if (!error.empty()) return {error, {}};
    return {{}, adopt(rom)};
}

// ---- battery ------------------------------------------------------------------------------------

Bytes NesCore::batteryData() const {
    Bytes b(nes_machine_battery_size(m_));
    if (!b.empty()) b.resize(nes_machine_battery_read(m_, b.data(), b.size()));
    return b;
}

void NesCore::noteChange(double now) {
    if (savePath_.empty()) return;
    if (!firstChange_) firstChange_ = now;
    lastChange_ = now;
}

void NesCore::tick(double now) {
    if (firstChange_ && (now - lastChange_ >= kQuietDelay || now - *firstChange_ >= kMaxDelay)) flush();
}

void NesCore::flush() {
    if (nes_machine_battery_dirty(m_, 1)) noteChange(clock_());
    if (!firstChange_) return;
    Bytes data = batteryData();
    if (savePath_.empty() || data.empty() || data == saved_) { firstChange_.reset(); return; }
    const std::string err = BatteryStore::write(data, savePath_);
    if (err.empty()) {
        saved_ = std::move(data);
        firstChange_.reset();
        saveError_.clear();
    } else {
        saveError_ = "Could not write " + leaf(savePath_) + ": " + err;
        ++saveErrorCount_;
        firstChange_ = lastChange_ = clock_();
    }
}

// ---- states -------------------------------------------------------------------------------------

Bytes NesCore::saveState(const std::string& title, int64_t created) {
    if (!hasCart_) return {};
    const Bytes thumb = nesPng(nes_machine_framebuffer(m_), int(nes_machine_region(m_)));
    NESStateMeta meta{};
    meta.title = title.c_str();
    meta.created = uint64_t(created > 0 ? created : 0);
    if (!thumb.empty()) {
        meta.thumb = thumb.data();
        meta.thumb_len = thumb.size();
        meta.thumb_format = NES_THUMB_PNG;
    }
    Bytes buf(nes_machine_save_state(m_, &meta, nullptr, 0));
    if (buf.empty() || nes_machine_save_state(m_, &meta, buf.data(), buf.size()) != buf.size()) return {};
    return buf;
}

NesLoadResult NesCore::loadState(const Bytes& data, const std::optional<NesCartridge>& rom) {
    flush();
    std::string warning;
    if (rom) {
        // Check on another machine that the state fits before anything of this one changes.
        std::unique_ptr<NESMachine, void (*)(NESMachine*)> next(nes_machine_create(), nes_machine_free);
        if (!next) return {"Out of memory", {}};
        nes_machine_set_audio_rate(next.get(), sampleRate_);
        std::string e = loadRom(next.get(), *rom);
        if (e.empty()) e = restore(next.get(), data);
        if (e.empty()) e = loadRom(m_, *rom);
        if (!e.empty()) return {e, {}};
        warning = adopt(*rom);
    }
    const Bytes before = batteryData();
    if (std::string e = restore(m_, data); !e.empty()) return {e, warning};
    // The state brings its region along; keep the reported choice in step with it.
    if (hasCart_) {
        const NesRegionChoice now = NesRegionChoice(int(nes_machine_region(m_)));
        if ((choice_ == NesRegionChoice::Auto ? detected_ : choice_) != now)
            choice_ = now == detected_ ? NesRegionChoice::Auto : now;
    }
    if (!savePath_.empty() && before != batteryData()) {
        const std::string e = BatteryStore::backUp(savePath_);
        if (!e.empty()) {   // without a backup the old save must survive: stop writing to it
            warning = "Could not back up " + leaf(savePath_) + " (" + e + "); it is left untouched.";
            savePath_.clear();
        }
        noteChange(clock_());
    }
    nes_machine_battery_dirty(m_, 1);
    return {{}, warning};
}

// ---- status -------------------------------------------------------------------------------------

NesStatus NesCore::status() const {
    NesStatus s;
    s.hasCartridge = hasCart_;
    s.region = NesRegionChoice(int(nes_machine_region(m_)));
    s.regionChoice = choice_;
    NESFrameInfo i{};
    nes_machine_frame_info(m_, &i);
    s.pixelAspect = float(i.pixel_aspect);
    if (hasCart_) {
        s.gameName = gameName_;
        s.crc32 = crc_;
        s.mapper = mapper_;
        s.detectedRegion = detected_;
        s.hasBattery = nes_machine_battery_size(m_) > 0;
    }
    s.batteryDirty = firstChange_.has_value();
    s.saveError = saveError_;
    s.saveErrorCount = saveErrorCount_;
    return s;
}

void NesCore::fillStatus(EmuStatus& s, bool /*force*/) {
    s.frames = nes_machine_frame_count(m_);
    s.nes = status();
}

}  // namespace zx
