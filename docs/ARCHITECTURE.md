# Architecture

SwiftPM package with separate C targets, so that modules can be built and tested on their own:

- `Sources/Z80`: Z80 CPU (contract: `include/z80.h`)
- `Sources/ZXTape`: TAP/TZX/WAV playback (contract: `include/zxtape.h`)
- `Sources/ZXBeta`: Beta 128 / WD1793 / TRD+SCL (contract: `include/zxbeta.h`)
- `Sources/ZXMachine`: 48K machine, ULA beam renderer, contention, beeper, glue (contract: `include/zxmachine.h`).
  `machine_stub.c` is a temporary stand-in that the real implementation replaces.
- `Sources/ZXSim`: macOS app (AppKit, Metal CRT shader, Core Audio, input)
- `Tests/*`: XCTest suites per module

Rules
- Contract headers change only when unavoidable; record any change in the commit message.
- The C code is C11 with no dependencies beyond libc/libm; it never calls UI code.
- Times are T-states at 3.5 MHz. A frame is 69888 T; a line is 224 T.
- Build with `swift build`; test with `swift test`. `roms/` holds ROM images (48.rom, trdos.rom).
