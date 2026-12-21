# Building ZXSim

## Requirements

- macOS 14 (Sonoma) or later. Any Mac with Metal works, Intel or Apple silicon.
- Xcode 26, or the matching command-line tools with Swift 6. Check with `swift --version`.
- No other dependencies. The C cores use only libc/libm. The app uses AppKit, Metal, AVFoundation and GameController.

## Build and run from the command line

```sh
git clone <repo> zxsim && cd zxsim
swift build                         # debug build of everything
swift build -c release              # optimised build (use this to play)
swift run -c release ZXSim          # run the emulator
swift run -c release ZXSim FILE     # run and load a file (tap/tzx/wav/trd/scl/sna/z80/zip)
```

Debug builds are much slower; the emulator runs best in release. Release runs at about 60× real time on an Intel UHD 630 Mac.

## Products

- `ZXSim`: the macOS app (`Sources/ZXSim`).
- `zxrun`: headless command-line runner (`Sources/zxrun`); see [ZXRUN.md](ZXRUN.md).
- Libraries, C targets: `Z80`, `ZXTape`, `ZXBeta`, `ZXMachine`; see [ARCHITECTURE.md](ARCHITECTURE.md).

## Building a double-clickable app

```sh
scripts/make-app.sh            # release (default)
scripts/make-app.sh debug
open build/ZXSim.app
```

The script:
- builds the release binary;
- creates `build/ZXSim.app` and copies in the shader resource bundle and the ROMs from `roms/`;
- writes an `Info.plist` that declares the document types `.tap .tzx .wav .trd .scl .sna .z80 .zip`, so Finder's "Open With" works;
- ad-hoc signs the bundle.

The bundle is not notarized. To run it on another Mac, right-click it and choose Open the first time, or sign it with your own Developer ID.

## Xcode

Open the folder in Xcode (`xed .`); Xcode reads `Package.swift` directly. Select the `ZXSim` scheme to run the app, or `zxrun` to run the headless runner; add arguments in the scheme editor.

## ROMs

| File | Needed for | Where it is looked for (first match wins) |
|---|---|---|
| `48.rom` (16384 bytes) | always | `$ZXSIM_ROM` → `~/Library/Application Support/ZXSim/48.rom` → app bundle resources → `roms/48.rom` (searched upwards from the executable and the current folder) |
| `trdos.rom` (16384 bytes) | Beta 128 disks | same places, without the environment variable |

`roms/48.rom` is included. `roms/trdos.rom` is not, because its copyright status is unclear. It's only needed for disks; download it once (git ignores it):

```sh
curl -L -o roms/trdos.rom https://raw.githubusercontent.com/programandala-net/tr-dos/HEAD/trdos.rom
```

The expected MD5 is `0c42e3b9ab8dd91ea096f1d0c07c55e5`. If the app can't find `48.rom`, it asks you for a file and copies it to `~/Library/Application Support/ZXSim/`. You can load a different TR-DOS ROM with **File → Load TR-DOS ROM…**.

## Shader

`Sources/ZXSim/Resources/CRT.metal` is compiled at run time with `makeLibrary(source:)`, because SwiftPM does not compile `.metal` files. If compilation fails, the error is printed to stderr and the app falls back to the built-in raw-pixel shader. You can edit the shader and restart the app without rebuilding.

## Troubleshooting

- **"needs the 16 KB ROM" dialog at start:** `roms/48.rom` was not found. Choose the file, or run from the repository folder.
- **No sound:** check **Machine → Mute** (⇧⌘M). The audio output device is picked when the app starts; if you change devices while it runs, restart the app.
- **Choppy or too fast:** use a release build. Make sure Turbo (⇧⌘T) is off and Tab is not held.
- **Debug log:** set `ZXSIM_DEBUG=1` to print the frame rate, audio buffer level and frame timing every second.
