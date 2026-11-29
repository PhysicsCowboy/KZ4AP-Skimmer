// Receiver audio live (design section 3.3): a sound card's samples, as the device delivers them, made into the engine's input.
// The device's own code (the app's SoundCardInput, app/src/sound_card_input.hpp) only converts its bytes to mono audio, FS, and
// pushes them into an AudioCapture; the pipeline reads them through a ReceiverAudioSource, which runs the same receiver-audio
// chain as a file (audio_input.hpp: resampled to 48 kHz, made analytic, conjugated on the lower sideband). Nothing here opens a
// device: the tests feed an AudioCapture from WAV files. docs/signal-processing.md, section 1 and A.1, "Receiver audio".
#pragma once

#include "kz4ap/audio_input.hpp"
#include "kz4ap/iq_ring.hpp"
#include "kz4ap/iq_source.hpp"
#include "kz4ap/live_start.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace kz4ap {

// The sound-card rates a live receiver-audio source takes, samples/s: 8 000 to 192 000 whose ratio to 48 000, reduced, has both
// terms at most 4 096 (RationalResampler's limit; 44 100 is 147/160). Every rate a sound card offers passes (8, 11.025, 16, 22.05,
// 32, 44.1, 48, 88.2, 96, 176.4, 192 kHz).
bool receiver_audio_rate_ok(int rate);

// The hand-over from the device's thread to the pipeline's: a lock-free ring of mono audio, FS, at the device's rate. What does not
// fit is lost and counted; the reader then empties the ring (one gap of about kRingS, then clean audio), as SdrplaySource does,
// rather than lose a little of every block.
class AudioCapture {
public:
    // The ring, at least this, s of audio: time for a loaded pipeline to catch up. Heuristic, as SdrplaySource::kRingS; SpscRing rounds
    // up to a power of two (2^18 = 262 144 samples at 48 kHz, 5.46 s; 2^15 at 8 kHz, 4.10 s).
    static constexpr double kRingS = 4.0;

    // Throws std::invalid_argument for a rate receiver_audio_rate_ok refuses.
    explicit AudioCapture(int audio_rate);

    int audio_rate() const { return rate_; }
    std::size_t capacity() const { return ring_.capacity(); }

    // The device's thread: the next audio, FS, as it came. The first push with samples stamps the stream's start (LiveStart).
    void push(std::span<const float> mono);
    // The device's thread (or any): the device stopped for good; the stream ends as failed, saying this.
    void fail(const std::string& message);

    // The pipeline's thread: the audio waiting, up to out.size(), after first emptying the ring if it overflowed. Returns how many.
    std::size_t pop(std::span<float> out);
    // The pipeline's thread: samples waiting.
    std::size_t waiting() const { return ring_.size(); }
    // Why the device stopped, once it has.
    std::optional<std::string> failure() const;

    // Any thread. Samples the device delivered; samples lost (not taken by a full ring, and emptied after it); the times the ring
    // overflowed (each one gap in the stream).
    std::uint64_t received() const { return received_.load(std::memory_order_relaxed); }
    std::uint64_t dropped() const { return dropped_.load(std::memory_order_relaxed); }
    std::uint64_t overruns() const { return overruns_.load(std::memory_order_relaxed); }
    std::optional<std::int64_t> start_unix_ms() const { return start_.unix_ms(); }
    // Any thread: the samples since the last one that was not exactly 0 (all of them if none was): a muted or privacy-blocked input
    // delivers exact zeros (WASAPI's silent buffers), which a receiver's line output never does.
    // (The two counts are read apart while the device's thread may push between them: clamped, so a race reads 0, never a wrap.)
    std::uint64_t trailing_zeros() const {
        const std::uint64_t end = nonzero_end_.load(std::memory_order_relaxed);
        const std::uint64_t got = received();
        return got > end ? got - end : 0;
    }

private:
    const int rate_;
    SpscRing<float> ring_;
    LiveStart start_;
    std::atomic<std::uint64_t> received_{0}, dropped_{0}, overruns_{0};
    std::atomic<std::uint64_t> nonzero_end_{0};  // received count just after the last sample not exactly 0
    std::atomic<bool> overflowed_{false};
    std::atomic<bool> failed_{false};
    mutable std::mutex mutex_;
    std::string failure_;
};

// A live receiver-audio stream as the engine's input: the capture's audio through AudioAnalytic to 48 000 complex samples/s,
// conjugated on the lower sideband, exactly as RecordingReader reads a one-channel file (the same samples for the same audio,
// however the audio arrives in pieces). Its frequencies are audio tones (negated on the lower sideband); its center, when the
// tuning has a dial frequency, is receiver_center_hz, so that RF = center + frequency.
class ReceiverAudioSource final : public IqSource {
public:
    // Throws std::invalid_argument for a tuning check_receiver_tuning refuses.
    ReceiverAudioSource(std::shared_ptr<AudioCapture> capture, ReceiverTuning tuning, std::string description);

    int sample_rate() const override { return kAudioEngineRate; }
    std::string description() const override { return description_; }
    std::optional<double> center_frequency_hz() const override { return receiver_center_hz(tuning_); }
    // The system clock at the first block of audio, less its length (LiveStart): late by the sound card's and its driver's buffering
    // (a few ms to a few tens of ms, a heuristic estimate, not measured), and early by any gap after it (dropped_samples).
    std::optional<std::int64_t> start_unix_ms() const override { return capture_->start_unix_ms(); }
    // Waits at most timeout for audio, in steps of 2 ms (the ring cannot wake a reader). Throws std::runtime_error with the
    // capture's failure once the device has stopped and its audio is all read.
    IqRead read(std::span<Sample> out, std::chrono::milliseconds timeout) override;
    void interrupt() override { interrupted_ = true; }
    // In the engine's samples (48 000 a second): the capture's lost audio, scaled by 48 000 / its rate.
    std::uint64_t dropped_samples() const override;
    // The audio waiting in the ring and the analytic samples made but not read, s of stream.
    double backlog_s() const override;

    const ReceiverTuning& tuning() const { return tuning_; }
    const AudioCapture& capture() const { return *capture_; }
    const AudioAnalytic& analytic() const { return analytic_; }
    // For a test only: called once, between the read's look at the device's failure and its pop of the ring (the window a device's
    // last audio and its failure can arrive in), so that a test can put them there deterministically.
    void set_race_hook_for_test(std::function<void()> hook) { race_hook_ = std::move(hook); }

private:
    std::shared_ptr<AudioCapture> capture_;
    ReceiverTuning tuning_;
    std::string description_;
    AudioAnalytic analytic_;  // the pipeline's thread
    std::vector<float> audio_;
    std::vector<Sample> ready_;
    std::size_t ready_at_ = 0;
    std::atomic<bool> interrupted_{false};
    std::function<void()> race_hook_;
};

}  // namespace kz4ap
