// Save states (.nesstate): exactness, the file format, and hostile files.
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include "../../../tools/nesrun/testroms.h"
#include "../test_util.h"
extern "C" {
#include "../../../Sources/NESMachine/nes_internal.h"
}

namespace {

struct Free { void operator()(NESMachine* m) const { nes_machine_free(m); } };
using Machine = std::unique_ptr<NESMachine, Free>;
using Bytes = std::vector<uint8_t>;

Machine make(const Bytes& rom, NESRegion region = NES_REGION_AUTO, const char* name = "test.nes") {
  Machine m(nes_machine_create());
  char err[200] = "";
  const int ok = nes_machine_load_rom(m.get(), rom.data(), rom.size(), name, region, err, sizeof err);
  if (!ok) FAIL(err);
  return m;
}

struct Output {
  std::vector<float> audio;
  std::vector<uint64_t> frames;        // a hash of each framebuffer
};

void drain(NESMachine* m, std::vector<float>* out) {
  float buf[2048];
  for (size_t n; (n = nes_machine_audio_read(m, buf, 2048)) > 0;)
    if (out) out->insert(out->end(), buf, buf + n);
}

// Frames `from`..`from + count - 1`; the pads depend on the frame number alone.
void run(NESMachine* m, int from, int count, Output* out = nullptr) {
  for (int f = from; f < from + count; f++) {
    nes_machine_set_pad(m, 0, (uint8_t)((f / 7) * 37));
    nes_machine_set_pad(m, 1, (uint8_t)((f / 11) * 91));
    nes_machine_run_frame(m);
    drain(m, out ? &out->audio : nullptr);
    if (out) {
      const uint16_t* fb = nes_machine_framebuffer(m);
      uint64_t h = 1469598103934665603ull;
      for (int i = 0; i < NES_SCREEN_W * NES_SCREEN_H; i++) h = (h ^ fb[i]) * 1099511628211ull;
      out->frames.push_back(h);
    }
  }
}

Bytes save(NESMachine* m, const NESStateMeta* meta = nullptr) {
  const size_t n = nes_machine_save_state(m, meta, nullptr, 0);
  REQUIRE(n > 0);
  Bytes d(n);
  REQUIRE(nes_machine_save_state(m, meta, d.data(), d.size()) == n);
  return d;
}

bool load(NESMachine* m, const Bytes& d, std::string* why = nullptr) {
  char err[256] = "";
  const int ok = nes_machine_load_state(m, d.data(), d.size(), err, sizeof err);
  if (why) *why = err;
  return ok != 0;
}

// Field by field over the structures (their padding is zero in both), so that
// a field missing from state.c shows up even if it never changes the output.
void compareMachines(const NESMachine* a, const NESMachine* b) {
  CHECK(std::memcmp(&a->cpu, &b->cpu, offsetof(M6502, bus)) == 0);
  CHECK(std::memcmp(&a->ppu, &b->ppu, sizeof a->ppu) == 0);
  // The APU up to the derived filter coefficients.
  CHECK(std::memcmp(&a->apu, &b->apu, offsetof(NESApu, hp1_a)) == 0);
  CHECK(std::memcmp(&a->dma, &b->dma, sizeof a->dma) == 0);
  CHECK(a->region == b->region);
  CHECK(a->region_choice == b->region_choice);
  CHECK(a->cycles == b->cycles);
  CHECK(a->master == b->master);
  CHECK(a->ppu_master == b->ppu_master);
  CHECK(a->frames == b->frames);
  CHECK(std::memcmp(a->ram, b->ram, sizeof a->ram) == 0);
  CHECK(a->open_bus == b->open_bus);
  CHECK(a->strobe == b->strobe);
  CHECK(std::memcmp(a->pad_shift, b->pad_shift, 2) == 0);
  CHECK(std::memcmp(a->fb, b->fb, sizeof a->fb) == 0);
  const NESCart &x = a->cart, &y = b->cart;
  CHECK(std::memcmp(x.prg_map, y.prg_map, sizeof x.prg_map) == 0);
  CHECK(std::memcmp(x.chr_map, y.chr_map, sizeof x.chr_map) == 0);
  CHECK(std::memcmp(x.nt_map, y.nt_map, sizeof x.nt_map) == 0);
  CHECK(x.ram_map == y.ram_map);
  CHECK(x.ram_enabled == y.ram_enabled);
  CHECK(x.ram_writable == y.ram_writable);
  CHECK(x.irq == y.irq);
  CHECK(x.battery_dirty == y.battery_dirty);
  CHECK(std::memcmp(x.vram, y.vram, sizeof x.vram) == 0);
  CHECK(std::memcmp(&x.reg, &y.reg, sizeof x.reg) == 0);
  if (x.chr_ram_size) CHECK(std::memcmp(x.chr_ram, y.chr_ram, x.chr_ram_size) == 0);
  if (x.prg_ram_size) CHECK(std::memcmp(x.prg_ram, y.prg_ram, x.prg_ram_size) == 0);
}

// Saves the running machine, loads that into `other` (which is somewhere else
// entirely) and runs both on: they must not be told apart. Returns the number
// of the next frame.
int checkExact(NESMachine* m, NESMachine* other, int frame, int count) {
  drain(m, nullptr);
  const Bytes state = save(m);
  std::string why;
  REQUIRE_MESSAGE(load(other, state, &why), why);
  compareMachines(m, other);
  CHECK(save(other) == state);
  Output a, b;
  run(m, frame, count, &a);
  run(other, frame, count, &b);
  CHECK(a.frames == b.frames);
  CHECK(a.audio.size() == b.audio.size());
  CHECK(a.audio == b.audio);
  CHECK(save(m) == save(other));
  return frame + count;
}

void determinism(const Bytes& rom, NESRegion region, int length, const std::vector<int>& points) {
  Machine m = make(rom, region), other = make(rom, region);
  run(other.get(), 500, 45);                          // different history
  int frame = 0;
  for (int at : points) {
    if (at > frame) { run(m.get(), frame, at - frame); frame = at; }
    frame = checkExact(m.get(), other.get(), frame, length);
  }
  // Between instructions: in mid-frame, with sprite evaluation, fetches, OAM
  // DMA and sample DMA under way in one or another of them.
  uint32_t seed = 12345;
  for (int i = 0; i < 12; i++) {
    seed = seed * 1103515245u + 12345u;
    for (uint32_t n = (seed >> 8) % 9000; n; n--) nes_machine_step(m.get());
    frame = checkExact(m.get(), other.get(), frame, 3);
  }
  // Right after the NMI starts the OAM DMA, and while a $2006 write is on its way.
  for (int i = 0; i < 4; i++) {
    for (int n = 0; n < 40000 && !m->dma.oam_pending && !m->ppu.v_delay; n++) nes_machine_step(m.get());
    frame = checkExact(m.get(), other.get(), frame, 2);
    nes_machine_step(m.get());
  }
}

void putU32(Bytes& d, size_t at, uint32_t v) {
  for (int i = 0; i < 4; i++) d[at + (size_t)i] = (uint8_t)(v >> (8 * i));
}
uint32_t getU32(const Bytes& d, size_t at) {
  return d[at] | (uint32_t)d[at + 1] << 8 | (uint32_t)d[at + 2] << 16 | (uint32_t)d[at + 3] << 24;
}

struct Chunk { std::string id; size_t header, len; };

std::vector<Chunk> chunks(const Bytes& d) {
  std::vector<Chunk> v;
  for (size_t at = 8; at + 8 <= d.size();) {
    Chunk c{std::string(d.begin() + (long)at, d.begin() + (long)at + 4), at, getU32(d, at + 4)};
    v.push_back(c);
    at += 8 + c.len;
  }
  return v;
}

// Recomputes the checksum, so that a damaged file reaches the parser.
void fixCrc(Bytes& d) {
  if (d.size() < 20) return;
  const size_t at = d.size() - 12;
  if (std::memcmp(&d[at], "CRC ", 4) != 0) return;
  putU32(d, d.size() - 4, nes_crc32(0, d.data(), at));
}

// A rejected file leaves the machine as it was; an accepted one must still run.
// Returns whether it was accepted.
struct Target {
  Machine m;
  Bytes good, before;
  Target(const Bytes& rom) : m(make(rom)) {
    run(m.get(), 0, 40);
    good = save(m.get());
    run(m.get(), 40, 25);
    drain(m.get(), nullptr);
    before = save(m.get());
  }
  bool feed(const Bytes& d) {
    // An exact copy, so that reading past the end is seen by the sanitizers.
    std::unique_ptr<uint8_t[]> exact(new uint8_t[d.size() ? d.size() : 1]);
    if (!d.empty()) std::memcpy(exact.get(), d.data(), d.size());
    NESStateInfo info;
    char err[256] = "";
    nes_state_read_info(exact.get(), d.size(), &info, err, sizeof err);
    if (!nes_machine_load_state(m.get(), exact.get(), d.size(), err, sizeof err)) {
      CHECK(err[0] != 0);
      return false;
    }
    run(m.get(), 0, 1);
    REQUIRE(load(m.get(), before));
    return true;
  }
  void checkUnchanged() { CHECK(save(m.get()) == before); }
};

}  // namespace

TEST_CASE("state: a loaded machine runs on exactly, every mapper and region") {
  for (int mapper : nestestrom::MAPPERS) {
    CAPTURE(mapper);
    const Bytes rom = nestestrom::build(mapper);
    for (NESRegion region : {NES_REGION_NTSC, NES_REGION_PAL, NES_REGION_DENDY}) {
      CAPTURE((int)region);
      determinism(rom, region, 24, {1, 2, 3, 9, 64, 131, 200});
    }
  }
}

TEST_CASE("state: the test ROM does what it is meant to exercise") {
  for (int mapper : nestestrom::MAPPERS) {
    CAPTURE(mapper);
    Machine m = make(nestestrom::build(mapper));
    Output o;
    run(m.get(), 0, 200, &o);
    CHECK(m->frames == 200);
    CHECK(m->ram[0x10] > 180);                       // NMIs
    CHECK((m->ppu.status & 0x40) == 0x40);           // sprite 0 hit
    CHECK(m->apu.dmc.remaining > 0);
    const uint8_t irqs = m->ram[0x12];
    run(m.get(), 200, 10);
    const int per10 = (uint8_t)(m->ram[0x12] - irqs);
    CHECK(per10 >= 10);                              // the frame counter's
    if (mapper == 4 || mapper == 5 || mapper == 69) CHECK(per10 >= 18);       // and the mapper's
    CHECK(o.frames[198] != o.frames[199]);
    CHECK(std::count_if(o.audio.begin(), o.audio.end(), [](float v) { return v > 0.05f; }) > 1000);
  }
}

TEST_CASE("state: round trip, description and thumbnail") {
  Machine m = make(nestestrom::build(4), NES_REGION_PAL, "Round (Europe).nes");
  run(m.get(), 0, 50);
  const uint8_t thumb[5] = {1, 2, 3, 4, 5};
  NESStateMeta meta{};
  meta.title = "A title \xC3\xA9";
  meta.created = 1700000000;
  meta.thumb = thumb;
  meta.thumb_len = sizeof thumb;
  meta.thumb_format = NES_THUMB_PNG;
  const Bytes d = save(m.get(), &meta);
  CHECK(nes_machine_save_state(m.get(), &meta, nullptr, 0) == d.size());
  Bytes small(d.size() - 1, 0xAA);
  CHECK(nes_machine_save_state(m.get(), &meta, small.data(), small.size()) == d.size());
  CHECK(std::count(small.begin(), small.end(), 0xAA) == (long)small.size());

  NESStateInfo info;
  char err[200] = "x";
  REQUIRE(nes_state_read_info(d.data(), d.size(), &info, err, sizeof err) == 1);
  CHECK(err[0] == 0);
  NESCartInfo ci;
  nes_machine_cart_info(m.get(), &ci);
  CHECK(info.version == 1);
  CHECK(info.created == 1700000000);
  CHECK(info.frames == 50);
  CHECK(info.region == NES_REGION_PAL);
  CHECK(info.rom_crc32 == ci.crc32);
  CHECK(std::string(info.rom_name, info.rom_name_len) == "Round (Europe).nes");
  CHECK(std::string(info.title, info.title_len) == meta.title);
  CHECK(info.thumb_format == NES_THUMB_PNG);
  REQUIRE(info.thumb_len == sizeof thumb);
  CHECK(std::memcmp(info.thumb, thumb, sizeof thumb) == 0);

  Machine n = make(nestestrom::build(4), NES_REGION_NTSC, "Round (Europe).nes");
  REQUIRE(load(n.get(), d));
  CHECK(nes_machine_region(n.get()) == NES_REGION_PAL);
  CHECK(save(n.get(), &meta) == d);
  // Pads are the host's: a load leaves them alone.
  nes_machine_set_pad(n.get(), 0, 0x5A);
  REQUIRE(load(n.get(), d));
  CHECK(n->pad[0] == 0x5A);
  // Unknown chunks are skipped.
  Bytes more = d;
  const uint8_t extra[] = {'N', 'E', 'W', '!', 2, 0, 0, 0, 7, 7};
  more.insert(more.end() - 12, extra, extra + sizeof extra);
  fixCrc(more);
  CHECK(load(n.get(), more));
}

TEST_CASE("state: battery RAM and its dirty flag travel with the state") {
  Machine m = make(nestestrom::build(4));
  run(m.get(), 0, 30);
  REQUIRE(nes_machine_battery_size(m.get()) > 0);
  Bytes ram(nes_machine_battery_size(m.get())), other(ram.size());
  nes_machine_battery_read(m.get(), ram.data(), ram.size());
  const Bytes d = save(m.get());
  CHECK(nes_machine_battery_dirty(m.get(), 1) == 1);
  run(m.get(), 30, 9);
  nes_machine_battery_dirty(m.get(), 1);
  REQUIRE(load(m.get(), d));
  CHECK(nes_machine_battery_dirty(m.get(), 0) == 1);
  nes_machine_battery_read(m.get(), other.data(), other.size());
  CHECK(ram == other);
}

TEST_CASE("state: another output rate changes the sound only") {
  for (int rate : {8000, 44100, 96000}) {
    const Bytes rom = nestestrom::build(5);
    Machine m = make(rom), o = make(rom);
    nes_machine_set_audio_rate(o.get(), rate);
    run(m.get(), 0, 90);
    drain(m.get(), nullptr);
    const Bytes d = save(m.get());
    REQUIRE(load(o.get(), d));
    CHECK(o->apu.rate == rate);
    Output a, b;
    run(m.get(), 90, 120, &a);
    run(o.get(), 90, 120, &b);
    CHECK(a.frames == b.frames);
    const double ratio = (double)b.audio.size() / (double)a.audio.size();
    CHECK(ratio == doctest::Approx(rate / 48000.0).epsilon(0.001));
    CHECK(std::memcmp(&m->apu, &o->apu, offsetof(NESApu, sample_acc)) != 0);    // rate differs
    CHECK(m->apu.cycle == o->apu.cycle);
    CHECK(m->apu.noise.lfsr == o->apu.noise.lfsr);
    CHECK(m->apu.dmc.next == o->apu.dmc.next);
    CHECK(std::memcmp(m->ram, o->ram, sizeof m->ram) == 0);
    CHECK(std::any_of(b.audio.begin(), b.audio.end(), [](float v) { return v > 0.05f; }));
  }
}

TEST_CASE("state: wrong ROM, wrong header, newer version, not a state") {
  const Bytes rom = nestestrom::build(0);
  Machine m = make(rom, NES_REGION_AUTO, "Right Game.nes");
  run(m.get(), 0, 10);
  const Bytes d = save(m.get());
  std::string why;

  Machine other = make(nestestrom::build(2));
  run(other.get(), 0, 5);
  drain(other.get(), nullptr);
  const Bytes before = save(other.get());
  CHECK_FALSE(load(other.get(), d, &why));
  CHECK(why.find("Right Game.nes") != std::string::npos);
  NESCartInfo ci;
  nes_machine_cart_info(m.get(), &ci);
  CHECK(why.find(zxt::fmt("%08X", (unsigned)ci.crc32)) != std::string::npos);
  CHECK(save(other.get()) == before);

  Machine empty(nes_machine_create());
  CHECK_FALSE(load(empty.get(), d, &why));
  CHECK(why.find("Right Game.nes") != std::string::npos);
  CHECK(nes_machine_save_state(empty.get(), nullptr, nullptr, 0) == 0);

  Bytes header = rom;                                  // the same ROM data, another mapper
  header[6] = 0x20;
  Machine wrong = make(header);
  CHECK_FALSE(load(wrong.get(), d, &why));

  Bytes newer = d;
  newer[4] = 2;
  CHECK_FALSE(load(m.get(), newer, &why));
  CHECK(why.find("newer version") != std::string::npos);
  NESStateInfo info;
  char err[200] = "";
  CHECK(nes_state_read_info(newer.data(), newer.size(), &info, err, sizeof err) == 0);
  CHECK(std::string(err).find("newer version") != std::string::npos);

  CHECK_FALSE(load(m.get(), Bytes{'Z', 'X', 'S', 'T', 1, 0, 0, 0}, &why));
  CHECK_FALSE(load(m.get(), Bytes{}, &why));
  CHECK(nes_machine_load_state(m.get(), nullptr, 0, nullptr, 0) == 0);
  CHECK(nes_state_read_info(nullptr, 0, &info, nullptr, 0) == 0);
  Bytes flipped = d;
  flipped[d.size() / 2] ^= 1;
  CHECK_FALSE(load(m.get(), flipped, &why));
  CHECK(why.find("checksum") != std::string::npos);
}

TEST_CASE("state: every truncation is rejected") {
  const Bytes rom = nestestrom::build(0);
  Target t(rom);
  for (size_t n = 0; n < t.good.size(); n++) {
    std::unique_ptr<uint8_t[]> cut(new uint8_t[n ? n : 1]);
    if (n) std::memcpy(cut.get(), t.good.data(), n);
    char err[256];
    if (nes_machine_load_state(t.m.get(), cut.get(), n, err, sizeof err) != 0) FAIL_CHECK("accepted " << n);
  }
  t.checkUnchanged();
  // ... and with a good checksum appended, so that the chunks are read.
  for (const Chunk& c : chunks(t.good)) {
    if (c.id == "CRC ") continue;
    for (size_t cut : {c.header, c.header + 4, c.header + 8, c.header + 8 + c.len / 2, c.header + 7 + c.len}) {
      Bytes d(t.good.begin(), t.good.begin() + (long)std::min(cut, t.good.size() - 12));
      d.insert(d.end(), t.good.end() - 12, t.good.end());
      fixCrc(d);
      const bool accepted = t.feed(d);
      // Only the optional thumbnail may be missing.
      CHECK_MESSAGE(!accepted, c.id);
    }
  }
  // A chunk whose length says less than it holds.
  for (const Chunk& c : chunks(t.good)) {
    if (c.id == "CRC " || c.id == "THMB" || !c.len) continue;
    Bytes d = t.good;
    d.erase(d.begin() + (long)(c.header + 8 + c.len - 1));
    putU32(d, c.header + 4, (uint32_t)c.len - 1);
    fixCrc(d);
    CHECK_MESSAGE(!t.feed(d), c.id);
  }
  t.checkUnchanged();
}

TEST_CASE("state: damaged files neither crash nor hang") {
  uint32_t seed = 1;
  auto random = [&](size_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (size_t)seed % n;
  };
  for (int mapper : nestestrom::MAPPERS) {
    CAPTURE(mapper);
    Target t(nestestrom::build(mapper));
    const std::vector<Chunk> list = chunks(t.good);
    int accepted = 0, rejected = 0;
    for (int i = 0; i < 250; i++) {
      Bytes d = t.good;
      for (size_t flips = 1 + random(4) * random(3); flips; flips--) {
        const Chunk& c = list[random(list.size())];       // small chunks as often as large
        const size_t at = c.header + random(8 + c.len);
        d[at] = random(3) ? (uint8_t)random(256) : (uint8_t)(random(2) ? 0xFF : 0x7F);
      }
      fixCrc(d);
      (t.feed(d) ? accepted : rejected)++;
    }
    CHECK(accepted > 0);
    CHECK(rejected > 0);
  }
}

TEST_CASE("state: extreme values in every field") {
  for (int mapper : {0, 1, 4, 5, 69}) {
    CAPTURE(mapper);
    Target t(nestestrom::build(mapper));
    for (const Chunk& c : chunks(t.good)) {
      if (c.id == "CRC " || c.id == "FB  " || c.id == "CART" || c.id == "THMB") continue;
      // The fields are at the front (and the end) of a chunk; the middle of the
      // long ones is OAM, RAM or ExRAM.
      for (size_t at = 0; at < c.len; at++) {
        if (at >= 200 && at + 12 < c.len) continue;
        for (int pattern = 0; pattern < 2; pattern++) {
          Bytes d = t.good;
          for (size_t k = at; k < c.len && k < at + 8; k++)
            d[c.header + 8 + k] = pattern == 0 ? 0xFF : k == at + 7 ? 0x3F : 0xFF;
          fixCrc(d);
          t.feed(d);
        }
      }
    }
    t.checkUnchanged();
  }
}

TEST_SUITE("testroms") {
  TEST_CASE("state: downloaded ROMs run on exactly") {
    namespace fs = std::filesystem;
    const fs::path root = fs::path(zxt::source_dir()) / "testdata" / "nes";
    std::error_code ec;
    std::vector<std::string> paths;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::follow_directory_symlink, ec), end;
         !ec && it != end; it.increment(ec))
      if (it->path().extension() == ".nes") paths.push_back(it->path().string());
    if (paths.empty()) {
      std::printf("[SKIPPED] NES states: %s is empty, run scripts/fetch-nes-tests.sh\n", root.string().c_str());
      return;
    }
    std::sort(paths.begin(), paths.end());
    int done = 0;
    for (const std::string& path : paths) {
      Bytes rom;
      REQUIRE(zxt::read_file(path, rom));
      NESCartInfo ci;
      char err[200];
      Machine m(nes_machine_create()), other(nes_machine_create());
      if (!nes_rom_info(rom.data(), rom.size(), path.c_str(), &ci, err, sizeof err) ||
          !nes_machine_load_rom(m.get(), rom.data(), rom.size(), path.c_str(), NES_REGION_AUTO, err, sizeof err))
        continue;                                     // unsupported mapper
      REQUIRE(nes_machine_load_rom(other.get(), rom.data(), rom.size(), path.c_str(), NES_REGION_AUTO, err,
                                   sizeof err));
      CAPTURE(path);
      run(m.get(), 0, 37);
      int frame = checkExact(m.get(), other.get(), 37, 20);
      run(m.get(), frame, 60);
      for (int n = 0; n < 5000; n++) nes_machine_step(m.get());
      checkExact(m.get(), other.get(), frame + 60, 20);
      done++;
    }
    std::printf("NES states: %d downloaded ROMs\n", done);
    CHECK(done > 100);
  }
}
