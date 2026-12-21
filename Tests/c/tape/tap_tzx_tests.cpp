// Port of Tests/ZXTapeTests/TapTzxTests.swift
#include "tape_support.h"
using namespace zxt;

namespace {
std::vector<uint32_t> rep(uint32_t v, size_t n) { return std::vector<uint32_t>(n, v); }
std::vector<uint32_t> operator+(std::vector<uint32_t> a, const std::vector<uint32_t>& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
std::vector<uint32_t> prefix(const std::vector<uint32_t>& v, size_t n) { return std::vector<uint32_t>(v.begin(), v.begin() + std::min(n, v.size())); }
std::vector<uint32_t> U(std::initializer_list<uint32_t> l) { return std::vector<uint32_t>(l); }
std::string blockDesc(ZXTape* t, int i) { return zx_tape_block_desc(t, i); }
}

// ===================================================================== TapTests
TEST_SUITE_BEGIN("TapTests");

TEST_CASE("testHeaderBlockTimings") {
  Bytes hdr = headerBlock(0, "TESTPROG", 100, 10, 100);
  auto t = openTape(tapFile({hdr}));
  EQ(zx_tape_format(t.get()), ZX_TAPE_TAP);
  auto p = pulseWidths(t.get());
  auto exp = expectedStd(hdr);
  EQ(exp.size(), 8063 + 2 + 19 * 16);
  CHECK(p.size() >= exp.size());
  CHECK(prefix(p, exp.size()) == exp);
}

TEST_CASE("testDataBlockPilotLength") {
  Bytes blk = stdBlock(0xFF, testPayload(40));
  auto t = openTape(tapFile({blk}));
  auto p = pulseWidths(t.get());
  REQUIRE(p.size() > 3224);
  EQ(p[3222], 2168);
  EQ(p[3223], 667);
  EQ(p[3224], 735);
  CHECK(prefix(p, expectedStd(blk).size()) == expectedStd(blk));
}

TEST_CASE("testPauseAndEndOfTape") {
  Bytes blk = stdBlock(0xFF, {0x55, 0xAA});
  auto t = openTape(tapFile({blk}));
  long long total = sumOf(expectedStd(blk));
  zx_tape_play(t.get());
  int r = zx_tape_advance(t.get(), (uint32_t)total);
  EQ(r, zx_tape_ear(t.get()));
  EQ(zx_tape_is_playing(t.get()), 1);
  size_t n = expectedStd(blk).size();
  EQ(n % 2, 1);
  zx_tape_advance(t.get(), 1);
  EQ(zx_tape_ear(t.get()), 0);
  for (int i = 0; i < 10; i++) EQ(zx_tape_advance(t.get(), 100000), 0);
  EQ(zx_tape_is_playing(t.get()), 1);
  EQ(zx_tape_at_end(t.get()), 0);
  zx_tape_advance(t.get(), 3500000 - 1000001);
  CHECK_MESSAGE(zx_tape_is_playing(t.get()) == 1, "pause must last exactly 1000 ms");
  zx_tape_advance(t.get(), 1);
  EQ(zx_tape_is_playing(t.get()), 0);
  EQ(zx_tape_at_end(t.get()), 1);
}

TEST_CASE("testFinalOneMsEdgeAndLowPause") {
  TZXBuilder z;
  z.pure(800, 1600, 1, 100, {0x80});
  auto t = openTape(z.bytes);
  ZXTape* p = t.get();
  zx_tape_play(p);
  EQ(zx_tape_advance(p, 1), 1);
  EQ(zx_tape_advance(p, 1599), 1);
  EQ(zx_tape_advance(p, 1), 0);
  EQ(zx_tape_advance(p, 1599), 0);
  EQ(zx_tape_advance(p, 1), 1);
  EQ(zx_tape_advance(p, 3499), 1);
  EQ(zx_tape_advance(p, 1), 0);
  EQ(zx_tape_advance(p, 100 * 3500 - 3500 - 2), 0);
  EQ(zx_tape_is_playing(p), 1);
  zx_tape_advance(p, 2);
  EQ(zx_tape_is_playing(p), 0);
}

TEST_CASE("testRomDecodeTwoBlocks") {
  Bytes hdr = headerBlock(3, "SCREEN$", 6912, 16384);
  Bytes data = stdBlock(0xFF, testPayload(300, 7));
  auto t = openTape(tapFile({hdr, data}));
  CHECK(decodeBlocks(pulseWidths(t.get())) == std::vector<Bytes>{hdr, data});
}

TEST_CASE("testPollingLoaderMatchesEdges") {
  Bytes data = stdBlock(0xFF, testPayload(120, 3));
  auto t = openTape(tapFile({data, data}));
  CHECK(decodeBlocks(pollIntervals(t.get())) == std::vector<Bytes>{data, data});
}

TEST_CASE("testAdvanceGranularityInvariant") {
  TZXBuilder z;
  z.std_(stdBlock(0xFF, testPayload(8)), 20);
  z.pulses({100, 3, 1000, 5000});
  z.pause(3);
  auto a = openTape(z.bytes), b = openTape(z.bytes);
  zx_tape_play(a.get()); zx_tape_play(b.get());
  int k = 0;
  int mismatches = 0;
  while (zx_tape_is_playing(a.get()) != 0 && k < 400000) {
    int la = zx_tape_advance(a.get(), 1);
    int lb = zx_tape_ear(b.get());
    if (k % 7 == 6) { lb = zx_tape_advance(b.get(), 7); if (la != lb) mismatches++; }
    k++;
  }
  EQ(mismatches, 0);
  CHECK(k > 100000);
}

TEST_CASE("testStoppedTapeDoesNotAdvance") {
  auto t = openTape(tapFile({stdBlock(0xFF, {1, 2, 3})}));
  ZXTape* p = t.get();
  EQ(zx_tape_is_playing(p), 0);
  for (int i = 0; i < 10; i++) EQ(zx_tape_advance(p, 10000), 0);
  zx_tape_play(p);
  zx_tape_advance(p, 5000);
  EQ(zx_tape_ear(p), 1);
  zx_tape_stop(p);
  int c = zx_tape_current_block(p);
  zx_tape_advance(p, 100000000);
  EQ(zx_tape_current_block(p), c);
  EQ(zx_tape_is_playing(p), 0);
}

TEST_CASE("testTruncatedTAP") {
  Bytes blk = stdBlock(0xFF, testPayload(50));
  Bytes f = tapFile({blk});
  f.resize(f.size() - 10);
  auto t = openTape(f);
  EQ(zx_tape_block_count(t.get()), 1);
  auto p = pulseWidths(t.get());
  CHECK(p.size() > 3223);
}

TEST_CASE("testBlockListAndDescriptions") {
  Bytes h1 = headerBlock(0, "TESTPROG", 100), h2 = headerBlock(3, "SCREEN$", 6912);
  Bytes d = stdBlock(0xFF, Bytes(6912, 0));
  auto t = openTape(tapFile({h1, h2, d}));
  EQ(zx_tape_block_count(t.get()), 3);
  CHECK(blockDesc(t.get(), 0) == "Program: TESTPROG");
  CHECK(blockDesc(t.get(), 1) == "Bytes: SCREEN$");
  CHECK(blockDesc(t.get(), 2) == "Data 6912 bytes");
  CHECK(blockDesc(t.get(), 9) == "");
}

TEST_CASE("testSeekAndRewind") {
  std::vector<Bytes> b;
  for (int i = 0; i < 3; i++) b.push_back(stdBlock(0xFF, testPayload(10, (uint32_t)i)));
  auto t = openTape(tapFile(b));
  ZXTape* p = t.get();
  zx_tape_seek_block(p, 1);
  EQ(zx_tape_current_block(p), 1);
  CHECK(decodeBlocks(pulseWidths(p)) == std::vector<Bytes>{b[1], b[2]});
  EQ(zx_tape_at_end(p), 1);
  zx_tape_play(p);
  CHECK_MESSAGE(zx_tape_is_playing(p) == 0, "playing at end is a no-op");
  zx_tape_rewind(p);
  EQ(zx_tape_at_end(p), 0);
  EQ(zx_tape_current_block(p), 0);
  CHECK(decodeBlocks(pulseWidths(p)) == b);
}

TEST_CASE("testCurrentBlockFollowsPlayback") {
  std::vector<Bytes> b;
  for (int i = 0; i < 2; i++) b.push_back(stdBlock(0xFF, testPayload(4, (uint32_t)i)));
  auto t = openTape(tapFile(b));
  ZXTape* p = t.get();
  zx_tape_play(p);
  zx_tape_advance(p, 1000);
  EQ(zx_tape_current_block(p), 0);
  long long one = sumOf(expectedStd(b[0])) + 3500000;
  zx_tape_advance(p, (uint32_t)one);
  EQ(zx_tape_current_block(p), 1);
}

TEST_CASE("testAutoDetectAndErrors") {
  char err[128] = {0};
  CHECK(zx_tape_open(nullptr, 0, ZX_TAPE_AUTO, err, 128) == nullptr);
  CHECK_FALSE(std::string(err).empty());
  Bytes bad = str("ZXTape!") + Bytes{0, 1, 2};
  CHECK(zx_tape_open(bad.data(), bad.size(), ZX_TAPE_TZX, err, 128) == nullptr);
  Bytes riff = str("RIFF") + Bytes{0, 0, 0, 0} + str("WAVE");
  CHECK(zx_tape_open(riff.data(), riff.size(), ZX_TAPE_AUTO, err, 128) == nullptr);
  Bytes tzx = TZXBuilder().bytes;
  ZXTape* t = zx_tape_open(tzx.data(), tzx.size(), ZX_TAPE_AUTO, nullptr, 0);
  CHECK(t != nullptr);
  if (t) { EQ(zx_tape_format(t), ZX_TAPE_TZX); zx_tape_free(t); }
}

TEST_SUITE_END();

// ===================================================================== TZXTests
TEST_SUITE_BEGIN("TZXTests");

TEST_CASE("testStandardBlock") {
  Bytes hdr = headerBlock(0, "ELITE", 1000), dat = stdBlock(0xFF, testPayload(200));
  TZXBuilder z;
  z.std_(hdr, 1000); z.std_(dat, 500);
  auto t = openTape(z.bytes);
  EQ(zx_tape_block_count(t.get()), 2);
  CHECK(blockDesc(t.get(), 0) == "Standard: Program: ELITE");
  CHECK(blockDesc(t.get(), 1) == "Standard: data 200 bytes");
  CHECK(decodeBlocks(pulseWidths(t.get())) == std::vector<Bytes>{hdr, dat});
}

TEST_CASE("testPauseDurationsFollowBlocks") {
  TZXBuilder z;
  z.std_(stdBlock(0xFF, {1}), 250);
  auto t = openTape(z.bytes);
  long long total = sumOf(expectedStd({0xFF, 1, 0xFE})) + 250 * 3500;
  zx_tape_play(t.get());
  zx_tape_advance(t.get(), (uint32_t)total);
  EQ(zx_tape_is_playing(t.get()), 1);
  zx_tape_advance(t.get(), 1);
  EQ(zx_tape_is_playing(t.get()), 0);
}

TEST_CASE("testTurboBlockCustomTimings") {
  Bytes data = testPayload(64, 11);
  TZXBuilder z;
  z.turbo(1000, 300, 400, 400, 800, 300, 8, 1000, data);
  auto t = openTape(z.bytes);
  CHECK(blockDesc(t.get(), 0) == "Turbo data 64 bytes");
  auto p = pulseWidths(t.get());
  CHECK(prefix(p, 300) == rep(1000, 300));
  EQ(p[300], 300);
  EQ(p[301], 400);
  DecodeParams params;
  params.pilotLo = 900; params.pilotHi = 1100; params.syncMax = 500; params.bitThreshold = 1200; params.pulseMax = 1000;
  CHECK(decodeBlocks(p, params) == std::vector<Bytes>{data});
}

TEST_CASE("testTurboUsedBits") {
  TZXBuilder z;
  z.turbo(2168, 667, 735, 855, 1710, 300, 3, 1000, {0xA5, 0xE0});
  auto t = openTape(z.bytes);
  auto bits = decodeBits(pulseWidths(t.get()));
  CHECK(bits == std::vector<Bytes>{Bytes{1, 0, 1, 0, 0, 1, 0, 1, 1, 1, 1}});
}

TEST_CASE("testPureToneAndPulseSequence") {
  TZXBuilder z;
  z.tone(1234, 5);
  z.pulses({111, 222, 333});
  z.pause(2);
  auto t = openTape(z.bytes);
  auto p = pulseWidths(t.get());
  CHECK(prefix(p, 8) == U({1234, 1234, 1234, 1234, 1234, 111, 222, 333}));
  CHECK(blockDesc(t.get(), 0) == "Pure tone: 5 x 1234 T");
  CHECK(blockDesc(t.get(), 1) == "Pulse sequence: 3 pulses");
  CHECK(blockDesc(t.get(), 2) == "Pause 2 ms");
}

TEST_CASE("testPureDataBlock") {
  Bytes data = testPayload(32, 5);
  TZXBuilder z;
  z.tone(2168, 400);
  z.pulses({667, 735});
  z.pure(855, 1710, 8, 10, data);
  auto t = openTape(z.bytes);
  CHECK(decodeBlocks(pulseWidths(t.get())) == std::vector<Bytes>{data});
  CHECK(blockDesc(t.get(), 2) == "Pure data 32 bytes");
}

TEST_CASE("testDirectRecording") {
  TZXBuilder z;
  z.direct(100, 6, 2, {0xE3, 0x70});
  auto t = openTape(z.bytes);
  CHECK(prefix(pulseWidths(t.get()), 6) == U({300, 300, 200, 100, 300, 200}));
}

TEST_CASE("testCSWRunLength") {
  Bytes body = le16(2) + le24(35000) + Bytes{1} + le32(4);
  body = body + Bytes{5, 10, 0} + le32(300) + Bytes{7};
  TZXBuilder z;
  z.dword(0x18, body);
  z.pause(2);
  auto t = openTape(z.bytes);
  CHECK(prefix(pulseWidths(t.get()), 4) == U({500, 1000, 30000, 700}));
}

TEST_CASE("testCSWZRLEDynamicHuffman") {
  Bytes comp = hexBytes(csw_compressedHex);
  Bytes e = hexBytes(csw_expectedHex);
  std::vector<uint32_t> exp;
  for (uint8_t v : e) exp.push_back((uint32_t)v * 100);
  EQ(exp.size(), 600);
  TZXBuilder z;
  z.dword(0x18, le16(2) + le24(35000) + Bytes{2} + le32((long long)exp.size()) + comp);
  z.pause(2);
  auto t = openTape(z.bytes);
  auto p = pulseWidths(t.get());
  CHECK(prefix(p, exp.size()) == exp);
}

TEST_CASE("testCSWZRLEStoredAndFixed") {
  Bytes stored = Bytes{0x78, 0x01, 0x01} + le16(3) + le16(0xFFFC) + Bytes{3, 4, 5} + Bytes{0, 0, 0, 0};
  Bytes fixed = {0x78, 0x01, 0x63, 0xe5, 0x62, 0xd0, 0x61, 0x64, 0x60, 0x60, 0x67, 0x06, 0x03, 0x00, 0x03, 0x34, 0x00, 0x56};
  std::vector<std::pair<Bytes, std::vector<uint32_t>>> cases = {
      {stored, U({300, 400, 500})},
      {fixed, U({500, 1000, 30000, 700, 300, 300, 300, 300, 300, 300})},
  };
  for (auto& [comp, exp] : cases) {
    TZXBuilder z;
    z.dword(0x18, le16(2) + le24(35000) + Bytes{2} + le32(0) + comp);
    z.pause(2);
    auto t = openTape(z.bytes);
    CHECK(prefix(pulseWidths(t.get()), exp.size()) == exp);
  }
}

TEST_CASE("testGeneralizedData") {
  Bytes data = testPayload(48, 9);
  Bytes body = le16(100) + le32(2) + Bytes{2, 2} + le32((long long)data.size() * 8) + Bytes{2, 2};
  body = body + Bytes{0} + le16(2168) + le16(0);
  body = body + Bytes{0} + le16(667) + le16(735);
  body = body + Bytes{0} + le16(3223) + Bytes{1} + le16(1);
  body = body + Bytes{0} + le16(855) + le16(855);
  body = body + Bytes{0} + le16(1710) + le16(1710);
  body = body + data;
  TZXBuilder z;
  z.dword(0x19, body);
  auto t = openTape(z.bytes);
  CHECK(blockDesc(t.get(), 0) == "Generalized data: 384 symbols");
  CHECK(decodeBlocks(pulseWidths(t.get())) == std::vector<Bytes>{data});
}

TEST_CASE("testGeneralizedLevelFlags") {
  Bytes body = le16(0) + le32(3) + Bytes{1, 3} + le32(0) + Bytes{0, 0};
  body = body + Bytes{3} + le16(100);
  body = body + Bytes{1} + le16(200);
  body = body + Bytes{2} + le16(300);
  body = body + Bytes{0} + le16(1) + Bytes{1} + le16(1) + Bytes{2} + le16(1);
  TZXBuilder z;
  z.dword(0x19, body);
  auto t = openTape(z.bytes);
  ZXTape* p = t.get();
  zx_tape_play(p);
  zx_tape_advance(p, 1);
  EQ(zx_tape_ear(p), 1);
  zx_tape_advance(p, 100);
  EQ(zx_tape_ear(p), 1);
  zx_tape_advance(p, 200);
  EQ(zx_tape_ear(p), 0);
}

TEST_CASE("testPauseAndStopTheTape") {
  TZXBuilder z;
  z.tone(1000, 3);
  z.pause(0);
  z.tone(2000, 3);
  z.pause(2);
  auto t = openTape(z.bytes);
  ZXTape* p = t.get();
  zx_tape_play(p);
  auto e = runEdges(p);
  e.erase(e.begin());
  CHECK(e == U({1000, 1000}));
  EQ(zx_tape_is_playing(p), 0);
  EQ(zx_tape_current_block(p), 2);
  EQ(zx_tape_at_end(p), 0);
  zx_tape_play(p);
  auto e2 = runEdges(p);
  e2.erase(e2.begin());
  CHECK(prefix(e2, 2) == U({2000, 2000}));
}

TEST_CASE("testStopIfIn48K") {
  TZXBuilder z;
  z.tone(1000, 2);
  z.dword(0x2A, {});
  z.tone(3000, 2);
  z.pause(2);
  auto t = openTape(z.bytes);
  ZXTape* p = t.get();
  zx_tape_play(p);
  runEdges(p);
  EQ(zx_tape_is_playing(p), 0);
  EQ(zx_tape_current_block(p), 2);
  zx_tape_play(p);
  auto e = runEdges(p);
  e.erase(e.begin());
  CHECK(prefix(e, 1) == U({3000}));
}

TEST_CASE("testSetSignalLevel") {
  for (int lvl = 0; lvl <= 1; lvl++) {
    TZXBuilder z;
    z.dword(0x2B, Bytes{(uint8_t)lvl});
    z.tone(1000, 2);
    z.pause(2);
    auto t = openTape(z.bytes);
    zx_tape_play(t.get());
    zx_tape_advance(t.get(), 1);
    CHECK_MESSAGE(zx_tape_ear(t.get()) == (lvl ^ 1), "first pulse toggles from the forced level");
  }
}

TEST_CASE("testSimpleLoop") {
  TZXBuilder z;
  z.add(0x24, le16(3));
  z.tone(1000, 4);
  z.add(0x25);
  z.tone(77, 1);
  z.pause(2);
  auto t = openTape(z.bytes);
  auto p = pulseWidths(t.get());
  CHECK(prefix(p, 13) == rep(1000, 12) + U({77}));
  CHECK(blockDesc(t.get(), 0) == "Loop start x3");
}

TEST_CASE("testNestedLoops") {
  TZXBuilder z;
  z.add(0x24, le16(2));
  z.tone(500, 10);
  z.add(0x24, le16(3));
  z.tone(700, 5);
  z.add(0x25);
  z.add(0x25);
  z.tone(9, 1);
  z.pause(2);
  auto t = openTape(z.bytes);
  auto p = pulseWidths(t.get());
  std::vector<uint32_t> exp;
  for (int i = 0; i < 2; i++) exp = exp + rep(500, 10) + rep(700, 15);
  exp.push_back(9);
  CHECK(prefix(p, exp.size()) == exp);
}

TEST_CASE("testJump") {
  TZXBuilder y;
  y.tone(111, 1);
  y.add(0x23, le16(2));
  y.tone(222, 1);
  y.tone(333, 1);
  y.pause(2);
  auto t = openTape(y.bytes);
  CHECK(prefix(pulseWidths(t.get()), 2) == U({111, 333}));
  CHECK(blockDesc(t.get(), 1) == "Jump 2");
}

TEST_CASE("testCallSequence") {
  TZXBuilder z;
  z.add(0x26, Bytes{2} + le16(3) + le16(5));
  z.tone(1111, 1);
  z.add(0x23, le16(5));
  z.tone(2222, 1);
  z.add(0x27);
  z.tone(3333, 1);
  z.add(0x27);
  z.tone(4444, 1);
  z.pause(2);
  auto t = openTape(z.bytes);
  CHECK(prefix(pulseWidths(t.get()), 4) == U({2222, 3333, 1111, 4444}));
}

TEST_CASE("testInfoBlocksAreSkippedAndDescribed") {
  Bytes dat = stdBlock(0xFF, testPayload(30, 2));
  TZXBuilder z;
  z.add(0x21, Bytes{6} + str("Loader"));
  z.add(0x30, Bytes{5} + str("Hello"));
  z.add(0x31, Bytes{5, 3} + str("Msg"));
  Bytes arch = Bytes{0, 5} + str("Elite") + Bytes{1, 4} + str("Acme");
  z.add(0x32, le16((int)arch.size() + 1) + Bytes{2} + arch);
  z.add(0x33, {1, 0, 0, 1});
  z.add(0x35, str("Custom    ") + le32(3) + Bytes{1, 2, 3});
  z.add(0x34, Bytes(8, 0));
  z.add(0x28, le16(3) + Bytes{0, 0, 0});
  z.add(0x40, Bytes{0} + le24(2) + Bytes{9, 9});
  z.add(0x5A, str("XTape!") + Bytes{0x1A, 1, 20});
  z.dword(0x77, {1, 2, 3, 4, 5});
  z.dword(0x16, {9, 9, 9});
  z.add(0x22);
  z.std_(dat, 5);
  auto t = openTape(z.bytes);
  ZXTape* p = t.get();
  EQ(zx_tape_block_count(p), 14);
  std::vector<std::string> d;
  for (int i = 0; i < 14; i++) d.push_back(blockDesc(p, i));
  CHECK(d[0] == "Group: Loader");
  CHECK(d[1] == "Text: Hello");
  CHECK(d[2] == "Message: Msg");
  CHECK(d[3] == "Archive info: Elite");
  CHECK(d[4] == "Hardware type");
  CHECK(d[5] == "Custom info: Custom");
  CHECK(d[9] == "Glue block");
  CHECK(d[10].rfind("Unknown block 0x77", 0) == 0);
  CHECK(d[12] == "Group end");
  CHECK(d[13] == "Standard: data 30 bytes");
  CHECK(decodeBlocks(pulseWidths(p)) == std::vector<Bytes>{dat});
}

TEST_CASE("testTruncatedDataBlockStillPlays") {
  TZXBuilder z;
  Bytes dat = stdBlock(0xFF, testPayload(100));
  z.std_(dat);
  z.bytes.resize(z.bytes.size() - 60);
  auto t = openTape(z.bytes);
  EQ(zx_tape_block_count(t.get()), 1);
  auto p = pulseWidths(t.get());
  CHECK(p.size() > 3223 + 2 + 16 * 30);
}

TEST_CASE("testTAPVsTZXSameWaveform") {
  Bytes hdr = headerBlock(0, "X", 10), dat = stdBlock(0xFF, testPayload(40, 4));
  TZXBuilder z;
  z.std_(hdr); z.std_(dat);
  auto a = openTape(tapFile({hdr, dat})), b = openTape(z.bytes);
  CHECK(pulseWidths(a.get()) == pulseWidths(b.get()));
}

TEST_CASE("testFuzzDoesNotCrashOrHang") {
  uint32_t seed = 42;
  auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
  const uint8_t ids[] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x18, 0x19, 0x20, 0x21, 0x23, 0x24, 0x25, 0x26,
                         0x27, 0x28, 0x2A, 0x2B, 0x30, 0x31, 0x32, 0x33, 0x35, 0x77};
  const int nids = (int)(sizeof ids / sizeof ids[0]);
  for (int iter = 0; iter < 300; iter++) {
    TZXBuilder z;
    uint32_t blocks = 1 + rnd() % 6;
    for (uint32_t b = 0; b < blocks; b++) {
      z.bytes.push_back(ids[(int)rnd() % nids]);
      uint32_t n = rnd() % 40;
      for (uint32_t k = 0; k < n; k++) {
        uint32_t v = (rnd() % 5 == 0) ? rnd() : rnd() % 3;
        z.bytes.push_back((uint8_t)v);
      }
    }
    char err[64] = {0};
    ZXTape* t = zx_tape_open(z.bytes.data(), z.bytes.size(), ZX_TAPE_TZX, err, 64);
    if (!t) continue;
    zx_tape_play(t);
    uint32_t el = 0;
    int n = 0;
    while (n < 2000 && zx_tape_next_edge(t, 50000000, &el) != 0) n++;
    const uint8_t* dp = nullptr;
    size_t len = 0;
    zx_tape_take_data_block(t, &dp, &len);
    zx_tape_rewind(t);
    zx_tape_free(t);
  }
}

TEST_SUITE_END();

// ============================================================ TakeDataBlockTests
TEST_SUITE_BEGIN("TakeDataBlockTests");

TEST_CASE("testTAPBlocks") {
  std::vector<Bytes> b;
  for (int i = 0; i < 2; i++) b.push_back(stdBlock(i == 0 ? 0 : 0xFF, testPayload(20, (uint32_t)i)));
  auto t = openTape(tapFile(b));
  ZXTape* tp = t.get();
  for (int i = 0; i < 2; i++) {
    const uint8_t* p = nullptr;
    size_t n = 0;
    EQ(zx_tape_take_data_block(tp, &p, &n), 1);
    CHECK(Bytes(p, p + n) == b[i]);
    EQ(zx_tape_current_block(tp), std::min(i + 1, 1));
  }
  const uint8_t* p = nullptr;
  size_t n = 0;
  EQ(zx_tape_take_data_block(tp, &p, &n), 0);
  EQ(zx_tape_at_end(tp), 1);
}

TEST_CASE("testTZXStandardTurboAndMeta") {
  Bytes std1 = stdBlock(0xFF, {1, 2, 3}), std2 = stdBlock(0xFF, {4, 5}), std3 = stdBlock(0, {6});
  TZXBuilder z;
  z.add(0x30, Bytes{2} + str("hi"));
  z.std_(std1);
  z.turbo(1000, 300, 400, 400, 800, 100, 8, 1000, {9, 9});
  z.turbo(2168, 667, 735, 855, 1710, 100, 8, 1000, std2);
  z.pause(500);
  z.add(0x24, le16(2));
  z.std_(std3);
  z.add(0x25);
  auto t = openTape(z.bytes);
  ZXTape* tp = t.get();
  auto take = [&](Bytes& out) {
    const uint8_t* p = nullptr;
    size_t n = 0;
    if (zx_tape_take_data_block(tp, &p, &n) == 1) { out.assign(p, p + n); return true; }
    return false;
  };
  Bytes r;
  CHECK(take(r)); CHECK(r == std1);
  CHECK_MESSAGE(!take(r), "turbo block with custom timings cannot be trapped");
  EQ(zx_tape_current_block(tp), 2);
  zx_tape_seek_block(tp, 3);
  CHECK(take(r)); CHECK(r == std2);
  CHECK(take(r)); CHECK(r == std3);
  CHECK(take(r)); CHECK(r == std3);
  CHECK(!take(r));
}

TEST_CASE("testNotAvailableMidBlockOrWAV") {
  Bytes b = stdBlock(0xFF, testPayload(20));
  auto t = openTape(tapFile({b, b}));
  ZXTape* tp = t.get();
  zx_tape_play(tp);
  zx_tape_advance(tp, 20000);
  const uint8_t* p = nullptr;
  size_t n = 0;
  EQ(zx_tape_take_data_block(tp, &p, &n), 0);
  long long total = sumOf(expectedStd(b));
  zx_tape_advance(tp, (uint32_t)(total - 20000 + 100000));
  EQ(zx_tape_take_data_block(tp, &p, &n), 1);
  CHECK(Bytes(p, p + n) == b);
  EQ(zx_tape_current_block(tp), 1);

  auto src = openTape(tapFile({b}));
  Bytes wav = renderWav(src.get(), WavOptions());
  auto w = openTape(wav);
  EQ(zx_tape_take_data_block(w.get(), &p, &n), 0);
}

TEST_SUITE_END();
