// Listening to the selected signal (design §3, C1), free of Qt: the stream runner's tap runs the engine's listening chain
// (kz4ap/live_listen.hpp) on each block as the stream runner's reader thread reads it, before the engine, and a buffer hands the
// audio to the output (the sound device's pull, or a file's timer: app/src/audio_output.hpp) at its own pace. The buffer absorbs the blocks' arrival in bursts: it starts
// playing at kMarginS + kStartExtraS, refills after running dry (an underrun) with kMarginStepS more margin, and drops what it
// held unused for kTrimWindowS (a source's clock faster than the device's, or a burst) down to the margin, with a cross-fade.
// The plain decoder's "Receiver audio" runs AudioPassThrough (the recording as it is) in the chain's place. docs/signal-processing.md,
// section 12 and A.15.
#pragma once

#include "kz4ap/live_listen.hpp"
#include "kz4ap/stream_runner.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kz4ap::app {

// What is heard: the followed signal through the CW receiver's chain (LiveListener: the skimmer's Listen, and the plain decoder's
// "Followed signal"), or the receiver's audio itself (AudioPassThrough: the plain decoder's "Receiver audio", a WAV file of receiver
// audio as recorded).
enum class ListenSource { FollowedSignal, ReceiverAudio };

// The listening controls (app_settings.hpp keeps them between runs).
struct ListenSettings {
    bool on = false;
    ListenSource source = ListenSource::FollowedSignal;
    double pitch_hz = 600.0;    // Hz
    double width_hz = 200.0;    // Hz, the CW filter's width at -6 dB re the passband
    double volume_db = -10.0;   // dB re the AGC's level (the followed signal)
    double receiver_volume_db = 0.0;  // dB re the recording's own level (receiver audio), AudioPassThrough's range

    bool operator==(const ListenSettings&) const = default;
};

struct ListenStats {
    bool output_running = false;
    int output_rate = 0;             // samples/s, the device's (or the file's)
    double device_buffer_s = 0.0;    // the device's own buffer, s, as the output reported it
    double dsp_delay_s = 0.0;        // the chain's delay (LiveListener::delay_s), s
    double block_mean_s = 0.0;       // the I/Q blocks' mean length, s: the wait of a block's first sample before it is read
    double fill_mean_s = 0.0;        // the buffer's fill when the output pulls, mean over the audio pulled, s
    double fill_max_s = 0.0;
    double margin_s = 0.0;           // the margin now, s
    std::uint64_t underruns = 0;     // the buffer ran dry while audio was expected
    std::uint64_t trims = 0;         // drops of unused fill
    double trimmed_s = 0.0;          // audio dropped by them, s
    double cpu_s = 0.0;              // the reader thread's CPU inside the chain, s (thread_cpu_precise_seconds)
    double stream_s = 0.0;           // stream the chain took, s
    bool out_of_band = false;
    // The stream time the tap has read to, s: the end of the latest block (each block's first sample is IqTap's first_sample), moved
    // back by a rewind. The audio heard is about latency_s() behind it.
    double position_s = 0.0;
    std::uint64_t jumps = 0;         // blocks that did not follow on from the one before (rewinds): the chain restarted at each
    std::uint64_t clipped = 0;       // receiver audio's samples clipped at full scale (AudioPassThrough::clipped), this stream
    std::string error;               // why listening stopped, if it did
    // Latency from a block's first sample to the speaker, s: block_mean_s + dsp_delay_s + fill_mean_s + device_buffer_s.
    double latency_s() const { return block_mean_s + dsp_delay_s + fill_mean_s + device_buffer_s; }
    // The chain's CPU per second of stream, ms; none before any.
    std::optional<double> cpu_ms_per_stream_s() const {
        return stream_s > 0.0 ? std::optional<double>(1000.0 * cpu_s / stream_s) : std::nullopt;
    }
};

class ListenFeed final : public IqTap {
public:
    // All heuristics, against blocks of up to 20 ms (a recording at 1x: FileIqSource's kChunkWallS) and a live radio's reads, each
    // the time of the engine's last block.
    static constexpr double kMarginS = 0.03;      // the least fill the buffer aims to keep, s
    static constexpr double kMarginStepS = 0.02;  // added to the margin at each underrun, s
    static constexpr double kMaxMarginS = 0.15;   // s
    // After kMarginQuietS of audio with no underrun, the margin comes down by kMarginStepS each kMarginDecayEveryS, to kMarginS,
    // so that one transient (a start under load) does not keep the latency high for the session: 150 ms back to 30 ms in 80 s.
    static constexpr double kMarginQuietS = 20.0;      // s
    static constexpr double kMarginDecayEveryS = 10.0;  // s
    static constexpr double kStartExtraS = 0.03;  // a start or a refill waits for the margin and this much more, s
    static constexpr double kTrimWindowS = 2.0;   // s of audio pulled over which the least fill is taken
    static constexpr double kTrimSlackS = 0.04;   // the least fill may exceed the margin by this much before it is dropped, s
    static constexpr double kCrossfadeS = 0.0025; // a drop's cross-fade, s
    static constexpr double kMaxFillS = 1.0;      // the buffer's capacity, s: past it the oldest audio goes
    // A cut of what plays (a pause, a rewind, a change of what is heard, listening off) keeps the next kFadeOutS of the buffer,
    // faded linearly to 0 (the trim's cross-fade into silence), and drops the rest, so that it makes no click; the stream's end
    // (finish) plays the whole buffer out, its last kFadeOutS faded. Heuristic: LiveListener::kRampS, 3 cycles at 600 Hz.
    static constexpr double kFadeOutS = 0.005;

    // The GUI's thread.
    void set_settings(const ListenSettings& settings);
    ListenSettings settings() const;
    // The followed signal's frequency, Hz from the stream's center, or none. new_signal: another station than before.
    void set_target(std::optional<double> freq_hz, bool new_signal);
    // False while a recording plays at another speed than 1x or is paused: no audio is made, and an empty buffer is no underrun.
    void set_realtime(bool realtime);
    // The stream has ended: what the buffer holds plays out, its last kFadeOutS faded to 0. Returns how long that takes, s (the
    // output may close after it and the device's own buffer).
    double finish();
    // Whether a faded tail is still playing.
    bool fading() const;
    // A new stream: the buffer emptied and the stream's counts zeroed.
    void stream_started();
    ListenStats stats() const;

    // The output's thread.
    void start_output(int rate, double device_buffer_s);
    // The device's own buffer once it has said, s (for the latency).
    void set_device_buffer_s(double device_buffer_s);
    void stop_output();
    // Fills `out` wholly: audio while the buffer plays, zeros otherwise. Returns how many samples were audio.
    std::size_t pull(std::span<float> out);

    // The stream runner's reader thread (the tap). A block that does not follow on from the one before (a rewind) empties the buffer
    // and restarts the chain, as a new station does.
    void on_samples(std::span<const Sample> iq, int sample_rate, std::uint64_t first_sample) noexcept override;

private:
    bool expecting_locked() const { return settings_.on && realtime_ && output_rate_ > 0 && error_.empty(); }
    void trim_locked(std::size_t count);
    // The cut described at kFadeOutS (nothing to fade while the buffer is not playing: it is emptied); a tail already fading stays.
    void fade_out_locked();
    void clear_locked();
    // The reader thread: the followed signal's chain over one block, into out_. Throws as LiveListener does.
    void push_followed(std::span<const Sample> iq, int sample_rate, int out_rate, const ListenSettings& s, std::optional<double> target,
                       bool new_signal, std::uint64_t revision);

    mutable std::mutex mutex_;
    // Shared, under mutex_.
    ListenSettings settings_;
    std::optional<double> target_;
    bool new_signal_ = false;
    std::uint64_t settings_revision_ = 0;
    bool realtime_ = true;
    int output_rate_ = 0;
    double device_buffer_s_ = 0.0;
    std::deque<float> buffer_;
    bool playing_ = false;
    std::size_t tail_left_ = 0;  // samples of a faded tail still to play, at the buffer's front; then it waits for its margin again
    double margin_s_ = kMarginS;
    std::size_t window_pulled_ = 0;
    std::size_t quiet_pulled_ = 0;  // samples pulled since the last underrun (or the last step down, less kMarginQuietS)
    std::size_t window_least_ = SIZE_MAX;
    ListenStats stats_;
    double fill_weighted_ = 0.0;  // sum of fill x samples pulled, samples^2
    double pulled_ = 0.0;         // samples pulled while playing
    std::uint64_t blocks_ = 0;
    std::string error_;
    std::optional<std::uint64_t> next_sample_;  // the stream index the next block should start at
    // The reader thread only.
    std::unique_ptr<LiveListener> listener_;
    std::unique_ptr<AudioPassThrough> pass_;
    std::uint64_t applied_revision_ = 0;
    std::vector<float> out_;
};

// A sound device's sample formats (QAudioFormat::SampleFormat's, free of Qt).
enum class PcmFormat { UInt8, Int16, Int32, Float };
std::size_t pcm_bytes(PcmFormat format);
// The mono audio (FS) as interleaved frames of `channels` equal samples in the format, at out (mono.size() x channels x
// pcm_bytes(format) bytes, the machine's byte order): integers at 1 FS = 2^(bits - 1) counts, rounded and clipped; UInt8 offset by
// 128; Float as is, clipped to [-1, 1].
void write_pcm(std::span<const float> mono, PcmFormat format, int channels, unsigned char* out);

}  // namespace kz4ap::app
