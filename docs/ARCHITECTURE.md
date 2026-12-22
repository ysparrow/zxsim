# Architecture

ZXSim is a SwiftPM package. The emulation code is plain C11 that depends only on libc/libm and never calls UI code. It is split into targets that can each be built and tested on their own. The macOS app and the headless runner are Swift.

```
            ┌──────────────┐     ┌─────────┐
            │ ZXSim (app)  │     │  zxrun  │
            └──────┬───────┘     └────┬────┘
                   └───────┬──────────┘
                     ┌─────▼──────┐
                     │ ZXMachine  │  48K: ULA beam, contention, ports, audio,
                     └─┬───┬────┬─┘  tape traps, SAVE, TR-DOS paging, snapshots, zip
               ┌───────┘   │    └────────┐
          ┌────▼──┐   ┌────▼───┐   ┌─────▼──┐
          │  Z80  │   │ ZXTape │   │ ZXBeta │
          └───────┘   └────────┘   └────────┘
```

| Target | Path | Contract header | Role |
|---|---|---|---|
| `Z80` | `Sources/Z80` | `include/z80.h` | cycle-exact CPU; bus callbacks and the contention hook |
| `ZXTape` | `Sources/ZXTape` | `include/zxtape.h`, `include/zxinflate.h` | TAP/TZX/WAV → EAR pulse stream; block list; instant-load support; tape writer (.tap/.tzx output); inflate |
| `ZXBeta` | `Sources/ZXBeta` | `include/zxbeta.h` | WD1793 FDC, four drives, TRD/SCL images |
| `ZXMachine` | `Sources/ZXMachine` | `include/zxmachine.h` | the 48K machine; the only API the front ends use |
| `ZXSim` | `Sources/ZXSim` | – | macOS app (see below) |
| `zxrun` | `Sources/zxrun` | – | headless runner ([ZXRUN.md](ZXRUN.md)) |

## Machine (Sources/ZXMachine)

- `machine.c`: memory map, TR-DOS paging, contention table, port decoding, keyboard/EAR, tape sync and the LD-BYTES trap, frame loop.
- `video.c`: the ULA racing-beam renderer and the floating bus.
- `audio.c`: band-limited beeper/MIC/tape synthesis.
- `snapshot.c`: `.sna` / `.z80` load and `.z80` v3 save.
- `state.c`: save states (`.zxstate`): chunked, checksummed, exact; see [EMULATION.md](EMULATION.md#save-states-zxstate). `ZXTape` and `ZXBeta` each have a `state.c` that serialises their own state.
- `tape_rec.c`: SAVE: the SA-BYTES trap, MIC edge recording, the recorded tape.
- `media.c`: ZIP dispatch (the reader is in `Sources/ZXArchive`) and `zx_machine_load_file` dispatch.
- `machine_internal.h`: timing constants (see [EMULATION.md](EMULATION.md)).

## App (Sources/ZXSim)

- **Threads:** the emulation runs on a dedicated thread (`Emu/Emulator.swift`) that owns the machines.
  - Each machine is a `MachineCore` (`Emu/MachineCore.swift`); `Emu/SpectrumCore.swift` wraps the `ZXMachine`. Only the active core runs (`EmuCommand.activate`); machine-specific commands reach their own core (`EmuCommand.target`), and unsaved disks and recordings stay in `EmuStatus` whichever core is active.
  - The UI sends commands to it through a lock-protected queue; nothing else calls into the machine.
  - Finished frames go to the renderer through a triple buffer (`Emu/FrameMailbox.swift`); each carries a `FrameFormat` (machine, size, bytes per pixel, pixel aspect, frame duration).
  - Audio goes through a ring buffer (`Audio/AudioOutput.swift`, AVAudioEngine). Its fill level paces emulation at the machine's frame rate (50.08 Hz for the Spectrum).
- **Rendering:** `Video/Renderer.swift` uses Metal; `Resources/CRT.metal` is compiled at run time. The passes are:
  - palette;
  - PAL composite low-pass, at the 7 MHz pixel clock (Spectrum, `frame_fs`), or the NES composite decoder (`nes_frame_fs`, below);
  - phosphor persistence, per emulated frame;
  - frame blending to the display rate;
  - bloom;
  - beam, mask and geometry, per display refresh.

  Textures follow the frame's `FrameFormat`. The processed image can be wider than the source (`hScale`, 2 for the NES); beam widths and jitter stay in source pixels. Frame blending is skipped when the display rate is an integer multiple of the content rate (`Video/FrameBlend.swift`).
- **NES in the app:** `Emu/NESCore.swift` wraps `NESMachine`, writes the battery saves and swaps cartridges and states; `Emu/NESSaves.swift` holds the save folder, the ROM index (CRC → file and region) and the routing of files to a machine; `Input/NESInput.swift` maps keys and pads; `App/AppModel+Machines.swift` switches machines.
- **NES composite picture:** `nes_frame_fs` decodes the PPU signal (12 samples per subcarrier cycle, 8 per dot NTSC, 10 PAL/Dendy) into two output pixels per dot. `Video/NESComposite.swift` computes on the CPU the table of samples (from `nes_signal_sample`), the demodulation references (those of `colour.c`) and the kernels. Every kernel sums to 1/12 over each residue class of the sample index, so it is exact at DC and zero at the subcarrier and its harmonics: flat areas decode to `nes_palette_rgb`. Luma is a blend of a low-pass of the colours' mean levels (no crawl) and a notched low-pass of the signal (`dotCrawl`). PAL mirrors the colour generator on odd lines and averages chroma with the line above.
- **A look per machine:** `Settings/MachineDisplay.swift` (storage) and `App/AppModel+Looks.swift` (swapping on a machine switch, overscan crop).
- **Skins:** `Resources/Skins/` holds one PNG per frame and `skins.json` (id, title, size, the opening for the glass), both written by `scripts/make-skins.swift`. `Settings/Skin.swift` is the catalogue and the layout: the frame is fitted into the view and the picture into the opening. The renderer draws the picture as usual into that rectangle and blends the frame over it as a last pass (`skin_fs` in `Video/RawShader.swift`), premultiplied in linear light (`Video/SkinTexture.swift`). The id is stored with the other display options; an unknown id shows no frame.
- **Input:** `Input/` maps Mac key codes onto the 8×5 matrix and handles joystick modes and GameController pads.
- **UI:** `App/`, `UI/` and `Settings/` hold the menus, the settings panel, the tape block list, the on-screen keyboard and the persisted settings.
- **Save states:** `App/StateManager.swift` implements the File menu items and the auto-save. `Emu/StateSupport.swift` wraps the C API, renders the thumbnail and manages the States folder. `UI/StatesWindow.swift` is the browser. The machine is only touched by the `saveState`, `loadState` and `exportZ80` commands on the emulation thread.

## Desktop front end (desktop/, Windows and Linux)

A C++17 front end on SDL3, Dear ImGui and OpenGL 3.3 core, built by CMake (see [BUILDING.md](BUILDING.md#windows-and-linux-cmake)). It is a port of the Swift app, file by file, and links the same C libraries (`ZXMachine`, `NESMachine`). `desktop/src/`:

- **Threads:**
  - The UI thread runs the SDL event loop, ImGui and the renderer (`app/App.cpp`; the other `app/App*.cpp` files hold media handling, save states and the test hooks).
  - The emulation thread (`emu/Emulator.cpp`) owns the machines, each behind a `MachineCore` (`SpectrumCore`, `NesCore`); one is active, the others stay in memory. The UI posts an `EmuCommand` to it: a `std::variant` of small structs in `EmuTypes.h` (`cmd::Reset`, `cmd::LoadFile`, `cmd::SaveState` and so on) behind a mutex. Completion callbacks run on the emulation thread and are marshalled back with `App::post()`. It publishes an `EmuStatus` snapshot every 100 ms.
  - SDL's audio thread drains the ring buffer (`audio/AudioOut.cpp`, an `SDL_AudioStream`). The ring's fill level paces emulation at the machine's frame rate, as in the Swift app, with a wall-clock fallback when there is no audio.
  - Frames reach the renderer through a triple buffer (`emu/FrameMailbox.cpp`), each with its `FrameFormat`.
- **NES:** `emu/NesSaves.cpp` has the save folder, the ROM index and the routing of files to a machine; `input/NesControls.cpp` maps keys and pads; `app/AppMachines.cpp` switches machines. `video/NesComposite.cpp` computes the decoder's kernels and signal table for the `PASS_NES_FRAME` program of `crt.glsl`, as described [above](#app-sourceszxsim) for the Mac.
- **Machine looks:** `app/DisplayModel.cpp` keeps the inactive machine's look parked and swaps it in on a switch (`settings/MachineDisplay.cpp`). `prefs.json` always holds the Spectrum's.
- **Skins:** `settings/Skin.cpp` reads `skins.json` from the folder found by `findSkinDir` (`skins/` next to the exe, `../share/zxsim/skins`, or the Mac app's resources searched upwards); the renderer draws the image over the finished picture.
- **Rendering:** `video/Renderer.cpp` uploads each frame into an index texture (`R8UI`, `R16UI` for the NES) and hands it to the active `IDisplayPipeline` (`video/Pipeline.h`): `RawPipeline` (palette lookup, nearest sampling) or `CrtPipeline` (`video/CrtPipeline.cpp`: frame, blend, blur and display passes with float FBOs; a port of `CRT.metal`). The GLSL is in `desktop/shaders/` and is compiled at run time from the folder found by `platform/Paths.cpp` (`findShaderDir`: next to the exe, `../share/zxsim/shaders`, or `desktop/shaders` searched upwards). If `crt.glsl` fails to compile, the raw pipeline is used. `video/GL.cpp` loads the GL functions through `SDL_GL_GetProcAddress`; there is no loader library.
- **Input:** `input/KeyMap.cpp` maps SDL scancodes (physical positions) to the 8×5 matrix; `InputManager` tracks shifts and joystick modes; `Gamepads.cpp` reads SDL gamepads; `PadButtons.cpp` turns them into Kempston bits.
- **UI:** `ui/` holds the ImGui menu bar (`Menu*.cpp`), `Shortcuts.cpp` (the one shortcut table and the `Action` enum shared by menus and keys), the settings panel, profile manager, NES Controls window, States window, tape block window, on-screen keyboard and toasts.
- **Settings:** `settings/` ports the Swift Codable types as JSON with the same keys: `prefs.json`, `crt.json`, `profiles.json`, `recent.json` and `window.json` in the per-user folder from `SDL_GetPrefPath` (`%APPDATA%\ZXSim\`, `~/.local/share/ZXSim/`). `.zxstate` and profile files are interchangeable with the Mac. `emu/StateCodec.cpp` ports `StateSupport.swift` (the States folder; thumbnails with stb).
- **Platform:** `platform/` has paths and ROM search, PNG I/O (stb), logging, and file operations (Recycle Bin and Explorer on Windows, XDG trash on Linux).

## tools/zxrun-cli

Portable C++17 port of `Sources/zxrun/main.swift` with the same options and output ([ZXRUN.md](ZXRUN.md#portable-build-zxrunexe-on-windows-linux)). `scripts/pnghash.cpp` (target `pnghash`) decodes PNGs so that the golden check compares pixels.

## Tests/c and the golden check

`Tests/c/` is a doctest port of the main Swift suites, run by CTest, one executable per C module. `scripts/golden.{sh,ps1}` runs `zxrun` over fixed scenarios and compares SHA-256 hashes with `Tests/golden/golden.sha256`: this shows that different compilers and platforms emulate identically ([TESTING.md](TESTING.md#golden-check)).

## Rules

- Contract headers only gain functions; existing signatures stay unchanged.
- Times are T-states at 3.5 MHz. A frame is 69888 T; a line is 224 T.
- Every module has its own XCTest suite ([TESTING.md](TESTING.md)).

## NES / Famicom

`M6502` (`Sources/M6502`, cycle-exact 2A03) and `NESMachine` (`Sources/NESMachine`, contract `include/nesmachine.h`; `include/nesdebug.h` for tools and tests) sit beside the Spectrum targets and share only `ZXArchive`. The headless runner is `tools/nesrun` ([NESRUN.md](NESRUN.md)), built by both SwiftPM and CMake.

- `machine.c`: CPU bus, open bus, controllers, clocks, public API. A CPU cycle is 12/16/15 master clocks and a PPU dot 4/5/5 (NTSC/PAL/Dendy). Every CPU bus callback runs the PPU up to the access point, performs the access, then runs it to the end of the cycle.
- `ppu.c`: dot-by-dot PPU with the real fetch pipeline, sprite evaluation and address bus.
- `dma.c`: OAM DMA (DMC DMA goes here too). `apu.c`: stub that produces silence.
- `cart.c`: iNES / NES 2.0 / zip loading, region detection, bank helpers. `mappers.c` and one `mapperNNN.c` per family (the list is in [EMULATION.md](EMULATION.md#cartridges)): a `const NESMapperOps` table each, listed in `nes_internal.h`.
- `colour.c`: composite signal levels and the decoded palette. `state.c`: save states (`.nesstate`); see [EMULATION.md](EMULATION.md#save-states-nesstate).

All emulation state is plain data in `nes_internal.h`. Tests: `Tests/c/nes` (`nesmachine_tests` with ROMs built in code; `nesmachine_testroms_tests` over the downloaded test ROMs, with a named list of expected failures).

Known simplifications: a cold start has no PPU warm-up (as on a Famicom; reset does have it); no OAMADDR corruption glitches; PAL's forced OAM refresh in vblank is not emulated; `$2006` reaches `v` three dots late, but `$2007` increments are immediate.
