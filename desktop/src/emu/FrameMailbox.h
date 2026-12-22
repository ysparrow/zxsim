// Triple buffer of 352x296 palette-index frames: the emulation thread publishes, the render
// thread picks up the newest complete frame. Port of Emu/FrameMailbox.swift.
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <mutex>

namespace zx {

class FrameMailbox {
public:
    static constexpr int kWidth = 352;   // ZX_SCREEN_W
    static constexpr int kHeight = 296;  // ZX_SCREEN_H
    static constexpr int kSize = kWidth * kHeight;

    FrameMailbox();

    // Writer side (emulation thread). `src` points at kSize bytes.
    void publish(const uint8_t* src, double timestamp);

    struct Frame {
        const uint8_t* data = nullptr;  // valid until the next latest() call
        uint64_t seq = 0;
        double timestamp = 0;
        bool isNew = false;
    };
    // Reader side (render thread). Returns false until the first frame is published.
    bool latest(Frame& out);

private:
    std::array<std::unique_ptr<uint8_t[]>, 3> slots_;
    double ts_[3] = {0, 0, 0};
    uint64_t seqs_[3] = {0, 0, 0};
    int w_ = 0, m_ = 1, r_ = 2;
    bool fresh_ = false;
    uint64_t counter_ = 0;
    std::mutex lock_;
};

}  // namespace zx
