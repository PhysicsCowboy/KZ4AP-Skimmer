// Saves raw I/Q to the project's WAV form (wav_reader.hpp: 16-bit stereo PCM, left = I, right = Q) as it arrives. The
// producer is a driver's thread, which must not wait for a disk: it puts the samples in a ring of their own, apart from the
// pipeline's, and a thread of the recorder's writes them, so a pipeline that falls behind loses nothing from the recording.
#pragma once

#include "kz4ap/iq_ring.hpp"
#include "kz4ap/sample_numbering.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace kz4ap {

// What a recording has done so far.
struct RecordingStatus {
    bool active = false;
    std::filesystem::path path;
    std::uint64_t samples = 0;  // I/Q samples written
    std::uint64_t dropped = 0;  // lost because the disk could not keep up: a gap in time in the file
    bool full = false;          // stopped at the form's limit of 4 GiB of data
    std::string error;          // stopped by a write that failed
    // The places the file departs from wall time, or where the radio's numbers say it might (StreamGap: the clock check's losses,
    // the numbers' skips, filled or not, and steps back, the radio's resets, the disk's losses), each a row of the sidecar at gaps_path (IqRecorder, "The gaps' sidecar").
    std::uint64_t gaps = 0;
    std::uint64_t filled = 0;  // samples of exact zeros put in for samples the radio skipped
    std::filesystem::path gaps_path;
};

// The recording's sidecar of gaps for a recording at `recording`: its name with the extension ".gaps.csv" in place of its own
// (band.wav: band.gaps.csv).
std::filesystem::path gaps_sidecar_path(const std::filesystem::path& recording);

class IqRecorder {
public:
    // sample_rate: complex samples/s, written in the file's header. The ring holds kRingS of stream.
    explicit IqRecorder(int sample_rate);
    ~IqRecorder();
    IqRecorder(const IqRecorder&) = delete;
    IqRecorder& operator=(const IqRecorder&) = delete;

    // Starts a new file, replacing one at that path. Throws std::runtime_error if it cannot be created or a recording is
    // already running. Any thread but the producer's.
    void start(const std::filesystem::path& path);
    // Writes what is queued and closes the file; a valid recording is left. Any thread but the producer's.
    void stop();
    RecordingStatus status() const;

    // The producer: one block, I and Q as the driver gives them, returning at once. Nothing happens unless recording.
    void push(const short* xi, const short* xq, std::size_t count);
    // The producer: `count` samples of exact zeros, in place of samples the radio skipped (SampleNumbering), after note_gap noted
    // that skip: its row counts the zeros the ring took (filled_samples); those it refused are a disk row after it.
    void push_zeros(std::size_t count);
    // The producer: a gap at the file's next sample (gap.at_sample is replaced by it), before any zeros that fill it are pushed.
    // utc_unix_ms: wall time of that place, ms since 1970 UTC, if known. Returns at once; a mutex held only to append.
    void note_gap(StreamGap gap, std::optional<std::int64_t> utc_unix_ms);
    // The producer: a gap found late (the clock check's, DeliveryClock), `samples_ago` samples of the radio's before the file's next
    // sample (gap.at_sample is replaced by that place; nothing is noted if the file starts after it). Disk losses since then make
    // the place late by their size. Returns at once.
    void note_gap_back(StreamGap gap, std::uint64_t samples_ago, std::optional<std::int64_t> utc_unix_ms);

    // The gaps' sidecar (gaps_sidecar_path), written from the recording's start and brought up to date with the header: CSV,
    // a header line and then one row per gap in the file's order, the columns
    //   kind         gap_kind_name: lost (the clock check found samples missing), numbering (where the radio's sample numbers
    //                skipped: unverified, not known to be lost samples), numbering_back (they stepped back), reset, disk
    //   file_sample  the file's sample index where it falls (a filled gap's first zero; a disk loss's first sample after it; a
    //                loss's to within DeliveryClock::kWindowS)
    //   file_s       file_sample / the sample rate, s, to 1 µs
    //   samples      the samples missing (numbering: how far the numbers jumped; numbering_back: how far back); empty when
    //                unknown (reset)
    //   ms           samples / the sample rate, ms, to 1 µs; empty when unknown
    //   filled_samples  the samples of exact zeros that stand in the file in their place, as the disk took them (push_zeros): 0
    //                for any but a filled skip; fewer than `samples` if the disk refused some, which a disk row then lists
    //   utc          wall time of the place, ISO 8601 with ms: the system clock at the radio's first block (LiveStart) plus the
    //                samples the radio made before the place over the rate; empty if unknown (a disk row)
    //   confirmed    lost: 1 if the numbers skipped as much there, 0 if not (clock only); empty for the other kinds
    // Past kMaxGapsListed rows, a last row "not_listed" gives in its samples column how many more there were. A disk loss at the
    // same place as the one before, with no other gap between, adds to it, listed or not, and is no new gap.
    static constexpr std::size_t kMaxGapsListed = 10000;  // heuristic: about 0.6 MB of sidecar

    // The most of a file's data, bytes: the form's 32-bit sizes, with room for its header.
    static constexpr std::uint64_t kMaxDataBytes = 0xFFFFFF00ull;
    // Heuristic: long enough for a disk's stall; 31 MB at 192 kHz.
    static constexpr double kRingS = 10.0;
    // How often the header is brought up to date, s of stream, so a crash loses no more than this. Heuristic.
    static constexpr double kHeaderEveryS = 1.0;

private:
    using Pair = std::array<short, 2>;
    struct NotedGap {
        StreamGap gap;
        std::optional<std::int64_t> utc_unix_ms;
        std::uint64_t filled_samples = 0;  // the zeros the ring took for it
    };
    void write_loop(std::filesystem::path path);
    void push_pairs(std::size_t count);  // scratch_'s first count pairs
    void add_gap(const NotedGap& noted);
    // Writes the sidecar whole; false if it could not.
    bool write_gaps(const std::filesystem::path& gaps_path) const;

    int sample_rate_;
    SpscRing<Pair> ring_;
    std::array<Pair, 4096> scratch_;  // the producer's
    std::atomic<bool> accepting_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<std::uint64_t> samples_{0};
    std::atomic<std::uint64_t> dropped_{0};
    std::atomic<std::uint64_t> accepted_{0};  // samples taken into the ring since the start: the next sample's index in the file
    std::atomic<std::uint64_t> filled_{0};
    mutable std::mutex gaps_mutex_;  // gaps_ and what goes with it below; never held across a wait
    std::vector<NotedGap> gaps_;
    std::uint64_t gaps_seen_ = 0;
    std::uint64_t gaps_version_ = 0;  // changes with every gap noted or grown, so the writer knows to write the sidecar again
    static constexpr std::size_t kNoRow = static_cast<std::size_t>(-1);
    std::size_t fill_row_ = kNoRow;  // the row push_zeros fills: the last gap noted, if listed
    // The last disk loss's place in the file, while no other gap has been noted since, and its row if listed: kept apart from the
    // rows, so that a loss at the same place adds to it past kMaxGapsListed too.
    std::optional<std::uint64_t> last_disk_at_;
    std::size_t last_disk_row_ = kNoRow;
    std::filesystem::path gaps_path_;
    std::atomic<bool> full_{false};
    mutable std::mutex mutex_;
    std::filesystem::path path_;
    std::string error_;
    std::thread writer_;
};

}  // namespace kz4ap
