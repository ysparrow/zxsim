// The emulation layer with two machines (ports of Tests/ZXSimTests/NESTests.swift and MachineTests.swift).
// ROMs and zips are built in code; no SDL subsystem, window or sound device is used.
#include <algorithm>
#include <doctest/doctest.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <thread>

#include "audio/AudioOut.h"
#include "emu/Emulator.h"
#include "emu/NesCore.h"
#include "emu/NesSaves.h"
#include "emu/StateCodec.h"
#include "input/NesControls.h"
#include "nesmachine.h"
#include "zxmachine.h"

using namespace zx;
namespace fs = std::filesystem;

namespace {

// A mapper 0 image (32K PRG, 8K CHR): `code` at $8000, run from reset. `tag` makes images differ (CRC).
Bytes nesImage(const Bytes& code = {0x4C, 0x00, 0x80}, bool battery = false, int mapper = 0, uint8_t tag = 0) {
    Bytes prg(0x8000, 0xEA);
    std::copy(code.begin(), code.end(), prg.begin());
    prg[0x7F00] = tag;
    prg[0x7FFC] = 0x00;
    prg[0x7FFD] = 0x80;
    Bytes d = {'N', 'E', 'S', 0x1A, 2, 1, uint8_t((battery ? 2 : 0) | (mapper & 15) << 4), uint8_t(mapper & 0xF0), 0, 0, 0, 0, 0, 0, 0, 0};
    d.insert(d.end(), prg.begin(), prg.end());
    d.resize(d.size() + 0x2000);
    return d;
}
// Reads pad 1 for ever and stores it at $6000 (A in bit 7 ... Right in bit 0).
const Bytes kPadReader = {0xA9, 0x01, 0x8D, 0x16, 0x40, 0xA9, 0x00, 0x8D, 0x16, 0x40, 0xA2, 0x08, 0xAD, 0x16, 0x40,
                          0x4A, 0x26, 0x00, 0xCA, 0xD0, 0xF7, 0xA5, 0x00, 0x8D, 0x00, 0x60, 0x4C, 0x00, 0x80};
// Stores 0x42 at $6000 once, then loops.
const Bytes kWritesSave = {0xA9, 0x42, 0x8D, 0x00, 0x60, 0x4C, 0x05, 0x80};

Bytes text(const std::string& s) { return Bytes(s.begin(), s.end()); }

// A ZIP with stored entries (the reader does not check CRCs).
Bytes zipFile(const std::vector<std::pair<std::string, Bytes>>& entries) {
    Bytes out, dir;
    auto le16 = [](Bytes& b, size_t v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); };
    auto le32 = [&](Bytes& b, size_t v) { le16(b, v & 0xFFFF); le16(b, v >> 16); };
    auto bytes = [](Bytes& b, const Bytes& d) { b.insert(b.end(), d.begin(), d.end()); };
    for (const auto& [name, data] : entries) {
        const size_t at = out.size();
        bytes(out, {0x50, 0x4B, 3, 4}); le16(out, 20); le16(out, 0); le16(out, 0); le32(out, 0); le32(out, 0);
        le32(out, data.size()); le32(out, data.size()); le16(out, name.size()); le16(out, 0); bytes(out, text(name)); bytes(out, data);
        bytes(dir, {0x50, 0x4B, 1, 2}); le16(dir, 20); le16(dir, 20); le16(dir, 0); le16(dir, 0); le32(dir, 0); le32(dir, 0);
        le32(dir, data.size()); le32(dir, data.size()); le16(dir, name.size()); le16(dir, 0); le16(dir, 0);
        le16(dir, 0); le16(dir, 0); le32(dir, 0); le32(dir, at); bytes(dir, text(name));
    }
    const size_t off = out.size();
    bytes(out, dir);
    bytes(out, {0x50, 0x4B, 5, 6}); le16(out, 0); le16(out, 0); le16(out, entries.size()); le16(out, entries.size());
    le32(out, dir.size()); le32(out, off); le16(out, 0);
    return out;
}

struct TempDir {
    fs::path p;
    TempDir() {
        static int n = 0;
        p = fs::temp_directory_path() / ("zxsim-nes-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(n++));
        fs::create_directories(p);
    }
    ~TempDir() { std::error_code ec; fs::remove_all(p, ec); }
    std::string operator/(const std::string& s) const { return (p / fs::u8path(s)).u8string(); }
};

Bytes readFile(const std::string& path) {
    std::ifstream f(fs::u8path(path), std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}
void writeFile(const std::string& path, const Bytes& d) {
    fs::create_directories(fs::u8path(path).parent_path());
    std::ofstream(fs::u8path(path), std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
}
bool exists(const std::string& p) { return fs::exists(fs::u8path(p)); }
int first(const std::string& path) { Bytes b = readFile(path); return b.empty() ? -1 : b[0]; }
uint32_t crcOf(const Bytes& rom) { return nesRomInfo(rom, "x.nes").value().crc32; }

// A NesCore driven directly on the test thread.
struct Bench {
    FrameMailbox mailbox;
    double now = 100;
    BatteryStore store;
    CoreContext ctx{mailbox, nullptr, [this] { return now; }};
    std::unique_ptr<NesCore> core;

    explicit Bench(const std::string& dir) : store(dir + "/saves"), core(NesCore::create(48000, store, [this] { return now; })) {}
    void send(EmuCommand c) { core->handle(c, ctx); }
    NesLoadResult load(const Bytes& data, const std::string& name = "Game.nes", NesRegionChoice region = NesRegionChoice::Auto) {
        NesLoadResult r{"no answer", {}};
        send(cmd::NesLoad{NesCartridge{data, name, region}, [&](NesLoadResult x) { r = x; }});
        return r;
    }
    NesLoadResult loadState(const Bytes& data, std::optional<NesCartridge> rom = std::nullopt) {
        NesLoadResult r{"no answer", {}};
        send(cmd::NesLoadState{data, std::move(rom), [&](NesLoadResult x) { r = x; }});
        return r;
    }
    void frames(int n) { for (int i = 0; i < n; ++i) core->runFrame(); }
    NesStatus status() { EmuStatus s; core->fillStatus(s, true); return s.nes; }
    int peek(uint16_t a) { return nes_machine_peek(core->machine(), a); }
    std::string save(const std::string& name, const Bytes& rom) { return store.path(name, crcOf(rom)); }
};

bool waitFor(double seconds, const std::function<bool()>& cond) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (!cond()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}
void pause(double seconds) { waitFor(seconds, [] { return false; }); }

struct Rig {
    AudioRing ring;
    FrameMailbox mailbox;
    Emulator e;
    Rig(Bytes rom, const std::string& saves) : e(std::move(rom), saves, ring, mailbox, 48000, false) { e.start(); }
    ~Rig() { e.stop(); }
    MachineKind machine() { return e.status().machine; }
    std::string loadFile() {
        auto p = std::make_shared<std::promise<std::string>>();
        auto f = p->get_future();
        e.send(cmd::LoadFile{{1, 2, 3}, "x.tap", [p](std::string err) { p->set_value(err); }});
        return f.wait_for(std::chrono::seconds(3)) == std::future_status::ready ? f.get() : "timeout";
    }
    std::string loadNes(const Bytes& rom, const std::string& name) {
        auto p = std::make_shared<std::promise<std::string>>();
        auto f = p->get_future();
        e.send(cmd::NesLoad{NesCartridge{rom, name}, [p](NesLoadResult r) { p->set_value(r.error); }});
        return f.wait_for(std::chrono::seconds(3)) == std::future_status::ready ? f.get() : "timeout";
    }
};

Bytes spectrumRom() { return readFile(std::string(ZX_SOURCE_DIR) + "/roms/48.rom"); }

}  // namespace

// ---- the core -------------------------------------------------------------------------------------

TEST_CASE("loading a cartridge publishes the format of its region") {
    TempDir d;
    Bench b(d / "");
    CHECK(b.load(nesImage(), "Game (Europe).nes").error == "");
    NesStatus s = b.status();
    CHECK(s.gameName == "Game (Europe)");
    CHECK(s.region == NesRegionChoice::Pal);
    CHECK(s.detectedRegion == NesRegionChoice::Pal);
    CHECK(s.regionChoice == NesRegionChoice::Auto);
    CHECK(s.pixelAspect == doctest::Approx(1.3862).epsilon(0.001));
    CHECK_FALSE(s.hasBattery);
    FrameMailbox box;
    FrameMailbox::Frame f;
    b.frames(2);
    b.core->publish(box, 1);
    REQUIRE(box.latest(f));
    CHECK(f.format.kind == MachineKind::Nes);
    CHECK(f.format.width == 256);
    CHECK(f.format.height == 240);
    CHECK(f.format.bytesPerPixel == 2);
    CHECK(f.format.samplesPerDot == 10);
    CHECK(f.format.frameSeconds == b.core->frameSeconds());
    CHECK(f.format.frameSeconds == doctest::Approx(1 / 50.007).epsilon(1e-4));

    b.send(cmd::NesSetRegion{NesRegionChoice::Ntsc});
    s = b.status();
    CHECK(s.region == NesRegionChoice::Ntsc);
    CHECK(s.regionChoice == NesRegionChoice::Ntsc);
    CHECK(s.detectedRegion == NesRegionChoice::Pal);
    b.core->publish(box, 2);
    REQUIRE(box.latest(f));
    CHECK(f.format.pixelAspect == doctest::Approx(8.0 / 7).epsilon(0.001));
    CHECK(f.format.samplesPerDot == 8);
    b.send(cmd::NesSetRegion{NesRegionChoice::Dendy});
    CHECK(b.status().region == NesRegionChoice::Dendy);
    b.send(cmd::NesSetRegion{NesRegionChoice::Auto});
    CHECK(b.status().region == NesRegionChoice::Pal);
    CHECK(b.load(nesImage(), "Game (Europe).nes", NesRegionChoice::Ntsc).error == "");
    CHECK(b.status().region == NesRegionChoice::Ntsc);   // a remembered region is applied at load
}

TEST_CASE("a failed load keeps the running game") {
    TempDir d;
    Bench b(d / "");
    CHECK(b.load(nesImage(), "Good.nes").error == "");
    CHECK(b.load(nesImage({0x4C, 0, 0x80}, false, 0xFF), "Bad.nes").error.find("mapper") != std::string::npos);
    CHECK(b.load(text("junk"), "Junk.nes").error != "");
    CHECK(b.status().gameName == "Good");
}

TEST_CASE("pads reach the machine") {
    TempDir d;
    Bench b(d / "");
    CHECK(b.load(nesImage(kPadReader)).error == "");
    b.send(cmd::NesPads{uint8_t(nesBit(NesButton::A) | nesBit(NesButton::Right)), 0});
    b.frames(2);
    CHECK(b.peek(0x6000) == 0x81);
    b.send(cmd::NesPads{0, 0});
    b.frames(2);
    CHECK(b.peek(0x6000) == 0);
}

TEST_CASE("the battery is written after a quiet moment and loaded again") {
    TempDir d;
    const Bytes rom = nesImage(kWritesSave, true);
    {
        Bench b(d / "");
        CHECK(b.load(rom).warning == "");
        const std::string file = b.save("Game", rom);
        CHECK(fs::u8path(file).filename().u8string().rfind("Game-", 0) == 0);
        CHECK(fileExtension(file) == "sav");
        CHECK(b.status().hasBattery);
        b.frames(2);
        CHECK(b.status().batteryDirty);
        b.core->tick(b.now + 1);
        CHECK_FALSE(exists(file));
        b.core->tick(b.now + 2.5);
        CHECK(first(file) == 0x42);
        CHECK(readFile(file).size() == 8192);
        CHECK_FALSE(b.status().batteryDirty);
    }
    Bench c(d / "");
    CHECK(c.load(rom).warning == "");
    CHECK(c.core->batteryData().at(0) == 0x42);
}

TEST_CASE("the battery is written on a game switch, a power cycle and at the end") {
    TempDir d;
    const Bytes rom = nesImage(kWritesSave, true);
    for (int how = 0; how < 3; ++how) {
        CAPTURE(how);
        std::string file;
        {
            Bench b(d / std::to_string(how));
            CHECK(b.load(rom).error == "");
            b.frames(2);
            file = b.save("Game", rom);
            if (how == 0) CHECK(b.load(nesImage({0x4C, 0, 0x80}, false, 0, 1), "Other.nes").error == "");
            if (how == 1) b.send(cmd::NesPower{});
            if (how < 2) CHECK(first(file) == 0x42);
        }
        CHECK(first(file) == 0x42);
    }
}

TEST_CASE("a save of the wrong size is renamed, not overwritten") {
    TempDir d;
    Bench b(d / "");
    const Bytes rom = nesImage(kWritesSave, true), old(100, 7);
    const std::string file = b.save("Game", rom);
    CHECK(BatteryStore::write(old, file) == "");
    NesLoadResult r = b.load(rom);
    CHECK(r.error == "");
    CHECK(r.warning != "");
    CHECK(readFile(file + ".wrong-size.bak") == old);
    CHECK(b.core->batteryData().at(0) == 0);
    CHECK(BatteryStore::write(Bytes(5, 8), file) == "");   // a second bad file does not replace the first copy
    CHECK(b.load(rom).warning != "");
    CHECK(readFile(file + ".wrong-size.bak") == old);
    b.frames(2);
    b.core->flush();
    CHECK(readFile(file).size() == 8192);
}

TEST_CASE("a failed battery write is reported and tried again") {
    TempDir d;
    Bench b(d / "");
    const Bytes rom = nesImage(kWritesSave, true);
    writeFile(d / "saves", {});   // a file where the folder should be
    CHECK(b.load(rom).error == "");
    b.frames(2);
    std::string answer = "none";
    b.send(cmd::NesFlushBattery{[&](std::string e) { answer = e; }});
    CHECK(answer != "");
    CHECK(answer == b.status().saveError);
    CHECK(b.status().batteryDirty);
    fs::remove(d.p / "saves");
    b.core->tick(b.now + 3);
    CHECK(b.status().saveError == "");
    CHECK(first(b.save("Game", rom)) == 0x42);
}

TEST_CASE("a state round trip keeps a backup of the save") {
    TempDir d;
    Bench b(d / "");
    const Bytes rom = nesImage(kWritesSave, true);
    CHECK(b.load(rom).error == "");
    const Bytes fresh = b.core->saveState("Game", 1700000000);
    REQUIRE_FALSE(fresh.empty());
    auto summary = state::nesSummary(fresh);
    REQUIRE(summary);
    CHECK(summary->romCRC == crcOf(rom));
    CHECK(summary->title == "Game");
    CHECK(summary->created == 1700000000);
    CHECK(summary->machine == MachineKind::Nes);
    CHECK_FALSE(summary->thumbnail.empty());
    b.frames(2);
    b.core->flush();
    CHECK(b.loadState(fresh).error == "");
    CHECK(first(b.save("Game", rom) + ".bak") == 0x42);
    // Another game running: the state's ROM is loaded first.
    CHECK(b.load(nesImage({0x4C, 0, 0x80}, false, 0, 9), "Other.nes").error == "");
    CHECK(b.loadState(fresh).error != "");
    CHECK(b.loadState(fresh, NesCartridge{rom, "Game.nes"}).error == "");
    CHECK(b.status().gameName == "Game");
}

TEST_CASE("a state brings its region along; one that cannot load keeps the game") {
    TempDir d;
    Bench b(d / "");
    CHECK(b.core->saveState("x", 0).empty());   // nothing to save without a cartridge
    CHECK(b.load(nesImage(), "Running.nes").error == "");
    b.send(cmd::NesSetRegion{NesRegionChoice::Pal});
    b.frames(2);
    const Bytes state = b.core->saveState("Game", 0);
    b.send(cmd::NesSetRegion{NesRegionChoice::Auto});
    CHECK(b.loadState(state).error == "");
    CHECK(b.status().region == NesRegionChoice::Pal);
    CHECK(b.status().regionChoice == NesRegionChoice::Pal);
    CHECK(b.loadState(text("junk"), NesCartridge{nesImage({0x4C, 0, 0x80}, false, 0, 3), "Other.nes"}).error != "");
    CHECK(b.status().gameName == "Running");
}

// ---- the emulator -----------------------------------------------------------------------------------

TEST_CASE("only the active machine runs, and switching shows its frame") {
    TempDir d;
    const Bytes rom = spectrumRom();
    REQUIRE(rom.size() == 16384);
    Rig r(rom, d / "saves");
    FrameMailbox::Frame f;
    CHECK(waitFor(3, [&] { return r.e.status().frames > 3; }));
    CHECK(r.machine() == MachineKind::Spectrum);
    REQUIRE(r.mailbox.latest(f));
    CHECK(f.format == FrameFormat::spectrum());
    CHECK(r.loadNes(nesImage(), "Game.nes") == "");
    REQUIRE(r.mailbox.latest(f));
    CHECK(f.format == FrameFormat::spectrum());   // loading does not switch

    r.e.send(cmd::SetPaused{true});
    r.e.send(cmd::Activate{MachineKind::Nes});
    CHECK(waitFor(3, [&] { return r.machine() == MachineKind::Nes; }));
    REQUIRE(r.mailbox.latest(f));
    CHECK(f.format.kind == MachineKind::Nes);     // published at once, even while paused
    CHECK(r.e.status().frames == 0);
    r.e.send(cmd::SetPaused{false});
    CHECK(waitFor(3, [&] { return r.e.status().frames > 3; }));

    r.e.send(cmd::Activate{MachineKind::Spectrum});
    CHECK(waitFor(3, [&] { return r.machine() == MachineKind::Spectrum; }));
    pause(0.1);
    REQUIRE(r.mailbox.latest(f));
    CHECK(f.format == FrameFormat::spectrum());
    CHECK(r.e.status().nes.gameName == "Game");   // reported while inactive
}

TEST_CASE("the NES runs without a Spectrum, which can be added later") {
    TempDir d;
    const Bytes cart = nesImage(kWritesSave, true);
    Rig r({}, d / "saves");
    CHECK(waitFor(3, [&] { return r.machine() == MachineKind::Nes && r.e.status().frames > 3; }));
    CHECK(r.loadFile() != "");                    // a command without a machine still completes, with an error
    r.e.send(cmd::Activate{MachineKind::Spectrum});
    pause(0.1);
    CHECK(r.machine() == MachineKind::Nes);

    r.e.send(cmd::InstallSpectrum{spectrumRom()});
    r.e.send(cmd::Activate{MachineKind::Spectrum});
    CHECK(waitFor(3, [&] { return r.machine() == MachineKind::Spectrum; }));
    r.e.send(cmd::SetRecording{true});
    CHECK(waitFor(3, [&] { return r.e.status().recording != 0; }));

    CHECK(r.loadNes(cart, "Game.nes") == "");
    r.e.send(cmd::Activate{MachineKind::Nes});
    CHECK(waitFor(3, [&] { return r.e.status().nes.batteryDirty; }));
    r.e.send(cmd::Activate{MachineKind::Spectrum});
    CHECK(waitFor(3, [&] { return r.machine() == MachineKind::Spectrum; }));
    // The delayed write happens although the NES is no longer running.
    const std::string file = BatteryStore(d / "saves").path("Game", crcOf(cart));
    CHECK(waitFor(6, [&] { return exists(file) && !r.e.status().nes.batteryDirty; }));
    CHECK(first(file) == 0x42);
    CHECK(r.e.status().recording != 0);           // the Spectrum's state is untouched
}

TEST_CASE("an unsaved recording stays visible while the NES is active") {
    TempDir d;
    Rig r(spectrumRom(), d / "saves");
    r.e.send(cmd::SetTurbo{true});
    CHECK(waitFor(10, [&] { return r.e.status().frames > 130; }));   // boot
    r.e.send(cmd::SetTurbo{false});
    auto chord = [&](std::vector<std::pair<int, int>> keys) {
        for (auto k : keys) r.e.send(cmd::Key{k.first, k.second, true});
        pause(0.12);
        for (auto k : keys) r.e.send(cmd::Key{k.first, k.second, false});
        pause(0.2);
    };
    const std::pair<int, int> S{1, 1}, P{5, 0}, X{0, 2}, SYM{7, 1}, ENTER{6, 0}, Z{0, 1};
    chord({S}); chord({SYM, P}); chord({X}); chord({SYM, P}); chord({ENTER});   // SAVE "x"
    pause(1);
    chord({Z});
    CHECK(waitFor(5, [&] { return r.e.status().recordedBlocks == 2; }));
    r.e.send(cmd::Activate{MachineKind::Nes});
    CHECK(waitFor(3, [&] { return r.machine() == MachineKind::Nes; }));
    EmuStatus s = r.e.status();
    CHECK(s.recordedBlocks == 2);
    CHECK(s.recordedUnsaved == 2);
    CHECK_FALSE(s.tapePresent);                   // the rest of the status is the active machine's
    r.e.send(cmd::MarkRecordedSaved{});           // still delivered to the Spectrum
    CHECK(waitFor(3, [&] { return r.e.status().recordedUnsaved == 0; }));
}

TEST_CASE("frames carry their format") {
    FrameMailbox m;
    FrameMailbox::Frame f;
    std::vector<uint16_t> nes(256 * 240, 0x1C5);
    m.publish(nes.data(), FrameFormat::nesNtsc(), {7, true}, 1);
    REQUIRE(m.latest(f));
    CHECK(f.format == FrameFormat::nesNtsc());
    CHECK(f.phase.phase == 7);
    CHECK(f.phase.firstLineOdd);
    CHECK(std::memcmp(f.data, nes.data(), nes.size() * 2) == 0);
    std::vector<uint8_t> zx(352 * 296, 5);
    m.publish(zx.data(), 2);
    REQUIRE(m.latest(f));
    CHECK(f.format == FrameFormat::spectrum());
    CHECK(std::memcmp(f.data, zx.data(), zx.size()) == 0);
}

// ---- files -------------------------------------------------------------------------------------------

TEST_CASE("files go to their machine") {
    TempDir d;
    auto file = [&](const std::string& n, const Bytes& b = {1}) { writeFile(d / n, b); return d / n; };
    const Bytes rom = nesImage();
    FileRoute c = routeFile(file("A.NES", rom));
    CHECK(c.kind == FileRoute::NesRom);
    CHECK(c.cartridge.data == rom);
    CHECK(c.cartridge.name == "A.NES");
    FileRoute z = routeFile(file("set.zip", zipFile({{"x/readme.txt", {}}, {"x/Inner (E).nes", rom}})));
    CHECK(z.kind == FileRoute::NesRom);
    CHECK(z.cartridge.data == rom);
    CHECK(z.cartridge.name == "Inner (E).nes");
    CHECK(routeFile(file("tape.zip", zipFile({{"g.tap", {1}}}))).kind == FileRoute::Spectrum);
    CHECK(routeFile(file("bad.zip")).kind == FileRoute::Spectrum);   // the Spectrum path reports it
    for (const char* n : {"a.tap", "a.tzx", "a.z80", "a.sna", "a.trd", "a.scl", "a.wav"}) CHECK(routeFile(file(n)).kind == FileRoute::Spectrum);
    CHECK(routeFile(file("s.zxstate")).kind == FileRoute::SpectrumState);
    CHECK(routeFile(file("s.nesstate")).kind == FileRoute::NesState);
    CHECK(routeFile(file("s.nesstate")).isNes());
    CHECK(routeFile(file("s.txt")).kind == FileRoute::Unsupported);
    CHECK(routeFile(d / "missing.nes").kind == FileRoute::Unreadable);
    CHECK(StateStore::programName("Game.nes.zip") == "Game");
}

TEST_CASE("the ROM index and the region per game") {
    TempDir d;
    NesLibrary lib(d / "saves/rom-index.json");
    const Bytes rom = nesImage(), other = nesImage({0x4C, 0, 0x80}, false, 0, 5);
    const uint32_t crc = crcOf(rom);
    CHECK(lib.path(crc) == "");
    CHECK(lib.region(crc) == NesRegionChoice::Auto);
    const std::string zip = d / "g.zip";
    writeFile(zip, zipFile({{"g.nes", rom}}));
    lib.record(crc, zip);
    lib.setRegion(crc, NesRegionChoice::Dendy);
    auto found = NesLibrary(d / "saves/rom-index.json").cartridge(crc);   // from the file
    REQUIRE(found);
    CHECK(fs::equivalent(fs::u8path(found->path), fs::u8path(zip)));
    CHECK(found->cartridge.data == rom);
    CHECK(found->cartridge.region == NesRegionChoice::Dendy);
    writeFile(zip, other);                                                // no longer that game (and not a zip)
    CHECK_FALSE(lib.cartridge(crc));
    fs::remove(fs::u8path(zip));
    CHECK_FALSE(lib.cartridge(crc));
    CHECK(lib.region(crc) == NesRegionChoice::Dendy);
}

TEST_CASE("the state store keeps the machines apart") {
    TempDir d;
    StateStore store(d / "states");
    const auto nes = MachineKind::Nes;
    auto name = [](const std::string& p) { return fs::u8path(p).filename().u8string(); };
    CHECK(name(store.quickPath("A", nes)) == "A.quick.nesstate");
    CHECK(name(store.quickPath("", nes)) == "NES.quick.nesstate");
    CHECK(name(store.autosavePath(nes)) == "Auto-save on quit.nesstate");
    CHECK(StateStore::kind(store.autosavePath(nes)) == StateEntry::Kind::Auto);
    CHECK(StateStore::kind(store.quickPath("A", nes)) == StateEntry::Kind::Quick);
    CHECK(fileExtension(store.suggestedName("A", 1700000000, nes)) == "nesstate");
    CHECK(StateStore::write(text("junk"), store.quickPath("A", nes)) == "");
    CHECK(store.hasQuickState(nes));
    CHECK_FALSE(store.hasQuickState());
    CHECK_FALSE(store.quickLoadTarget("A", nes));   // unreadable
    CHECK_FALSE(store.newestAutosave());
}

TEST_CASE("the state store lists both kinds and offers the newest auto-save") {
    TempDir d;
    Bench b(d / "");
    CHECK(b.load(nesImage(), "N.nes").error == "");
    const Bytes nes = b.core->saveState("N", 1700000000);
    const Bytes rom(16384, 0);
    ZXMachine* m = zx_machine_create(rom.data());
    REQUIRE(m);
    const Bytes spectrum = state::save(m, "S", 1600000000);
    zx_machine_free(m);
    StateStore store(d / "states");
    CHECK(StateStore::write(spectrum, store.quickPath("S")) == "");
    CHECK(StateStore::write(nes, store.quickPath("N", MachineKind::Nes)) == "");
    CHECK(StateStore::write(spectrum, store.autosavePath()) == "");
    pause(0.05);
    CHECK(StateStore::write(nes, store.autosavePath(MachineKind::Nes)) == "");
    int counts[2] = {};
    for (const StateEntry& e : store.entries()) ++counts[int(e.summary.machine)];
    CHECK(counts[0] == 2);
    CHECK(counts[1] == 2);
    CHECK(store.quickLoadTarget("Other").value().summary.title == "S");
    CHECK(store.quickLoadTarget("Other", MachineKind::Nes).value().summary.title == "N");
    CHECK(store.newestAutosave().value().summary.machine == MachineKind::Nes);
}

TEST_CASE("a palette per region") {
    const auto &ntsc = nesPalette(1), &pal = nesPalette(2);
    CHECK(ntsc.size() == 512 * 3);
    CHECK(ntsc != pal);   // the emphasis bits are swapped
    CHECK(ntsc[0x20 * 3] > 0.9f);
    CHECK(ntsc[0x0F * 3] < 0.05f);
}
