// testroms.h - small NES images of our own, built in code: for the golden check
// (nesrun --make-test-rom) and for the save state tests. Nothing to download.
//
// One program, adapted to each mapper, that keeps the whole machine busy:
// scrolling, 64 moving sprites over OAM DMA, a sprite 0 split, emphasis and
// greyscale changes in mid frame, both pulses with sweep and envelope,
// triangle, noise, a looping DMC sample, frame and mapper IRQs (MMC3, MMC5,
// FME-7), bank switching and PRG RAM writes.
//
// The program lives in an 8K block that is repeated over all of PRG, so it is
// at $E000 whatever bank a mapper selects. Each copy carries its bank number at
// offset $1F00, which the program shows, so bank switching is visible.
#pragma once
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace nestestrom {

static const int MAPPERS[] = {0, 1, 2, 3, 4, 5, 7, 9, 10, 11, 66, 69, 71, 206};

struct Asm {
  std::vector<uint8_t> code;
  uint16_t org = 0xE000;

  uint16_t here() const { return (uint16_t)(org + code.size()); }
  void b(std::initializer_list<int> bytes) {
    for (int v : bytes) code.push_back((uint8_t)v);
  }
  void op(int opcode, int addr) { b({opcode, addr & 0xFF, (addr >> 8) & 0xFF}); }
  void lda(int v) { b({0xA9, v & 0xFF}); }
  void lda_a(int a) { op(0xAD, a); }
  void sta(int a) { op(0x8D, a); }
  void set(int a, int v) { lda(v); sta(a); }
  // A branch back to `target`.
  void back(int opcode, uint16_t target) { b({opcode, (target - (here() + 2)) & 0xFF}); }
  // A forward branch; returns what land() needs.
  size_t forward(int opcode) { b({opcode, 0}); return code.size() - 1; }
  void land(size_t at) { code[at] = (uint8_t)(code.size() - at - 1); }
  void waitVblank() { const uint16_t l = here(); op(0x2C, 0x2002); back(0x10, l); }
};

// Zero page.
enum { COUNT = 0x00, FRAME = 0x10, BANK = 0x11, IRQS = 0x12, TMP = 0x13 };

// Writes A into an MMC1 register, one bit at a time.
inline void mmc1Write(Asm& s, int addr) {
  for (int i = 0; i < 5; i++) {
    s.sta(addr);
    if (i < 4) s.b({0x4A});                       // LSR
  }
}

// Bank switching from A = the frame counter / 8.
inline void bankSwitch(Asm& s, int mapper) {
  s.b({0xA5, FRAME, 0x4A, 0x4A, 0x4A, 0x85, BANK});          // LDA FRAME, LSR x3, STA BANK
  switch (mapper) {
    case 1:
      s.b({0x29, 0x07}); mmc1Write(s, 0xE000);               // PRG
      s.b({0xA5, BANK, 0x29, 0x07}); mmc1Write(s, 0xA000);   // CHR 0
      break;
    case 2: case 3: s.sta(0x8000); break;
    case 11: case 66:                                        // PRG and CHR in one byte
      s.b({0x0A, 0x0A, 0x0A, 0x0A, 0x05, BANK}); s.sta(0x8000);   // ASL x4, ORA
      break;
    case 7: s.b({0x29, 0x13}); s.sta(0x8000); break;
    case 71: s.sta(0xC000); s.sta(0x9000); break;
    case 4: case 206:
      for (int r = 0; r < 8; r++) {
        s.set(0x8000, r);
        s.b({0xA5, BANK, 0x18, 0x69, r * 2});                // CLC, ADC
        s.sta(0x8001);
      }
      break;
    case 9: case 10:
      s.sta(0xA000);
      for (int r = 0; r < 4; r++) { s.b({0x18, 0x69, 0x01}); s.sta(0xB000 + r * 0x1000); }
      s.b({0xA5, BANK, 0x4A, 0x4A}); s.sta(0xF000);
      break;
    case 69:
      for (int r = 0; r < 12; r++) {
        if (r == 8) continue;                                // $6000 stays RAM
        s.set(0x8000, r);
        s.b({0xA5, BANK, 0x18, 0x69, r});
        s.sta(0xA000);
      }
      s.set(0x8000, 0x0C); s.b({0xA5, BANK}); s.sta(0xA000);
      break;
    case 5:
      for (int r = 0; r < 12; r++) { s.b({0x18, 0x69, 0x01}); s.sta(0x5120 + r); }
      s.b({0xA5, BANK, 0x09, 0x80}); s.sta(0x5114); s.sta(0x5115);
      s.set(0x5200, 0x8A); s.b({0xA5, FRAME}); s.sta(0x5201);      // vertical split
      s.set(0x5202, 3);
      break;
    default: break;
  }
}

inline std::vector<uint8_t> build(int mapper) {
  const bool chrRam = mapper == 2 || mapper == 7 || mapper == 71;
  Asm s;
  s.b({0x78, 0xD8, 0xA2, 0xFF, 0x9A});             // SEI CLD LDX #$FF TXS
  s.set(0x2000, 0);
  s.set(0x2001, 0);
  s.set(0x4017, 0x40);
  s.waitVblank();
  s.waitVblank();
  switch (mapper) {                                 // power-on set-up
    case 1: s.set(0x8000, 0x80); s.lda(0x1E); mmc1Write(s, 0x8000); break;
    case 4: s.set(0xA001, 0x80); s.set(0xA000, 0); break;
    case 5:
      s.set(0x5100, 3); s.set(0x5101, 3); s.set(0x5102, 2); s.set(0x5103, 1); s.set(0x5104, 0);
      s.set(0x5105, 0x44); s.set(0x5113, 0); s.set(0x5130, 0);
      break;
    case 69: s.set(0x8000, 8); s.set(0xA000, 0xC0); break;
    default: break;
  }
  if (chrRam) {                                     // 8K of patterns
    s.set(0x2006, 0); s.sta(0x2006);
    s.b({0xA2, 0x20, 0xA0, 0x00});                  // LDX #32, LDY #0
    const uint16_t l = s.here();
    s.b({0x8A, 0x45, TMP, 0x85, TMP, 0x98, 0x45, TMP});  // TXA EOR TMP STA TMP TYA EOR TMP
    s.sta(0x2007);
    s.b({0xC8}); s.back(0xD0, l);                   // INY BNE
    s.b({0xCA}); s.back(0xD0, l);                   // DEX BNE
  }
  s.set(0x2006, 0x3F); s.set(0x2006, 0x00);         // palette
  {
    s.b({0xA2, 0x00});
    const uint16_t l = s.here();
    s.b({0x8A, 0x0A, 0x69, 0x01, 0x29, 0x3F});      // TXA ASL ADC #1 AND #$3F
    s.sta(0x2007);
    s.b({0xE8, 0xE0, 0x20}); s.back(0xD0, l);
  }
  s.set(0x2006, 0x20); s.set(0x2006, 0x00);         // two nametables
  {
    s.b({0xA2, 0x08, 0xA0, 0x00});
    const uint16_t l = s.here();
    s.b({0x8A, 0x85, TMP, 0x98, 0x45, TMP});
    s.sta(0x2007);
    s.b({0xC8}); s.back(0xD0, l);
    s.b({0xCA}); s.back(0xD0, l);
  }
  {                                                 // sprites in $0200
    s.b({0xA2, 0x00});
    const uint16_t l = s.here();
    s.b({0x8A}); s.op(0x9D, 0x0200);                // TXA STA $0200,X
    s.b({0xE8}); s.back(0xD0, l);
    s.set(0x0200, 40); s.set(0x0201, 1); s.set(0x0202, 0); s.set(0x0203, 60);   // sprite 0
  }
  // Sound.
  s.set(0x4015, 0x0F);
  s.set(0x4000, 0x86); s.set(0x4001, 0xA9); s.set(0x4002, 0xFD); s.set(0x4003, 0x08);
  s.set(0x4004, 0x45); s.set(0x4005, 0x00); s.set(0x4006, 0x7C); s.set(0x4007, 0x09);
  s.set(0x4008, 0xC0); s.set(0x400A, 0x56); s.set(0x400B, 0x08);
  s.set(0x400C, 0x04); s.set(0x400E, 0x05); s.set(0x400F, 0x08);
  s.set(0x4010, 0x4E); s.set(0x4011, 0x20); s.set(0x4012, 0x80); s.set(0x4013, 0x10);
  s.set(0x4015, 0x1F);
  s.set(0x4017, 0x00);                              // frame IRQ on
  s.set(0x2005, 0); s.sta(0x2005);
  s.set(0x2000, 0x88);                              // NMI, sprites from $1000
  s.set(0x2001, 0x1E);
  s.b({0x58});                                      // CLI
  const uint16_t mainLoop = s.here();
  s.b({0xE6, COUNT, 0xA5, COUNT, 0x45, FRAME});     // INC, LDA, EOR
  s.sta(0x6001);
  s.lda_a(0x6001);
  s.b({0x65, TMP, 0x85, TMP});
  s.lda_a(0x9F00);
  s.b({0x85, 0x14});
  s.op(0x4C, mainLoop);

  // ---- NMI
  const uint16_t nmi = s.here();
  s.b({0x48, 0x8A, 0x48, 0x98, 0x48});
  s.set(0x2003, 0); s.set(0x4014, 2);
  s.b({0xE6, FRAME});
  bankSwitch(s, mapper);
  switch (mapper) {                                 // arm the mapper IRQ
    case 4:
      s.b({0xA5, FRAME, 0x29, 0x3F, 0x18, 0x69, 0x40});
      s.sta(0xC000); s.sta(0xC001); s.sta(0xE000); s.sta(0xE001);
      break;
    case 5:
      s.b({0xA5, FRAME, 0x29, 0x3F, 0x18, 0x69, 0x60}); s.sta(0x5203); s.set(0x5204, 0x80);
      break;
    case 69:
      s.set(0x8000, 0x0E); s.set(0xA000, 0x00); s.set(0x8000, 0x0F); s.set(0xA000, 0x38);
      s.set(0x8000, 0x0D); s.set(0xA000, 0x81);
      break;
    default: break;
  }
  s.lda_a(0x9F00); s.sta(0x6002); s.sta(0x0205);    // the bank shows in a sprite
  s.b({0xA5, FRAME, 0x29, 0x1F});
  {
    const size_t skip = s.forward(0xD0);            // every 32 frames
    s.b({0xA5, FRAME}); s.sta(0x4002); s.set(0x4003, 0x0A); s.set(0x400F, 0x18);
    s.b({0xA5, FRAME}); s.sta(0x400A); s.set(0x400B, 0x11); s.set(0x4001, 0x9B);
    s.b({0xA5, FRAME, 0x29, 0x8F}); s.sta(0x400E);
    s.set(0x4015, 0x0F); s.set(0x4015, 0x1F);       // restarts the sample too
    s.land(skip);
  }
  s.b({0xA5, FRAME}); s.sta(0x4006);
  s.b({0xA2, 0x04});                                // move the other sprites
  {
    const uint16_t l = s.here();
    s.op(0xFE, 0x0200); s.op(0xDE, 0x0203);         // INC y, DEC x
    s.b({0xE8, 0xE8, 0xE8, 0xE8}); s.back(0xD0, l);
  }
  s.set(0x2000, 0x88);
  s.b({0xA5, FRAME}); s.sta(0x2005); s.b({0x4A}); s.sta(0x2005);
  s.set(0x2001, 0x1E);
  // Sprite 0 split, with a time limit for frames without a hit.
  for (int phase = 0; phase < 2; phase++) {         // wait for clear, then set
    s.b({0xA2, 0x10, 0xA0, 0x00});
    const uint16_t l = s.here();
    s.op(0x2C, 0x2002);
    const size_t done = s.forward(phase ? 0x70 : 0x50);
    s.b({0x88}); s.back(0xD0, l);
    s.b({0xCA}); s.back(0xD0, l);
    s.land(done);
  }
  s.b({0xA5, FRAME, 0x0A, 0x0A}); s.sta(0x2005); s.set(0x2005, 0);
  s.b({0xA5, FRAME, 0x29, 0xE0, 0x09, 0x1E}); s.sta(0x2001);        // emphasis
  s.b({0xA0, 0x00});
  { const uint16_t l = s.here(); s.b({0x88}); s.back(0xD0, l); }    // about 11 lines
  s.set(0x2006, 0x21); s.b({0xA5, FRAME}); s.sta(0x2006);           // $2006 split
  s.set(0x2001, 0x1F);                                              // greyscale
  s.b({0xA0, 0x60});
  { const uint16_t l = s.here(); s.b({0x88}); s.back(0xD0, l); }
  s.set(0x2001, 0x3E);
  s.b({0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40});

  // ---- IRQ (frame counter and mapper)
  const uint16_t irq = s.here();
  s.b({0x48});
  s.b({0xE6, IRQS});
  s.lda_a(0x4015); s.sta(0x6003);
  if (mapper == 4) { s.sta(0xE000); s.sta(0xE001); }
  if (mapper == 5) s.lda_a(0x5204);
  if (mapper == 69) { s.set(0x8000, 0x0D); s.set(0xA000, 0x00); }
  s.b({0xA5, IRQS}); s.sta(0x4011);
  s.b({0xA5, IRQS, 0x0A, 0x0A, 0x0A, 0x0A, 0x0A, 0x09, 0x1E}); s.sta(0x2001);
  s.b({0x68, 0x40});

  std::vector<uint8_t> block(0x2000, 0xFF);
  for (size_t i = 0; i < s.code.size() && i < 0x1F00; i++) block[i] = s.code[i];
  const uint16_t vectors[3] = {nmi, 0xE000, irq};
  for (int i = 0; i < 3; i++) {
    block[0x1FFA + i * 2] = (uint8_t)vectors[i];
    block[0x1FFB + i * 2] = (uint8_t)(vectors[i] >> 8);
  }

  const int prgBanks = 16;                          // 128K
  const int chrBytes = chrRam ? 0 : 0x8000;
  const bool battery = mapper == 1 || mapper == 4 || mapper == 5;
  std::vector<uint8_t> d = {'N', 'E', 'S', 0x1A, (uint8_t)(prgBanks / 2), (uint8_t)(chrBytes / 0x2000),
                            (uint8_t)(((mapper & 0x0F) << 4) | (battery ? 2 : 0)), (uint8_t)(mapper & 0xF0),
                            0, 0, 0, 0, 0, 0, 0, 0};
  for (int bank = 0; bank < prgBanks; bank++) {
    block[0x1F00] = (uint8_t)(bank * 17 + 3);
    d.insert(d.end(), block.begin(), block.end());
  }
  for (int i = 0; i < chrBytes; i++)                // every 1K bank looks different
    d.push_back((uint8_t)((i * 7) ^ (i >> 4) ^ ((i >> 10) * 29) ^ (i & 8 ? 0x55 : 0)));
  return d;
}

}  // namespace nestestrom
