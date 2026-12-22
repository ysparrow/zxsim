// Port of Tests/ZXTapeTests/TapeWriterTests.swift
#include "tape_support.h"
using namespace zxt;

namespace {
struct Writer {
  ZXTapeWriter* w;
  Writer() : w(zx_tapew_create()) {}
  ~Writer() { zx_tapew_free(w); }
  Writer(const Writer&) = delete;
  bool data(const Bytes& b, int pause = 1000) { return zx_tapew_append_data(w, b.data(), b.size(), (uint32_t)pause) != 0; }
  bool pulses(const std::vector<uint32_t>& p, int pause = 1000) { return zx_tapew_append_pulses(w, p.data(), p.size(), (uint32_t)pause) != 0; }
  int recording(const std::vector<uint32_t>& p, int pause = 1000) { return (int)zx_tapew_append_recording(w, p.data(), p.size(), (uint32_t)pause); }
  int count() const { return zx_tapew_block_count(w); }
  std::string desc(int i) const { return zx_tapew_block_desc(w, i); }
  std::pair<Bytes, std::string> exportAs(ZXTapeFormat fmt) {
    char err[256] = {0};
    size_t need = zx_tapew_serialize(w, fmt, nullptr, 0, err, 256);
    if (need == 0) return {Bytes(), std::string(err)};
    Bytes buf(need);
    size_t got = zx_tapew_serialize(w, fmt, buf.data(), need, err, 256);
    CHECK(got == need);
    return {buf, ""};
  }
  TapeP tape() {
    char err[256] = {0};
    ZXTape* t = zx_tapew_to_tape(w, err, 256);
    INFO("to_tape: " << err);
    REQUIRE(t != nullptr);
    return TapeP(t);
  }
};

const Bytes hdr = headerBlock(3, "code", 100, 32768, 32768);
const Bytes body = stdBlock(0xFF, testPayload(100, 7));

std::vector<uint32_t> jitter(const std::vector<uint32_t>& p, double pct, uint64_t seed) {
  uint64_t s = seed;
  std::vector<uint32_t> out;
  for (uint32_t v : p) {
    s = s * 6364136223846793005ULL + 1442695040888963407ULL;
    double r = (double)(s >> 33) / (double)(1ULL << 31) * 2 - 1;
    out.push_back((uint32_t)((double)v * (1 + r * pct)));
  }
  return out;
}
std::vector<uint32_t> operator+(std::vector<uint32_t> a, const std::vector<uint32_t>& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
}  // namespace

TEST_SUITE_BEGIN("TapeWriterTests");

TEST_CASE("testStandardBlocksExportAsTapAndTzx") {
  Writer w;
  CHECK(w.data(hdr)); CHECK(w.data(body));
  EQ(w.count(), 2);
  CHECK(w.desc(0) == "Standard: Bytes: code");
  CHECK(w.desc(1) == "Standard: data 100 bytes");
  EQ(zx_tapew_is_tap_compatible(w.w), 1);
  auto tap = w.exportAs(ZX_TAPE_TAP);
  CHECK(tap.first == tapFile({hdr, body}));
  auto tzx = w.exportAs(ZX_TAPE_TZX);
  CHECK(slice(tzx.first, 0, 10) == str("ZXTape!") + Bytes{0x1A, 1, 20});
  TZXBuilder expect; expect.std_(hdr); expect.std_(body);
  CHECK(tzx.first == expect.bytes);
  auto a = openTape(tap.first);
  auto b = w.tape();
  EQ(zx_tape_block_count(b.get()), 2);
  CHECK(pulseWidths(a.get()) == pulseWidths(b.get()));
}

TEST_CASE("testSizeQueryAndShortBuffer") {
  Writer w; w.data(hdr);
  char err[64] = {0};
  size_t need = zx_tapew_serialize(w.w, ZX_TAPE_TAP, nullptr, 0, err, 64);
  EQ(need, hdr.size() + 2);
  Bytes small(need - 1, 0xEE);
  EQ(zx_tapew_serialize(w.w, ZX_TAPE_TAP, small.data(), small.size(), err, 64), need);
  CHECK_MESSAGE(std::set<uint8_t>(small.begin(), small.end()) == std::set<uint8_t>{0xEE}, "nothing is written when the buffer is too small");
}

TEST_CASE("testEmptyTapeAndClear") {
  Writer w;
  EQ(w.exportAs(ZX_TAPE_TAP).first.size(), 0);
  CHECK(w.exportAs(ZX_TAPE_TZX).second.find("nothing") != std::string::npos);
  w.data(hdr);
  EQ(w.count(), 1);
  zx_tapew_clear(w.w);
  EQ(w.count(), 0);
  EQ(w.exportAs(ZX_TAPE_TZX).first.size(), 0);
  w.data(body);
  CHECK(w.exportAs(ZX_TAPE_TAP).first == tapFile({body}));
}

TEST_CASE("testPauseCanBeChangedAfterwards") {
  Writer w; w.data(hdr, 1000);
  EQ(zx_tapew_set_last_pause(w.w, 2500), 1);
  TZXBuilder expect; expect.std_(hdr, 2500);
  CHECK(w.exportAs(ZX_TAPE_TZX).first == expect.bytes);
  CHECK(w.pulses({1000, 2000, 3000}, 400));
  EQ(zx_tapew_set_last_pause(w.w, 777), 1);
  auto t = w.tape();
  CHECK(std::string(zx_tape_block_desc(t.get(), 2)) == "Pause 777 ms");
}

TEST_CASE("testDetectsStandardRecordings") {
  auto pulses = expectedStd(hdr);
  std::vector<std::pair<std::string, std::vector<uint32_t>>> variants = {
      {"exact", pulses},
      {"closing pulse after the data (level change after the block)", pulses + std::vector<uint32_t>{945}},
      {"last half-pulse has no closing edge", std::vector<uint32_t>(pulses.begin(), pulses.end() - 1)},
      {"first pilot pulse not seen", std::vector<uint32_t>(pulses.begin() + 1, pulses.end())},
      {"+-8% jitter", jitter(pulses, 0.08, 3)},
      {"short pilot", std::vector<uint32_t>(pulses.begin() + 7000, pulses.end())},
  };
  for (auto& [name, p] : variants) {
    INFO(name);
    Writer w;
    EQ(w.recording(p), 1);
    CHECK(w.exportAs(ZX_TAPE_TAP).first == tapFile({hdr}));
  }
  Bytes big = stdBlock(0xFF, testPayload(5000, 9));
  Writer w;
  EQ(w.recording(expectedStd(big) + std::vector<uint32_t>{900}), 1);
  CHECK(w.exportAs(ZX_TAPE_TAP).first == tapFile({big}));
}

TEST_CASE("testNonStandardRecordingKeptAsExactPulses") {
  std::vector<uint32_t> p(1500, 1000);
  p.push_back(350); p.push_back(380);
  Bytes payload = testPayload(200, 5);
  payload.push_back(0);
  for (uint8_t byte : payload)
    for (int b = 7; b >= 0; b--) { uint32_t v = ((byte >> b) & 1) == 1 ? 800 : 400; p.push_back(v); p.push_back(v); }
  Writer w;
  EQ(w.recording(p, 300), 2);
  EQ(zx_tapew_is_tap_compatible(w.w), 0);
  std::string pre = "Non-standard: " + std::to_string(p.size()) + " pulses";
  CHECK_MESSAGE(w.desc(0).rfind(pre, 0) == 0, w.desc(0));
  auto tap = w.exportAs(ZX_TAPE_TAP);
  EQ(tap.first.size(), 0);
  CHECK_MESSAGE(tap.second.find(".tzx") != std::string::npos, tap.second);
  Bytes tzx = w.exportAs(ZX_TAPE_TZX).first;
  auto t = openTape(tzx);
  auto pw = pulseWidths(t.get());
  CHECK_MESSAGE(std::vector<uint32_t>(pw.begin(), pw.begin() + std::min(pw.size(), p.size())) == p, "the pulses play back exactly");
}

TEST_CASE("testIrregularPulsesAndRuns") {
  std::vector<uint32_t> p;
  for (int i = 0; i < 700; i++) p.push_back((uint32_t)(500 + (i * 37) % 900));
  for (int i = 0; i < 300; i++) p.push_back(1234);
  p.push_back(10); p.push_back(20); p.push_back(30);
  Writer w;
  CHECK(w.pulses(p));
  EQ(w.count(), 1);
  auto t = w.tape();
  CHECK(zx_tape_block_count(t.get()) > 3);
  auto pw = pulseWidths(t.get());
  CHECK(std::vector<uint32_t>(pw.begin(), pw.begin() + std::min(pw.size(), p.size())) == p);
}

TEST_CASE("testLongPulsesBecomeDirectRecording") {
  std::vector<uint32_t> p = {2000, 90000, 855, 855, 70000, 1710, 123456, 700};
  Writer w;
  CHECK(w.pulses(p));
  CHECK_MESSAGE(w.desc(0).rfind("Non-standard (direct recording)", 0) == 0, w.desc(0));
  auto t = w.tape();
  CHECK(std::string(zx_tape_block_desc(t.get(), 0)).substr(0, 16) == "Direct recording");
  auto got = pulseWidths(t.get());
  for (size_t i = 0; i < p.size() && i < got.size(); i++)
    CHECK_MESSAGE(std::labs((long)got[i] - (long)p[i]) <= 41, got[i] << " vs " << p[i]);
}

TEST_CASE("testBlocksOver64KUseTurboBlockAndCannotBeTap") {
  Bytes big = stdBlock(0xFF, testPayload(65535, 2));
  Writer w;
  CHECK(w.data(big));
  auto tap = w.exportAs(ZX_TAPE_TAP);
  EQ(tap.first.size(), 0);
  CHECK_FALSE(tap.second.empty());
  Bytes tzx = w.exportAs(ZX_TAPE_TZX).first;
  REQUIRE(tzx.size() > 10);
  EQ(tzx[10], 0x11);
  auto t = openTape(tzx);
  const uint8_t* data = nullptr;
  size_t len = 0;
  CHECK_MESSAGE(zx_tape_take_data_block(t.get(), &data, &len) == 1, "ROM-timed, so it fast-loads");
  EQ(len, big.size());
  CHECK(Bytes(data, data + len) == big);
}

TEST_SUITE_END();
