// Port of Tests/ZXMachineTests/MachineTests.swift (MachineBasicTests)
#include <cmath>
#include "harness.h"
using namespace zxt;

#define EQ(a, b) CHECK((long long)(a) == (long long)(b))

TEST_SUITE_BEGIN("MachineBasicTests");

TEST_CASE("testBootsToCopyrightScreen") {
  Spec s;
  s.run(100);
  auto t = s.screenText();
  CHECK_MESSAGE(t[23].find("1982 Sinclair Research Ltd") != std::string::npos, t[23]);
  EQ(zx_machine_frame_count(s.m), 100);
}

TEST_CASE("testFramebufferGeometryAndColours") {
  Spec s;
  Bytes snap = makeSna({0xF3, 0x18, 0xFE}, 2);
  snap[27 + 0] = 0x80;
  snap[27 + 0x1800] = 0x0A;
  snap[27 + 0x1800 + 767] = 0x43;
  CHECK(s.load(snap, "t.sna").first);
  s.run(2);
  EQ(s.px(48, 48), 2);       // ink
  EQ(s.px(49, 48), 1);       // paper
  EQ(s.px(47, 48), 2);       // left border
  EQ(s.px(304, 48), 2);      // right border
  EQ(s.px(0, 0), 2);
  EQ(s.px(351, 295), 2);
  EQ(s.px(100, 47), 2);      // top border row 47
  EQ(s.px(100, 240), 2);     // bottom border starts at row 240
  EQ(s.px(303, 239), 8);     // last cell: bright black paper (attr 0x43)
  EQ(zx_machine_border(s.m), 2);
  Bytes snap2 = makeSna({0xF3, 0x18, 0xFE}, 0);
  snap2[27] = 0x80; snap2[27 + 0x1800] = 0x42;
  CHECK(s.load(snap2, "t.sna").first);
  s.run(2);
  EQ(s.px(48, 48), 10);
  EQ(s.px(49, 48), 8);       // bright applies to the paper too
}

TEST_CASE("testFlashSwapsEvery16Frames") {
  Spec s;
  Bytes snap = makeSna({0xF3, 0x18, 0xFE});
  snap[27] = 0x80; snap[27 + 0x1800] = 0x80 | 0x0A;
  CHECK(s.load(snap, "f.sna").first);
  std::vector<uint8_t> seen;
  for (int i = 0; i < 40; i++) { s.run(1); seen.push_back(s.px(48, 48)); }
  CHECK(std::set<uint8_t>(seen.begin(), seen.end()) == std::set<uint8_t>{1, 2});
  std::vector<int> changes;
  for (size_t i = 0; i + 1 < seen.size(); i++) if (seen[i] != seen[i + 1]) changes.push_back((int)i);
  REQUIRE(changes.size() == 2);
  EQ(changes[1] - changes[0], 16);
}

TEST_CASE("testKeyboardPortAndEar") {
  Spec s;
  Bytes code = {0xF3, 0x01, 0xFE, 0xFE, 0xED, 0x78, 0x32, 0x00, 0x90, 0x18, 0xF9};
  CHECK(s.load(makeSna(code), "k.sna").first);
  s.run(2);
  EQ(s.peek(0x9000), 0xBF);
  zx_machine_key(s.m, 0, 1, 1);
  s.run(1);
  EQ(s.peek(0x9000), 0xBD);
  zx_machine_key(s.m, 1, 0, 1);
  s.run(1);
  EQ(s.peek(0x9000), 0xBD);
  zx_machine_release_all_keys(s.m);
  s.run(1);
  EQ(s.peek(0x9000), 0xBF);
  Bytes code2 = {0xF3, 0x01, 0xFE, 0xFC, 0xED, 0x78, 0x32, 0x00, 0x90, 0x18, 0xF9};
  CHECK(s.load(makeSna(code2), "k.sna").first);
  zx_machine_key(s.m, 0, 1, 1); zx_machine_key(s.m, 1, 4, 1);
  s.run(2);
  EQ(s.peek(0x9000), 0xBF & ~0x02 & ~0x10);
  zx_machine_release_all_keys(s.m);
}

TEST_CASE("testIssue3VersusIssue2EarFollowsOut") {
  Spec s;
  Bytes code = {0xF3, 0x3E, 0x08, 0xD3, 0xFE, 0xDB, 0xFE, 0x32, 0x00, 0x90,
                0x3E, 0x10, 0xD3, 0xFE, 0xDB, 0xFE, 0x32, 0x01, 0x90, 0x18, 0xFE};
  zx_machine_set_issue3(s.m, 1);
  CHECK(s.load(makeSna(code), "e.sna").first);
  s.run(1);
  EQ(s.peek(0x9000) & 0x40, 0);       // issue 3: MIC bit does not reach EAR
  EQ(s.peek(0x9001) & 0x40, 0x40);    // issue 3: EAR bit follows bit 4
  zx_machine_set_issue3(s.m, 0);
  CHECK(s.load(makeSna(code), "e.sna").first);
  s.run(1);
  EQ(s.peek(0x9000) & 0x40, 0x40);    // issue 2: bit 3 also read back
  EQ(s.peek(0x9001) & 0x40, 0x40);
  EQ(s.peek(0x9000) & 0xA0, 0xA0);    // bits 5 and 7 read as 1
}

TEST_CASE("testKempstonPort") {
  Spec s(false, true);
  Bytes code = {0xF3, 0xDB, 0x1F, 0x32, 0x00, 0x90, 0xDB, 0x3F, 0x32, 0x01, 0x90, 0x18, 0xFE};
  CHECK(s.load(makeSna(code), "c.sna").first);
  zx_machine_kempston(s.m, 0x15);
  s.run(1);
  EQ(s.peek(0x9000), 0x15);
  EQ(s.peek(0x9001), 0xFF);
  zx_machine_set_kempston_enabled(s.m, 0);
  CHECK(s.load(makeSna(code), "c.sna").first);
  s.run(1);
  EQ(s.peek(0x9000), 0xFF);
}

TEST_CASE("testFloatingBusReturnsScreenBytesDuringPaper") {
  Spec s;
  Bytes code = {0xF3, 0x01, 0x30, 0x02, 0x0B, 0x78, 0xB1, 0x20, 0xFB};
  Bytes tail = {0x21, 0x00, 0x91, 0xDB, 0xFF, 0x77, 0x2C, 0x20, 0xFA, 0x18, 0xFE};
  code = cat(code, tail);
  Bytes snap = makeSna(code);
  for (int i = 0; i < 6144; i++) snap[27 + i] = 0xAA;
  for (int i = 0; i < 768; i++) snap[27 + 0x1800 + i] = 0x47;
  CHECK(s.load(snap, "c.sna").first);
  s.run(1);
  Bytes b = s.bytes(0x9100, 256);
  std::set<uint8_t> vals(b.begin(), b.end());
  CHECK_MESSAGE(vals.count(0xAA), "bitmap byte seen on the bus");
  CHECK_MESSAGE(vals.count(0x47), "attribute byte seen on the bus");
  CHECK_MESSAGE(vals.count(0xFF), "idle ULA cycles read 0xFF");
  bool subset = true;
  for (uint8_t v : vals) if (v != 0xAA && v != 0x47 && v != 0xFF) subset = false;
  CHECK(subset);
}

// Multicolour: the attribute of cell 0 is rewritten once per scan line.
TEST_CASE("testMulticolourAttributeChangesPerScanLine") {
  Spec s;
  Bytes code = {
      0xF3, 0x21, 0x00, 0x58, 0xAF,
      0x06, 0x0B, 0x10, 0xFE,
      0x77, 0x3C, 0xE6, 0x07,
      0x06, 0x0C, 0x10, 0xFE,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x18, 0xED,
  };
  Bytes snap = makeSna(code, 0);
  for (int y = 0; y < 192; y++) snap[27 + (((y & 0xC0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2))] = 0xFF;
  CHECK(s.load(snap, "m.sna").first);
  s.run(3);
  std::vector<uint8_t> col0, col1;
  for (int y = 0; y < 192; y++) { col0.push_back(s.px(48 + 3, 48 + y)); col1.push_back(s.px(56 + 3, 48 + y)); }
  CHECK(std::set<uint8_t>(col1.begin(), col1.end()) == std::set<uint8_t>{0});
  int steps = 0;
  for (int y = 1; y < 8; y++) if ((((int)col0[y] - (int)col0[y - 1] + 8) % 8) == 1) steps++;
  EQ(steps, 7);
  CHECK(std::set<uint8_t>(col0.begin() + 8, col0.end()) == std::set<uint8_t>{0});
  s.run(1);
  std::vector<uint8_t> again;
  for (int y = 0; y < 192; y++) again.push_back(s.px(48 + 3, 48 + y));
  CHECK(again == col0);
}

TEST_CASE("testBeeperFrequencyAndAmplitude") {
  Spec s;
  s.recordAudio = true;
  Bytes code = {0xF3,
                0x3E, 0x10, 0xD3, 0xFE, 0x06, 100, 0x10, 0xFE,
                0xAF, 0xD3, 0xFE, 0x06, 100, 0x10, 0xFE, 0x18, 0xEF};
  CHECK(s.load(makeSna(code), "b.sna").first);
  s.run(50);
  int period = 7 + 11 + 7 + (13 * 99 + 8) + 4 + 11 + 7 + (13 * 99 + 8) + 12;
  double expected = 3500000.0 / (double)period;
  REQUIRE(s.audio.size() >= 40000);
  std::vector<float> a(s.audio.end() - 40000, s.audio.end());
  EQ(a.size(), 40000);
  int crossings = 0;
  for (size_t i = 1; i < a.size(); i++) if (a[i - 1] < 0 && a[i] >= 0) crossings++;
  CHECK(std::fabs((double)crossings - expected * 40000.0 / 48000.0) <= expected * 0.01);
  float mx = *std::max_element(a.begin(), a.end());
  CHECK(mx > 0.15);
  CHECK(mx <= 1.0);
  double sum = 0;
  for (float v : a) sum += v;
  CHECK(std::fabs(sum) / (double)a.size() < 0.01);
  CHECK(std::fabs((double)s.audio.size() / 50.0 - 958.4) <= 3);
}

TEST_CASE("testAudioBufferIsBounded") {
  Spec s;
  for (int i = 0; i < 2000; i++) zx_machine_run_frame(s.m);
  std::vector<float> buf(200000);
  size_t n = zx_machine_audio_read(s.m, buf.data(), buf.size());
  CHECK(n > 0);
  CHECK(n <= 65536);
  EQ(zx_machine_audio_read(s.m, buf.data(), buf.size()), 0);
}

TEST_CASE("testSnapshotZ80RoundTrip") {
  Spec a;
  a.run(120);
  size_t n = zx_machine_save_z80(a.m, nullptr, 0);
  Bytes z(n);
  n = zx_machine_save_z80(a.m, z.data(), z.size());
  EQ(n, z.size());
  Spec b;
  auto r = b.load(z, "x.z80");
  CHECK_MESSAGE(r.first, r.second);
  CHECK(b.bytes(0x4000, 0xC000) == a.bytes(0x4000, 0xC000));
  a.run(10); b.run(10);
  CHECK(a.bytes(0x4000, 0xC000) == b.bytes(0x4000, 0xC000));
  EQ(zx_machine_pc(a.m), zx_machine_pc(b.m));
  EQ(zx_machine_frame_tstate(a.m), zx_machine_frame_tstate(b.m));
  CHECK((a.screenText()[23].find("1982") != std::string::npos && b.screenText()[23].find("1982") != std::string::npos));
}

TEST_CASE("testSnapshotRejects128K") {
  Spec s;
  Bytes z(86 + 100, 0);
  z[30] = 54; z[34] = 4;
  auto r = s.load(z, "x.z80");
  CHECK_FALSE(r.first);
  CHECK_MESSAGE(r.second.find("48K") != std::string::npos, r.second);
  Bytes big(27 + 131072 + 4, 0);
  auto r2 = s.load(big, "x.sna");
  CHECK_FALSE(r2.first);
  CHECK_MESSAGE(r2.second.find("128K") != std::string::npos, r2.second);
}

TEST_CASE("testZ80V1Uncompressed") {
  Bytes z(30 + 49152, 0);
  z[6] = 0x00; z[7] = 0x80; z[8] = 0x00; z[9] = 0x70; z[12] = 0x0A;
  z[29] = 1;
  z[30 + 0x4000] = 0x18; z[30 + 0x4001] = 0xFE;
  Spec s;
  auto r = s.load(z, "v1.z80");
  CHECK_MESSAGE(r.first, r.second);
  s.run(1);
  EQ(zx_machine_pc(s.m) & 0xFFFE, 0x8000);
  EQ(zx_machine_border(s.m), 5);
}

TEST_CASE("testTimingTestSnapshotLoads") {
  Spec s;
  auto r = s.loadFile("testdata/tests/timing_tests_48k_v1.0.z80");
  CHECK_MESSAGE(r.first, r.second);
  s.run(300);
  CHECK_MESSAGE(s.screenContains("TYPE1 (Early) timings detected"), s.screenDump());
}

TEST_SUITE_END();
