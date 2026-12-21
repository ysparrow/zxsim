#include "audio/AudioOut.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>
#include <limits>

#include "platform/Log.h"

namespace zx {

AudioRing::AudioRing(size_t capacity) : capacity_(capacity), buf_(capacity, 0.0f) {}

long AudioRing::level() const {
    std::lock_guard<std::mutex> g(lock_);
    return long(tail_ - head_);
}

double AudioRing::secondsSinceLastRead() const {
    std::lock_guard<std::mutex> g(lock_);
    return lastRead_ == 0 ? std::numeric_limits<double>::infinity() : nowSeconds() - lastRead_;
}

int AudioRing::underrunCount() const {
    std::lock_guard<std::mutex> g(lock_);
    return underruns_;
}

void AudioRing::setCountingUnderruns(bool on) {
    std::lock_guard<std::mutex> g(lock_);
    counting_ = on;
}

void AudioRing::clear() {
    std::lock_guard<std::mutex> g(lock_);
    head_ = tail_;
}

size_t AudioRing::write(const float* src, size_t count) {
    std::lock_guard<std::mutex> g(lock_);
    size_t n = std::min(count, capacity_ - (tail_ - head_));
    if (n == 0) return 0;
    size_t start = tail_ % capacity_;
    size_t first = std::min(n, capacity_ - start);
    std::memcpy(&buf_[start], src, first * sizeof(float));
    if (n > first) std::memcpy(&buf_[0], src + first, (n - first) * sizeof(float));
    tail_ += n;
    return n;
}

void AudioRing::read(float* dst, size_t count) {
    std::unique_lock<std::mutex> g(lock_, std::try_to_lock);
    if (!g.owns_lock()) { std::memset(dst, 0, count * sizeof(float)); return; }
    size_t avail = tail_ - head_;
    size_t n = std::min(count, avail);
    if (n > 0) {
        size_t start = head_ % capacity_;
        size_t first = std::min(n, capacity_ - start);
        std::memcpy(dst, &buf_[start], first * sizeof(float));
        if (n > first) std::memcpy(dst + first, &buf_[0], (n - first) * sizeof(float));
        head_ += n;
    }
    if (n < count) {
        std::memset(dst + n, 0, (count - n) * sizeof(float));
        if (primed_ && counting_) ++underruns_;
    } else {
        primed_ = true;
    }
    lastRead_ = nowSeconds();
}

void AudioOut::callback(void* userdata, SDL_AudioStream* stream, int additional, int /*total*/) {
    auto* self = static_cast<AudioOut*>(userdata);
    if (additional <= 0) return;
    size_t remaining = size_t(additional) / sizeof(float);
    while (remaining > 0) {
        size_t frames = std::min(remaining, self->scratch_.size());
        self->ring.read(self->scratch_.data(), frames);
        if (self->muted_.load(std::memory_order_relaxed))
            std::memset(self->scratch_.data(), 0, frames * sizeof(float));
        SDL_PutAudioStreamData(stream, self->scratch_.data(), int(frames * sizeof(float)));
        remaining -= frames;
    }
}

bool AudioOut::start() {
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        log("audio init failed: %s (falling back to wall-clock pacing)", SDL_GetError());
        return false;
    }
    SDL_AudioSpec dev{};
    int devFrames = 0;
    int rate = 48000;
    if (SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev, &devFrames) && dev.freq > 8000)
        rate = dev.freq;
    sampleRate_ = rate;
    scratch_.assign(1 << 16, 0.0f);

    SDL_AudioSpec want{};
    want.format = SDL_AUDIO_F32;
    want.channels = 1;
    want.freq = rate;
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, &AudioOut::callback, this);
    if (!stream_) {
        log("audio stream failed: %s (falling back to wall-clock pacing)", SDL_GetError());
        return false;
    }
    SDL_ResumeAudioStreamDevice(stream_);
    started_ = true;
    log("audio: %d Hz mono float (device buffer %d frames)", rate, devFrames);
    return true;
}

void AudioOut::stop() {
    if (stream_) {
        SDL_DestroyAudioStream(stream_);   // closes the device and joins the callback
        stream_ = nullptr;
    }
    started_ = false;
}

}  // namespace zx
