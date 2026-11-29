#include "kz4ap/receiver_audio_source.hpp"

#include "kz4ap/resampler.hpp"
#include "kz4ap/utc_time.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <utility>

namespace kz4ap {

bool receiver_audio_rate_ok(int rate) {
    if (rate < 8000 || rate > 192000) return false;
    const int g = std::gcd(rate, kAudioEngineRate);
    return rate / g <= RationalResampler::kMaxFactor && kAudioEngineRate / g <= RationalResampler::kMaxFactor;
}

namespace {

int checked_rate(int rate) {
    if (!receiver_audio_rate_ok(rate))
        throw std::invalid_argument("receiver audio: the sound card's rate must be 8000 to 192000 samples/s, with a ratio to 48000 "
                                    "of terms at most 4096 once reduced (not " +
                                    std::to_string(rate) + ")");
    return rate;
}

}  // namespace

AudioCapture::AudioCapture(int audio_rate)
    : rate_(checked_rate(audio_rate)), ring_(static_cast<std::size_t>(std::ceil(kRingS * audio_rate))) {}

void AudioCapture::push(std::span<const float> mono) {
    const std::uint64_t before = received_.fetch_add(mono.size(), std::memory_order_relaxed);
    for (std::size_t i = mono.size(); i > 0; --i)
        if (mono[i - 1] != 0.0f) {
            nonzero_end_.store(before + i, std::memory_order_relaxed);
            break;
        }
    start_.on_block(mono.size(), rate_, system_unix_ms);
    const std::size_t taken = ring_.push(mono);
    if (taken < mono.size()) {
        dropped_.fetch_add(mono.size() - taken, std::memory_order_relaxed);
        if (!overflowed_.exchange(true, std::memory_order_acq_rel)) overruns_.fetch_add(1, std::memory_order_relaxed);
    }
}

void AudioCapture::fail(const std::string& message) {
    {
        std::lock_guard lock(mutex_);
        if (failed_.load()) return;
        failure_ = message;
    }
    failed_.store(true, std::memory_order_release);
}

std::size_t AudioCapture::pop(std::span<float> out) {
    // A full ring: the reader drops what it holds, so the stream has one gap and then clean audio (the overflow's flag goes once
    // the ring is empty; what the device pushed meanwhile is the clean audio after the gap).
    if (overflowed_.load(std::memory_order_acquire)) {
        dropped_.fetch_add(ring_.clear(), std::memory_order_relaxed);
        overflowed_.store(false, std::memory_order_release);
    }
    return ring_.pop(out);
}

std::optional<std::string> AudioCapture::failure() const {
    if (!failed_.load(std::memory_order_acquire)) return std::nullopt;
    std::lock_guard lock(mutex_);
    return failure_;
}

ReceiverAudioSource::ReceiverAudioSource(std::shared_ptr<AudioCapture> capture, ReceiverTuning tuning, std::string description)
    : capture_(std::move(capture)), tuning_(tuning), description_(std::move(description)), analytic_(capture_->audio_rate()) {
    check_receiver_tuning(tuning_);
    // Up to 0.1 s of audio taken a read: the reads keep up with a hop (21.33 ms) and a block of the analytic filter (2 857 samples,
    // 59.5 ms at 48 kHz) at any rate. Heuristic.
    audio_.resize(static_cast<std::size_t>(capture_->audio_rate() / 10));
}

IqRead ReceiverAudioSource::read(std::span<Sample> out, std::chrono::milliseconds timeout) {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point deadline = Clock::now() + timeout;
    for (;;) {
        if (ready_at_ < ready_.size()) {
            const std::size_t n = std::min(out.size(), ready_.size() - ready_at_);
            std::copy_n(ready_.begin() + static_cast<std::ptrdiff_t>(ready_at_), n, out.begin());
            ready_at_ += n;
            return IqRead{n, false};
        }
        ready_.clear();
        ready_at_ = 0;
        // The failure is looked at before the ring: the device pushes its last audio before it fails, so a failure seen here means
        // that audio is in the ring for the pop below, and an empty pop after it means everything delivered has been read.
        const std::optional<std::string> failed = capture_->failure();
        if (race_hook_) std::exchange(race_hook_, nullptr)();
        const std::size_t got = capture_->pop(audio_);
        if (got > 0) {
            analytic_.push(std::span<const float>(audio_).first(got), ready_);
            if (tuning_.lower_sideband)
                for (Sample& z : ready_) z = std::conj(z);
            continue;
        }
        if (failed) throw std::runtime_error(*failed);
        if (interrupted_.load() || Clock::now() >= deadline) return {};
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

std::uint64_t ReceiverAudioSource::dropped_samples() const {
    return AudioAnalytic::outputs_for(capture_->dropped(), capture_->audio_rate());
}

double ReceiverAudioSource::backlog_s() const {
    return static_cast<double>(capture_->waiting()) / capture_->audio_rate() +
           static_cast<double>(ready_.size() - ready_at_) / kAudioEngineRate;
}

}  // namespace kz4ap
