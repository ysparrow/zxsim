#include "emu/FrameMailbox.h"

#include <cstring>
#include <utility>

namespace zx {

FrameMailbox::FrameMailbox() {
    for (Slot& s : slots_) {
        s.data.reset(new uint8_t[kCapacity]);
        std::memset(s.data.get(), 0, kCapacity);
    }
}

void FrameMailbox::publish(const void* src, const FrameFormat& format, const FrameSignalPhase& phase, double timestamp) {
    if (format.byteCount() > kCapacity) return;   // cannot happen with the formats above
    uint8_t* dst;
    {
        std::lock_guard<std::mutex> g(lock_);
        dst = slots_[w_].data.get();
    }
    std::memcpy(dst, src, format.byteCount());   // slot w_ belongs to the writer until swapped
    std::lock_guard<std::mutex> g(lock_);
    Slot& s = slots_[w_];
    s.ts = timestamp;
    s.seq = ++counter_;
    s.format = format;
    s.phase = phase;
    std::swap(w_, m_);
    fresh_ = true;
}

bool FrameMailbox::latest(Frame& out) {
    std::lock_guard<std::mutex> g(lock_);
    const bool isNew = fresh_;
    if (fresh_) { std::swap(r_, m_); fresh_ = false; }
    const Slot& s = slots_[r_];
    if (s.seq == 0) return false;
    out.data = s.data.get();
    out.seq = s.seq;
    out.timestamp = s.ts;
    out.isNew = isNew;
    out.format = s.format;
    out.phase = s.phase;
    return true;
}

}  // namespace zx
