// Builds small iNES images in code for the machine tests.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace nesrom {

struct Rom {
  std::vector<uint8_t> prg = std::vector<uint8_t>(0x8000, 0xEA);
  std::vector<uint8_t> chr = std::vector<uint8_t>(0x2000, 0);
  uint8_t flags6 = 0, flags7 = 0;
  uint8_t header[8] = {0};        // bytes 8-15
  std::vector<uint8_t> trainer;
  size_t at = 0;                  // next code byte, offset into prg

  void code(std::initializer_list<int> bytes) {
    for (int b : bytes) prg[at++] = (uint8_t)b;
  }
  uint16_t here() const { return (uint16_t)(0x10000 - prg.size() + at); }
  void jmpSelf() {
    const uint16_t a = here();
    code({0x4C, a & 0xFF, a >> 8});
  }
  void waitVblank() { code({0x2C, 0x02, 0x20, 0x10, 0xFB}); }           // BIT $2002 / BPL
  void lda_sta(uint8_t v, uint16_t a) { code({0xA9, v, 0x8D, a & 0xFF, a >> 8}); }
  void vector(int index, uint16_t target) {                            // 0 NMI, 1 reset, 2 IRQ
    const size_t o = prg.size() - 6 + (size_t)index * 2;
    prg[o] = (uint8_t)target;
    prg[o + 1] = (uint8_t)(target >> 8);
  }
  // Image with reset pointing at the first byte of code.
  std::vector<uint8_t> image() {
    vector(1, (uint16_t)(0x10000 - prg.size()));
    std::vector<uint8_t> d = {'N', 'E', 'S', 0x1A, (uint8_t)(prg.size() / 0x4000), (uint8_t)(chr.size() / 0x2000),
                              (uint8_t)(flags6 | (trainer.empty() ? 0 : 4)), flags7};
    d.insert(d.end(), header, header + 8);
    d.insert(d.end(), trainer.begin(), trainer.end());
    d.insert(d.end(), prg.begin(), prg.end());
    d.insert(d.end(), chr.begin(), chr.end());
    return d;
  }
};

}  // namespace nesrom
