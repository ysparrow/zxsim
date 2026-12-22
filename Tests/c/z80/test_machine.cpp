#include "test_machine.h"
#include <cstring>
#include <string>
#include "../test_util.h"

static Machine* M(void* ctx) { return static_cast<Machine*>(ctx); }

Machine::Machine(bool withDelay) {
  std::memset(&cpu_storage, 0, sizeof cpu_storage);
  Z80Bus bus;
  std::memset(&bus, 0, sizeof bus);
  bus.ctx = this;
  bus.fetch = [](void* ctx, uint16_t a) -> uint8_t {
    Machine* m = M(ctx);
    uint8_t v = m->mem[a];
    if (m->recording) m->log.push_back(evFetch(a, v, m->cpu->tstates));
    return v;
  };
  bus.read = [](void* ctx, uint16_t a) -> uint8_t {
    Machine* m = M(ctx);
    uint8_t v = m->mem[a];
    if (m->recording) m->log.push_back(evRead(a, v, m->cpu->tstates));
    return v;
  };
  bus.write = [](void* ctx, uint16_t a, uint8_t v) {
    Machine* m = M(ctx);
    if (m->recording) m->log.push_back(evWrite(a, v, m->cpu->tstates));
    m->mem[a] = v;
  };
  bus.in = [](void* ctx, uint16_t p) -> uint8_t {
    Machine* m = M(ctx);
    uint8_t v = m->portIn(p);
    if (m->recording) m->log.push_back(evPortIn(p, v, m->cpu->tstates));
    return v;
  };
  bus.out = [](void* ctx, uint16_t p, uint8_t v) {
    Machine* m = M(ctx);
    m->outs.emplace_back(p, v);
    if (m->recording) m->log.push_back(evPortOut(p, v, m->cpu->tstates));
  };
  if (withDelay) {
    bus.mem_delay = [](void* ctx, uint16_t a, uint32_t t) -> uint32_t {
      Machine* m = M(ctx);
      if (m->recording) m->log.push_back(evDelay(a, t));
      return m->delayFn ? m->delayFn(a, t) : 0;
    };
  }
  z80_init(cpu, &bus);
}

void Machine::load(const std::vector<uint8_t>& bytes, int addr) {
  for (size_t i = 0; i < bytes.size(); i++) mem[(addr + (int)i) & 0xFFFF] = bytes[i];
}

uint32_t Machine::step(int n) {
  uint32_t t = 0;
  for (int i = 0; i < n; i++) t += z80_step(cpu);
  return t;
}

void Machine::run(const std::vector<uint8_t>& bytes, int org, int maxSteps) {
  load(bytes, org);
  cpu->pc = (uint16_t)org;
  int n = 0;
  while ((int)cpu->pc != org + (int)bytes.size() && n < maxSteps) {
    z80_step(cpu);
    n++;
  }
}

std::string zx_resource(const char* name) {
  return zxt::source_dir() + "/Tests/Z80Tests/Resources/" + name;
}
