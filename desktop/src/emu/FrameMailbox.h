// Triple buffer of palette-index frames: the emulation thread publishes, the render thread picks up
// the newest complete frame. Port of Emu/FrameMailbox.swift.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>

#include "emu/MachineKind.h"

namespace zx {

// Geometry and signal description of a frame. The renderer rebuilds its textures when this changes,
// so values that differ from frame to frame live in FrameSignalPhase instead.
struct FrameFormat {
    MachineKind kind = MachineKind::Spectrum;
    int width = 352, height = 296;          // ZX_SCREEN_W, ZX_SCREEN_H
    int bytesPerPixel = 1;                  // 1: 8-bit palette indices; 2: 16-bit (NES, see nesmachine.h)
    float pixelAspect = 1.0546f;            // width / height of one source pixel on screen
    double frameSeconds = 69888.0 / 3500000.0;
    // NES composite signal (NESFrameInfo); zero for the Spectrum.
    int nesRegion = 0, samplesPerDot = 0, phasePerLine = 0;

    constexpr size_t byteCount() const { return size_t(width) * size_t(height) * size_t(bytesPerPixel); }
    bool operator==(const FrameFormat& o) const {
        return kind == o.kind && width == o.width && height == o.height && bytesPerPixel == o.bytesPerPixel &&
               pixelAspect == o.pixelAspect && frameSeconds == o.frameSeconds && nesRegion == o.nesRegion &&
               samplesPerDot == o.samplesPerDot && phasePerLine == o.phasePerLine;
    }
    bool operator!=(const FrameFormat& o) const { return !(*this == o); }

    static constexpr FrameFormat spectrum() { return {}; }
    // NTSC NES; the NES core publishes the values of the region it runs.
    static constexpr FrameFormat nesNtsc() {
        return {MachineKind::Nes, 256, 240, 2, 8.0f / 7.0f, 1 / 60.0988, 1, 8, 4};
    }
    // The format of a machine before it has produced a frame.
    static constexpr FrameFormat nominal(MachineKind k) { return k == MachineKind::Nes ? nesNtsc() : spectrum(); }
};

// The part of the NES signal description that changes every frame.
struct FrameSignalPhase {
    int phase = 0;
    bool firstLineOdd = false;
};

class FrameMailbox {
public:
    // Bytes per slot: the largest frame of any machine.
    static constexpr size_t kCapacity = FrameFormat::nesNtsc().byteCount();
    static_assert(FrameFormat::spectrum().byteCount() <= kCapacity, "slot too small");

    FrameMailbox();

    // Writer side (emulation thread). `src` points at format.byteCount() bytes.
    void publish(const void* src, const FrameFormat& format, const FrameSignalPhase& phase, double timestamp);
    void publish(const uint8_t* spectrumFrame, double timestamp) { publish(spectrumFrame, FrameFormat::spectrum(), {}, timestamp); }

    struct Frame {
        const uint8_t* data = nullptr;  // format.byteCount() bytes, valid until the next latest() call
        uint64_t seq = 0;
        double timestamp = 0;
        bool isNew = false;
        FrameFormat format;
        FrameSignalPhase phase;
    };
    // Reader side (render thread). Returns false until the first frame is published.
    bool latest(Frame& out);

private:
    struct Slot {
        std::unique_ptr<uint8_t[]> data;
        double ts = 0;
        uint64_t seq = 0;
        FrameFormat format;
        FrameSignalPhase phase;
    };
    std::array<Slot, 3> slots_;
    int w_ = 0, m_ = 1, r_ = 2;
    bool fresh_ = false;
    uint64_t counter_ = 0;
    std::mutex lock_;
};

}  // namespace zx
