// Port of Tests/ZXTapeTests/TapeStateTests.swift
#include "tape_support.h"
using namespace zxt;

namespace {
Bytes saveT(ZXTape* t) {
  size_t n = zx_tape_save_state(t, nullptr, 0);
  CHECK(n > 0);
  Bytes b(n);
  CHECK(zx_tape_save_state(t, b.data(), n) == n);
  return b;
}
TapeP restoreT(const Bytes& b) {
  char err[128] = {0};
  ZXTape* t = zx_tape_load_state(b.data(), b.size(), err, 128);
  INFO("restore failed: " << err);
  REQUIRE(t != nullptr);
  return TapeP(t);
}

void checkCuts(const Bytes& bytes, ZXTapeFormat fmt, const std::vector<uint32_t>& cuts, size_t limit = 400000) {
  for (uint32_t cut : cuts) {
    INFO("cut " << cut);
    auto a = openTape(bytes, fmt);
    zx_tape_play(a.get());
    zx_tape_advance(a.get(), cut);
    Bytes blob = saveT(a.get());
    auto b = restoreT(blob);
    EQ(zx_tape_is_playing(b.get()), zx_tape_is_playing(a.get()));
    EQ(zx_tape_ear(b.get()), zx_tape_ear(a.get()));
    EQ(zx_tape_current_block(b.get()), zx_tape_current_block(a.get()));
    CHECK_MESSAGE(saveT(b.get()) == blob, "re-saving a restored tape gives the same bytes (cut " << cut << ")");
    auto ea = runEdges(a.get(), limit), eb = runEdges(b.get(), limit);
    CHECK(ea == eb);
    EQ(zx_tape_at_end(a.get()), zx_tape_at_end(b.get()));
  }
}
}  // namespace

TEST_SUITE_BEGIN("TapeStateTests");

TEST_CASE("testTapMidPilotMidDataAndBetweenBlocks") {
  Bytes tap = tapFile({headerBlock(3, "state", 40), stdBlock(0xFF, testPayload(40, 5)), stdBlock(0xFF, testPayload(30, 6))});
  checkCuts(tap, ZX_TAPE_TAP, {0, 1, 1000, 70000, 5000000, 9000000, 20000000, 27000000, 60000000});
}

TEST_CASE("testTzxWithTurboPulsesLoopsAndPauses") {
  TZXBuilder z;
  z.std_(stdBlock(0xFF, testPayload(20, 9)), 300);
  z.add(0x24, le16(3));
  z.tone(2000, 30);
  z.pulses({700, 800, 900});
  z.add(0x25);
  z.turbo(1500, 400, 500, 500, 1000, 200, 5, 50, testPayload(25, 3));
  z.pure(600, 1200, 8, 20, testPayload(10, 4));
  z.direct(80, 3, 5, testPayload(12, 7));
  z.pause(40);
  z.add(0x20, le16(0));
  z.std_(stdBlock(0xFF, {1, 2, 3}));
  checkCuts(z.bytes, ZX_TAPE_TZX, {100, 500000, 2000000, 3000000, 5500000, 7000000, 9000000, 12000000});
}

TEST_CASE("testTzxCSWZRLEBlockKeepsItsInflatedBufferAcrossRestore") {
  Bytes comp = hexBytes(csw_compressedHex);
  Bytes exp = hexBytes(csw_expectedHex);
  TZXBuilder z;
  z.std_(stdBlock(0xFF, {9, 9}), 10);
  z.dword(0x18, le16(2) + le24(35000) + Bytes{2} + le32((long long)exp.size()) + comp);
  z.std_(stdBlock(0xFF, {7}));
  checkCuts(z.bytes, ZX_TAPE_TZX, {300000, 400000, 2000000, 8000000, 20000000, 100000000});
}

TEST_CASE("testWavDecoderStateIsRestoredExactly") {
  auto src = openTape(tapFile({stdBlock(0xFF, testPayload(30, 21))}), ZX_TAPE_TAP);
  WavOptions o; o.noise = 0.02f; o.dc = 0.1f;
  Bytes wav = renderWav(src.get(), o);
  src.reset();
  checkCuts(wav, ZX_TAPE_WAV, {10, 1000000, 8000000, 30000000}, 100000);
}

TEST_CASE("testSeekedAndStoppedTapeRestoresStopped") {
  Bytes tap = tapFile({stdBlock(0xFF, testPayload(8, 1)), stdBlock(0xFF, testPayload(8, 2))});
  auto a = openTape(tap, ZX_TAPE_TAP);
  zx_tape_seek_block(a.get(), 1);
  auto b = restoreT(saveT(a.get()));
  EQ(zx_tape_is_playing(b.get()), 0);
  EQ(zx_tape_current_block(b.get()), 1);
  EQ(zx_tape_block_count(b.get()), 2);
  CHECK(std::string(zx_tape_block_desc(b.get(), 1)) == std::string(zx_tape_block_desc(a.get(), 1)));
}

TEST_CASE("testBadBlobsAreRejected") {
  auto a = openTape(tapFile({stdBlock(0xFF, {1, 2, 3})}), ZX_TAPE_TAP);
  Bytes good = saveT(a.get());
  char err[128] = {0};
  std::vector<Bytes> bads = {slice(good, 0, good.size() - 9), slice(good, 0, 7), Bytes(),
                             str("ZXTS") + Bytes{9} + slice(good, 5, good.size())};
  for (auto& bad : bads) {
    err[0] = 0;
    ZXTape* t = zx_tape_load_state(bad.data(), bad.size(), err, 128);
    CHECK(t == nullptr);
    if (t) zx_tape_free(t);
    CHECK(err[0] != 0);
  }
}

TEST_SUITE_END();
