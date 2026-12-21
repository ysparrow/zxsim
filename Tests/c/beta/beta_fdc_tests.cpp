// Port of Tests/ZXBetaTests/BetaFDCTests.swift
#include <cmath>
#include <memory>
#include "beta_support.h"
using namespace zxb;

namespace {
std::unique_ptr<Rig> rig(const Bytes* img = nullptr) {
  auto r = std::make_unique<Rig>();
  auto res = insertImg(*r, img ? *img : makeTRD());
  CHECK_MESSAGE(res.ok, res.err);
  r->power();
  return r;
}
Bytes fillSector(int logical) { Bytes b; for (int i = 0; i < 256; i++) b.push_back(fillByte(logical, i)); return b; }
}  // namespace

TEST_SUITE_BEGIN("BetaFDCTests");

TEST_CASE("testPorts") {
  for (int p : {0x1F, 0x3F, 0x5F, 0x7F, 0xFF, 0xFF1F, 0x01FF}) CHECK_MESSAGE(zx_beta_handles_port((uint16_t)p) == 1, p);
  for (int p : {0xFE, 0x9F, 0xBF, 0xDF, 0x1E, 0x00}) CHECK_MESSAGE(zx_beta_handles_port((uint16_t)p) == 0, p);
}

TEST_CASE("testResetRestoresAndSetsSector1") {
  auto r = rig();
  EQ(r->inp(0x5F), 1);
  EQ(r->inp(0x3F), 0);
  uint8_t s = r->status();
  EQ(s & 0x01, 0);
  NE(s & 0x04, 0);
}

TEST_CASE("testRestoreSeekStatus") {
  auto r = rig();
  uint64_t t0 = r->t;
  uint8_t s = r->seek(5, true);
  EQ(r->inp(0x3F), 5);
  EQ(s & 0x01, 0);
  CHECK_MESSAGE((s & 0x10) == 0, "seek error");
  CHECK_MESSAGE((s & 0x04) == 0, "TR00 must be clear");
  CHECK_MESSAGE(r->t - t0 > 5ull * 6 * 3500, "5 steps at 6 ms");
  s = r->runType1(0x08);
  NE(s & 0x04, 0);
  CHECK_MESSAGE((s & 0x20) != 0, "head loaded with h=1 and HLT");
  EQ(r->inp(0x3F), 0);
  r->out(0x7F, 3);
  r->cmd(0x10);
  EQ(r->status() & 1, 1);
  CHECK(r->waitIntrq().has_value());
}

TEST_CASE("testIntrqClearedByStatusRead") {
  auto r = rig();
  r->seek(2);
  CHECK_FALSE(r->intrq());
  r->cmd(0x0B);
  r->waitIntrq();
  CHECK(r->intrq());
  r->status();
  CHECK_FALSE(r->intrq());
}

TEST_CASE("testStepCommands") {
  auto r = rig();
  uint8_t s = r->runType1(0x50);
  EQ(r->inp(0x3F), 1);
  EQ(s & 4, 0);
  s = r->runType1(0x40);
  EQ(r->inp(0x3F), 1);
  r->out(0x3F, 2);
  s = r->runType1(0x70);
  EQ(r->inp(0x3F), 1);
  s = r->runType1(0x60);
  EQ(r->inp(0x3F), 1);
  s = r->runType1(0x30);
  EQ(r->inp(0x3F), 0);
  CHECK_MESSAGE((s & 4) != 0, "physically at track 0 after 2 in + 2 out");
}

TEST_CASE("testStepRates") {
  auto r = rig();
  r->out(0x7F, 10);
  uint64_t t0 = r->t;
  r->cmd(0x13);
  r->waitIntrq();
  uint64_t dt = r->t - t0;
  CHECK(dt > 10ull * 30 * 3500);
  CHECK(dt < 10ull * 30 * 3500 + 20000);
}

TEST_CASE("testSeekVerifyFailsOnMissingTrack") {
  Bytes img = makeTRD(80);
  img[0x8E3] = 0x17;
  auto r = rig(&img);
  int c = 0, s = 0;
  EQ(zx_beta_geometry(r->b, 0, &c, &s), 1);
  EQ(c, 40); EQ(s, 2);
  uint8_t st = r->seek(41, true);
  CHECK_MESSAGE((st & 0x10) != 0, "seek error");
  r->runType1(0x0C);
  EQ(r->seek(39, true) & 0x10, 0);
}

TEST_CASE("testGeometryDetection") {
  Rig r;
  CHECK(insertImg(r, makeTRD(40)).ok);
  int c = 0, s = 0;
  EQ(zx_beta_geometry(r.b, 0, &c, &s), 1);
  EQ(c, 40); EQ(s, 1);
  CHECK(insertImg(r, makeTRD()).ok);
  zx_beta_geometry(r.b, 0, &c, &s);
  EQ(c, 80); EQ(s, 2);
  Bytes big = makeTRD() + Bytes(8192 * 2, 0);
  CHECK(insertImg(r, big).ok);
  zx_beta_geometry(r.b, 0, &c, &s);
  EQ(c, 82);
  EQ(zx_beta_export_trd(r.b, 0, nullptr, 0), 82 * 8192);
  CHECK_FALSE(insertImg(r, {1, 2, 3}).ok);
}

TEST_CASE("testReadSector9ByteByByte") {
  auto r = rig();
  auto res = r->readSector(0, 9);
  EQ(res.data.size(), 256);
  Bytes expect = fillSector(8);
  expect[0xE1] = 0; expect[0xE2] = 1; expect[0xE3] = 0x16; expect[0xE7] = 0x10;
  CHECK(res.data == expect);
  CHECK_MESSAGE((res.status & 0x1D) == 0, "no busy/CRC/RNF/LD: " << (int)res.status);
}

TEST_CASE("testByteSpacing") {
  auto r = rig();
  r->out(0x3F, 0); r->out(0x5F, 9);
  r->cmd(0x80);
  auto res = r->readStream(1);
  EQ(res.data.size(), 256);
  for (size_t i = 1; i < res.times.size(); i++) {
    long d = (long)res.times[i] - (long)res.times[i - 1];
    CHECK_MESSAGE(std::labs(d - 112) <= 14, "delta " << d << " at " << i);
  }
  long rot = (long)(res.times[0] % 700000);
  CHECK_MESSAGE((rot % 112 < 30 || rot % 112 > 100), "byte aligned to rotation, rot=" << rot);
}

TEST_CASE("testMultiSectorRead") {
  auto r = rig();
  r->seek(3);
  auto res = r->readSector(3, 1, true);
  EQ(res.data.size(), 4096);
  Bytes expect;
  for (int s = 0; s < 16; s++) expect = expect + fillSector(3 * 32 + s);
  CHECK(res.data == expect);
  CHECK_MESSAGE((res.status & 0x10) != 0, "RNF after sector 16");
  EQ(r->inp(0x5F), 17);
}

TEST_CASE("testMultiSectorSpeedMatchesInterleave") {
  auto r = rig();
  r->seek(1);
  uint64_t t0 = r->t;
  r->readSector(1, 1, true);
  CHECK(r->t - t0 < 3ull * 700000 + 5ull * 700000);
}

TEST_CASE("testSideSelect") {
  auto r = rig();
  r->side0 = false; r->sys();
  auto up = r->readSector(0, 1);
  CHECK(up.data == fillSector(16));
  r->side0 = true; r->sys();
  auto lo = r->readSector(0, 1);
  CHECK(lo.data == fillSector(0));
}

TEST_CASE("testSideCompareFlag") {
  auto r = rig();
  r->out(0x3F, 0); r->out(0x5F, 1);
  r->cmd(0x80 | 0x02 | 0x08);
  auto res = r->readStream(6, 8000000);
  CHECK(res.data.empty());
  NE(r->status() & 0x10, 0);
  r->out(0x5F, 1);
  r->cmd(0x80 | 0x02);
  EQ(r->readStream().data.size(), 256);
}

TEST_CASE("testWriteThenReadBack") {
  auto r = rig();
  r->seek(2);
  Bytes payload;
  for (int i = 0; i < 256; i++) payload.push_back((uint8_t)(i * 3 + 7));
  uint8_t st = r->writeSector(2, 5, payload);
  CHECK_MESSAGE((st & 0x5D) == 0, "status " << (int)st);
  EQ(zx_beta_is_dirty(r->b, 0), 1);
  auto back = r->readSector(2, 5);
  CHECK(back.data == payload);
  CHECK(r->readSector(2, 6).data == fillSector(2 * 32 + 5));
  Bytes out = exportTrd(r->b);
  size_t off = (2 * 2 * 16 + 4) * 256;
  CHECK(slice(out, off, off + 256) == payload);
  EQ(zx_beta_track_dirty(r->b, 0, 2, 0), 1);
  EQ(zx_beta_track_dirty(r->b, 0, 3, 0), 0);
  zx_beta_clear_dirty(r->b, 0);
  EQ(zx_beta_is_dirty(r->b, 0), 0);
}

TEST_CASE("testDeletedMarkWrite") {
  auto r = rig();
  r->out(0x3F, 0); r->out(0x5F, 2);
  r->cmd(0xA1);
  r->writeStream(rep(0x55, 256));
  r->status();
  auto res = r->readSector(0, 2);
  CHECK_MESSAGE((res.status & 0x20) != 0, "record type");
  REQUIRE(res.data.size() > 10);
  EQ(res.data[10], 0x55);
}

TEST_CASE("testWriteProtect") {
  auto r = rig();
  zx_beta_set_write_protect(r->b, 0, 1);
  EQ(zx_beta_get_write_protect(r->b, 0), 1);
  uint8_t st = r->writeSector(0, 3, rep(0, 256));
  NE(st & 0x40, 0);
  EQ(st & 1, 0);
  EQ(zx_beta_is_dirty(r->b, 0), 0);
  CHECK(r->readSector(0, 3).data == fillSector(2));
  NE(r->runType1(0x00) & 0x40, 0);
}

TEST_CASE("testReadAddress") {
  auto r = rig();
  r->seek(3);
  r->cmd(0xC0);
  auto res = r->readStream();
  REQUIRE(res.data.size() == 6);
  EQ(res.data[0], 3); EQ(res.data[1], 0);
  EQ(res.data[3], 1);
  CHECK((res.data[2] >= 1 && res.data[2] <= 16));
  uint16_t crc = crc16(Bytes{0xA1, 0xA1, 0xA1, 0xFE} + slice(res.data, 0, 4));
  EQ(res.data[4], (uint8_t)(crc >> 8)); EQ(res.data[5], (uint8_t)(crc & 0xFF));
  CHECK_MESSAGE(r->inp(0x5F) == 3, "track address copied to sector register");
  EQ(r->status() & 0x1C, 0);
  std::set<uint8_t> seen;
  for (int i = 0; i < 16; i++) { r->cmd(0xC0); auto d = r->readStream().data; if (d.size() > 2) seen.insert(d[2]); }
  CHECK(seen.size() > 8);
}

TEST_CASE("testReadTrack") {
  auto r = rig();
  r->seek(1);
  r->cmd(0xE0);
  auto res = r->readStream(3);
  EQ(res.data.size(), 6250);
  int ids = 0;
  const Bytes& d = res.data;
  for (size_t i = 0; i + 8 < d.size(); i++)
    if (d[i] == 0xA1 && d[i + 1] == 0xA1 && d[i + 2] == 0xA1 && d[i + 3] == 0xFE) { ids++; EQ(d[i + 4], 1); }
  EQ(ids, 16);
  Bytes pat;
  for (int i = 0; i < 16; i++) pat.push_back(fillByte(32, i));
  bool found = false;
  for (size_t i = 0; i + 16 < d.size() && !found; i++) if (std::equal(pat.begin(), pat.end(), d.begin() + i)) found = true;
  CHECK(found);
}

TEST_CASE("testForceInterrupt") {
  auto r = rig();
  r->out(0x3F, 0); r->out(0x5F, 4);
  r->cmd(0x80);
  r->t += 200000;
  EQ(r->status() & 1, 1);
  r->cmd(0xD0);
  CHECK_FALSE(r->intrq());
  EQ(r->status() & 1, 0);
  r->cmd(0xD8);
  CHECK(r->intrq());
  r->status();
  CHECK_FALSE(r->intrq());
  r->cmd(0xD0);
  CHECK_FALSE(r->intrq());
  r->cmd(0xD4);
  CHECK_FALSE(r->intrq());
  CHECK(r->waitIntrq(800000).has_value());
  r->cmd(0xD0);
  CHECK_FALSE(r->waitIntrq(1500000).has_value());
}

TEST_CASE("testIndexBitInType1Status") {
  auto r = rig();
  int seen = 0, total = 0;
  uint64_t t0 = r->t;
  while (r->t - t0 < 700000ull * 2) {
    if (r->status() & 2) seen++;
    total++;
    r->t += 100;
  }
  CHECK(seen > 0);
  CHECK(seen < total / 10);
}

TEST_CASE("testWriteTrackFormatThenRead") {
  auto r = rig();
  r->seek(7);
  EQ(r->inp(0x3F), 7);
  Bytes s = rep(0x4E, 80) + rep(0, 12) + rep(0xF6, 3) + Bytes{0xFC} + rep(0x4E, 50);
  for (int sec = 1; sec <= 16; sec++) {
    s = s + rep(0, 12) + rep(0xF5, 3) + Bytes{0xFE, 7, 0, (uint8_t)sec, 1, 0xF7} + rep(0x4E, 22);
    s = s + rep(0, 12) + rep(0xF5, 3) + Bytes{0xFB} + rep((uint8_t)(0xA0 + sec), 256) + Bytes{0xF7} + rep(0x4E, 54);
  }
  r->cmd(0xF0);
  r->writeStream(s);
  uint8_t st = r->status();
  CHECK_MESSAGE((st & 0x5D) == 0, "status " << (int)st);
  EQ(zx_beta_track_dirty(r->b, 0, 7, 0), 1);
  for (int sec : {1, 5, 16}) {
    auto res = r->readSector(7, (uint8_t)sec);
    CHECK_MESSAGE(res.data == rep((uint8_t)(0xA0 + sec), 256), "sector " << sec);
    CHECK_MESSAGE((res.status & 0x1C) == 0, "sector " << sec << " status " << (int)res.status);
  }
  r->cmd(0xC0); uint8_t a = r->readStream().data[2];
  r->cmd(0xC0); uint8_t b = r->readStream().data[2];
  CHECK_MESSAGE((b == a % 16 + 1 || b == a), "a=" << (int)a << " b=" << (int)b);
  EQ(r->readSector(7, 17).status & 0x10, 0x10);
}

TEST_CASE("testWriteTrackFormatsBlankDisk") {
  Rig r;
  EQ(zx_beta_insert_blank(r.b, 0, 80, 2), 1);
  r.power();
  r.out(0x3F, 0); r.out(0x5F, 1);
  r.cmd(0x80);
  CHECK(r.waitIntrq().has_value());
  NE(r.status() & 0x10, 0);
}

TEST_CASE("testBadCRCInWriteTrack") {
  auto r = rig();
  Bytes s = rep(0x4E, 100) + rep(0, 12) + rep(0xF5, 3) + Bytes{0xFE, 0, 0, 1, 1, 0xF7} + rep(0x4E, 22);
  s = s + rep(0, 12) + rep(0xF5, 3) + Bytes{0xFB} + rep(0x11, 256) + Bytes{0x12, 0x34};
  r->cmd(0xF0);
  r->writeStream(s);
  r->status();
  auto res = r->readSector(0, 1);
  CHECK_MESSAGE((res.status & 0x08) != 0, "CRC error expected");
}

TEST_CASE("testLostDataOnRead") {
  auto r = rig();
  r->out(0x3F, 0); r->out(0x5F, 2);
  r->cmd(0x80);
  CHECK(r->waitIntrq(5000000, 1000).has_value());
  uint8_t st = r->status();
  CHECK_MESSAGE((st & 0x04) != 0, "lost data, status " << (int)st);
  EQ(st & 1, 0);
}

TEST_CASE("testSlowCPULosesData") {
  auto r = rig();
  r->out(0x3F, 0); r->out(0x5F, 2);
  r->cmd(0x80);
  int got = 0;
  uint64_t t0 = r->t;
  while (r->t - t0 < 5000000) {
    uint8_t s = r->inp(0xFF);
    if (s & 0x40) { r->inp(0x7F); got++; }
    else if (s & 0x80) break;
    r->t += 150;
  }
  CHECK(got < 256);
  NE(r->status() & 0x04, 0);
}

TEST_CASE("testLostDataOnWriteTrack") {
  auto r = rig();
  r->cmd(0xF0);
  r->t += 100;
  CHECK(r->drq());
  r->out(0x7F, 0x4E);
  r->t += 2000000;
  CHECK((r->drq() || r->intrq()));
  r->t += 100000;
  uint8_t st = r->status();
  NE(st & 0x04, 0);
  EQ(st & 1, 0);
  CHECK(r->readSector(0, 1).data == fillSector(0));
}

TEST_CASE("testNoDiskIsNotReady") {
  Rig r;
  r.power();
  NE(r.status() & 0x80, 0);
  r.cmd(0x80);
  CHECK(r.waitIntrq(100000).has_value());
  NE(r.status() & 0x80, 0);
  EQ(zx_beta_has_disk(r.b, 0), 0);
}

TEST_CASE("testDriveSelect") {
  auto r = rig();
  Bytes img = makeTRD(160);
  for (auto& v : img) v = (uint8_t)(v + 1);
  CHECK(insertImg(*r, img, "a.trd", 2).ok);
  r->drive = 2; r->sys();
  r->inp(0x1F);
  auto res = r->readSector(0, 1);
  REQUIRE(!res.data.empty());
  EQ(res.data[0], (uint8_t)(fillByte(0, 0) + 1));
  r->drive = 1; r->sys();
  CHECK_MESSAGE((r->status() & 0x80) != 0, "drive 1 empty");
  r->drive = 0; r->sys();
  EQ(r->status() & 0x80, 0);
}

TEST_CASE("testActivity") {
  auto r = rig();
  int d = -1;
  EQ(zx_beta_activity(r->b, &d), 0);
  r->out(0x7F, 20);
  r->cmd(0x10);
  EQ(zx_beta_activity(r->b, &d), 1);
  EQ(d, 0);
  r->t += 20000000;
  zx_beta_sync(r->b, r->t);
  EQ(zx_beta_activity(r->b, &d), 0);
}

TEST_SUITE_END();
