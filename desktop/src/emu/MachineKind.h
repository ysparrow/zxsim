// The emulated machines (port of MachineKind in Emu/MachineCore.swift).
#pragma once

namespace zx {

enum class MachineKind : int { Spectrum = 0, Nes = 1 };
constexpr int kMachineCount = 2;

}  // namespace zx
