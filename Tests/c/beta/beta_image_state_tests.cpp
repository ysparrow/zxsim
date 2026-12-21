// Port of Tests/ZXBetaTests/BetaImageTests.swift and BetaStateTests.swift
#include <memory>
#include "beta_support.h"
using namespace zxb;

namespace {
std::pair<Bytes, std::vector<Bytes>> makeSCL(bool corruptSum = false) {
  Bytes s = {'S', 'I', 'N', 'C', 'L', 'A', 'I', 'R'};
  s.push_back(2);
  auto hdr = [](const std::string& name, uint8_t ty, uint16_t start, uint16_t len, uint8_t secs) {
    Bytes h(name.begin(), name.end());
    while (h.size() < 8) h.push_back(0x20);
    h = h + Bytes{ty, (uint8_t)(start & 0xFF), (uint8_t)(start >> 8), (uint8_t)(len & 0xFF), (uint8_t)(len >> 8), secs};
    return h;
  };
  s = s + hdr("FILE1", 0x42, 0x1234, 300, 2);
  s = s + hdr("CODE", 0x43, 0x8000, 600, 3);
  std::vector<Bytes> files(2);
  for (int i = 0; i < 512; i++) files[0].push_back((uint8_t)(i + 1));
  for (int i = 0; i < 768; i++) files[1].push_back((uint8_t)(i * 5 + 2));
  for (auto& f : files) s = s + f;
  uint32_t sum = 0;
  for (uint8_t b : s) sum += b;
  if (corruptSum) sum ^= 0x55;
  s = s + Bytes{(uint8_t)(sum & 0xFF), (uint8_t)((sum >> 8) & 0xFF), (uint8_t)((sum >> 16) & 0xFF), (uint8_t)(sum >> 24)};
  return {s, files};
}
Bytes sclMagic() { return {'S', 'I', 'N', 'C', 'L', 'A', 'I', 'R'}; }
}  // namespace

TEST_SUITE_BEGIN("BetaImageTests");

TEST_CASE("testSCLToTRDStructure") {
  Rig r;
  auto [scl, files] = makeSCL();
  auto res = insertImg(r, scl, "game.scl");
  CHECK(res.ok);
  CHECK_MESSAGE(res.err == "", "good checksum gives no warning");
  Bytes t = exportTrd(r.b);
  REQUIRE(t.size() == 655360);
  CHECK(slice(t, 0, 8) == Bytes({'F', 'I', 'L', 'E', '1', ' ', ' ', ' '}));
  EQ(t[8], 0x42);
  EQ(t[9] | t[10] << 8, 0x1234);
  EQ(t[11] | t[12] << 8, 300);
  EQ(t[13], 2); EQ(t[14], 0); EQ(t[15], 1);
  CHECK(slice(t, 16, 20) == Bytes({'C', 'O', 'D', 'E'}));
  EQ(t[16 + 8], 0x43);
  EQ(t[16 + 13], 3); EQ(t[16 + 14], 2); EQ(t[16 + 15], 1);
  CHECK_MESSAGE(t[32] == 0, "end of catalog");
  CHECK(slice(t, 4096, 4096 + 512) == files[0]);
  CHECK(slice(t, 4096 + 512, 4096 + 512 + 768) == files[1]);
  int i = 0x800;
  EQ(t[i + 0xE1], 5);
  EQ(t[i + 0xE2], 1);
  EQ(t[i + 0xE3], 0x16);
  EQ(t[i + 0xE4], 2);
  EQ(t[i + 0xE5] | t[i + 0xE6] << 8, 2560 - 21);
  EQ(t[i + 0xE7], 0x10);
  EQ(t[i + 0xEA], 0x20);
  EQ(t[i + 0xF4], 0);
  CHECK(slice(t, i + 0xF5, i + 0xFD) == Bytes(8, ' '));
  int c = 0, s = 0;
  zx_beta_geometry(r.b, 0, &c, &s);
  EQ(c, 80); EQ(s, 2);
}

TEST_CASE("testSCLChecksumWarning") {
  Rig r;
  auto res = insertImg(r, makeSCL(true).first, "x.scl");
  CHECK(res.ok);
  CHECK_MESSAGE(res.err.find("checksum") != std::string::npos, res.err);
  EQ(zx_beta_has_disk(r.b, 0), 1);
}

TEST_CASE("testSCLReadThroughFDC") {
  Rig r;
  auto [scl, files] = makeSCL();
  CHECK(insertImg(r, scl, "g.scl").ok);
  r.power();
  r.seek(0);
  auto cat = r.readSector(0, 1);
  REQUIRE(cat.data.size() >= 5);
  CHECK(slice(cat.data, 0, 5) == Bytes({'F', 'I', 'L', 'E', '1'}));
  auto info = r.readSector(0, 9);
  REQUIRE(info.data.size() > 0xE7);
  EQ(info.data[0xE3], 0x16);
  EQ(info.data[0xE7], 0x10);
  EQ(info.data[0xE4], 2);
  r.side0 = false; r.sys();
  auto f = r.readSector(0, 3);
  CHECK(f.data == slice(files[1], 0, 256));
}

TEST_CASE("testBadSCL") {
  Rig r;
  Bytes s = sclMagic(); s.push_back(3);
  CHECK_FALSE(insertImg(r, s, "x.scl").ok);
  CHECK_FALSE(insertImg(r, sclMagic(), "x.scl").ok);
  CHECK_MESSAGE(insertImg(r, sclMagic() + Bytes{0}, "x.scl").ok, "empty SCL is valid");
}

TEST_CASE("testTRDExportRoundTrip") {
  Rig r;
  Bytes img = makeTRD();
  CHECK(insertImg(r, img).ok);
  CHECK(exportTrd(r.b) == img);
  zx_beta_eject(r.b, 0);
  EQ(zx_beta_has_disk(r.b, 0), 0);
  Bytes ss = makeTRD(40);
  CHECK(insertImg(r, ss).ok);
  CHECK(exportTrd(r.b) == ss);
}

TEST_CASE("testInterleaveOption") {
  Rig r;
  CHECK(insertImg(r, makeTRD()).ok);
  r.power();
  r.cmd(0xC0);
  auto order = [](Rig& r) {
    Bytes o;
    for (int i = 0; i < 16; i++) {
      r.cmd(0xC0);
      auto d = r.readStream().data;
      if (d.size() > 2) o.push_back(d[2]);
      r.t += 112 * 360 - 1500;
    }
    return o;
  };
  Bytes o2 = order(r);
  CHECK_FALSE(o2.empty());
  zx_beta_set_interleave(r.b, 1);
  CHECK(insertImg(r, makeTRD()).ok);
  Bytes o1 = order(r);
  CHECK_FALSE(o1.empty());
  int asc = 0;
  for (size_t i = 1; i < o1.size(); i++) if ((int)o1[i] == (int)o1[i - 1] % 16 + 1) asc++;
  CHECK(asc > 8);
  int asc2 = 0;
  for (size_t i = 1; i < o2.size(); i++) if ((int)o2[i] == (int)o2[i - 1] % 16 + 1) asc2++;
  CHECK(asc2 < asc);
}

TEST_SUITE_END();

// ---------------------------------------------------------------- BetaStateTests
namespace {
Bytes saveB(const ZXBeta* b) {
  size_t n = zx_beta_save_state(b, nullptr, 0);
  CHECK(n > 0);
  Bytes out(n);
  CHECK(zx_beta_save_state(b, out.data(), n) == n);
  return out;
}
bool loadB(ZXBeta* b, const Bytes& d) {
  char err[128] = {0};
  return zx_beta_load_state(b, d.data(), d.size(), err, 128) == 1;
}
std::unique_ptr<Rig> cloneRig(Rig& r) {
  auto c = std::make_unique<Rig>();
  CHECK(loadB(c->b, saveB(r.b)));
  c->t = r.t; c->side0 = r.side0; c->drive = r.drive;
  return c;
}
std::unique_ptr<Rig> ready() {
  auto r = std::make_unique<Rig>();
  CHECK(insertImg(*r, makeTRD()).ok);
  r->power();
  r->sys();
  r->seek(5);
  return r;
}
}  // namespace

TEST_SUITE_BEGIN("BetaStateTests");

TEST_CASE("testSaveLoadSaveIsIdentical") {
  auto r = ready();
  zx_beta_set_write_protect(r->b, 1, 1);
  Bytes s1 = saveB(r->b);
  Rig c;
  CHECK(loadB(c.b, s1));
  CHECK(saveB(c.b) == s1);
  EQ(zx_beta_get_write_protect(c.b, 1), 1);
  EQ(zx_beta_has_disk(c.b, 0), 1);
  EQ(zx_beta_has_disk(c.b, 1), 0);
  CHECK(exportTrd(c.b) == exportTrd(r->b));
}

TEST_CASE("testReadInProgressContinuesWithIdenticalByteTimes") {
  auto r = ready();
  r->out(0x3F, 5); r->out(0x5F, 3);
  r->cmd(0x80);
  int got = 0;
  while (got < 100) {
    if (r->drq()) { r->inp(0x7F); got++; }
    r->t += 6;
  }
  auto c = cloneRig(*r);
  auto ra = r->readStream(), rc = c->readStream();
  EQ(ra.data.size(), 156);
  CHECK(ra.data == rc.data);
  CHECK(ra.times == rc.times);
  uint8_t sa = r->status();
  uint8_t sc = c->status();
  EQ(sa, sc);
}

TEST_CASE("testWriteInProgressFinishesOnTheCopyAndDirtyFlagsMatch") {
  auto r = ready();
  Bytes payload;
  for (int i = 0; i < 256; i++) payload.push_back((uint8_t)(i * 5 + 3));
  r->out(0x3F, 5); r->out(0x5F, 7);
  r->cmd(0xA0);
  size_t i = 0;
  while (i < 120) {
    if (r->drq()) { r->out(0x7F, payload[i]); i++; }
    r->t += 6;
  }
  EQ(zx_beta_is_dirty(r->b, 0), 1);
  auto c = cloneRig(*r);
  for (Rig* rig : {r.get(), c.get()}) {
    size_t k = i;
    uint64_t t0 = rig->t;
    while (rig->t - t0 < 30000000) {
      uint8_t s = rig->inp(0xFF);
      if (s & 0x40) { rig->out(0x7F, k < 256 ? payload[k] : 0x4E); k++; }
      else if (s & 0x80) break;
      rig->t += 6;
    }
  }
  uint8_t sa = r->status();
  uint8_t sc = c->status();
  EQ(sa, sc);
  CHECK(exportTrd(r->b) == exportTrd(c->b));
  EQ(zx_beta_is_dirty(c->b, 0), 1);
  EQ(zx_beta_track_dirty(c->b, 0, 5, 0), 1);
  CHECK(c->readSector(5, 7).data == payload);
}

TEST_CASE("testBadStatesAreRejectedAndLeaveTheInterfaceUnchanged") {
  auto r = ready();
  Bytes good = saveB(r->b);
  Bytes before = good;
  std::vector<Bytes> bads = {slice(good, 0, good.size() / 2), slice(good, 0, 3), Bytes(), Bytes{'Z', 'X', 'B', 'S', 7}};
  for (auto& bad : bads) {
    CHECK_FALSE(loadB(r->b, bad));
    CHECK(saveB(r->b) == before);
  }
  Bytes corrupt = good;
  corrupt[5] = 0xFF; corrupt[6] = 0xFF; corrupt[7] = 0xFF; corrupt[8] = 0xFF;
  CHECK_FALSE(loadB(r->b, corrupt));
  CHECK(saveB(r->b) == before);
}

TEST_SUITE_END();
