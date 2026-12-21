// Port of Tests/ZXSimTests/StateStoreTests.swift (StateStore / StateCodec logic, no GUI).
#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#include "emu/StateCodec.h"
#include "zxbeta.h"
#include "zxmachine.h"

using namespace zx;
namespace fs = std::filesystem;

namespace {
struct Machine {
    ZXMachine* m;
    Machine() {
        std::vector<uint8_t> rom(16384, 0);
        m = zx_machine_create(rom.data());
    }
    ~Machine() { zx_machine_free(m); }
};

struct TempDir {
    fs::path p;
    TempDir() {
        p = fs::temp_directory_path() / ("zxsim-states-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(p);
    }
    ~TempDir() { std::error_code ec; fs::remove_all(p, ec); }
};
}  // namespace

TEST_CASE("sanitize and program names") {
    CHECK(StateStore::sanitize("A/B:C*D") == "A_B_C_D");
    CHECK(StateStore::sanitize("  ..hidden.. ") == "hidden");
    CHECK(StateStore::sanitize("") == "Spectrum");
    CHECK(StateStore::sanitize(std::string(200, 'x')).size() == 80);
    CHECK(StateStore::sanitize("Robin of the Wood (1985)") == "Robin of the Wood (1985)");
    CHECK(StateStore::programName("Exolon.tap.zip") == "Exolon");
    CHECK(StateStore::programName("Silkworm(MastertronicPlus).tap.zip") == "Silkworm(MastertronicPlus)");
    CHECK(StateStore::programName("game.z80") == "game");
    CHECK(StateStore::programName("my.game.v2.tzx") == "my.game.v2");
}

TEST_CASE("naming and kinds") {
    StateStore store("/x/States");
    auto leaf = [](const std::string& p) { return p.substr(p.find_last_of('/') + 1); };
    CHECK(leaf(store.quickPath("Exolon")) == "Exolon.quick.zxstate");
    CHECK(leaf(store.quickPath("")) == "Spectrum.quick.zxstate");
    CHECK(leaf(store.autosavePath()) == "Auto-save on quit.zxstate");
    CHECK(StateStore::kind(store.quickPath("A")) == StateEntry::Kind::Quick);
    CHECK(StateStore::kind(store.autosavePath()) == StateEntry::Kind::Auto);
    CHECK(StateStore::kind("/x/Exolon 2026.zxstate") == StateEntry::Kind::Saved);
    std::string name = store.suggestedName("Exolon", 86400 * 2);
    CHECK(name.rfind("Exolon 19", 0) == 0);
    CHECK(name.size() > 8);
    CHECK(name.substr(name.size() - 8) == ".zxstate");
}

TEST_CASE("save, list, load and quick target") {
    TempDir td;
    StateStore store((td.p / "nested").string());   // created on first write
    CHECK_FALSE(store.hasQuickState());
    CHECK(store.entries().empty());

    Machine a;
    for (int i = 0; i < 3; ++i) zx_machine_run_frame(a.m);
    zx_machine_poke(a.m, 0x8000, 0x42);
    Bytes old = state::save(a.m, "Old Game", 1600000000);
    REQUIRE_FALSE(old.empty());
    zx_machine_run_frame(a.m);
    Bytes neu = state::save(a.m, "New Game", 1700000000);
    REQUIRE_FALSE(neu.empty());
    CHECK(StateStore::write(old, store.quickPath("Old Game")).empty());
    CHECK(StateStore::write(neu, store.quickPath("New Game")).empty());
    CHECK(StateStore::write(neu, store.directory() + "/Manual.zxstate").empty());
    CHECK(StateStore::write(Bytes{'j', 'u', 'n', 'k'}, store.directory() + "/Junk.zxstate").empty());   // unreadable: ignored
    CHECK(StateStore::write(neu, store.quickPath("New Game")).empty());   // overwrite replaces atomically

    CHECK(store.hasQuickState());
    auto list = store.entries();
    REQUIRE(list.size() == 3);
    CHECK(list[0].summary.title == "New Game");
    CHECK(list[1].summary.title == "New Game");
    CHECK(list[2].summary.title == "Old Game");
    const StateEntry& e = list.back();
    CHECK(e.date == 1600000000);
    CHECK(e.summary.frames == 3);
    CHECK_FALSE(e.summary.hasTape);
    CHECK(e.contents() == "");
    REQUIRE(e.summary.thumbnail.size() > 8);   // a PNG of the framebuffer
    CHECK(e.summary.thumbnail[0] == 0x89);
    CHECK(e.summary.thumbnail[1] == 0x50);
    CHECK(e.summary.thumbnail[2] == 0x4E);
    CHECK(e.summary.thumbnail[3] == 0x47);

    CHECK(store.quickLoadTarget("Old Game")->summary.title == "Old Game");
    CHECK(store.quickLoadTarget("Other")->summary.title == "New Game");
    CHECK(store.quickLoadTarget("")->summary.title == "New Game");

    Machine b;
    std::string err, warn;
    CHECK(state::load(b.m, old, err, warn));
    CHECK(zx_machine_frame_count(b.m) == 3);
    CHECK(zx_machine_peek(b.m, 0x8000) == 0x42);
    Bytes cut(old.begin(), old.begin() + 100);
    CHECK_FALSE(state::load(b.m, cut, err, warn));
    CHECK_FALSE(err.empty());
    CHECK(zx_machine_frame_count(b.m) == 3);   // a failed load changes nothing
}

TEST_CASE("summary describes tape and disks") {
    Machine a;
    char err[128] = {0};
    const uint8_t tap[] = {2, 0, 0xFF, 0xFF};   // one TAP block
    CHECK(zx_machine_load_file(a.m, tap, sizeof tap, "a.tap", err, sizeof err) == 1);
    std::vector<uint8_t> trd(640 * 1024, 0);
    trd[0x8E3] = 0x16;
    CHECK(zx_beta_insert(zx_machine_beta(a.m), 1, trd.data(), trd.size(), "d.trd", err, sizeof err) == 1);
    zx_machine_run_frame(a.m);
    Bytes data = state::save(a.m, "Combo", 1700000000);
    auto s = state::summary(data);
    REQUIRE(s.has_value());
    CHECK(s->hasTape);
    REQUIRE(s->drives.size() == 1);
    CHECK(s->drives[0] == 1);
    StateEntry e;
    e.summary = *s;
    CHECK(e.contents() == "tape, disk B");
}
