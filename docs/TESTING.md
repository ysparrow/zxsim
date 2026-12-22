# Testing

```sh
swift test                                   # all fast tests (~30 s)
swift test --filter ZXMachineTests           # one suite
ZXSLOW=1 swift test -c release --filter SlowTests            # long machine tests (~45 s in release)
ZEXALL=1 swift test -c release --filter Z80Tests.ZexTests    # zexdoc + zexall (~3 min)
```

Use `-c release` for the long runs; they are 5–10× slower in debug.

## Suites

| Suite | What it covers |
|---|---|
| `Z80Tests` | 44 unit tests: flags, DAA (checked exhaustively against a reference), block instructions, interrupts IM0/1/2, NMI, EI delay, HALT, R, MEMPTR, SCF/CCF Q quirk, prefix chains, undocumented opcodes, callback timing, contention. `FuseTests` runs all 1356 FUSE vectors, comparing registers, memory, T-states and the per-cycle bus event list. `ZexTests` (opt-in) runs zexdoc and zexall through a CP/M BDOS shim. `SpeedTests` checks throughput. |
| `ZXTapeTests` | 62 tests, including the tape writer (standard-block detection with jitter, missing or extra closing pulses, exact pulse replay, direct recordings, `.tap` limits): TAP/TZX pulse timings, all playable TZX blocks, loops/jumps/calls, CSW RLE and Z-RLE, WAV formats, and round trips from WAV to bytes with noise, DC offset, filtering and inverted polarity, using a ROM-like loader model. |
| `ZXBetaTests` | 36 tests: the WD1793 driven through its ports with a simulated clock. Covers restore/seek/step, read/write sector (single and multi), read address/track, write track (format), force interrupt, lost data, write protect, SCL→TRD conversion and TRD export. |
| `ZXMachineTests` | Boot screen, framebuffer, FLASH, keyboard/EAR, Kempston, floating bus, multicolour stability, beeper frequency and buffering, `.z80` round trip, tape fast/real-time loading, saving (`SAVE` of a program, `SCREEN$` and `CODE` with fast save and in real time, exported as `.tap` and `.tzx`, loaded back into a fresh machine, register state after the ROM routine, custom savers recorded from the MIC edges), WAV, ZIP, the 48K timing suite, TR-DOS boot/catalogue/run, and disk write then read back. |
| `SaveStateTests`, `BetaStateTests`, `TapeStateTests` | Save states: the machine continues cycle-for-cycle after a load (real-time tape load mid-block, beeper, TR-DOS reading a disk), modified disks and TR-DOS paging survive, corrupt and truncated files are rejected without changing the machine; FDC and tape position round trips at many cut points. |
| `SlowTests` (`ZXSLOW=1`) | z80test 1.2a (z80full, z80doc, z80flags, z80docflags, z80ccf, z80memptr) and the Woodmass tests on the real ROM; real-time loading of Exolon. |
| `ZXSimTests` | App units: key mapping, audio ring buffer, frame mailbox, settings, display profiles, the States folder (names, listing, quick-load choice, thumbnails), and the emulator thread's recording commands (type `SAVE`, export, insert, clear) and appending to tape files. |

A `.zxstate` can be given on the command line like any other file, so `ZXSIM_SNAPSHOT` shows a loaded state.

Tests that need `games/` (your own files, not in git) or `roms/trdos.rom` (not in git; see [BUILDING.md](BUILDING.md#roms)) are skipped when the file is missing.

## Test data

- `testdata/tests/`: z80test 1.2a, the Woodmass Z80 tests, and the 48K timing snapshot.
- `testdata/tap/`: 48K demos for border, multicolour and colour effects.
- `testdata/trd/`: TR-DOS disk images.
- `Tests/Z80Tests/Resources/`: zexdoc/zexall binaries and the FUSE test vectors.

Sources and licences are listed in [testdata/README.md](../testdata/README.md) and `Tests/Z80Tests/Resources/README.txt`.

## Checking by eye

Some things are easiest to judge by looking. Use [`zxrun`](ZXRUN.md) to take screenshots of a demo at several frames and compare them:
- border effects must be identical frame to frame;
- multicolour must not tear;
- loading stripes must be straight.

For the CRT shader, run the app with test hooks:

| Variable | Effect |
|---|---|
| `ZXSIM_SNAPSHOT=/path.png` `ZXSIM_SNAPSHOT_AFTER=seconds` | save the rendered window (with CRT effects) to a PNG |
| `ZXSIM_PRESET=raw\|sharp\|pal\|worn` | force a preset (not saved) |
| `ZXSIM_GLARE=0\|1` | force Screen Glare (not saved) |
| `ZXSIM_SKIN=id` | show a skin (ids in `Sources/ZXSim/Resources/Skins/skins.json`; not saved) |
| `ZXSIM_SCALE=1…6` | window size (not saved) |
| `ZXSIM_ROM=/path/48.rom` | use another ROM |
| `ZXSIM_ALLOW_NO_ROM=1` | run with a blank ROM |
| `ZXSIM_NO_AUDIO=1` | no audio device; paced by the wall clock |
| `ZXSIM_DEBUG=1` | print fps, audio level and frame timing every second |
| `ZXSIM_NES_SAVES_DIR=/path` | use another folder for NES battery saves and the ROM index |
| `ZXSIM_NO_PERSIST=1` | do not store preferences or recent documents (implied by `ZXSIM_SNAPSHOT`) |
| `ZXSIM_STATES_DIR=/path` | use another States folder (instead of `~/Library/Application Support/ZXSim/States`) |
| `ZXSIM_QUICKSAVE_AFTER=s` / `ZXSIM_QUICKLOAD_AFTER=s` | do File → Save State / Load State after s seconds |
| `ZXSIM_STATES_SNAPSHOT=/path.png` `ZXSIM_STATES_SNAPSHOT_AFTER=s` | open the States window and save its picture |
| `ZXSIM_AUTOSAVE=1` / `ZXSIM_AUTORESUME=1` | force auto-save on quit on (not stored), and resume at launch without asking |

Example:
```sh
ZXSIM_PRESET=pal ZXSIM_SNAPSHOT=/tmp/pal.png ZXSIM_SNAPSHOT_AFTER=3 .build/release/ZXSim exolon.z80
```

# Core tests with CTest (Windows, Linux, macOS)

`Tests/c/` (C++17, [doctest](https://github.com/doctest/doctest)) ports the high-value Swift suites so the C core can be tested without Swift. There is one executable per module, run by CTest. The Swift suites above remain the full reference on the Mac.

```sh
cmake --preset windows-msvc                    # or linux-gcc, macos-clang
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release            # about 15 s
```

| Test | Module | Covers |
|---|---|---|
| `z80_tests` | `Sources/Z80` | unit tests, the FUSE vectors, zexdoc/zexall (opt-in), speed |
| `zxtape_tests` | `Sources/ZXTape` | TAP/TZX/WAV/CSW decoding, tape state, tape writer |
| `zxbeta_tests` | `Sources/ZXBeta` | WD1793 FDC and TRD/SCL images, image state |
| `zxmachine_tests` | `Sources/ZXMachine` | boot screen, keyboard, Kempston, `.z80`, media loading, tape recording, save states |
| `state_store_tests` | `desktop/` | the States folder and state codec of the desktop app (no window needed) |
| `desktop_nes_tests` | the desktop app's machines: switching, cartridges, battery saves, `.nesstate` files, file routing (no window) |
| `desktop_settings_tests` | NES controls, gamepads, preferences and looks per machine, profiles, skins (no window) |
| `desktop_render_tests` | the OpenGL renderer in a hidden window: NES composite decoding, frame formats, cropping, skins; the cases are skipped without OpenGL 3.3 |

Opt-in and optional tests (set the variable in the environment, for example `$env:ZEXALL=1` in PowerShell):
- `ZEXALL=1` runs zexdoc and zexall (minutes).
- `ZXSLOW=1` runs the long machine tests.
- Tests that need `roms/trdos.rom` or `games/` skip themselves when the file is missing.

Run one executable directly for details: `out\build\windows-msvc\Tests\c\Release\zxmachine_tests.exe -tc="*boot*"` (doctest options such as `-ltc` list the cases). Tests run with the repository root as the working directory. `-DZX_BUILD_TESTS=OFF` skips them.

## NES tests

CTest only (`m6502_tests`, `nesmachine_tests`), plus `ZXSimTests` for the app.

| Test | Covers |
|---|---|
| `m6502_tests` | unit tests of the CPU core |
| `m6502_nestest_tests`, `m6502_vector_tests` | nestest; the SingleStepTests vectors (downloaded) |
| `nesmachine_tests` | PPU, APU, DMA, cartridges and mappers with ROMs built in code; save states: exactness for every mapper and region, the format, damaged files |
| `nesmachine_testroms_tests` | the downloaded test ROMs and AccuracyCoin, with a named list of expected failures; save state exactness over all of them |

`scripts/fetch-nes-tests.sh` downloads the test material into `testdata/nes/` (not in git; the CPU vectors are a 1.3 GB download). Without it, the tests that need it show as skipped. CI does not download it.

The save state tests in `nesmachine_tests` take a few minutes. To check for memory errors, build them with `-fsanitize=address,undefined`.

### Known gaps

- AccuracyCoin passes 128 of 145 tests. Failing: the unstable stores under DMA (page 10: SHA, SHS, SHY, SHX) and finer PPU behaviour (pages 19-22: `$2002` flag timing, OAM corruption and misaligned OAM, `$2004` and `$2007` stress tests, stale shift registers).
- `double_2007_read`: two `$2007` reads on consecutive cycles both advance the address.
- MMC3 revision A is used only when an NES 2.0 header says submapper 4; iNES images get revision B.
- StarTropics and StarTropics 2 need the MMC6, which an iNES header cannot name; they run as MMC3 and their saves do not work. Use an NES 2.0 header with submapper 1.

## Golden check

`scripts/golden.ps1` (Windows) and `scripts/golden.sh` (Linux, macOS) run `zxrun` over the scenarios in `scripts/golden-scenarios.txt` and compare SHA-256 hashes of every output with `Tests/golden/golden.sha256`: screenshots (by decoded pixels), `.z80` exports, WAV audio, saved tapes, screen text and state round trips. Since the hashes were produced on one platform and compared on others, a match proves that MSVC, GCC and clang give the same emulation. Details and the regeneration procedure are in [Tests/golden/README.md](../Tests/golden/README.md).

The NES has its own scenarios (`scripts/golden-nes-scenarios.txt`, `Tests/golden/golden-nes.sha256`), run through `nesrun` with `--nes` (PowerShell: `-Nes`). They need no downloads: `nesrun` builds the test cartridges itself.

```sh
scripts/golden.sh --nes .build/release/nesrun
```

```powershell
scripts\golden.ps1 -ZxRun out\build\windows-msvc\tools\zxrun-cli\Release\zxrun.exe
```
```sh
scripts/golden.sh .build/release/zxrun        # Swift zxrun on the Mac: the cross-compiler check
scripts/golden.sh out/build/linux-gcc/tools/zxrun-cli/Release/zxrun
```

## Desktop app test hooks

The desktop app has the same hooks as the Mac app (the table above: `ZXSIM_SNAPSHOT`, `ZXSIM_SNAPSHOT_AFTER`, `ZXSIM_PRESET`, `ZXSIM_GLARE`, `ZXSIM_SKIN`, `ZXSIM_SCALE`, `ZXSIM_NES_SAVES_DIR`, `ZXSIM_ROM`, `ZXSIM_ALLOW_NO_ROM`, `ZXSIM_NO_AUDIO`, `ZXSIM_DEBUG`, `ZXSIM_STATES_DIR`, the quick save/load, States snapshot and auto-save/resume hooks) plus:

| Variable | Effect |
|---|---|
| `ZXSIM_SNAPSHOT_UI=1` | include the ImGui windows and menu in the `ZXSIM_SNAPSHOT` picture |
| `ZXSIM_EXIT_AFTER=s` | quit after s seconds |
| `ZXSIM_LOG=file` | write the log to a file (the Windows exe has no console) |
| `ZXSIM_TYPE="frame:text"` | type keys from an emulator frame (`zxrun --type` syntax) |
| `ZXSIM_SHOW=keyboard,blocks,nescontrols` | open the on-screen keyboard / tape block list / NES Controls at start |
| `ZXSIM_PREF_DIR=folder` | use another (existing) folder instead of the per-user data folder |
| `ZXSIM_SETTINGS=1`, `ZXSIM_MANAGER=1` | open the Display Settings / Manage Profiles windows |
| `ZXSIM_CLICK="frame:x:y;..."` | synthetic left clicks at window points |
| `ZXSIM_INSERT_DISK="B:file.trd"`, `ZXSIM_SAVE_DISK="A:out.trd"` | insert a disk at start; export a drive at exit |
| `ZXSIM_RECORD_ARM=1` | arm Tape → Record Tape Output |
| `ZXSIM_SAVE_RECORDED=f.tap\|f.tzx`, `ZXSIM_APPEND_RECORDED=f.tap\|f.tzx` | at exit save / append the recorded tape |
| `ZXSIM_RESTORE_WINDOW=1` | with the hooks, still use the remembered window geometry (otherwise the default size) |

The Windows exe uses the GUI subsystem and returns at once from a shell, so wait for it: `Start-Process ZXSim.exe -Wait`. Example:

```powershell
$env:ZXSIM_PRESET="pal"; $env:ZXSIM_SNAPSHOT="pal.png"; $env:ZXSIM_SNAPSHOT_AFTER="3"
Start-Process .\ZXSim.exe -Wait
```
