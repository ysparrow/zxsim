// Port of Tests/ZXTapeTests/TapeTestSupport.swift
#pragma once
#include <cmath>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "../test_util.h"
extern "C" {
#include "zxtape.h"
}
#include "csw_vectors.h"

namespace zxt {
using Bytes = std::vector<uint8_t>;

#define EQ(a, b) CHECK((long long)(a) == (long long)(b))

inline Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }
inline Bytes str(const char* s) { return Bytes(s, s + std::strlen(s)); }
inline Bytes slice(const Bytes& a, size_t from, size_t to) { return Bytes(a.begin() + from, a.begin() + to); }

inline Bytes le16(int v) { return {(uint8_t)(v & 255), (uint8_t)((v >> 8) & 255)}; }
inline Bytes le24(int v) { return le16(v) + Bytes{(uint8_t)((v >> 16) & 255)}; }
inline Bytes le32(long long v) { return le16((int)(v & 0xFFFF)) + le16((int)((v >> 16) & 0xFFFF)); }

inline uint8_t xorSum(const Bytes& b) { uint8_t x = 0; for (uint8_t v : b) x ^= v; return x; }

inline Bytes stdBlock(uint8_t flag, const Bytes& payload) {
  Bytes body = Bytes{flag} + payload;
  body.push_back(xorSum(body));
  return body;
}
inline Bytes headerBlock(uint8_t type, const std::string& name, int length, int p1 = 0, int p2 = 0) {
  Bytes n(name.begin(), name.end());
  if (n.size() > 10) n.resize(10);
  while (n.size() < 10) n.push_back(0x20);
  return stdBlock(0, Bytes{type} + n + le16(length) + le16(p1) + le16(p2));
}
inline Bytes tapFile(const std::vector<Bytes>& blocks) {
  Bytes out;
  for (auto& b : blocks) out = out + le16((int)b.size()) + b;
  return out;
}
inline Bytes testPayload(int n, uint32_t seed = 1) {
  uint32_t s = seed * 2654435761u + 12345u;
  Bytes r;
  for (int i = 0; i < n; i++) { s = s * 1664525u + 1013904223u; r.push_back((uint8_t)(s >> 24)); }
  return r;
}
inline Bytes hexBytes(const char* hex) {
  Bytes b;
  size_t n = std::strlen(hex);
  for (size_t i = 0; i + 1 < n; i += 2) b.push_back((uint8_t)std::strtoul(std::string(hex + i, 2).c_str(), nullptr, 16));
  return b;
}

struct TZXBuilder {
  Bytes bytes = str("ZXTape!") + Bytes{0x1A, 1, 20};
  void add(uint8_t id, const Bytes& body = {}) { bytes.push_back(id); bytes = bytes + body; }
  void std_(const Bytes& data, int pause = 1000) { add(0x10, le16(pause) + le16((int)data.size()) + data); }
  void turbo(int pilot, int s1, int s2, int b0, int b1, int pilotN, int used, int pause, const Bytes& data) {
    add(0x11, le16(pilot) + le16(s1) + le16(s2) + le16(b0) + le16(b1) + le16(pilotN) + Bytes{(uint8_t)used}
               + le16(pause) + le24((int)data.size()) + data);
  }
  void tone(int len, int count) { add(0x12, le16(len) + le16(count)); }
  void pulses(const std::vector<int>& p) {
    Bytes b{(uint8_t)p.size()};
    for (int v : p) b = b + le16(v);
    add(0x13, b);
  }
  void pure(int b0, int b1, int used, int pause, const Bytes& data) {
    add(0x14, le16(b0) + le16(b1) + Bytes{(uint8_t)used} + le16(pause) + le24((int)data.size()) + data);
  }
  void direct(int ts, int used, int pause, const Bytes& data) {
    add(0x15, le16(ts) + le16(pause) + Bytes{(uint8_t)used} + le24((int)data.size()) + data);
  }
  void pause(int ms) { add(0x20, le16(ms)); }
  void dword(uint8_t id, const Bytes& body) { add(id, le32((long long)body.size()) + body); }
};

struct TapeDel { void operator()(ZXTape* t) const { if (t) zx_tape_free(t); } };
using TapeP = std::unique_ptr<ZXTape, TapeDel>;

inline TapeP openTape(const Bytes& bytes, ZXTapeFormat fmt = ZX_TAPE_AUTO) {
  char err[256] = {0};
  ZXTape* t = zx_tape_open(bytes.data(), bytes.size(), fmt, err, 256);
  INFO("open failed: " << err);
  REQUIRE(t != nullptr);
  return TapeP(t);
}

inline std::vector<uint32_t> runEdges(ZXTape* t, size_t limit = 5000000) {
  std::vector<uint32_t> out;
  uint32_t el = 0;
  while (out.size() < limit && zx_tape_next_edge(t, 0x7fffffff, &el) != 0) out.push_back(el);
  return out;
}
inline std::vector<uint32_t> pulseWidths(ZXTape* t) {
  zx_tape_play(t);
  auto v = runEdges(t);
  if (!v.empty()) v.erase(v.begin());
  return v;
}
inline std::vector<uint32_t> pollIntervals(ZXTape* t, uint32_t step = 59) {
  zx_tape_play(t);
  std::vector<uint32_t> out;
  int level = zx_tape_advance(t, 0);
  uint32_t count = 0;
  while (zx_tape_is_playing(t) != 0) {
    int l = zx_tape_advance(t, step);
    count++;
    if (l != level) { out.push_back(count * step); count = 0; level = l; }
  }
  if (!out.empty()) out.erase(out.begin());
  return out;
}

struct DecodeParams {
  uint32_t pilotLo = 1800, pilotHi = 2700;
  uint32_t syncMax = 1200;
  uint32_t bitThreshold = 2565;
  uint32_t pulseMax = 3000;
  int minPilot = 256;
};

inline std::vector<Bytes> decodeBits(const std::vector<uint32_t>& iv, const DecodeParams& p = DecodeParams()) {
  std::vector<Bytes> blocks;
  size_t i = 0, n = iv.size();
  while (i < n) {
    int run = 0;
    while (i < n && iv[i] >= p.pilotLo && iv[i] <= p.pilotHi) { run++; i++; }
    if (run < p.minPilot) { if (run == 0) i++; continue; }
    if (!(i + 1 < n && iv[i] < p.syncMax && iv[i + 1] < p.syncMax)) continue;
    i += 2;
    Bytes bits;
    while (i + 1 < n && iv[i] < p.pulseMax && iv[i + 1] < p.pulseMax) {
      bits.push_back(iv[i] + iv[i + 1] > p.bitThreshold ? 1 : 0);
      i += 2;
    }
    blocks.push_back(bits);
  }
  return blocks;
}
inline std::vector<Bytes> decodeBlocks(const std::vector<uint32_t>& iv, const DecodeParams& p = DecodeParams()) {
  std::vector<Bytes> out;
  for (auto& bits : decodeBits(iv, p)) {
    Bytes b;
    for (size_t k = 0; k < bits.size() - bits.size() % 8; k += 8) {
      uint8_t v = 0;
      for (size_t j = 0; j < 8; j++) v = (uint8_t)((v << 1) | bits[k + j]);
      b.push_back(v);
    }
    out.push_back(b);
  }
  return out;
}

struct WavOptions {
  int rate = 44100, bits = 16;
  bool isFloat = false;
  int channels = 1;
  float amp = 0.5f, dc = 0, noise = 0, lowpassHz = 0;
  bool invert = false;
  double tail = 0.2;
};

inline Bytes encodeWav(const std::vector<float>& s, const WavOptions& o) {
  Bytes pcm;
  int bytesPer = o.bits / 8;
  auto put = [&](float v) {
    float c = std::max(-1.0f, std::min(1.0f, v));
    if (o.isFloat) {
      uint32_t u; std::memcpy(&u, &c, 4);
      { auto tmp__ = le32((long long)u); pcm.insert(pcm.end(), tmp__.begin(), tmp__.end()); }
      return;
    }
    switch (o.bits) {
      case 8: pcm.push_back((uint8_t)std::max(0.0f, std::min(255.0f, std::round(c * 127) + 128))); break;
      case 16: { auto tmp__ = le16((int)(int16_t)std::round(c * 32767) & 0xFFFF); pcm.insert(pcm.end(), tmp__.begin(), tmp__.end()); } break;
      case 24: { auto tmp__ = le24((int)(int32_t)std::round(c * 8388607) & 0xFFFFFF); pcm.insert(pcm.end(), tmp__.begin(), tmp__.end()); } break;
      default: { auto tmp__ = le32((long long)((int64_t)(int32_t)std::llround((double)c * 2147483647.0) & 0xFFFFFFFFLL)); pcm.insert(pcm.end(), tmp__.begin(), tmp__.end()); }
    }
  };
  for (float v : s) {
    put(v);
    if (o.channels >= 2) put(v * 0.8f);
    if (o.channels >= 3) put(v * 0.6f);
  }
  Bytes out = str("RIFF") + le32(36 + (long long)pcm.size()) + str("WAVE");
  out = out + str("fmt ") + le32(16) + le16(o.isFloat ? 3 : 1) + le16(o.channels) + le32(o.rate)
        + le32((long long)o.rate * o.channels * bytesPer) + le16(o.channels * bytesPer) + le16(o.bits);
  out = out + str("data") + le32((long long)pcm.size()) + pcm;
  return out;
}

inline Bytes renderWav(ZXTape* t, const WavOptions& o = WavOptions()) {
  zx_tape_play(t);
  std::vector<float> samples;
  int64_t prevT = 0, i = 0;
  float lp = -o.amp;
  const float pi = 3.14159274f;
  float a = o.lowpassHz > 0 ? 1 - std::exp(-2 * pi * o.lowpassHz / (float)o.rate) : 1;
  uint32_t rng = 987654321;
  auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (float)(rng >> 8) / (float)(1 << 24) * 2 - 1; };
  int tailLeft = (int)(o.tail * (double)o.rate);
  while (true) {
    int64_t target = (int64_t)std::llround((double)i * 3500000.0 / (double)o.rate);
    int level = zx_tape_advance(t, (uint32_t)(target - prevT));
    prevT = target;
    float v = ((level != 0) == !o.invert) ? o.amp : -o.amp;
    lp += (v - lp) * a;
    v = lp + o.dc + rnd() * o.noise;
    samples.push_back(v);
    i++;
    if (zx_tape_is_playing(t) == 0) {
      tailLeft--;
      if (tailLeft <= 0) break;
    }
  }
  return encodeWav(samples, o);
}

/// Expected pulse widths of a standard-timing block (without the pause).
inline std::vector<uint32_t> expectedStd(const Bytes& data, int pilotN = -1) {
  std::vector<uint32_t> out((size_t)(pilotN >= 0 ? pilotN : (data[0] < 128 ? 8063 : 3223)), 2168);
  out.push_back(667); out.push_back(735);
  for (uint8_t byte : data)
    for (int b = 7; b >= 0; b--) {
      uint32_t w = ((byte >> b) & 1) == 1 ? 1710 : 855;
      out.push_back(w); out.push_back(w);
    }
  return out;
}
inline long long sumOf(const std::vector<uint32_t>& v) { long long t = 0; for (auto x : v) t += x; return t; }
inline std::string desc(ZXTape* t, int i) { return zx_tape_block_desc(t, i); }
}  // namespace zxt
