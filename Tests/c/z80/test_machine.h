// Port of Tests/Z80Tests/TestMachine.swift: a flat 64K machine around one Z80.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <utility>
extern "C" {
#include "z80.h"
}

enum class EvKind { Delay, Fetch, Read, Write, PortIn, PortOut };
struct Ev {
  EvKind kind;
  uint16_t addr;
  uint8_t val;     // unused for Delay
  uint32_t t;      // tstate (Delay: the tstate passed to mem_delay)
  bool operator==(const Ev& o) const {
    return kind == o.kind && addr == o.addr && val == o.val && t == o.t;
  }
};
inline Ev evDelay(uint16_t a, uint32_t t) { return {EvKind::Delay, a, 0, t}; }
inline Ev evFetch(uint16_t a, uint8_t v, uint32_t t) { return {EvKind::Fetch, a, v, t}; }
inline Ev evRead(uint16_t a, uint8_t v, uint32_t t) { return {EvKind::Read, a, v, t}; }
inline Ev evWrite(uint16_t a, uint8_t v, uint32_t t) { return {EvKind::Write, a, v, t}; }
inline Ev evPortIn(uint16_t a, uint8_t v, uint32_t t) { return {EvKind::PortIn, a, v, t}; }
inline Ev evPortOut(uint16_t a, uint8_t v, uint32_t t) { return {EvKind::PortOut, a, v, t}; }

namespace Fl {
constexpr uint8_t c = 0x01, n = 0x02, p = 0x04, x = 0x08, h = 0x10, y = 0x20, z = 0x40, s = 0x80;
}

struct Machine {
  Z80 cpu_storage;
  Z80* cpu = &cpu_storage;
  std::vector<uint8_t> mem_storage = std::vector<uint8_t>(65536, 0);
  uint8_t* mem = mem_storage.data();
  bool recording = false;
  std::vector<Ev> log;
  std::function<uint8_t(uint16_t)> portIn = [](uint16_t p) { return (uint8_t)(p >> 8); };
  std::function<uint32_t(uint16_t, uint32_t)> delayFn;
  std::vector<std::pair<uint16_t, uint8_t>> outs;

  explicit Machine(bool withDelay = false);
  Machine(const Machine&) = delete;
  Machine& operator=(const Machine&) = delete;

  void load(const std::vector<uint8_t>& bytes, int addr = 0);
  uint32_t step(int n = 1);
  void run(const std::vector<uint8_t>& bytes, int org = 0x8000, int maxSteps = 100000);

  uint8_t a() const { return (uint8_t)(cpu->af >> 8); }
  void a(uint8_t v) { cpu->af = (uint16_t)((cpu->af & 0xFF) | (uint16_t)v << 8); }
  uint8_t f() const { return (uint8_t)(cpu->af & 0xFF); }
  void f(uint8_t v) { cpu->af = (uint16_t)((cpu->af & 0xFF00) | v); }
  uint8_t b() const { return (uint8_t)(cpu->bc >> 8); }
  void b(uint8_t v) { cpu->bc = (uint16_t)((cpu->bc & 0xFF) | (uint16_t)v << 8); }
};

std::string zx_resource(const char* name);   // Tests/Z80Tests/Resources/<name>
