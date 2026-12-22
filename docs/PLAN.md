# ZX Spectrum 48K Emulator for macOS: Plan

Assumptions: ".tar" means .tap; disk images mean TR-DOS (Beta 128: .trd/.scl), the usual disk add-on for a 48K. .tzx tape support is included as well.

## Stack
- Swift + SwiftUI/AppKit app shell, Metal for video, Core Audio (AVAudioEngine) for sound.
- Emulation core in portable C (`ZXCore`, a Swift Package target) for speed and testability; no UI dependencies.

## Core (cycle-exact)
1. Z80 CPU, T-state exact, with undocumented opcodes/flags, MEMPTR, R register, IM0/1/2, HALT, EI delay. Validate against zexall/zexdoc and the FUSE test suite.
2. Memory: 16K ROM + 48K RAM, with contended memory (6,5,4,3,2,1,0,0 pattern from T 14335) and contended I/O.
3. ULA timing: 69888 T/frame, 224 T/line, 312 lines, 32 T INT pulse, floating bus (port 0xFF reads).
4. Beam-racing video: the ULA renders pixels as T-states advance, so mid-frame changes to border, attributes and pixels show where the beam is (multicolor, border effects, rainbow demos).
5. Border: OUT 0xFE is latched at the real ULA granularity; beeper/EAR/MIC bits are timestamped per T-state.

## CRT output
6. The core writes a full raster (borders included, ~352x296 visible) per frame, with no smoothing.
7. Metal shader pass: PAL composite effects (horizontal chroma blur so dithered and alternating-line colors blend the way they did on real TVs), scanlines, phosphor persistence across frames (flicker blending, e.g. 25 Hz interlace tricks), bloom, barrel curvature, shadow mask. Each effect can be switched on or off; there is also a "raw pixels" mode.
8. Frame pacing at 50.08 Hz, synced to the audio clock. Display vsync uses CVDisplayLink/CAMetalDisplayLink, with frame blending on 60/120 Hz displays.

## Audio
9. Band-limited (BLEP) beeper synthesis from the timestamped edges, with tape noise mixed in optionally.

## Media
10. TAP: real-time EAR pulse playback plus an optional ROM-trap instant load (LD-BYTES at 0x0556).
11. TZX: all common blocks (turbo, pure tone, pulses, direct recording, loops) for protected loaders.
12. WAV: decode to EAR edges with a Schmitt trigger and adjustable threshold; any sample rate, mono or stereo.
13. Beta 128 / TR-DOS: WD1793 FDC emulation, TR-DOS ROM paging (user-supplied ROM), .trd and .scl.
14. Snapshots (.sna/.z80) as a cheap extra for quick testing.

## App
15. Drag & drop/open dialog, tape deck controls (play/stop/rewind, auto-start), disk drive A–D, Mac keyboard mapping with a Spectrum keyboard overlay, Kempston joystick via GameController, pause/reset/turbo, settings for CRT options.

## Milestones
- M1: repo, SwiftPM layout, Z80 core passing zexall/FUSE tests.
- M2: ULA + contention + beam renderer to an offscreen buffer; boots the ROM; timing tests (btime, ulatest).
- M3: macOS app with Metal raw output, keyboard, beeper.
- M4: TAP/TZX/WAV loading.
- M5: CRT shader pipeline.
- M6: Beta 128 / TR-DOS disks.
- M7: demo compatibility pass (multicolor/border demos), polish, notarized .app build.

ROMs: the 48K ROM is freely distributable (Amstrad permission); TR-DOS ROM loaded from a user-supplied file.

## Status (2026-12-21)
- Done: M1–M6 first pass.
  - Z80 passes zexdoc/zexall, FUSE 1356/1356 and z80test 1.2a.
  - Machine passes the 48K timing suite, including contention and floating bus.
  - Tape: TAP, TZX and WAV play in real time; standard blocks also load instantly. .zip archives open directly.
  - Disk: Beta 128 / TR-DOS with TRD and SCL images.
  - App: Metal CRT shader.
  - Headless runner: `swift run -c release zxrun --help`.
- Windows/Linux port: done in phases (core under CMake, SDL3/ImGui front end, CRT pipeline, feature parity, packaging and CI). See [BUILDING.md](BUILDING.md#windows-and-linux-cmake), [ARCHITECTURE.md](ARCHITECTURE.md#desktop-front-end-desktop-windows-and-linux) and [USER_GUIDE.md](USER_GUIDE.md#windows-and-linux). Not yet: an installer with file-type registration, AppImage, code signing.
- NES / Famicom: core (`M6502`, `NESMachine`), `nesrun` and the Mac front end are done: 14 mappers, NTSC/PAL/Dendy, sound, battery saves, saved states and a composite picture. See [EMULATION.md](EMULATION.md) and the [known gaps](TESTING.md#known-gaps).
  - Left: NES in the Windows/Linux front end; expansion audio and more Famicom mappers; tuning the composite picture on real games.
- Next:
  - Auto-play for custom loaders (e.g. the TZX of Exolon). Auto-type LOAD "" on tape open is done.
  - Interactive testing of the app (menus, keyboard, gamepad).
  - Tuning the CRT on real demos.
  - Signed/notarized .app.
