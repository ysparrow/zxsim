// Port of Tests/ZXMachineTests/TapeRecordTests.swift
#include <memory>
#include "harness.h"
using namespace zxt;

#define EQ(a, b) CHECK((long long)(a) == (long long)(b))

namespace {

/// Splits a .tap into its blocks (flag + data + checksum).
std::vector<Bytes> tapBlocks(const Bytes& tap) {
  std::vector<Bytes> out;
  size_t p = 0;
  while (p + 2 <= tap.size()) {
    size_t l = tap[p] | (size_t)tap[p + 1] << 8;
    if (p + 2 + l > tap.size()) break;
    out.push_back(slice(tap, p + 2, p + 2 + l));
    p += 2 + l;
  }
  return out;
}

struct TzxStd { int pause; Bytes data; };
std::vector<TzxStd> tzxStdBlocks(const Bytes& tzx) {
  const Bytes magic = {'Z', 'X', 'T', 'a', 'p', 'e', '!', 0x1A};
  CHECK(slice(tzx, 0, std::min<size_t>(8, tzx.size())) == magic);
  std::vector<TzxStd> out;
  size_t p = 10;
  while (p < tzx.size()) {
    CHECK_MESSAGE(tzx[p] == 0x10, "block at " << p);
    if (tzx[p] != 0x10) break;
    int pause = tzx[p + 1] | tzx[p + 2] << 8;
    size_t l = tzx[p + 3] | (size_t)tzx[p + 4] << 8;
    out.push_back({pause, slice(tzx, p + 5, p + 5 + l)});
    p += 5 + l;
  }
  return out;
}

const Bytes programBytes = {0x00, 0x0A, 0x06, 0x00, 0xF5, 0x22, 0x48, 0x49, 0x22, 0x0D,
                            0x00, 0x14, 0x09, 0x00, 0xE7, 0x32, 0x0E, 0, 0, 2, 0, 0, 0x0D};
Bytes mk(int n, int (*f)(int)) { Bytes b; for (int i = 0; i < n; i++) b.push_back((uint8_t)f(i)); return b; }
const Bytes codeBytes = mk(100, [](int i) { return i * 53 + 7; });
const Bytes screenBitmap = mk(4096, [](int i) { return (i * 31) ^ (i >> 5); });
const Bytes screenAttrs = mk(512, [](int i) { return (i * 5 + 1) & 0x7F; });

Bytes nameField(const std::string& n) { Bytes b(n.begin(), n.end()); while (b.size() < 10) b.push_back(32); return b; }

Bytes blk(uint8_t flag, const Bytes& payload) {
  Bytes b{flag};
  b.insert(b.end(), payload.begin(), payload.end());
  uint8_t x = 0;
  for (uint8_t v : b) x ^= v;
  b.push_back(x);
  return b;
}

std::vector<Bytes> expectedBlocks(const Bytes& screen) {
  Bytes h0{0}; h0 = cat(h0, nameField("test")); h0 = cat(h0, le16((int)programBytes.size()));
  h0 = cat(h0, le16(32768)); h0 = cat(h0, le16((int)programBytes.size()));
  Bytes h1{3}; h1 = cat(h1, nameField("scr")); h1 = cat(h1, le16(6912)); h1 = cat(h1, le16(16384)); h1 = cat(h1, le16(32768));
  Bytes h2{3}; h2 = cat(h2, nameField("code")); h2 = cat(h2, le16(100)); h2 = cat(h2, le16(32768)); h2 = cat(h2, le16(32768));
  return {blk(0, h0), blk(0xFF, programBytes), blk(0, h1), blk(0xFF, screen), blk(0, h2), blk(0xFF, codeBytes)};
}

const char* saveScreen = "\"scr\" CAPS+SYMBOL SYMBOL+K";
const char* saveCode = "\"code\" CAPS+SYMBOL I 32768 , 100";

std::unique_ptr<Spec> saveSession(bool fast, bool autoRecord = true) {
  auto s = std::make_unique<Spec>();
  zx_machine_set_fast_save(s->m, fast ? 1 : 0);
  zx_machine_set_auto_record(s->m, autoRecord ? 1 : 0);
  s->run(120);
  s->typeAndRun("10 P \" CAPS+H CAPS+I \" ENTER");
  s->typeAndRun("20 B 2 ENTER");
  s->save("\"test\"");
  s->poke(0x4000, screenBitmap);
  s->poke(0x5800, screenAttrs);
  s->poke(32768, codeBytes);
  s->save(saveScreen);
  s->save(saveCode);
  return s;
}

Bytes screenDataSaved(const Bytes& block) {
  return cat(slice(block, 1, 1 + 4096), slice(block, 1 + 6144, 1 + 6144 + 512));
}

int progLen(Spec& f, int& prog) {
  prog = f.peek(23635) | f.peek(23636) << 8;
  int vars = f.peek(23627) | f.peek(23628) << 8;
  return vars - prog;
}

}  // namespace

TEST_SUITE_BEGIN("TapeRecordTests");

TEST_CASE("testFastSaveRecordsHeaderAndDataBlocks") {
  auto s = saveSession(true);
  EQ(s->recordedCount(), 6);
  std::vector<std::string> descs, want = {"Standard: Program: test", "Standard: data 23 bytes",
                                          "Standard: Bytes: scr", "Standard: data 6912 bytes",
                                          "Standard: Bytes: code", "Standard: data 100 bytes"};
  for (int i = 0; i < 6; i++) descs.push_back(s->recordedDesc(i));
  CHECK(descs == want);
  auto blocks = tapBlocks(s->exportRecorded(ZX_TAPE_TAP).first);
  REQUIRE(blocks.size() == 6);
  auto exp = expectedBlocks(slice(blocks[3], 1, 6913));
  for (int i : {0, 1, 4, 5}) CHECK_MESSAGE(blocks[i] == exp[i], "block " << i);
  CHECK(slice(blocks[2], 0, 16) == slice(exp[2], 0, 16));
  CHECK(screenDataSaved(blocks[3]) == cat(screenBitmap, screenAttrs));
  for (auto& b : blocks) { uint8_t x = 0; for (uint8_t v : b) x ^= v; CHECK_MESSAGE(x == 0, "checksum"); }
  EQ(zx_machine_recorded_unsaved(s->m), 6);
  zx_machine_recorded_mark_saved(s->m);
  EQ(zx_machine_recorded_unsaved(s->m), 0);
}

TEST_CASE("testRealTimeSaveGivesTheSameBlocksAsFastSave") {
  auto fast = saveSession(true);
  auto slow = saveSession(false);
  EQ(slow->recordedCount(), 6);
  for (int i = 0; i < 6; i++) CHECK(slow->recordedDesc(i) == fast->recordedDesc(i));
  auto a = tapBlocks(fast->exportRecorded(ZX_TAPE_TAP).first), b = tapBlocks(slow->exportRecorded(ZX_TAPE_TAP).first);
  REQUIRE(a.size() == b.size());
  for (size_t i = 0; i < a.size(); i++) {
    if (i == 3) CHECK(screenDataSaved(a[i]) == screenDataSaved(b[i]));
    else CHECK_MESSAGE(a[i] == b[i], "block " << i);
  }
  auto tzx = tzxStdBlocks(slow->exportRecorded(ZX_TAPE_TZX).first);
  REQUIRE(tzx.size() == 6);
  for (int i : {0, 2, 4}) CHECK_MESSAGE((tzx[i].pause >= 900 && tzx[i].pause <= 1300), "pause after header " << i << ": " << tzx[i].pause << " ms");
  CHECK_MESSAGE(tzx[5].pause == 1000, "the last block has the default pause");
}

TEST_CASE("testRealTimeSaveNeedsNoArming_andCanBeSwitchedOff") {
  auto off = saveSession(false, false);
  CHECK_MESSAGE(off->recordedCount() == 0, "not armed and auto-record off: nothing is recorded");
  EQ(zx_machine_tape_recording(off->m), 0);
  Spec on;
  EQ(zx_machine_tape_recording(on.m), 0);
}

TEST_CASE("testSavedTapAndTzxLoadIntoAFreshMachine") {
  auto s = saveSession(true);
  for (auto [fmt, name] : {std::make_pair(ZX_TAPE_TAP, "saved.tap"), std::make_pair(ZX_TAPE_TZX, "saved.tzx")}) {
    INFO("file " << name);
    Bytes file = s->exportRecorded(fmt).first;
    Spec f;
    f.run(120);
    CHECK(f.load(file, name).first);
    f.typeAndRun("J \"\" ENTER", 60);
    CHECK_MESSAGE(f.screenContains("0 OK"), name << "\n" << f.screenDump());
    int prog;
    int len = progLen(f, prog);
    CHECK_MESSAGE(f.bytes(prog, len) == programBytes, name);
    f.typeAndRun("R ENTER", 30);
    CHECK_MESSAGE(f.screenContains("HI"), name << "\n" << f.screenDump());
    EQ(zx_machine_border(f.m), 2);
    f.typeAndRun("J \"\" CAPS+SYMBOL SYMBOL+K ENTER", 60);
    CHECK_MESSAGE(f.bytes(0x4000, 4096) == screenBitmap, name);
    CHECK_MESSAGE(f.bytes(0x5800, 512) == screenAttrs, name);
    f.typeAndRun("J \"\" CAPS+SYMBOL I ENTER", 60);
    CHECK_MESSAGE(f.bytes(32768, 100) == codeBytes, name);
    CHECK_MESSAGE(f.screenContains("0 OK"), name);
  }
}

TEST_CASE("testRealTimeRecordingReloadsInRealTime") {
  auto s = saveSession(false);
  Bytes file = s->exportRecorded(ZX_TAPE_TZX).first;
  Spec f;
  zx_machine_set_fast_load(f.m, 0);
  f.run(120);
  CHECK(f.load(file, "rt.tzx").first);
  f.typeAndRun("J \"\" ENTER", 0);
  f.run(1500);
  int prog;
  int len = progLen(f, prog);
  CHECK(f.bytes(prog, len) == programBytes);
}

TEST_CASE("testInsertRecordedTapeLoadsInTheSameMachine") {
  auto s = saveSession(true);
  s->typeAndRun("A ENTER", 100);
  CHECK_MESSAGE(s->bytes(s->peek(23635) | s->peek(23636) << 8, 1) == Bytes({0x80}), "no program");
  CHECK(zx_machine_tape(s->m) == nullptr);
  char err[256] = {0};
  CHECK_MESSAGE(zx_machine_insert_recorded_tape(s->m, err, 256) == 1, err);
  REQUIRE(zx_machine_tape(s->m) != nullptr);
  EQ(zx_tape_block_count(zx_machine_tape(s->m)), 6);
  EQ(zx_tape_is_playing(zx_machine_tape(s->m)), 0);
  s->typeAndRun("J \"\" ENTER", 60);
  s->typeAndRun("R ENTER", 30);
  CHECK_MESSAGE(s->screenContains("HI"), s->screenDump());
  CHECK_MESSAGE(s->recordedCount() == 6, "the recorder keeps its blocks");
}

TEST_CASE("testFastSaveLeavesTheRegistersTheRomDoes") {
  Bytes code = {
      0xDD, 0x21, 0x00, 0x90, 0x11, 0x0A, 0x00, 0x3E, 0xFF, 0xCD, 0xC2, 0x04,
      0xDD, 0x22, 0x00, 0x91, 0xED, 0x53, 0x02, 0x91, 0x22, 0x04, 0x91, 0xED, 0x43, 0x06, 0x91,
      0xF5, 0xE1, 0x22, 0x08, 0x91, 0x08, 0xF5, 0xE1, 0x08, 0x22, 0x0A, 0x91,
      0x3E, 0x01, 0x32, 0x0C, 0x91, 0xC9,
  };
  std::vector<Bytes> results;
  for (bool fast : {true, false}) {
    Spec s;
    zx_machine_set_fast_save(s.m, fast ? 1 : 0);
    s.run(120);
    s.poke(32768, code);
    Bytes ten;
    for (int i = 0; i < 10; i++) ten.push_back((uint8_t)i);
    s.poke(0x9000, ten);
    s.typeAndRun("T CAPS+SYMBOL L 32768 ENTER", 0);
    int n = 0;
    while (s.peek(0x910C) != 1 && n < 3000) { s.run(5); n += 5; }
    CHECK_MESSAGE(s.peek(0x910C) == 1, "fast=" << fast << ": the call returned");
    results.push_back(s.bytes(0x9100, 12));
    s.run(30);
    EQ(s.recordedCount(), 1);
    uint8_t x = 0xFF;
    for (uint8_t v : ten) x ^= v;
    Bytes want = cat(cat(Bytes{0xFF}, ten), Bytes{x});
    auto blocks = tapBlocks(s.exportRecorded(ZX_TAPE_TAP).first);
    CHECK_MESSAGE((!blocks.empty() && blocks[0] == want), "fast=" << fast);
  }
  CHECK_MESSAGE(results[0] == results[1], "registers after SA-BYTES: trap vs ROM differ");
}

TEST_CASE("testResetKeepsRecordedBlocksAndClearEmptiesThem") {
  auto s = saveSession(true);
  zx_machine_reset(s->m);
  EQ(s->recordedCount(), 6);
  zx_machine_clear_recorded(s->m);
  EQ(s->recordedCount(), 0);
  EQ(zx_machine_recorded_unsaved(s->m), 0);
  CHECK(s->exportRecorded(ZX_TAPE_TAP).second.find("nothing") != std::string::npos);
  char err[64] = {0};
  EQ(zx_machine_insert_recorded_tape(s->m, err, 64), 0);
}

TEST_CASE("testInsertTapeWithoutReset") {
  Spec s;
  s.run(120);
  s.typeAndRun("10 P \"X\" ENTER");
  char err[64] = {0};
  Bytes tap = makeCodeTap("x", 40000, {1, 2, 3});
  EQ(zx_machine_insert_tape(s.m, tap.data(), tap.size(), ZX_TAPE_AUTO, err, 64), 1);
  EQ(zx_tape_block_count(zx_machine_tape(s.m)), 2);
  s.run(5);
  CHECK_MESSAGE(s.screenContains("PRINT \"x\""), "the machine was not reset\n" << s.screenDump());
  EQ(zx_machine_insert_tape(s.m, tap.data(), 3, ZX_TAPE_TZX, err, 64), 0);
}

TEST_SUITE_END();

// ---------------------------------------------------------------------------
namespace {
struct Pulses { std::vector<uint32_t> pulses; std::vector<int> pauses; };
Pulses tzxPulses(const Bytes& tzx) {
  Pulses r;
  size_t p = 10;
  while (p < tzx.size()) {
    switch (tzx[p]) {
      case 0x12: {
        uint32_t len = tzx[p + 1] | (uint32_t)tzx[p + 2] << 8;
        int n = tzx[p + 3] | tzx[p + 4] << 8;
        for (int i = 0; i < n; i++) r.pulses.push_back(len);
        p += 5;
        break;
      }
      case 0x13: {
        int n = tzx[p + 1];
        for (int i = 0; i < n; i++) r.pulses.push_back(tzx[p + 2 + 2 * i] | (uint32_t)tzx[p + 3 + 2 * i] << 8);
        p += 2 + 2 * n;
        break;
      }
      case 0x20: r.pauses.push_back(tzx[p + 1] | tzx[p + 2] << 8); p += 3; break;
      default: FAIL_CHECK("unexpected block " << (int)tzx[p]); return r;
    }
  }
  return r;
}

/// One pulse lasts 13*b + 60 T.
Bytes pulseCode(int count) {
  Bytes c = {0xF3};
  c = cat(c, {0x21, 0x00, 0x90, 0x11}); c = cat(c, le16(count)); c = cat(c, {0x0E, 0x00});
  int loop = (int)c.size();
  c = cat(c, {0x79, 0xEE, 0x08, 0x4F, 0xD3, 0xFE, 0x46, 0x23, 0x10, 0xFE, 0x1B, 0x7A, 0xB3});
  c = cat(c, {0x20, (uint8_t)(loop - ((int)c.size() + 2))});
  c = cat(c, {0xAF, 0xD3, 0xFE});
  return c;
}
uint32_t pulseDuration(uint8_t b) { return 13 * (uint32_t)b + 60; }

void runSaver(Spec& s, const Bytes& table, const Bytes& tail, int frames) {
  Bytes snap = makeSna(cat(pulseCode((int)table.size()), tail));
  for (size_t i = 0; i < table.size(); i++) snap[27 + 0x5000 + i] = table[i];
  CHECK(s.load(snap, "saver.sna").first);
  s.run(frames);
}
const Bytes jrSelf = {0x18, 0xFE};
}  // namespace

TEST_SUITE_BEGIN("CustomSaverRecordingTests");

TEST_CASE("testManualRecordingKeepsExactPulsesAndTheTapeReplaysThem") {
  Spec s;
  Bytes table;
  for (int i = 0; i < 301; i++) table.push_back((uint8_t)(20 + (i * 7) % 150));
  zx_machine_tape_record(s.m, 1);
  EQ(zx_machine_tape_recording(s.m), 1);
  runSaver(s, table, jrSelf, 40);
  EQ(s.recordedCount(), 1);
  CHECK_MESSAGE(s.recordedDesc(0).rfind("Non-standard: 301 pulses", 0) == 0, s.recordedDesc(0));
  auto tap = s.exportRecorded(ZX_TAPE_TAP);
  EQ(tap.first.size(), 0);
  CHECK_MESSAGE(tap.second.find(".tzx") != std::string::npos, tap.second);
  Bytes tzx = s.exportRecorded(ZX_TAPE_TZX).first;
  auto recorded = tzxPulses(tzx).pulses;
  REQUIRE(recorded.size() == 301);
  for (size_t i = 0; i < 300; i++) {
    long d = std::labs((long)recorded[i] - (long)pulseDuration(table[i]));
    CHECK_MESSAGE(d <= 8, "pulse " << i);
  }
  EQ(zx_machine_insert_recorded_tape(s.m, nullptr, 0), 1);
  ZXTape* t = zx_machine_tape(s.m);
  REQUIRE(t != nullptr);
  zx_tape_play(t);
  std::vector<uint32_t> widths;
  uint32_t el = 0;
  zx_tape_next_edge(t, 0x7fffffff, &el);
  while (widths.size() < 301 && zx_tape_next_edge(t, 0x7fffffff, &el) != 0) widths.push_back(el);
  CHECK_MESSAGE(widths == recorded, "exact pulse widths");
}

TEST_CASE("testStandardTimedBlockFromACustomSaverIsStoredAsAStandardBlock") {
  Bytes payload = {0xFF};
  for (int i = 0; i < 20; i++) payload.push_back((uint8_t)(i * 29 + 3));
  Bytes data = payload;
  uint8_t x = 0;
  for (uint8_t v : payload) x ^= v;
  data.push_back(x);
  Bytes table(3223, 162);
  table.push_back(47); table.push_back(52);
  for (uint8_t byte : data)
    for (int k = 7; k >= 0; k--) { uint8_t b = ((byte >> k) & 1) == 1 ? 127 : 61; table.push_back(b); table.push_back(b); }
  Spec s;
  zx_machine_tape_record(s.m, 1);
  runSaver(s, table, jrSelf, 220);
  EQ(s.recordedCount(), 1);
  CHECK(s.recordedDesc(0) == "Standard: data 20 bytes");
  auto blocks = tapBlocks(s.exportRecorded(ZX_TAPE_TAP).first);
  REQUIRE(blocks.size() == 1);
  CHECK(blocks[0] == data);
}

TEST_CASE("testSilenceSplitsBlocksAndTheMeasuredPauseIsStored") {
  Bytes burst = pulseCode(301);
  Bytes code = {0xCD, 0x10, 0x80, 0xCD, 0x30, 0x80, 0xCD, 0x10, 0x80, 0x18, 0xFE};
  while (code.size() < 0x10) code.push_back(0);
  code = cat(code, burst);
  code.push_back(0xC9);
  while (code.size() < 0x30) code.push_back(0);
  code = cat(code, {0x16, 0x02, 0x01, 0xFF, 0xFF, 0x0B, 0x78, 0xB1, 0x20, 0xFB, 0x15, 0x20, 0xF5, 0xC9});
  Bytes snap = makeSna(code);
  for (int i = 0; i < 301; i++) snap[27 + 0x5000 + i] = (uint8_t)(30 + (i * 11) % 100);
  Spec s;
  zx_machine_tape_record(s.m, 1);
  CHECK(s.load(snap, "two.sna").first);
  s.run(25);
  CHECK_MESSAGE(s.recordedCount() == 1, "the first burst is closed after the silence, the second is still being recorded");
  s.run(60);
  EQ(s.recordedCount(), 2);
  Bytes tzx = s.exportRecorded(ZX_TAPE_TZX).first;
  auto pauses = tzxPulses(tzx).pauses;
  REQUIRE(pauses.size() == 2);
  CHECK_MESSAGE((pauses[0] >= 940 && pauses[0] <= 1000), pauses[0]);
  EQ(pauses[1], 1000);
}

TEST_CASE("testCustomSaverIsNotTrappedAndStopRecordingClosesTheBlock") {
  Spec s;
  Bytes table(101, 100);
  zx_machine_tape_record(s.m, 1);
  runSaver(s, table, jrSelf, 3);
  CHECK_MESSAGE(s.recordedCount() == 0, "the block is still open");
  zx_machine_tape_record(s.m, 0);
  EQ(zx_machine_tape_recording(s.m), 0);
  EQ(s.recordedCount(), 1);
  runSaver(s, table, jrSelf, 40);
  EQ(s.recordedCount(), 1);
}

TEST_CASE("testShortBurstsAreIgnoredAsNoise") {
  Spec s;
  zx_machine_tape_record(s.m, 1);
  runSaver(s, {60, 60, 60, 60, 60}, jrSelf, 40);
  EQ(s.recordedCount(), 0);
}

TEST_SUITE_END();
