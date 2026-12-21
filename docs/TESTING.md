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
| `SlowTests` (`ZXSLOW=1`) | z80test 1.2a (z80full, z80doc, z80flags, z80docflags, z80ccf, z80memptr) and the Woodmass tests on the real ROM; real-time loading of Exolon. |
| `ZXSimTests` | App units: key mapping, audio ring buffer, frame mailbox, settings, and the emulator thread's recording commands (type `SAVE`, export, insert, clear) and appending to tape files. |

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
| `ZXSIM_ROM=/path/48.rom` | use another ROM |
| `ZXSIM_ALLOW_NO_ROM=1` | run with a blank ROM |
| `ZXSIM_NO_AUDIO=1` | no audio device; paced by the wall clock |
| `ZXSIM_DEBUG=1` | print fps, audio level and frame timing every second |

Example:
```sh
ZXSIM_PRESET=pal ZXSIM_SNAPSHOT=/tmp/pal.png ZXSIM_SNAPSHOT_AFTER=3 .build/release/ZXSim exolon.z80
```
