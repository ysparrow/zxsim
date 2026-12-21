#include "emu/FrameMailbox.h"

#include <cstring>
#include <utility>

namespace zx {

FrameMailbox::FrameMailbox() {
    for (auto& s : slots_) {
        s.reset(new uint8_t[kSize]);
        std::memset(s.get(), 0, kSize);
    }
}

void FrameMailbox::publish(const uint8_t* src, double timestamp) {
    uint8_t* dst;
    {
        std::lock_guard<std::mutex> g(lock_);
        dst = slots_[w_].get();
    }
    std::memcpy(dst, src, kSize);   // slot w_ belongs to the writer until swapped
    std::lock_guard<std::mutex> g(lock_);
    ++counter_;
    ts_[w_] = timestamp;
    seqs_[w_] = counter_;
    std::swap(w_, m_);
    fresh_ = true;
}

bool FrameMailbox::latest(Frame& out) {
    std::lock_guard<std::mutex> g(lock_);
    bool isNew = fresh_;
    if (fresh_) { std::swap(r_, m_); fresh_ = false; }
    if (seqs_[r_] == 0) return false;
    out.data = slots_[r_].get();
    out.seq = seqs_[r_];
    out.timestamp = ts_[r_];
    out.isNew = isNew;
    return true;
}

}  // namespace zx
