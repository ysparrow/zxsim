// Audio output: SDL3 audio stream (mono float at the device rate) fed from a ring buffer that the
// emulation thread fills. Port of Audio/AudioOutput.swift (AudioRing + AudioOutput).
#pragma once
#include <atomic>
#include <cstddef>
#include <mutex>
#include <vector>

struct SDL_AudioStream;

namespace zx {

// Single-producer (emulation thread) / single-consumer (audio callback) sample ring.
// The consumer only ever try-locks so the audio thread never blocks.
class AudioRing {
public:
    explicit AudioRing(size_t capacity = 1 << 15);

    long level() const;                  // samples queued
    double secondsSinceLastRead() const; // +inf if never read
    int underrunCount() const;
    void setCountingUnderruns(bool on);  // not counted while paused / in turbo
    void clear();
    size_t write(const float* src, size_t count);
    void read(float* dst, size_t count); // real-time safe; fills the remainder with silence

private:
    const size_t capacity_;
    std::vector<float> buf_;
    size_t head_ = 0, tail_ = 0;   // total samples consumed / produced
    double lastRead_ = 0;
    int underruns_ = 0;
    bool primed_ = false, counting_ = true;
    mutable std::mutex lock_;
};

class AudioOut {
public:
    AudioOut() = default;
    ~AudioOut() { stop(); }

    // Opens the default playback device. Returns false if audio is unavailable (wall-clock pacing then).
    bool start();
    void stop();
    void setMuted(bool m) { muted_.store(m); }

    AudioRing ring;
    int sampleRate() const { return sampleRate_; }
    bool started() const { return started_; }

private:
    static void callback(void* userdata, SDL_AudioStream* stream, int additional, int total);
    SDL_AudioStream* stream_ = nullptr;
    int sampleRate_ = 48000;
    bool started_ = false;
    std::atomic<bool> muted_{false};
    std::vector<float> scratch_;
};

}  // namespace zx
