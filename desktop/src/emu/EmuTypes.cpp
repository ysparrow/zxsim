#include "emu/EmuTypes.h"

#include <type_traits>

namespace zx {

namespace {
template <class T, class... Us> constexpr bool kOneOf = (std::is_same_v<T, Us> || ...);
}

std::optional<MachineKind> commandTarget(const EmuCommand& c) {
    return std::visit([](const auto& x) -> std::optional<MachineKind> {
        using T = std::decay_t<decltype(x)>;
        if constexpr (kOneOf<T, cmd::Activate, cmd::Reset, cmd::SetPaused, cmd::SetTurbo, cmd::InstallSpectrum>)
            return std::nullopt;
        else if constexpr (kOneOf<T, cmd::NesLoad, cmd::NesPads, cmd::NesSetRegion, cmd::NesPower, cmd::NesSaveState,
                                  cmd::NesLoadState, cmd::NesFetchBattery, cmd::NesFlushBattery>)
            return MachineKind::Nes;
        else
            return MachineKind::Spectrum;
    }, c);
}

void failCommand(EmuCommand& c, const std::string& message) {
    std::visit(Overloaded{
        [&](cmd::LoadFile& x) { if (x.done) x.done(message); },
        [&](cmd::InsertDisk& x) { if (x.done) x.done(message); },
        [&](cmd::ExportDisk& x) { if (x.done) x.done({}); },
        [&](cmd::LoadTRDOSROM& x) { if (x.done) x.done(false); },
        [&](cmd::SaveState& x) { if (x.done) x.done({}); },
        [&](cmd::LoadState& x) { if (x.done) x.done(message, {}); },
        [&](cmd::ExportZ80& x) { if (x.done) x.done({}); },
        [&](cmd::InsertRecordedTape& x) { if (x.done) x.done(message); },
        [&](cmd::ExportRecorded& x) { if (x.done) x.done({}, message); },
        [&](cmd::InsertTape& x) { if (x.done) x.done(message); },
        [&](cmd::NesLoad& x) { if (x.done) x.done({message, {}}); },
        [&](cmd::NesSaveState& x) { if (x.done) x.done({}); },
        [&](cmd::NesLoadState& x) { if (x.done) x.done({message, {}}); },
        [&](cmd::NesFetchBattery& x) { if (x.done) x.done({}); },
        [&](cmd::NesFlushBattery& x) { if (x.done) x.done({}); },
        [](auto&) {},
    }, c);
}

}  // namespace zx
