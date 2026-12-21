# ZXSim

ZXSim is a ZX Spectrum 48K emulator for macOS. It aims for cycle-exact timing: the ULA draws the screen as a beam that moves with the CPU T-states. Border effects, multicolour and other raster tricks in old demos therefore appear as they did on real hardware. A Metal CRT shader then reproduces how a PAL TV showed the picture, including colour blending of dithered pixels, scanlines, phosphor afterglow, a shadow mask and curvature.

- **Loads:** `.tap`, `.tzx`, `.wav` tapes, Beta 128 / TR-DOS disks (`.trd`, `.scl`), `.sna` / `.z80` snapshots, and `.zip` archives containing any of these.
- **Saves:** save and resume a game at any moment (File → Save State, ⌘S): memory, tape position and disks come back exactly. Saved states are `.zxstate` files that the headless runner replays too. Standard `.z80` snapshots can be exported.
- **Saving to tape:** BASIC `SAVE` (instantly or in real time) and programs with their own saver are recorded and written as `.tap` or `.tzx`; see [Saving to tape](docs/USER_GUIDE.md#saving-to-tape).
- **Accuracy:**
  - The Z80 passes zexdoc, zexall, the FUSE per-cycle tests and z80test 1.2a.
  - The machine passes the 48K timing test suite, including contended memory, contended I/O and the floating bus.
- **Requirements:** macOS 14 or later, and Xcode 26 or the Swift 6 toolchain.

## Quick start

```sh
swift run -c release ZXSim                       # start the emulator
swift run -c release ZXSim testdata/tap/BorderTrix.tap
scripts/make-app.sh                              # build build/ZXSim.app
```

The emulator boots to the © 1982 screen. Open a tape (⌘O or drag and drop) and it loads by itself: the machine resets and types `LOAD ""` for you. To type it yourself, press `J`, then SYMBOL SHIFT+`P` twice, then `Return`. SYMBOL SHIFT is **Right Shift** or **Control**; Left Shift is CAPS SHIFT.

## Documentation

- [Building](docs/BUILDING.md): toolchain, build, app bundle, ROMs
- [User guide](docs/USER_GUIDE.md): running programs, keyboard, tapes, disks, saving and resuming, display/CRT settings, menus
- [Headless runner (zxrun)](docs/ZXRUN.md): scripted runs, screenshots, screen text, for testing and debugging
- [Testing](docs/TESTING.md): test suites and how to run them
- [Emulation internals](docs/EMULATION.md): timing model, ULA beam, contention, floating bus, audio, tape, disk
- [Architecture](docs/ARCHITECTURE.md): modules and their contracts
- [Plan and status](docs/PLAN.md)

## Licences of bundled data

`roms/48.rom` is © Amstrad, which allows it to be distributed with emulators. The TR-DOS ROM is not included; [BUILDING.md](docs/BUILDING.md#roms) says how to get it. The programs in `testdata/` belong to their authors and are kept only for testing; see [roms/README.txt](roms/README.txt) and [testdata/README.md](testdata/README.md). `games/` is for your own files and is ignored by git.
