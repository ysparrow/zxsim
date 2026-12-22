// swift-tools-version: 6.0
import PackageDescription

let cOpt: [CSetting] = [.unsafeFlags(["-O2", "-Wall", "-Wno-nonportable-include-path"])]

let package = Package(
    name: "ZXSim",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "ZXSim", targets: ["ZXSim"]),
    ],
    targets: [
        // Cycle-exact Z80 CPU core (C).
        .target(name: "Z80", path: "Sources/Z80", cSettings: cOpt),
        // Inflate + ZIP reader shared by both machines (C).
        .target(name: "ZXArchive", path: "Sources/ZXArchive", cSettings: cOpt),
        // Tape formats: TAP, TZX, WAV -> EAR pulse stream (C).
        .target(name: "ZXTape", dependencies: ["ZXArchive"], path: "Sources/ZXTape", cSettings: cOpt),
        // Beta 128 interface: WD1793 FDC, TRD/SCL images (C).
        .target(name: "ZXBeta", path: "Sources/ZXBeta", cSettings: cOpt),
        // 48K machine: ULA, contention, beam renderer, beeper, glue (C).
        .target(name: "ZXMachine", dependencies: ["Z80", "ZXTape", "ZXBeta", "ZXArchive"],
                path: "Sources/ZXMachine", cSettings: cOpt),
        // Cycle-stepped 2A03 CPU core (C).
        .target(name: "M6502", path: "Sources/M6502", cSettings: cOpt),
        // NES / Famicom: PPU, APU, cartridges, mappers, states (C).
        .target(name: "NESMachine", dependencies: ["M6502", "ZXArchive"],
                path: "Sources/NESMachine", cSettings: cOpt),
        // macOS app: AppKit + Metal CRT renderer + Core Audio.
        .executableTarget(name: "ZXSim", dependencies: ["ZXMachine", "NESMachine", "ZXArchive"],
                          path: "Sources/ZXSim",
                          resources: [.copy("Resources")]),

        // Headless runner: screenshots, key typing, screen text, WAV (for verification).
        .executableTarget(name: "zxrun", dependencies: ["ZXMachine"], path: "Sources/zxrun"),

        // Headless NES runner (C++), the same source CMake builds.
        .executableTarget(name: "nesrun", dependencies: ["NESMachine"], path: "tools/nesrun",
                          exclude: ["CMakeLists.txt"],
                          cxxSettings: [.headerSearchPath("../../third_party/stb")]),

        .testTarget(name: "ZXSimTests", dependencies: ["ZXSim"], path: "Tests/ZXSimTests"),
        .testTarget(name: "Z80Tests", dependencies: ["Z80"], path: "Tests/Z80Tests", exclude: ["Resources"]),
        .testTarget(name: "ZXTapeTests", dependencies: ["ZXTape"], path: "Tests/ZXTapeTests"),
        .testTarget(name: "ZXBetaTests", dependencies: ["ZXBeta"], path: "Tests/ZXBetaTests"),
        .testTarget(name: "ZXMachineTests", dependencies: ["ZXMachine"], path: "Tests/ZXMachineTests"),
    ],
    cxxLanguageStandard: .cxx17
)
