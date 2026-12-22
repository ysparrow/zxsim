// The 48K Spectrum as a MachineCore: the only code on the emulation side that drives zx_*
// (port of Emu/SpectrumCore.swift).
#pragma once
#include "emu/MachineCore.h"

struct ZXMachine;
struct ZXTape;

namespace zx {

class SpectrumCore : public MachineCore {
public:
    static std::unique_ptr<SpectrumCore> create(const Bytes& rom, int sampleRate);   // null: bad ROM / no memory
    ~SpectrumCore() override;
    SpectrumCore(const SpectrumCore&) = delete;
    SpectrumCore& operator=(const SpectrumCore&) = delete;

    MachineKind kind() const override { return MachineKind::Spectrum; }
    double frameSeconds() const override { return FrameFormat::spectrum().frameSeconds; }
    void runFrame() override;
    void publish(FrameMailbox& mailbox, double timestamp) override;
    size_t readAudio(float* buf, size_t max) override;
    void handle(EmuCommand& c, CoreContext& ctx) override;
    void fillStatus(EmuStatus& s, bool force) override;
    void fillUnsavedStatus(EmuStatus& s) override;

private:
    explicit SpectrumCore(ZXMachine* m) : m_(m) {}
    ZXMachine* m_;
    int tapeGen_ = 0;
    std::vector<std::string> tapeBlocks_;
    const ZXTape* lastTape_ = nullptr;
};

}  // namespace zx
