// Port of Tests/ZXMachineTests/StateTests.swift
#include <cmath>
#include <memory>
#include "harness.h"
using namespace zxt;

#define EQ(a, b) CHECK((long long)(a) == (long long)(b))

namespace {
inline void fnvB(uint64_t& h, uint8_t b) { h = (h ^ b) * 0x100000001B3ULL; }
inline void fnvW(uint64_t& h, uint64_t v) { h = (h ^ v) * 0x100000001B3ULL; h ^= h >> 29; }
void hashBlock(uint64_t& h, const void* ptr, size_t count) {
  const uint8_t* p = static_cast<const uint8_t*>(ptr);
  size_t i = 0;
  while (i + 8 <= count) { uint64_t w; std::memcpy(&w, p + i, 8); fnvW(h, w); i += 8; }
  while (i < count) { fnvB(h, p[i]); i++; }
}

uint64_t digest(Spec& s) {
  uint64_t h = 0xCBF29CE484222325ULL;
  hashBlock(h, s.fb(), (size_t)ZX_SCREEN_W * ZX_SCREEN_H);
  size_t zn = zx_machine_save_z80(s.m, nullptr, 0);
  Bytes z(zn);
  zx_machine_save_z80(s.m, z.data(), zn);
  hashBlock(h, z.data(), z.size());
  fnvW(h, zx_machine_pc(s.m)); fnvW(h, zx_machine_frame_tstate(s.m));
  fnvW(h, zx_machine_border(s.m)); fnvW(h, zx_machine_frame_count(s.m));
  if (ZXTape* t = zx_machine_tape(s.m)) {
    fnvW(h, (uint64_t)(int64_t)zx_tape_current_block(t));
    fnvW(h, (uint64_t)(int64_t)zx_tape_is_playing(t));
    fnvW(h, (uint64_t)(int64_t)zx_tape_ear(t));
  }
  hashBlock(h, s.audio.data(), s.audio.size() * sizeof(float));
  return h;
}

struct Digests { std::vector<uint64_t> hashes; float audioPeak; };
Digests digests(Spec& s, int n) {
  s.recordAudio = true;
  Digests d{{}, 0};
  for (int i = 0; i < n; i++) {
    s.audio.clear();
    s.run(1);
    for (float v : s.audio) d.audioPeak = std::max(d.audioPeak, std::fabs(v));
    d.hashes.push_back(digest(s));
  }
  return d;
}

Bytes saveState(Spec& s, const char* title = nullptr, const Bytes* thumb = nullptr) {
  ZXStateMeta meta;
  std::memset(&meta, 0, sizeof meta);
  meta.title = title;
  meta.created = 1700000000;
  if (thumb) { meta.thumb = thumb->data(); meta.thumb_len = thumb->size(); meta.thumb_format = ZX_THUMB_PNG; }
  size_t n = zx_machine_save_state(s.m, &meta, nullptr, 0);
  CHECK(n > 0);
  Bytes out(n);
  size_t got = zx_machine_save_state(s.m, &meta, out.data(), n);
  CHECK(got == n);
  return out;
}

std::pair<bool, std::string> loadState(Spec& s, const Bytes& d, unsigned flags = 0) {
  char err[256] = {0};
  int ok = zx_machine_load_state_ex(s.m, d.data(), d.size(), flags, err, 256);
  return {ok != 0, std::string(err)};
}

bool trdosAvailable() { return repo_exists("roms/trdos.rom"); }

Bytes exportTRD(Spec& s, int drive = 0) {
  ZXBeta* b = zx_machine_beta(s.m);
  size_t n = zx_beta_export_trd(b, drive, nullptr, 0);
  Bytes img(n);
  zx_beta_export_trd(b, drive, img.data(), n);
  return img;
}

Bytes makeBig() {
  Bytes p;
  for (int i = 0; i < 2400; i++) p.push_back((uint8_t)(i * 131 + (i >> 3)));
  return p;
}
const Bytes bigPayload = makeBig();
}  // namespace

TEST_SUITE_BEGIN("SaveStateTests");

TEST_CASE("testSaveLoadSaveGivesIdenticalBytes") {
  Spec a;
  a.run(120);
  Bytes s1 = saveState(a, "boot");
  Spec b;
  auto r = loadState(b, s1);
  CHECK_MESSAGE(r.first, r.second);
  CHECK_MESSAGE(saveState(b, "boot") == s1, "a restored machine saves the same file");
  CHECK(slice(s1, 0, 4) == Bytes({'Z', 'X', 'S', 'T'}));
}

TEST_CASE("testBootedMachineContinuesIdentically") {
  Spec a;
  a.run(120);
  int typed = a.type("P \"HELLO\" ENTER");
  a.run(typed - a.frame + 3);
  Bytes st = saveState(a);
  auto da = digests(a, 200);
  Spec b;
  CHECK(loadState(b, st).first);
  auto db = digests(b, 200);
  CHECK(da.hashes == db.hashes);
}

TEST_CASE("testRealTimeTapeLoadContinuesIdenticallyMidBlock") {
  auto make = []() {
    auto s = std::make_unique<Spec>();
    zx_machine_set_fast_load(s->m, 0);
    zx_machine_set_tape_sound(s->m, 1);
    s->run(100);
    CHECK(s->load(makeCodeTap("big", 40000, bigPayload), "big.tap").first);
    s->type("J \"\" CAPS+SYMBOL I ENTER");
    return s;
  };
  auto a = make();
  a->run(900);
  ZXTape* tape = zx_machine_tape(a->m);
  REQUIRE(tape != nullptr);
  CHECK_MESSAGE(zx_tape_is_playing(tape) == 1, "the tape is playing when saved");
  int blockAtSave = zx_tape_current_block(tape);
  CHECK(blockAtSave >= 1);
  Bytes st = saveState(*a);
  auto da = digests(*a, 700);
  CHECK_MESSAGE(a->bytes(40000, (int)bigPayload.size()) == bigPayload, "the load completed in the original");
  CHECK_MESSAGE(da.audioPeak > 0.01, "tape sound was audible");

  // 1. settings restored from the state
  Spec b;
  auto r = loadState(b, st, ZX_STATE_APPLY_SETTINGS);
  CHECK_MESSAGE(r.first, r.second);
  REQUIRE(zx_machine_tape(b.m) != nullptr);
  EQ(zx_tape_current_block(zx_machine_tape(b.m)), blockAtSave);
  EQ(zx_tape_is_playing(zx_machine_tape(b.m)), 1);
  auto db = digests(b, 700);
  CHECK_MESSAGE(da.hashes == db.hashes, "cycle-for-cycle identical after restore");
  CHECK(b.bytes(40000, (int)bigPayload.size()) == bigPayload);

  // 2. settings kept by the loading machine (the app's mode)
  Spec c;
  zx_machine_set_fast_load(c.m, 0); zx_machine_set_tape_sound(c.m, 1);
  CHECK(loadState(c, st).first);
  CHECK(da.hashes == digests(c, 700).hashes);

  // 3. a machine with other settings really keeps them (no silent override)
  Spec d;
  CHECK(loadState(d, st).first);
  auto dd = digests(d, 300);
  CHECK_MESSAGE(std::vector<uint64_t>(da.hashes.begin(), da.hashes.begin() + 300) != dd.hashes,
                "fast-load/tape-sound settings of the loader differ");
}

TEST_CASE("testBeeperKeepsSoundingIdentically") {
  Bytes code = {0xF3,
                0x3E, 0x10, 0xD3, 0xFE, 0x06, 100, 0x10, 0xFE,
                0xAF, 0xD3, 0xFE, 0x06, 100, 0x10, 0xFE, 0x18, 0xEF};
  Spec a;
  CHECK(a.load(makeSna(code, 2), "b.sna").first);
  a.run(37);
  Bytes st = saveState(a);
  auto da = digests(a, 150);
  CHECK_MESSAGE(da.audioPeak > 0.15, "the beeper is active");
  Spec b;
  CHECK(loadState(b, st).first);
  auto db = digests(b, 150);
  CHECK_MESSAGE(da.hashes == db.hashes, "audio samples and video identical");
  Spec c;
  zx_machine_set_audio_rate(c.m, 44100);
  CHECK(loadState(c, st).first);
  c.run(5);
  int pc = zx_machine_pc(c.m);
  CHECK_MESSAGE((pc >= 0x8000 && pc <= 0x8012), "still running the beeper loop");
}

TEST_CASE("testStateSavedWhileTRDOSReadsADisk") {
  if (!trdosAvailable()) ZX_SKIP("no TR-DOS ROM");
  Spec a(true);
  CHECK(a.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd").first);
  CHECK_MESSAGE(a.runUntil("A>", 900), a.screenDump());
  a.run(10);
  a.type("CAPS+SYMBOL SYMBOL+9 ENTER");
  bool found = false;
  for (int i = 0; i < 300; i++) {
    a.run(1);
    int drv = 0;
    if (zx_beta_activity(zx_machine_beta(a.m), &drv) != 0) { found = true; break; }
  }
  CHECK_MESSAGE(found, "caught the disk mid-command");
  EQ(zx_machine_trdos_paged(a.m), 1);
  Bytes st = saveState(a);
  auto da = digests(a, 400);
  CHECK_MESSAGE(a.screenContains("File(s)"), a.screenDump());

  Spec b(true);
  auto r = loadState(b, st);
  CHECK_MESSAGE(r.first, r.second);
  EQ(zx_beta_has_disk(zx_machine_beta(b.m), 0), 1);
  EQ(zx_machine_trdos_paged(b.m), 1);
  auto db = digests(b, 400);
  CHECK_MESSAGE(da.hashes == db.hashes, "TR-DOS and the WD1793 continue cycle-for-cycle");
  CHECK(b.screenContains("File(s)"));
  CHECK(exportTRD(a) == exportTRD(b));
}

TEST_CASE("testModifiedDiskAndTRDOSPagingSurviveAndCanBeReadBack") {
  if (!trdosAvailable()) ZX_SKIP("no TR-DOS ROM");
  Spec a(true);
  CHECK(a.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd").first);
  a.run(300);
  Bytes data(256);
  for (int i = 0; i < 256; i++) data[i] = (uint8_t)((i * 7) & 255);
  for (int i = 0; i < 256; i++) a.poke(32768 + i, data[i]);
  a.type("S \" t 1 \" CAPS+SYMBOL I 3 2 7 6 8 , 2 5 6 ENTER");
  a.run(500);
  EQ(zx_beta_is_dirty(zx_machine_beta(a.m), 0), 1);
  Bytes st = saveState(a);

  Spec b(true);
  EQ(zx_beta_has_disk(zx_machine_beta(b.m), 0), 0);
  CHECK(loadState(b, st).first);
  CHECK_MESSAGE(zx_beta_is_dirty(zx_machine_beta(b.m), 0) == 1, "unsaved changes are still flagged");
  CHECK_MESSAGE(exportTRD(a) == exportTRD(b), "modified disk contents restored");
  for (int i = 0; i < 256; i++) b.poke(40000 + i, 0);
  b.type("J \" t 1 \" CAPS+SYMBOL I 4 0 0 0 0 ENTER");
  b.run(500);
  CHECK_MESSAGE(b.bytes(40000, 256) == data, "the file written before the save loads back from the restored disk");
}

TEST_CASE("testRestoringIntoABusyMachineReplacesTapeAndDisks") {
  Spec a;
  a.run(50);
  Bytes st = saveState(a);
  Spec b;
  CHECK(b.load(makeCodeTap("x", 40000, {1, 2, 3}), "x.tap").first);
  CHECK(zx_machine_tape(b.m) != nullptr);
  CHECK(loadState(b, st).first);
  CHECK_MESSAGE(zx_machine_tape(b.m) == nullptr, "the tape in the state (none) replaces the current one");
}

TEST_CASE("testLoadFileByExtensionAndZ80ExportOfARestoredState") {
  Spec a;
  a.run(100);
  a.type("P \"ZX\" ENTER");
  a.run(30);
  Bytes st = saveState(a);
  Spec b;
  auto r = b.load(st, "game.zxstate");
  CHECK_MESSAGE(r.first, r.second);
  CHECK(b.bytes(0x4000, 0xC000) == a.bytes(0x4000, 0xC000));
  size_t n = zx_machine_save_z80(b.m, nullptr, 0);
  Bytes z(n);
  n = zx_machine_save_z80(b.m, z.data(), z.size());
  EQ(n, z.size());
  Spec c;
  CHECK(c.load(z, "x.z80").first);
  CHECK(c.bytes(0x4000, 0xC000) == a.bytes(0x4000, 0xC000));
}

TEST_CASE("testInfoTitleThumbnailAndDescription") {
  Spec a;
  a.run(33);
  Bytes png = {0x89, 0x50, 0x4E, 0x47, 1, 2, 3, 4, 5};
  const char* titleStr = "Exolon \xE2\x80\x94 level 2";
  Bytes st = saveState(a, titleStr, &png);
  ZXStateInfo info;
  std::memset(&info, 0, sizeof info);
  char err[128] = {0};
  EQ(zx_state_read_info(st.data(), st.size(), &info, err, 128), 1);
  EQ(info.version, 1);
  EQ(info.created, 1700000000);
  EQ(info.frames, 33);
  EQ(info.has_tape, 0);
  EQ(info.drive_mask, 0);
  EQ(info.thumb_format, ZX_THUMB_PNG);
  CHECK(Bytes(info.thumb, info.thumb + info.thumb_len) == png);
  CHECK(std::string(info.title, info.title_len) == titleStr);
  Spec fresh;
  CHECK(loadState(fresh, st).first);
}

TEST_CASE("testCorruptTruncatedAndForeignFilesAreRejectedAndLeaveTheMachineAlone") {
  Spec a;
  a.run(60);
  Bytes st = saveState(a);
  Spec b;
  b.run(10);
  Bytes before = b.bytes(0x4000, 0xC000);
  uint64_t frames = zx_machine_frame_count(b.m);
  std::vector<Bytes> bad;
  bad.push_back(slice(st, 0, st.size() - 5));
  Bytes flipped = st; flipped[st.size() / 2] ^= 0x40; bad.push_back(flipped);
  Bytes newer = st; newer[4] = 99; bad.push_back(newer);
  std::string ns = "not a state";
  bad.push_back(Bytes(ns.begin(), ns.end()));
  bad.push_back(Bytes());
  for (size_t i = 0; i < bad.size(); i++) {
    auto r = loadState(b, bad[i]);
    CHECK_MESSAGE(!r.first, "case " << i);
    CHECK_MESSAGE(!r.second.empty(), "case " << i << " explains itself");
  }
  CHECK(b.bytes(0x4000, 0xC000) == before);
  EQ(zx_machine_frame_count(b.m), frames);
  CHECK_MESSAGE(loadState(b, st).first, "and the good file still loads");
}

TEST_CASE("testStateInsideTRDOSNeedsTheTRDOSROM") {
  if (!trdosAvailable()) ZX_SKIP("no TR-DOS ROM");
  Spec a(true);
  CHECK(a.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd").first);
  a.run(100);
  zx_machine_reset_trdos(a.m);
  a.run(30);
  EQ(zx_machine_trdos_paged(a.m), 1);
  Bytes st = saveState(a);
  Spec plain;
  auto r = loadState(plain, st);
  CHECK_FALSE(r.first);
  CHECK_MESSAGE(r.second.find("TR-DOS") != std::string::npos, r.second);
}

TEST_CASE("testRLEHandlesIncompressibleAndSparseData") {
  Spec a;
  uint32_t x = 12345;
  for (int addr = 0x4000; addr < 0x10000; addr++) { x = x * 1664525u + 1013904223u; a.poke(addr, (uint8_t)(x >> 24)); }
  Bytes st = saveState(a);
  Spec b;
  CHECK(loadState(b, st).first);
  CHECK(b.bytes(0x5B00, 0xA500) == a.bytes(0x5B00, 0xA500));
  for (int addr = 0x4000; addr < 0x10000; addr++) a.poke(addr, 0);
  Bytes st2 = saveState(a);
  CHECK_MESSAGE(st2.size() < 20000, "sparse states are small");
  CHECK(loadState(b, st2).first);
  CHECK(b.bytes(0x5B00, 100) == Bytes(100, 0));
}

TEST_SUITE_END();
