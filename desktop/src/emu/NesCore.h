// The NES as a MachineCore: the only code on the emulation side that drives nes_*
// (port of Emu/NESCore.swift). Used on the emulation thread only; no SDL / GUI.
#pragma once
#include <functional>
#include <optional>

#include "emu/MachineCore.h"
#include "emu/NesSaves.h"

struct NESMachine;

namespace zx {

class NesCore : public MachineCore {
public:
    // Battery RAM is written this long after the last change, and at the latest this long after the first.
    static constexpr double kQuietDelay = 2.0, kMaxDelay = 10.0;

    // `clock` (seconds) times the battery writes; null on out of memory.
    static std::unique_ptr<NesCore> create(int sampleRate, BatteryStore store, std::function<double()> clock);
    ~NesCore() override;   // writes unsaved battery RAM
    NesCore(const NesCore&) = delete;
    NesCore& operator=(const NesCore&) = delete;

    MachineKind kind() const override { return MachineKind::Nes; }
    double frameSeconds() const override;
    void runFrame() override;
    void publish(FrameMailbox& mailbox, double timestamp) override;
    size_t readAudio(float* buf, size_t max) override;
    void handle(EmuCommand& c, CoreContext& ctx) override;
    void fillStatus(EmuStatus& s, bool force) override;
    void fillUnsavedStatus(EmuStatus& s) override { s.nes = status(); }
    void tick(double now) override;   // writes a battery change that is due

    NesLoadResult load(const NesCartridge& rom);
    // Restores a state. With `rom` (another game than the running one) the state is tried on a
    // second machine first, so a failure leaves the running game as it was.
    NesLoadResult loadState(const Bytes& data, const std::optional<NesCartridge>& rom);
    Bytes saveState(const std::string& title, int64_t created);   // empty without a cartridge
    // Writes battery RAM now if it differs from the file. After a failure it is tried again later.
    void flush();
    Bytes batteryData() const;
    NesStatus status() const;
    NESMachine* machine() { return m_; }   // tests look into it

private:
    NesCore(NESMachine* m, int sampleRate, BatteryStore store, std::function<double()> clock)
        : m_(m), sampleRate_(sampleRate), store_(std::move(store)), clock_(std::move(clock)) {}
    std::string adopt(const NesCartridge& rom);   // returns a warning or empty
    void noteChange(double now);

    NESMachine* m_;
    int sampleRate_;
    BatteryStore store_;
    std::function<double()> clock_;

    NesRegionChoice choice_ = NesRegionChoice::Auto, detected_ = NesRegionChoice::Ntsc;
    bool hasCart_ = false;
    uint32_t crc_ = 0;
    int mapper_ = 0;
    std::string gameName_;
    std::string savePath_;               // "": never write (no battery, or the file is unusable)
    Bytes saved_;                        // what the file holds, or the RAM at load
    std::optional<double> firstChange_;  // set while battery RAM waits to be written
    double lastChange_ = 0;
    std::string saveError_;
    int saveErrorCount_ = 0;
};

}  // namespace zx
