// Where the pipeline's I/Q samples come from (design section 4.1, step 1): a recording (FileIqSource) or, next, the
// SDRplay API. The stream runner (stream_runner.hpp) and the app see only this interface; a source that lives on a
// driver's thread keeps its own ring buffer behind read().
#pragma once

#include "kz4ap/iq_recorder.hpp"
#include "kz4ap/types.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kz4ap {

// What a recording can do and a live radio cannot. Every member may be called from any thread.
class PlaybackControl {
public:
    virtual ~PlaybackControl() = default;
    // speed: stream seconds per second of wall clock, > 0; kAsFastAsPossible (file_iq_source.hpp) for no pacing. Throws
    // std::invalid_argument otherwise.
    virtual void set_speed(double speed) = 0;
    virtual void set_paused(bool paused) = 0;
    virtual bool paused() const = 0;
    virtual double speed() const = 0;
    // Moves the reading back by `seconds` of stream, clipped to the stream's start, so that those samples are read again (the plain
    // decoder's Back 10 s). The reads then say where their samples lie (IqRead::first_sample), and the stream runner gives the engine
    // only samples it has not had: the decoding holds until the reading is past where it was, and no text is decoded again.
    // Returns the stream moved back, s; 0 from a source that cannot.
    virtual double rewind(double seconds) {
        (void)seconds;
        return 0.0;
    }
    // How far the reading is behind the farthest it has read, s of stream: 0 unless rewound.
    virtual double replay_behind_s() const { return 0.0; }
};

// Saving the raw I/Q of a live source (the project's WAV form). May be called from any thread but the source's driver's.
class RecordControl {
public:
    virtual ~RecordControl() = default;
    // Throws std::runtime_error if the file cannot be created or a recording is running.
    virtual void start_recording(const std::filesystem::path& path) = 0;
    virtual void stop_recording() = 0;
    virtual RecordingStatus recording_status() const = 0;
};

struct RadioStatus {
    int if_gain_reduction_db = 0;   // dB, as set
    int lna_state = 0;              // as set
    std::optional<double> gain_db;  // the radio's own figure for its total gain, dB, when it has said
    bool overload = false;          // the radio's ADC is overloaded now
    std::uint64_t resets = 0;       // times the radio's stream restarted
    std::uint64_t received = 0;     // samples the radio has delivered (no filler counted)
    // The clock check (DeliveryClock, delivery_clock.hpp): the losses found, the samples lost, the losses the numbers confirmed;
    // whether it has compared yet; the radio's rate against the performance counter's, ppm, once measured.
    std::uint64_t losses = 0;
    std::uint64_t lost_samples = 0;
    std::uint64_t losses_confirmed = 0;
    bool clock_armed = false;
    std::optional<double> rate_offset_ppm;
    // At the stream's end (RadioControl::stop_stream), clock-only shortfalls too recent to judge: their count and total, ms.
    std::uint64_t unjudged_at_end = 0;
    double unjudged_at_end_ms = 0.0;
    // The radio's own sample numbers (SampleNumbering, sample_numbering.hpp), corroboration only: the places they skipped and the
    // samples skipped, filled or not (unverified: on the first radio runs most skips were no loss); the samples of exact zeros put in
    // their place; the times trusted numbers stepped backward.
    std::uint64_t numbering_skips = 0;
    std::uint64_t numbering_skipped_samples = 0;
    std::uint64_t filled_samples = 0;
    std::uint64_t numbering_steps_back = 0;
    bool fills_gaps = false;  // whether skips are filled (SdrplaySettings::fill_gaps); off by default
    // Whether the numbers are trusted now, and were ever (never: they count something else, or nothing, and no gap is found);
    // the blocks compared with the one before, and those that did not follow on.
    bool numbers_trusted = false;
    bool numbers_ever_trusted = false;
    std::uint64_t numbered_steps = 0;
    std::uint64_t unmatched_steps = 0;
};

// A place where a radio's stream departs from wall time, or its numbers say it might, as the source found it.
struct RadioGap {
    // at_sample: the decoder's stream index of the place, the index StreamRunner's stream time counts: samples received and zeros
    // filled before it, less those the ring had dropped by then (dropped_samples). An overflow found after the gap, whose ring held
    // samples from before it, moves the decoder's place earlier than this by those samples.
    StreamGap gap;
    double stream_s = 0.0;  // at_sample / the sample rate, s: the decoder's stream time
    // The wall clock's time of the place, ms since 1970 UTC, if the start is known: the stream's start (IqSource::start_unix_ms) plus
    // every sample the radio made before it (received and filled) over the rate, the ring's losses counted, since they took time.
    std::optional<std::int64_t> utc_unix_ms;
};

// A trace of a radio's API callbacks (RadioTrace): its file, the rows written and the rows it could not keep.
struct RadioTraceStatus {
    std::filesystem::path path;
    std::uint64_t rows = 0;
    std::uint64_t lost = 0;
    std::string error;  // empty while the file takes every write
};

// The controls of a live radio that do not end the stream. A radio can only receive: nothing here or anywhere else in this
// program transmits. May be called from any thread.
class RadioControl {
public:
    virtual ~RadioControl() = default;
    // Throws std::invalid_argument out of range, std::runtime_error if the radio refuses.
    virtual void set_gain(int if_gain_reduction_db, int lna_state) = 0;
    virtual RadioStatus radio_status() const = 0;
    // The losses, numbering skips and steps back and resets found so far, in stream order (a loss is reported about 60 s late,
    // and put in its place): the first kMaxRadioGapsKept (the counts in RadioStatus go on past it).
    virtual std::vector<RadioGap> radio_gaps() const { return {}; }
    // The callback trace, if one is being written.
    virtual std::optional<RadioTraceStatus> radio_trace_status() const { return std::nullopt; }
    // Ends the stream (no sample follows) and judges the last of the clock check's evidence (DeliveryClock::finish): a loss in
    // the last minute is then counted and listed. For a final report; the source stays readable. Idempotent.
    virtual void stop_stream() {}
    static constexpr std::size_t kMaxRadioGapsKept = 10000;  // heuristic: about 0.4 MB
};

struct IqRead {
    std::size_t count = 0;       // samples written to the front of out
    bool end_of_stream = false;  // no sample will follow these; a live source that stays open never sets it
    // The stream index of out[0] (0: the stream's first sample), from a source that can be rewound (PlaybackControl::rewind); none
    // from one whose reads always follow on.
    std::optional<std::uint64_t> first_sample = std::nullopt;
};

class IqSource {
public:
    virtual ~IqSource() = default;
    // Complex samples/s; fixed for the source's life.
    virtual int sample_rate() const = 0;
    // A name for display: the recording's file name, the radio's model.
    virtual std::string description() const = 0;
    // The stream's length in samples, if it has one (a live source does not).
    virtual std::optional<std::uint64_t> total_samples() const { return std::nullopt; }
    // The radio's tuned frequency at 0 Hz in the samples, Hz, if known (FileIqSource: from the recording's header or its
    // file name; otherwise the display shows kHz relative to center only).
    virtual std::optional<double> center_frequency_hz() const { return std::nullopt; }
    // The time of the stream's first sample, ms since 1970-01-01 00:00 UTC, if known (a recording whose header says).
    virtual std::optional<std::int64_t> start_unix_ms() const { return std::nullopt; }
    // Fills the front of out with the next samples, at most out.size(). Waits at most timeout for samples; with none
    // by then returns count 0, end_of_stream false, and the caller calls again. Called from one thread at a time, the
    // pipeline's. Throws std::runtime_error if the source fails; the stream ends there.
    virtual IqRead read(std::span<Sample> out, std::chrono::milliseconds timeout) = 0;
    // Makes a blocked read return at once, and every later one without waiting. Callable from any thread.
    virtual void interrupt() = 0;
    // The transport of a recording; nullptr for a live source.
    virtual PlaybackControl* playback() { return nullptr; }
    // A live source's: samples lost because the pipeline fell behind (a gap in the stream), the recorder, the radio's controls.
    virtual std::uint64_t dropped_samples() const { return 0; }
    // A live source's: the samples waiting for the pipeline, s of stream. Called from the pipeline's thread.
    virtual double backlog_s() const { return 0.0; }
    virtual RecordControl* recorder() { return nullptr; }
    virtual RadioControl* radio() { return nullptr; }
};

}  // namespace kz4ap
