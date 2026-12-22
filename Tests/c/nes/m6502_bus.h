// Flat 64K test bus for the M6502 core: logs every cycle and can change the
// interrupt lines during a chosen cycle.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "m6502.h"
#include "../test_util.h"

namespace m65t {

struct Cycle {
  uint16_t addr;
  uint8_t value;
  uint8_t write;
  bool operator==(const Cycle& o) const { return addr == o.addr && value == o.value && write == o.write; }
};
inline Cycle R(uint16_t a, uint8_t v) { return {a, v, 0}; }
inline Cycle W(uint16_t a, uint8_t v) { return {a, v, 1}; }

inline std::string show(const std::vector<Cycle>& v) {
  std::string s;
  for (const Cycle& c : v) s += zxt::fmt(" %c%04X=%02X", c.write ? 'W' : 'R', c.addr, c.value);
  return s;
}

struct Bus {
  std::vector<uint8_t> mem = std::vector<uint8_t>(65536, 0);
  std::vector<Cycle> log;
  M6502 cpu{};
  // Lines to drive during the cycle with this number (cpu.cycles, 1-based).
  std::map<uint64_t, int> nmi_at, irq_at;

  Bus() {
    cpu.bus.ctx = this;
    cpu.bus.read = [](void* ctx, uint16_t a) -> uint8_t {
      Bus* b = static_cast<Bus*>(ctx);
      uint8_t v = b->mem[a];
      b->log.push_back(R(a, v));
      b->drive();
      return v;
    };
    cpu.bus.write = [](void* ctx, uint16_t a, uint8_t v) {
      Bus* b = static_cast<Bus*>(ctx);
      b->mem[a] = v;
      b->log.push_back(W(a, v));
      b->drive();
    };
    m6502_init(&cpu);
  }
  Bus(const Bus&) = delete;

  void drive() {
    auto n = nmi_at.find(cpu.cycles);
    if (n != nmi_at.end()) cpu.nmi_line = (uint8_t)n->second;
    auto i = irq_at.find(cpu.cycles);
    if (i != irq_at.end()) cpu.irq_line = (uint8_t)i->second;
  }
  void load(uint16_t at, std::initializer_list<int> bytes) {
    for (int v : bytes) mem[at++] = (uint8_t)v;
  }
  void vector(uint16_t at, uint16_t target) { load(at, {target & 0xFF, target >> 8}); }
};

}  // namespace m65t
