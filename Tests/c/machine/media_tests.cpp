// Port of Tests/ZXMachineTests/MediaTests.swift
#include <cmath>
#include <memory>
#include "fixtures.h"
#include "harness.h"
using namespace zxt;

#define EQ(a, b) CHECK((long long)(a) == (long long)(b))

namespace {
Bytes wavFile(const std::vector<float>& samples, int rate) {
  Bytes d;
  auto u32 = [&](int v) { for (int i = 0; i < 4; i++) d.push_back((uint8_t)((v >> (8 * i)) & 255)); };
  auto u16 = [&](int v) { for (int i = 0; i < 2; i++) d.push_back((uint8_t)((v >> (8 * i)) & 255)); };
  auto str = [&](const char* s) { while (*s) d.push_back((uint8_t)*s++); };
  str("RIFF"); u32(36 + (int)samples.size() * 2); str("WAVEfmt ");
  u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
  str("data"); u32((int)samples.size() * 2);
  for (float s : samples) u16((int)(int16_t)(std::max(-1.0f, std::min(1.0f, s)) * 30000) & 0xFFFF);
  return d;
}

Bytes makePayload() {
  Bytes p;
  for (int i = 0; i < 150; i++) p.push_back((uint8_t)(i * 37 + 11));
  return p;
}
const Bytes payload = makePayload();

std::unique_ptr<Spec> loadCodeTap(const Bytes& tap, bool fast, int frames, const char* name = "t.tap") {
  auto s = std::make_unique<Spec>();
  zx_machine_set_fast_load(s->m, fast ? 1 : 0);
  s->run(100);
  CHECK(s->load(tap, name).first);
  s->type("J \"\" CAPS+SYMBOL I ENTER");
  s->run(frames);
  return s;
}

bool trdosAvailable() { return repo_exists("roms/trdos.rom"); }

int distinctScreenBytes(Spec& s) {
  std::set<uint8_t> v;
  for (int i = 0; i < 6144; i++) v.insert(s.peek(0x4000 + i));
  return (int)v.size();
}
}  // namespace

// ---------------------------------------------------------------- TapeLoadingTests
TEST_SUITE_BEGIN("TapeLoadingTests");

TEST_CASE("testFastLoadCodeBlock") {
  auto s = loadCodeTap(makeCodeTap("test", 40000, payload), true, 250);
  CHECK(s->bytes(40000, (int)payload.size()) == payload);
  CHECK_MESSAGE(s->screenContains("0 OK"), s->screenDump());
  EQ(zx_tape_is_playing(zx_machine_tape(s->m)), 0);
  EQ(zx_tape_at_end(zx_machine_tape(s->m)), 1);
}

TEST_CASE("testFastLoadChecksumErrorReportsTapeLoadingError") {
  Bytes tap = makeCodeTap("test", 40000, payload);
  tap.back() ^= 0x55;
  auto s = loadCodeTap(tap, true, 250);
  CHECK_MESSAGE(s->screenContains("R Tape loading error"), s->screenDump());
}

TEST_CASE("testRealTimeLoadWithAutoTape") {
  auto s = loadCodeTap(makeCodeTap("test", 40000, payload), false, 900);
  CHECK(s->bytes(40000, (int)payload.size()) == payload);
  CHECK_MESSAGE(s->screenContains("0 OK"), s->screenDump());
}

TEST_CASE("testRealTimeLoadWithoutAutoTapeNeedsPlay") {
  Spec s;
  zx_machine_set_fast_load(s.m, 0); zx_machine_set_auto_tape(s.m, 0);
  s.run(100);
  CHECK(s.load(makeCodeTap("test", 40000, payload), "t.tap").first);
  s.type("J \"\" CAPS+SYMBOL I ENTER");
  s.run(300);
  EQ(zx_tape_is_playing(zx_machine_tape(s.m)), 0);
  CHECK(s.bytes(40000, 10) != slice(payload, 0, 10));
  zx_tape_play(zx_machine_tape(s.m));
  s.run(900);
  CHECK(s.bytes(40000, (int)payload.size()) == payload);
}

TEST_CASE("testBorderStripesDuringRealTimeLoad") {
  Spec s;
  zx_machine_set_fast_load(s.m, 0);
  s.run(100);
  CHECK(s.load(makeCodeTap("test", 40000, payload), "t.tap").first);
  s.type("J \"\" CAPS+SYMBOL I ENTER");
  s.run(200);
  std::set<uint8_t> colours;
  for (int y = 0; y < 48; y++) colours.insert(s.px(10, y));
  CHECK(colours.count(2));
  CHECK(colours.count(5));
  int changes = 0;
  for (int y = 1; y < 48; y++) if (s.px(10, y) != s.px(10, y - 1)) changes++;
  CHECK(changes >= 4);
}

TEST_CASE("testWavFromRecordedTapeSound") {
  Spec a;
  zx_machine_set_fast_load(a.m, 0);
  zx_machine_set_tape_sound(a.m, 1);
  a.recordAudio = true;
  a.run(100);
  CHECK(a.load(makeCodeTap("test", 40000, payload), "t.tap").first);
  a.type("J \"\" CAPS+SYMBOL I ENTER");
  a.run(900);
  CHECK(a.bytes(40000, (int)payload.size()) == payload);
  Bytes wav = wavFile(a.audio, 48000);

  Spec b;
  zx_machine_set_fast_load(b.m, 0);
  b.run(100);
  auto r = b.load(wav, "recorded.WAV");
  CHECK_MESSAGE(r.first, r.second);
  EQ(zx_tape_format(zx_machine_tape(b.m)), ZX_TAPE_WAV);
  b.type("J \"\" CAPS+SYMBOL I ENTER");
  b.run(1000);
  CHECK(b.bytes(40000, (int)payload.size()) == payload);
}

TEST_CASE("testTapeSoundOffByDefaultIsSilentDuringLoad") {
  Spec s;
  zx_machine_set_fast_load(s.m, 0);
  s.recordAudio = true;
  s.run(100);
  CHECK(s.load(makeCodeTap("test", 40000, payload), "t.tap").first);
  s.type("J \"\" CAPS+SYMBOL I ENTER");
  s.run(300);
  float mx = 0;
  size_t n = s.audio.size();
  for (size_t i = n > 20000 ? n - 20000 : 0; i < n; i++) mx = std::max(mx, std::fabs(s.audio[i]));
  CHECK(mx < 0.01);
}

TEST_SUITE_END();

// ---------------------------------------------------------------- ZipTests
TEST_SUITE_BEGIN("ZipTests");

TEST_CASE("testDeflatedZipWithTap") {
  Spec s;
  auto r = s.load(base64_decode(fixtureDeflateZip), "Demo.TAP.ZIP");
  CHECK_MESSAGE(r.first, r.second);
  ZXTape* t = zx_machine_tape(s.m);
  CHECK(t != nullptr);
  if (!t) return;
  EQ(zx_tape_block_count(t), 4);
  EQ(zx_tape_format(t), ZX_TAPE_TAP);
}

TEST_CASE("testStoredZipPicksBestType") {
  Spec s;
  auto r = s.load(base64_decode(fixtureStoredZip), "x.zip");
  CHECK_MESSAGE(r.first, "tap is preferred over the (invalid) sna: " << r.second);
  CHECK(zx_machine_tape(s.m) != nullptr);
}

TEST_CASE("testZipWithoutMediaAndGarbage") {
  Spec s;
  auto r = s.load(base64_decode(fixtureNoMediaZip), "x.zip");
  CHECK_FALSE(r.first);
  CHECK_MESSAGE(r.second.find("No supported file") != std::string::npos, r.second);
  auto g = s.load(Bytes(100, 7), "x.zip");
  CHECK_FALSE(g.first);
  CHECK_MESSAGE(g.second.find("ZIP") != std::string::npos, g.second);
  CHECK_FALSE(s.load({1, 2, 3}, "x.xyz").first);
}

TEST_CASE("testZippedTapeLoadsAndRuns") {
  Spec s;
  s.run(100);
  CHECK(s.load(base64_decode(fixtureDeflateZip), "demo.tap.zip").first);
  s.type("J \"\" ENTER");
  s.run(500);
  CHECK_MESSAGE(s.screenContains("COLOR MESH 256B"), s.screenDump());
}

TEST_CASE("testAutoLoadTypesLoadOnTapeOpen") {
  Spec s;
  s.run(100);
  zx_machine_set_auto_load(s.m, 1);
  CHECK(s.load(base64_decode(fixtureDeflateZip), "demo.tap.zip").first);
  s.run(500);
  CHECK_MESSAGE(s.screenContains("COLOR MESH 256B"), s.screenDump());
}

TEST_CASE("testAutoLoadOffOnlyInsertsTape") {
  Spec s;
  s.run(100);
  CHECK(s.load(base64_decode(fixtureDeflateZip), "demo.tap.zip").first);
  s.run(300);
  CHECK_MESSAGE(s.screenContains("1982 Sinclair Research Ltd"), s.screenDump());
  CHECK_FALSE(s.screenContains("COLOR MESH 256B"));
}

TEST_CASE("testGamesFolderZipsIfPresent") {
  if (!repo_exists("games/Exolon.tap.zip")) ZX_SKIP("games/ not present");
  Spec s;
  s.run(100);
  CHECK(s.loadFile("games/Exolon.tap.zip").first);
  s.type("J \"\" ENTER");
  s.run(900);
  CHECK_MESSAGE(distinctScreenBytes(s) > 20, "the loading screen is on display");
  Spec t;
  auto r = t.loadFile("games/Exolon(ErbeSoftwareS.A.).tzx.zip");
  CHECK_MESSAGE(r.first, r.second);
  EQ(zx_tape_format(zx_machine_tape(t.m)), ZX_TAPE_TZX);
}

TEST_SUITE_END();

// ---------------------------------------------------------------- MachineTimingSuiteTests
TEST_CASE("MachineTimingSuiteTests: testTimingSuite48K") {
  Spec s;
  CHECK(s.loadFile("testdata/tests/timing_tests_48k_v1.0.z80").first);
  s.type("ENTER", 250);
  std::set<std::string> results;
  bool finished = false;
  int frames = 0;
  while (frames < 9000 && !finished) {
    s.run(8); frames += 8;
    for (auto& l : s.screenText()) {
      if (l.rfind("R=", 0) == 0 && (l.find("Pass") != std::string::npos || l.find("Fail") != std::string::npos)) {
        size_t a = l.find_first_not_of(' '), b = l.find_last_not_of(' ');
        results.insert(l.substr(a, b - a + 1));
      }
      if (l.find("Press any Key") != std::string::npos) finished = true;
    }
  }
  CHECK_MESSAGE(finished, "suite did not complete");
  std::string failed;
  int pass = 0;
  for (auto& r : results) {
    if (r.find("Fail") != std::string::npos) failed += r + "; ";
    if (r.find("Pass") != std::string::npos) pass++;
  }
  CHECK_MESSAGE(failed.empty(), "failed: " << failed);
  CHECK_MESSAGE(pass > 60, results.size() << " distinct results");
}

// ---------------------------------------------------------------- TRDOSTests
TEST_SUITE_BEGIN("TRDOSTests");

TEST_CASE("testResetIntoTRDOSAndCatalogue") {
  if (!trdosAvailable()) ZX_SKIP("no TR-DOS ROM");
  Spec s(true);
  EQ(zx_machine_has_trdos(s.m), 1);
  zx_machine_set_auto_trdos(s.m, 0);
  auto r = s.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd");
  CHECK_MESSAGE(r.first, r.second);
  EQ(zx_machine_trdos_paged(s.m), 0);
  zx_machine_reset_trdos(s.m);
  EQ(zx_machine_trdos_paged(s.m), 1);
  CHECK(s.runUntil("TR-DOS Ver 5.03", 200));
  CHECK_MESSAGE(s.runUntil("A>", 400), s.screenDump());
  s.type("CAPS+SYMBOL SYMBOL+9 ENTER");
  s.run(120);
  CHECK_MESSAGE(s.screenContains("TRDN073b"), s.screenDump());
  CHECK(s.screenContains("File(s)"));
}

TEST_CASE("testInsertingDiskBootsTRDOSAutomaticallyAndCanBeDisabled") {
  if (!trdosAvailable()) ZX_SKIP("no TR-DOS ROM");
  Spec a(true);
  a.run(100);
  CHECK(a.loadFile("testdata/trd/RED_SECT.TRD").first);
  a.run(100);
  CHECK(a.screenContains("TR-DOS Ver 5.03"));
  Spec b(true);
  zx_machine_set_auto_trdos(b.m, 0);
  b.run(100);
  CHECK(b.loadFile("testdata/trd/RED_SECT.TRD").first);
  b.run(20);
  CHECK_FALSE(b.screenContains("TR-DOS Ver 5.03"));
  EQ(zx_beta_has_disk(zx_machine_beta(b.m), 0), 1);
}

TEST_CASE("testRunBootFileStartsRedSectorDemo") {
  if (!trdosAvailable()) ZX_SKIP("no TR-DOS ROM");
  Spec s(true);
  CHECK(s.loadFile("testdata/trd/RED_SECT.TRD").first);
  s.run(300);
  s.type("R ENTER");
  s.run(1500);
  CHECK(distinctScreenBytes(s) > 10);
  CHECK_FALSE(s.screenContains("A>"));
}

TEST_CASE("testDiskWriteAndReadBack") {
  if (!trdosAvailable()) ZX_SKIP("no TR-DOS ROM");
  Spec s(true);
  CHECK(s.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd").first);
  s.run(300);
  Bytes data(256);
  for (int i = 0; i < 256; i++) data[i] = (uint8_t)i;
  for (int i = 0; i < 256; i++) s.poke(32768 + i, data[i]);
  s.type("S \" t 1 \" CAPS+SYMBOL I 3 2 7 6 8 , 2 5 6 ENTER");
  s.run(500);
  EQ(zx_beta_is_dirty(zx_machine_beta(s.m), 0), 1);
  for (int i = 0; i < 256; i++) s.poke(40000 + i, 0);
  s.type("J \" t 1 \" CAPS+SYMBOL I 4 0 0 0 0 ENTER");
  s.run(500);
  CHECK(s.bytes(40000, 256) == data);
  s.type("CAPS+SYMBOL SYMBOL+9 ENTER");
  s.run(150);
  CHECK_MESSAGE(s.screenContains("t1"), s.screenDump());
  ZXBeta* b = zx_machine_beta(s.m);
  size_t n = zx_beta_export_trd(b, 0, nullptr, 0);
  Bytes img(n);
  zx_beta_export_trd(b, 0, img.data(), n);
  bool found = false;
  for (size_t i = 0; i < img.size() && !found; i++)
    if (i + 256 <= img.size() && img[i] == 0 && img[i + 1] == 1 && std::equal(data.begin(), data.end(), img.begin() + i)) found = true;
  CHECK_MESSAGE(found, "written sector found in the exported image");
}

TEST_SUITE_END();

// ---------------------------------------------------------------- SlowTests (ZXSLOW=1)
namespace {
void runSuite(const char* path, const char* key, const char* expect, int maxFrames = 80000) {
  if (!slow_tests()) ZX_SKIP("set ZXSLOW=1");
  Spec s;
  CHECK(s.loadFile(path).first);
  s.run(100);
  s.type("J \"\" ENTER");
  s.run(60);
  if (key) s.type(key, 400);
  int frames = 0, lastKey = -1;
  while (frames < maxFrames) {
    s.run(10); frames += 10;
    auto t = s.screenText();
    if (join(t).find(expect) != std::string::npos) return;
    if (t[23].find("scroll?") != std::string::npos && frames - lastKey > 20) {
      lastKey = frames;
      zx_machine_key(s.m, 5, 4, 1); s.run(4); frames += 4; zx_machine_key(s.m, 5, 4, 0);
    }
  }
  FAIL_CHECK("did not reach '" << expect << "':\n" << s.screenDump());
}
}  // namespace

TEST_SUITE_BEGIN("SlowTests");
TEST_CASE("testZ80Full") { runSuite("testdata/tests/z80test-1.2a/z80full.tap", nullptr, "Result: all tests passed"); }
TEST_CASE("testZ80Doc") { runSuite("testdata/tests/z80test-1.2a/z80doc.tap", nullptr, "Result: all tests passed"); }
TEST_CASE("testZ80Flags") { runSuite("testdata/tests/z80test-1.2a/z80flags.tap", nullptr, "Result: all tests passed"); }
TEST_CASE("testZ80DocFlags") { runSuite("testdata/tests/z80test-1.2a/z80docflags.tap", nullptr, "Result: all tests passed"); }
TEST_CASE("testZ80Ccf") { runSuite("testdata/tests/z80test-1.2a/z80ccf.tap", nullptr, "Result: all tests passed"); }
TEST_CASE("testZ80Memptr") { runSuite("testdata/tests/z80test-1.2a/z80memptr.tap", nullptr, "Result: all tests passed"); }
TEST_CASE("testWoodmassFlags") { runSuite("testdata/tests/z80tests-woodmass.tap", "1", "All tests finished"); }
TEST_CASE("testWoodmassMemptr") { runSuite("testdata/tests/z80tests-woodmass.tap", "2", "All tests finished"); }

// Real-time (fast load off) load of a real game with auto tape: ~4 minutes of emulated time.
TEST_CASE("testExolonRealTimeLoad") {
  if (!slow_tests()) ZX_SKIP("set ZXSLOW=1");
  if (!repo_exists("games/Exolon.tap.zip")) ZX_SKIP("games/ not present");
  Spec s;
  zx_machine_set_fast_load(s.m, 0);
  s.run(100);
  CHECK(s.loadFile("games/Exolon.tap.zip").first);
  s.type("J \"\" ENTER");
  int frames = 0;
  while (frames < 30000 && (zx_tape_at_end(zx_machine_tape(s.m)) == 0 || frames < 12000)) { s.run(100); frames += 100; }
  s.run(500);
  EQ(zx_tape_at_end(zx_machine_tape(s.m)), 1);
  CHECK(distinctScreenBytes(s) > 100);
}
TEST_SUITE_END();
