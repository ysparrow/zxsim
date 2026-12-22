# ZXSim

ZXSim is a ZX Spectrum 48K emulator for macOS, Windows and Linux. It aims for cycle-exact timing: the ULA draws the screen as a beam that moves with the CPU T-states. Border effects, multicolour and other raster tricks in old demos therefore appear as they did on real hardware. A Metal CRT shader then reproduces how a PAL TV showed the picture, including colour blending of dithered pixels, scanlines, phosphor afterglow, a shadow mask and curvature.

On macOS it also runs **NES / Famicom** games (`.nes`, also zipped), with battery saves and saved states. Windows and Linux have the NES core and the headless [`nesrun`](docs/NESRUN.md), but the desktop app does not run NES games yet. No NES ROMs are included.

- **Loads:** `.tap`, `.tzx`, `.wav` tapes, Beta 128 / TR-DOS disks (`.trd`, `.scl`), `.sna` / `.z80` snapshots, and `.zip` archives containing any of these.
- **Saves:** save and resume a game at any moment (File → Save State, ⌘S): memory, tape position and disks come back exactly. Saved states are `.zxstate` files that the headless runner replays too. Standard `.z80` snapshots can be exported.
- **Saving to tape:** BASIC `SAVE` (instantly or in real time) and programs with their own saver are recorded and written as `.tap` or `.tzx`; see [Saving to tape](docs/USER_GUIDE.md#saving-to-tape).
- **Accuracy:**
  - The Z80 passes zexdoc, zexall, the FUSE per-cycle tests and z80test 1.2a.
  - The machine passes the 48K timing test suite, including contended memory, contended I/O and the floating bus.
- **Requirements:** macOS 14 or later, and Xcode 26 or the Swift 6 toolchain.
- **Platforms:** the macOS app (Swift, Metal) is the reference. A portable front end (C++17, SDL3, Dear ImGui, OpenGL 3.3) runs on **Windows 10/11 x64** and **Linux** with the same features, file formats and saved states; see [Building](docs/BUILDING.md#windows-and-linux-cmake) and the [Windows and Linux](docs/USER_GUIDE.md#windows-and-linux) guide.

## Quick start

```sh
swift run -c release ZXSim                       # start the emulator
swift run -c release ZXSim testdata/tap/BorderTrix.tap
scripts/make-app.sh                              # build build/ZXSim.app
```

The emulator boots to the © 1982 screen. Open a tape (⌘O or drag and drop) and it loads by itself: the machine resets and types `LOAD ""` for you. To type it yourself, press `J`, then SYMBOL SHIFT+`P` twice, then `Return`. SYMBOL SHIFT is **Right Shift** or **Control**; Left Shift is CAPS SHIFT.

## Quick start on Windows

Download or build `ZXSim-<version>-win64.zip`, unzip it and run `ZXSim.exe` (no installer, no extra DLLs; `roms\48.rom` is included). Drop a `.tap`, `.tzx`, `.z80`, `.zip` or other file on the window, or press Ctrl+Alt+O. Tapes load by themselves. F1 shows the keyboard help, F10 toggles the menu bar. To build it yourself:

```powershell
# Developer PowerShell for VS 2022, with CMake and Ninja installed
cmake --preset windows-msvc
cmake --build --preset windows-msvc-release
out\build\windows-msvc\desktop\Release\ZXSim.exe testdata\tap\BorderTrix.tap
```

The PC keyboard: SYMBOL SHIFT is **Ctrl** or Right Shift, CAPS SHIFT is Left Shift. See [Building](docs/BUILDING.md#windows) for the toolchain.

## Documentation

- [Building](docs/BUILDING.md): toolchain, build, app bundle, ROMs
- [User guide](docs/USER_GUIDE.md): running programs, keyboard, tapes, disks, saving and resuming, display/CRT settings, menus
- [Headless runner (zxrun)](docs/ZXRUN.md): scripted runs, screenshots, screen text, for testing and debugging
- [Headless NES runner (nesrun)](docs/NESRUN.md)
- [Testing](docs/TESTING.md): test suites and how to run them
- [Emulation internals](docs/EMULATION.md): timing model, ULA beam, contention, floating bus, audio, tape, disk
- [Architecture](docs/ARCHITECTURE.md): modules and their contracts
- [Plan and status](docs/PLAN.md)

## Licences of bundled data

`roms/48.rom` is © Amstrad, which allows it to be distributed with emulators. The TR-DOS ROM is not included; [BUILDING.md](docs/BUILDING.md#roms) says how to get it. The programs in `testdata/` belong to their authors and are kept only for testing; see [roms/README.txt](roms/README.txt) and [testdata/README.md](testdata/README.md). `games/` is for your own files and is ignored by git.
