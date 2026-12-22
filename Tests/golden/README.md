# Golden hashes (cross-compiler / cross-platform check)

`golden.sha256` lists `scenario/file  SHA-256` for every output of the scenarios in
`scripts/golden-scenarios.txt`: screenshots of the demos in `testdata/tap` (auto-load), the 48K timing
suite, `.z80` export, a state save/load round trip, real-time tape loading with sound (WAV), BASIC
SAVE to tape (fast and real-time), screen text and `--tape-info` output (the stdout of each run, minus
the timing line), and a TR-DOS catalogue (only when `roms/trdos.rom` exists).

What is hashed:
- **PNG** files: the *decoded RGBA pixels* (via `scripts/pnghash.cpp`), not the file, because ImageIO
  (Swift zxrun, macOS) and stb_image_write (zxrun-cli) compress differently. The pixels must match.
- **`.zxstate`** files are *not* hashed: the embedded PNG thumbnail makes their bytes encoder
  dependent. They are checked by loading them in a later scenario (`state_load`) and hashing the
  resulting frames and `.z80`, which proves the state is replayed cycle for cycle.
- everything else (`.z80`, `.wav`, `.tap`, `.trd`, stdout) byte for byte.

## Running

```
# Windows (PowerShell)
scripts\golden.ps1 [-ZxRun path\to\zxrun.exe]            # compare, exit 1 on mismatch
scripts\golden.ps1 -Generate [-ZxRun ...]                # rewrite golden.sha256
# macOS / Linux / Git Bash
scripts/golden.sh [ZXRUN_BINARY]
scripts/golden.sh --generate [ZXRUN_BINARY]
```
The binary defaults to the newest CMake build output (`.build/release/zxrun` for the Swift one with
`golden.sh`). `pnghash` must sit next to `zxrun.exe` on Windows (CMake target `pnghash`, built with
`zxrun-cli`); `golden.sh` builds it with `c++` when it is not next to the binary. Outputs go to
`out/golden/`.

## The cross-compiler check

The committed `golden.sha256` was generated on **Windows (MSVC) with zxrun-cli**. The real check is
against the Mac reference:

1. On macOS: `swift build -c release --product zxrun`, then
   `scripts/golden.sh --generate .build/release/zxrun` (regenerates this file from the Swift zxrun / clang core).
2. Commit that file as the reference. `git diff Tests/golden/golden.sha256` against the Windows
   version, or run `scripts\golden.ps1` on Windows against the Mac-made file.
3. Every line that matches proves that MSVC and clang give the same emulation; any difference is a
   portability bug in the core (or in the zxrun-cli port).

Once the Mac file is the reference, a Windows run must report `golden: all hashes match`. Scenarios
skipped for a missing ROM (`trdos_catalogue`) are ignored when comparing; generate on a machine that has
`roms/trdos.rom` to include them.

## NES

`golden-nes.sha256` and `scripts/golden-nes-scenarios.txt` are the same for `nesrun`: screenshots, framebuffer hashes, stdout, WAV, `.sav` and the built test cartridges. Run with `scripts/golden.sh --nes [--generate] [NESRUN]` or `scripts\golden.ps1 -Nes`. The committed file was generated with clang on an Intel Mac. `.nesstate` files are not hashed (they hold the time of saving).

The sound and the pictures do not depend on the maths library: the values taken from it are rounded, and none is close to a rounding boundary (smallest distances: resampler kernel 0.0004 of a Q15 step, filter coefficients 0.01 of a Q30 step, palette 0.0003 of an 8-bit step).
