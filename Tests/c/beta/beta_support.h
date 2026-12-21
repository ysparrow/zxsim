// Port of Tests/ZXBetaTests/BetaTestSupport.swift
#pragma once
#include <cstring>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "../test_util.h"
extern "C" {
#include "zxbeta.h"
}

namespace zxb {
using Bytes = std::vector<uint8_t>;
#define EQ(a, b) CHECK((long long)(a) == (long long)(b))
#define NE(a, b) CHECK((long long)(a) != (long long)(b))

inline Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
inline Bytes slice(const Bytes& a, size_t from, size_t to) { return Bytes(a.begin() + from, a.begin() + to); }
inline Bytes rep(uint8_t v, size_t n) { return Bytes(n, v); }

/// Drives the Beta 128 through its ports with a fake T-state clock, the way TR-DOS would.
struct Rig {
  ZXBeta* b;
  uint64_t t = 5000;
  bool side0 = true;
  int drive = 0;

  Rig() : b(zx_beta_create()) {}
  ~Rig() { zx_beta_free(b); }
  Rig(const Rig&) = delete;

  uint8_t out(uint16_t port, uint8_t v) { zx_beta_out(b, port, v, t); t += 11; return v; }
  uint8_t inp(uint16_t port) { uint8_t v = zx_beta_in(b, port, t); t += 11; return v; }
  void sys() { out(0xFF, (uint8_t)((0x3C | drive) & ~(side0 ? 0 : 0x10))); }
  void power() {
    out(0xFF, 0x38); out(0xFF, 0x3C);
    waitIntrq();
    inp(0x1F);
  }
  uint8_t status() { return inp(0x1F); }
  void cmd(uint8_t c) { out(0x1F, c); }
  bool intrq() { return (inp(0xFF) & 0x80) != 0; }
  bool drq() { return (inp(0xFF) & 0x40) != 0; }

  std::optional<uint64_t> waitIntrq(uint64_t limit = 20000000, uint64_t poll = 40) {
    uint64_t t0 = t;
    while (t - t0 < limit) {
      if (intrq()) return t - t0;
      t += poll;
    }
    return std::nullopt;
  }
  uint8_t runType1(uint8_t c) {
    cmd(c);
    CHECK(waitIntrq().has_value());
    return status();
  }
  uint8_t seek(uint8_t trk, bool verify = false) {
    out(0x7F, trk);
    return runType1(0x10 | (verify ? 4 : 0));
  }

  struct Stream { Bytes data; std::vector<uint64_t> times; };
  Stream readStream(uint64_t poll = 6, uint64_t limit = 30000000) {
    Stream r;
    uint64_t t0 = t;
    while (t - t0 < limit) {
      uint8_t s = inp(0xFF);
      if (s & 0x40) { r.times.push_back(t); r.data.push_back(inp(0x7F)); }
      else if (s & 0x80) break;
      t += poll;
    }
    return r;
  }
  void writeStream(const Bytes& bytes, uint8_t pad = 0x4E, uint64_t poll = 6, uint64_t limit = 30000000) {
    size_t i = 0;
    uint64_t t0 = t;
    while (t - t0 < limit) {
      uint8_t s = inp(0xFF);
      if (s & 0x40) { out(0x7F, i < bytes.size() ? bytes[i] : pad); i++; }
      else if (s & 0x80) break;
      t += poll;
    }
  }
  struct Sector { Bytes data; uint8_t status; };
  Sector readSector(uint8_t track, uint8_t sector, bool multi = false) {
    out(0x3F, track); out(0x5F, sector);
    cmd(multi ? 0x90 : 0x80);
    auto r = readStream();
    uint8_t s = status();
    return {r.data, s};
  }
  uint8_t writeSector(uint8_t track, uint8_t sector, const Bytes& data) {
    out(0x3F, track); out(0x5F, sector);
    cmd(0xA0);
    writeStream(data);
    return status();
  }
};

inline uint8_t fillByte(int logicalSector, int i) { return (uint8_t)(logicalSector * 13 + i + 1); }

inline Bytes makeTRD(int logical = 160) {
  Bytes img((size_t)logical * 4096, 0);
  for (int l = 0; l < logical * 16; l++)
    for (int i = 0; i < 256; i++) img[l * 256 + i] = fillByte(l, i);
  if (logical >= 1) {
    int info = 0x800;
    img[info + 0xE1] = 0; img[info + 0xE2] = 1;
    img[info + 0xE3] = logical == 160 ? 0x16 : (logical == 80 ? 0x17 : 0x19);
    img[info + 0xE7] = 0x10;
  }
  return img;
}

struct InsertResult { bool ok; std::string err; };
inline InsertResult insertImg(Rig& r, const Bytes& img, const char* hint = "a.trd", int drive = 0) {
  char err[128] = {0};
  int ok = zx_beta_insert(r.b, drive, img.data(), img.size(), hint, err, 128);
  return {ok == 1, std::string(err)};
}

inline uint16_t crc16(const Bytes& bytes) {
  uint16_t crc = 0xFFFF;
  for (uint8_t b : bytes) {
    crc ^= (uint16_t)((uint16_t)b << 8);
    for (int i = 0; i < 8; i++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
  }
  return crc;
}

inline Bytes exportTrd(const ZXBeta* b, int drive = 0) {
  size_t n = zx_beta_export_trd(b, drive, nullptr, 0);
  Bytes out(n);
  zx_beta_export_trd(b, drive, out.data(), n);
  return out;
}
}  // namespace zxb
