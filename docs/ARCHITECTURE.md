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
- `zip.c`, `media.c`: archive reader and `zx_machine_load_file` dispatch.
- `machine_internal.h`: timing constants (see [EMULATION.md](EMULATION.md)).

## App (Sources/ZXSim)

- **Threads:** the emulation runs on a dedicated thread (`Emu/Emulator.swift`) that owns the `ZXMachine`.
  - The UI sends commands to it through a lock-protected queue; nothing else calls into the machine.
  - Finished frames go to the renderer through a triple buffer (`Emu/FrameMailbox.swift`).
  - Audio goes through a ring buffer (`Audio/AudioOutput.swift`, AVAudioEngine). Its fill level paces emulation at 50.08 Hz.
- **Rendering:** `Video/Renderer.swift` uses Metal; `Resources/CRT.metal` is compiled at run time. The passes are:
  - palette;
  - PAL composite low-pass, at the 7 MHz pixel clock;
  - phosphor persistence, per emulated frame;
  - frame blending to the display rate;
  - bloom;
  - beam, mask and geometry, per display refresh.
- **Input:** `Input/` maps Mac key codes onto the 8×5 matrix and handles joystick modes and GameController pads.
- **UI:** `App/`, `UI/` and `Settings/` hold the menus, the settings panel, the tape block list, the on-screen keyboard and the persisted settings.
- **Save states:** `App/StateManager.swift` implements the File menu items and the auto-save. `Emu/StateSupport.swift` wraps the C API, renders the thumbnail and manages the States folder. `UI/StatesWindow.swift` is the browser. The machine is only touched by the `saveState`, `loadState` and `exportZ80` commands on the emulation thread.

## Rules

- Contract headers only gain functions; existing signatures stay unchanged.
- Times are T-states at 3.5 MHz. A frame is 69888 T; a line is 224 T.
- Every module has its own XCTest suite ([TESTING.md](TESTING.md)).
