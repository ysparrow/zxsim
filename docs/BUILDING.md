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
- `nesrun`: headless NES runner (`tools/nesrun`); see [NESRUN.md](NESRUN.md).
- Libraries, C targets: `Z80`, `ZXArchive`, `ZXTape`, `ZXBeta`, `ZXMachine`, `M6502`, `NESMachine`; see [ARCHITECTURE.md](ARCHITECTURE.md).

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

## Skins

The images are in the repository. To change or add one, edit `scripts/make-skins.swift` and run it (about half a minute): `xcrun swiftc -O scripts/make-skins.swift -o /tmp/make-skins && /tmp/make-skins`.

## Troubleshooting

- **"needs the 16 KB ROM" dialog at start:** `roms/48.rom` was not found. Choose the file, or run from the repository folder.
- **No sound:** check **Machine → Mute** (⇧⌘M). The audio output device is picked when the app starts; if you change devices while it runs, restart the app.
- **Choppy or too fast:** use a release build. Make sure Turbo (⇧⌘T) is off and Tab is not held.
- **Debug log:** set `ZXSIM_DEBUG=1` to print the frame rate, audio buffer level and frame timing every second.

# Windows and Linux (CMake)

The portable front end (`desktop/`, C++17 with SDL3, Dear ImGui and OpenGL 3.3) and the portable `zxrun` (`tools/zxrun-cli`) are built with CMake. The C core is the same code that the Swift app uses. SDL3, Dear ImGui, nlohmann/json and doctest are downloaded by CMake at configure time (pinned tags, see `cmake/Dependencies.cmake`), so the first configure needs internet access. No vcpkg or other package manager is needed.

Presets in `CMakePresets.json`: `windows-msvc`, `linux-gcc`, `macos-clang`. They use Ninja Multi-Config and build into `out/build/<preset>/`. Build presets are `<preset>-debug` and `<preset>-release`, test presets likewise.

Options: `-DZX_BUILD_APP=OFF` (core + tools only), `-DZX_BUILD_TOOLS=OFF`, `-DZX_BUILD_TESTS=OFF`, `-DZXSIM_CONSOLE=ON` (Windows: console subsystem, so logs show in the terminal).

## Windows

Requirements: Windows 10/11 x64, a GPU driver with OpenGL 3.3, and these tools. With winget:

```powershell
winget install Microsoft.VisualStudio.2022.BuildTools --override "--passive --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
winget install Kitware.CMake
winget install Ninja-build.Ninja
```

Visual Studio 2022 Build Tools with the **Desktop development with C++** workload is enough; the full IDE works too. CMake 3.25 or later and Git are required. (The Visual Studio installer's CMake and Ninja also work if you start from its Developer PowerShell.)

Open **Developer PowerShell for VS 2022** (or run `VsDevCmd.bat -arch=x64`), so that `cl` is on the path, then:

```powershell
git clone <repo> zxsim; cd zxsim
cmake --preset windows-msvc
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release           # core tests (about 20 s)
cpack --config out\build\windows-msvc\CPackConfig.cmake -C Release   # zip package
```

Outputs, in `out\build\windows-msvc\`:

| Path | What |
|---|---|
| `desktop\Release\ZXSim.exe` | the emulator; `shaders\` is copied next to it after each build |
| `tools\zxrun-cli\Release\zxrun.exe`, `pnghash.exe` | headless runner and the PNG hash helper used by the golden check |
| `package\ZXSim-<version>-win64.zip` | `ZXSim.exe`, `zxrun.exe`, `shaders\`, `roms\48.rom`, `docs\` |

The build is a single static `.exe` (SDL3 is linked statically), so the zip needs no DLLs or runtime installers. Run `cmake --install out\build\windows-msvc --config Release --prefix <dir>` to get the same layout in a folder. To run from the repository during development: `out\build\windows-msvc\desktop\Release\ZXSim.exe [file]`.

**ROMs on Windows.** `48.rom` is looked for in this order: `%ZXSIM_ROM%` → `%APPDATA%\ZXSim\48.rom` → next to the exe → `roms\48.rom` next to the exe, or in a parent folder of the exe or the current folder (so the build tree inside the repository finds `roms\48.rom`). `trdos.rom` is looked for in the same places except the environment variable. If nothing is found, the app asks for a file and copies it to `%APPDATA%\ZXSim\`. See [ROMs](#roms) for where to get the TR-DOS ROM.

Debug builds (`windows-msvc-debug`) are slow; play with Release. The Release build uses the GUI subsystem, so there is no console window; use `ZXSIM_LOG=file.txt` or a `-DZXSIM_CONSOLE=ON` build to see the log.

## Linux

Tested configuration: GCC 11 or later (or Clang), CMake 3.25 or later, Ninja. On Debian/Ubuntu:

```sh
sudo apt-get install build-essential cmake ninja-build git \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libwayland-dev \
  libxkbcommon-dev libegl1-mesa-dev libgl1-mesa-dev libasound2-dev libpulse-dev \
  libpipewire-0.3-dev libdbus-1-dev libudev-dev
cmake --preset linux-gcc
cmake --build --preset linux-gcc-release
ctest --preset linux-gcc-release
out/build/linux-gcc/desktop/Release/ZXSim [file]
```

SDL3 is built from source with X11, Wayland, PulseAudio, PipeWire and ALSA support when those packages are present, and picks one at run time. `cpack --config out/build/linux-gcc/CPackConfig.cmake -C Release` makes a `ZXSim-<version>-linux-<arch>.tar.gz`. `cmake --install out/build/linux-gcc --config Release --prefix ~/.local` installs `bin/ZXSim`, `bin/zxrun`, `share/zxsim/{shaders,roms}`, `share/applications/zxsim.desktop`, and the icon; the app finds `share/zxsim` relative to the binary. Settings and states go to `~/.local/share/ZXSim/` (the XDG data folder).

The CMake build also has the NES core, its tests and `nesrun`. The desktop app for Windows and Linux does not run NES games yet. No NES ROMs are included.

On macOS the same presets (`macos-clang`) build the portable front end next to the Swift app; this is used for cross-checking, and the Swift app remains the Mac product.

## Continuous integration

`.github/workflows/ci.yml` builds and tests on Windows (MSVC), Ubuntu (GCC) and macOS. Each job runs the core tests and the [golden check](TESTING.md#golden-check); Windows and Linux upload the packages as artifacts, and macOS also runs `swift build`/`swift test`.
