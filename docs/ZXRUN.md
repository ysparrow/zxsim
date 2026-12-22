# zxrun: headless runner

`zxrun` runs the emulator with no window and no sound device, as fast as the CPU allows. On an Intel Mac that is about 60× real time. It can load files, type keys at given frames, save screenshots and audio, and read the text off the Spectrum screen. Use it for testing, debugging, regression checks and batch jobs.

```sh
swift run -c release zxrun --help
# or build once and call the binary directly
swift build -c release --product zxrun && .build/release/zxrun --help
```

Frames are counted from 1. One frame is 69888 T-states, 1/50.08 s.

## Options

| Option | Meaning |
|---|---|
| `--rom FILE` | 48K ROM (default `roms/48.rom`) |
| `--trdos FILE` | TR-DOS ROM (default `roms/trdos.rom` if present) |
| `--frames N` | number of frames to run (default 100) |
| `--load FILE` | load a tap/tzx/wav/trd/scl/sna/z80/zxstate/zip before frame 0 |
| `--load-at F:FILE` | load a file at frame F |
| `--trdos-boot` | reset into TR-DOS at frame 0, after loading |
| `--no-auto-trdos` | don't reset into TR-DOS when a disk is loaded |
| `--auto-load` | when a tape is loaded, reset and type `LOAD ""` automatically (as the app does) |
| `--no-fast-load` | real-time tape loading, with no ROM trap |
| `--no-auto-tape` | don't start the tape automatically |
| `--no-fast-save` | real-time SAVE: no ROM trap; the MIC output is recorded instead |
| `--record` | arm edge recording from the start, for programs with their own saver (ROM SAVE is always recorded) |
| `--save-tape FILE` | at the end, write everything that was saved to FILE (`.tzx` for a TZX, anything else for a TAP) and list the recorded blocks |
| `--play-at F` | press PLAY on the tape at frame F |
| `--tape-sound` | mix the tape signal into the audio |
| `--no-kempston` | remove the Kempston interface (needed by the timing tests) |
| `--issue2` | ULA issue 2 EAR behaviour |
| `--type F:TEXT` | type keys starting at frame F (see below) |
| `--hold N` / `--gap N` | frames a key is held (default 4) / released between keys (default 6; the ROM needs ≥5 to see a repeated key) |
| `--shot F:FILE.png` | screenshot after frame F (raw palette, full border, 352×296) |
| `--shot-every N:PREFIX` | write `PREFIX-<frame>.png` every N frames |
| `--text F` | print the screen text after frame F (`end` = last frame) |
| `--text-every N` | print the screen text every N frames, when it changed |
| `--auto-scroll` | answer the ROM "scroll?" prompt |
| `--stop-on TEXT` | stop as soon as TEXT appears on the screen |
| `--wav FILE` | write the audio (48 kHz, mono, 16-bit) |
| `--save-z80 F:FILE` | save a `.z80` v3 snapshot after frame F |
| `--save-state F:FILE` | save a complete `.zxstate` after frame F (memory, CPU, tape position, disks, thumbnail) |
| `--save-disk FILE` | export drive A as `.trd` at the end |
| `--poke ADDR=VAL` / `--poke-at F:ADDR=VAL` | write memory before frame 0 / before frame F (decimal or `0x..`) |
| `--peek ADDR[:N]` | print N bytes of memory at the end |
| `--border-trace F` | print the border colour per frame from frame F |
| `--tape-info` | print the tape block list and state at the end |
| `--quiet` | less output |

## Saving and replaying states

`--save-state F:FILE` writes the same `.zxstate` file the app does. `--load FILE.zxstate` restores it, and the run continues cycle for cycle as the saved machine would have. A state also carries the emulation settings it was saved with (`--no-fast-load`, `--issue2`, `--no-kempston`, `--tape-sound`, and so on), and `zxrun` applies them, so a replay behaves like the original without repeating the flags. A flag you give explicitly still wins. The ROMs are not in the file: pass the same `--rom` and `--trdos`, or `zxrun` prints a warning when they differ. A state saved inside TR-DOS needs the TR-DOS ROM.

This is the way to look into a freeze that happened in the app: save a state there (⌘S, or Save State As… to send it to someone), then
```sh
zxrun --load frozen.zxstate --frames 300 --text end --shot 300:after.png --save-z80 300:after.z80
```
Frame counting starts again from 1 at the load. The same file always gives the same result, so you can bisect with `--frames N` or `--poke-at`.

## Typing keys

`TEXT` is a list of tokens separated by spaces:
- `ENTER`, `SPACE`, `CAPS`, `SYMBOL`;
- chords such as `SYMBOL+P` or `CAPS+1`;
- any other word is typed one character at a time. Letters and digits are plain keys; punctuation goes through SYMBOL SHIFT, so `"` is SYMBOL+P.

The BASIC keyword rules apply: in K mode `J` gives `LOAD`. See the [user guide](USER_GUIDE.md#typing-on-a-spectrum).

## Screen text

`--text` reads the 32×24 character grid by matching each 8×8 cell against the ROM font at 0x3D00, and prints the matches as text. Cells that don't match a character are shown as spaces. This is how the test suites below are checked.

## Examples

Boot and read the copyright line:
```sh
zxrun --frames 120 --text end
```

Load a tape instantly and take a screenshot:
```sh
zxrun --load testdata/tap/BorderTrix.tap --type '150:J"" ENTER' --frames 700 --shot 700:bordertrix.png
```

Load a tape the way the app does, with the machine typing `LOAD ""` itself:
```sh
zxrun --auto-load --load games/Exolon.tap.zip --frames 600 --shot 600:exolon.png
```

Real-time load with tape sound, saving the audio:
```sh
zxrun --load games/Exolon.tap.zip --no-fast-load --tape-sound --type '150:J"" ENTER' \
      --frames 15000 --shot-every 1000:exo --wav exolon-load.wav
```

Tape with a custom loader (press Play yourself):
```sh
zxrun --load 'games/Exolon(ErbeSoftwareS.A.).tzx.zip' --type '150:J"" ENTER' --play-at 200 --frames 12000 --shot 12000:exo.png
```

Run Patrik Rak's z80full test and stop when it finishes:
```sh
zxrun --no-kempston --load testdata/tests/z80test-1.2a/z80full.tap --type '150:J"" ENTER' \
      --auto-scroll --stop-on 'Result:' --frames 200000 --text end
```

48K timing suite (a snapshot; ENTER runs all tests). It ends with "All Tests Complete 100% Pass":
```sh
zxrun --no-kempston --load testdata/tests/timing_tests_48k_v1.0.z80 --type '250:ENTER' \
      --auto-scroll --stop-on 'Press any' --frames 60000 --text end
```

TR-DOS: catalogue a disk, then run a program. TR-DOS needs about 500 frames to reach the `A>` prompt, because the drive head first steps back to track 0. File names are case-sensitive, so capitals are typed with `CAPS+`:
```sh
zxrun --load testdata/trd/TR-DOSNavigatorV0.73b.trd --type '600:K ENTER' --frames 800 --text end
zxrun --load testdata/trd/TR-DOSNavigatorV0.73b.trd \
      --type '600:R " CAPS+T CAPS+R CAPS+D CAPS+N 073b " ENTER' --frames 2500 --shot 2500:nav.png
```

Save a program to tape: type a one-line program, `SAVE "test"`, then any key (not SPACE, which is BREAK) at the prompt. The result is a `.tap` that `--load` and `--auto-load` accept:
```sh
zxrun --frames 900 --type '150:10 P " CAPS+H CAPS+I " ENTER' --type '300:S "test" ENTER' --type '500:Z' \
      --save-tape test.tap
zxrun --auto-load --load test.tap --type '400:R ENTER' --frames 600 --text end    # prints HI
```
Add `--no-fast-save` to run the real ROM save routine (about 10 s of emulated time for a small program) and record it from the MIC edges; the file is the same. `--record --save-tape out.tzx` captures a program's own saver; a `.tap` is refused if a block isn't standard.

Save a snapshot for later use, for example in the app:
```sh
zxrun --load games/Exolon.tap.zip --type '150:J"" ENTER' --frames 900 --save-z80 899:exolon.z80
```

Save a complete state (the app opens it too), then continue it:
```sh
zxrun --auto-load --load games/Exolon.tap.zip --frames 600 --save-state 600:exolon.zxstate
zxrun --load exolon.zxstate --frames 300 --shot 300:later.png
```

## Portable build (zxrun.exe on Windows, Linux)

`tools/zxrun-cli/main.cpp` is a C++17 port with the same options, defaults and output as the Swift `zxrun`. It is built by the CMake project (see [BUILDING.md](BUILDING.md#windows-and-linux-cmake)) and installed as `zxrun` / `zxrun.exe`; the Windows zip contains it. Usage is the same:

```powershell
zxrun.exe --load testdata\tap\BorderTrix.tap --auto-load --frames 600 --shot 600:border.png
```

Differences:
- PNGs are written with stb_image_write, so the file bytes differ from the Mac's (ImageIO). The decoded pixels are identical; the golden check compares pixels for that reason.
- File names and arguments are UTF-8 on every platform. On Windows the arguments are read from the wide command line and stdout/stderr are written without CRLF translation, so text output (`--text`, `--tape-info`) is byte for byte what the Mac prints.
- The default ROM paths (`roms/48.rom`, `roms/trdos.rom`) are relative to the current folder, as on the Mac; run it from the repository root or pass `--rom` and `--trdos`.
- Speed depends on the compiler and CPU; there is no fixed "60×" figure.

[`scripts/golden.sh`](../Tests/golden/README.md) and `scripts/golden.ps1` run both tools over the same scenarios to prove that they agree.
