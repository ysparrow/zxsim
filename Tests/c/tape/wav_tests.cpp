// Port of Tests/ZXTapeTests/WavTests.swift
#include "tape_support.h"
using namespace zxt;

namespace {
struct Made { Bytes tap; std::vector<Bytes> blocks; };
Made makeTape() {
  std::vector<Bytes> b = {stdBlock(0xFF, testPayload(60, 21)), stdBlock(0xFF, testPayload(45, 22))};
  return {tapFile(b), b};
}

void roundTrip(const WavOptions& o, float hysteresis = -1) {
  auto [tap, blocks] = makeTape();
  auto src = openTape(tap, ZX_TAPE_TAP);
  Bytes wav = renderWav(src.get(), o);
  src.reset();
  auto t = openTape(wav, ZX_TAPE_AUTO);
  EQ(zx_tape_format(t.get()), ZX_TAPE_WAV);
  EQ(zx_tape_block_count(t.get()), 1);
  if (hysteresis >= 0) zx_tape_set_wav_hysteresis(t.get(), hysteresis);
  auto iv = pulseWidths(t.get());
  CHECK_MESSAGE(decodeBlocks(iv) == blocks, "rate " << o.rate << " bits " << o.bits << " ch " << o.channels);
  EQ(zx_tape_at_end(t.get()), 1);
}
}  // namespace

TEST_SUITE_BEGIN("WavTests");

TEST_CASE("testClean44k16") { roundTrip(WavOptions()); }

TEST_CASE("testNoiseAndDCOffset") {
  WavOptions o; o.noise = 0.03f; o.dc = 0.2f;
  roundTrip(o);
}

TEST_CASE("testEightBitStereo48k") {
  WavOptions o; o.rate = 48000; o.bits = 8; o.channels = 2; o.noise = 0.02f; o.dc = -0.1f;
  roundTrip(o);
}

TEST_CASE("testLowRate22k") {
  WavOptions o; o.rate = 22050; o.noise = 0.02f;
  roundTrip(o);
}

TEST_CASE("test24BitAnd32BitInt") {
  WavOptions o; o.bits = 24; o.noise = 0.01f;
  roundTrip(o);
  o.bits = 32; o.rate = 96000;
  roundTrip(o);
}

TEST_CASE("testFloat32StereoLowpassed") {
  WavOptions o; o.isFloat = true; o.bits = 32; o.channels = 2; o.lowpassHz = 5000; o.noise = 0.02f; o.dc = 0.05f;
  roundTrip(o);
}

TEST_CASE("testInvertedPolarityAndQuietSignal") {
  WavOptions o; o.invert = true; o.amp = 0.08f; o.noise = 0.004f;
  roundTrip(o);
}

TEST_CASE("testCustomHysteresis") {
  WavOptions o; o.noise = 0.03f;
  roundTrip(o, 0.3f);
}

TEST_CASE("testPilotPulseAccuracy") {
  auto src = openTape(tapFile({stdBlock(0xFF, {1, 2, 3, 4})}));
  WavOptions o; o.noise = 0.02f; o.dc = 0.1f;
  Bytes wav = renderWav(src.get(), o);
  src.reset();
  auto t = openTape(wav);
  auto p = pulseWidths(t.get());
  std::vector<uint32_t> pilot;
  for (auto v : p) if (v >= 1900 && v <= 2400) pilot.push_back(v);
  CHECK(pilot.size() > 3000);
  if (pilot.size() < 100) return;
  double mean = (double)sumOf(pilot) / (double)pilot.size();
  CHECK_MESSAGE(std::fabs(mean - 2168) <= 6, "average pilot pulse must not drift");
  double first = 0, last = 0;
  for (size_t i = 0; i < 100; i++) { first += pilot[i]; last += pilot[pilot.size() - 100 + i]; }
  CHECK(std::fabs(first / 100 - last / 100) <= 60);
}

TEST_CASE("testTotalDurationMatchesTape") {
  Bytes blk = stdBlock(0xFF, testPayload(20));
  auto src = openTape(tapFile({blk}));
  WavOptions o; o.noise = 0.01f;
  Bytes wav = renderWav(src.get(), o);
  src.reset();
  auto t = openTape(wav);
  zx_tape_play(t.get());
  double expected = (double)((wav.size() - 44) / 2);
  double totalT = expected * 3500000 / 44100;
  double total = 0;
  while (zx_tape_is_playing(t.get()) != 0) {
    zx_tape_advance(t.get(), 35000);
    total += 35000;
  }
  CHECK(std::fabs(total - totalT) <= 35000 + 100);
}

TEST_CASE("testRewindRestartsDecoding") {
  auto [tap, blocks] = makeTape();
  auto src = openTape(tap);
  Bytes wav = renderWav(src.get(), WavOptions());
  src.reset();
  auto t = openTape(wav);
  auto a = pulseWidths(t.get());
  zx_tape_rewind(t.get());
  EQ(zx_tape_at_end(t.get()), 0);
  CHECK(pulseWidths(t.get()) == a);
  CHECK(decodeBlocks(a) == blocks);
}

TEST_CASE("testPollingLoaderFromWav") {
  auto [tap, blocks] = makeTape();
  auto src = openTape(tap);
  WavOptions o; o.noise = 0.02f; o.dc = 0.1f;
  Bytes wav = renderWav(src.get(), o);
  src.reset();
  auto t = openTape(wav);
  CHECK(decodeBlocks(pollIntervals(t.get(), 59)) == blocks);
}

TEST_CASE("testDescriptionAndErrors") {
  auto src = openTape(tapFile({stdBlock(0xFF, {1})}));
  Bytes wav = renderWav(src.get(), WavOptions());
  src.reset();
  auto t = openTape(wav);
  std::string d = zx_tape_block_desc(t.get(), 0);
  CHECK_MESSAGE(d.rfind("WAV: 44100 Hz, 16-bit, mono", 0) == 0, d);
  Bytes bad = wav;
  bad[20] = 2;
  char err[128] = {0};
  CHECK(zx_tape_open(bad.data(), bad.size(), ZX_TAPE_AUTO, err, 128) == nullptr);
  CHECK(std::string(err).find("unsupported") != std::string::npos);
  Bytes shortW = slice(wav, 0, wav.size() / 2);
  auto t2 = openTape(shortW);
}

TEST_CASE("testFuzzWavDoesNotCrash") {
  uint32_t seed = 7;
  auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (uint8_t)(seed >> 24); };
  for (int bits : {8, 16, 24, 32}) {
    WavOptions o; o.bits = bits; o.channels = 2;
    std::vector<float> pcm;
    for (int i = 0; i < 5000; i++) pcm.push_back((float)((int)rnd() - 128) / 128);
    Bytes w = encodeWav(pcm, o);
    for (int k = 0; k < 5; k++) { size_t idx = 44 + (size_t)rnd() % (w.size() - 44); w[idx] = rnd(); }
    auto t = openTape(w);
    zx_tape_play(t.get());
    runEdges(t.get(), 100000);
  }
}

TEST_SUITE_END();
