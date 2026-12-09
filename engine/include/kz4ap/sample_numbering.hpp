// Where a live radio's stream lost samples before they reached this program. The SDRplay API gives each stream callback the
// number of its first sample (sdrplay_api_StreamCbParamsT::firstSampleNum, an unsigned int, 32 bits on every platform the API
// ships for). Its specification (v3.15, sections 2.10.2 and 3.21) gives the field's name and type and nothing more: not its
// unit, its wrap or what it does at a reset. So SampleNumbering takes it for a count of the samples delivered, modulo 2^32, only
// once it has stepped by exactly each block's length for kTrustSteps blocks running; a reset (the callback's flag: "a
// re-initialisation has occurred within the API", section 3.21) or a step backward takes that trust away until it is earned
// again. A step forward by d samples while trusted is taken for a gap of d samples the API skipped; on_block returns d for one up to
// kMaxFillS of stream, the zeros that would keep stream time (samples / rate) with wall time if put in its place
// (docs/decision-log.md, 2026-12-08, sample-count-1). The numbering's meaning is inferred from its name, and the first run on a real
// radio contradicted it: 22 skips, 5.07 s, while the samples received kept up with the wall clock (2026-12-09, sample-count-2). So
// SdrplaySource reports the gaps as unverified and fills them only when asked (SdrplaySettings::fill_gaps).
#pragma once

#include <cstdint>
#include <optional>

namespace kz4ap {

// A place where a stream, or a recording of it, departs from wall time.
struct StreamGap {
    enum class Kind {
        Skipped,     // the API's sample numbers skipped `samples`
        Reset,       // the API restarted its stream (the callback's reset flag after the first block): a loss of unknown size
        Renumbered,  // trusted numbers stepped backward: a loss, if any, of unknown size
        Disk,        // a recording's own ring was full (the disk fell behind): `samples` missing from the file, never filled
    };
    Kind kind = Kind::Skipped;
    std::uint64_t at_sample = 0;  // the stream's (or file's) sample index where it falls: the first filler sample, if filled
    std::uint64_t samples = 0;    // the samples missing; 0 when unknown (Reset, Renumbered)
    bool filled = false;          // that many exact zeros stand in their place (only if the caller fills)
};

// "skipped", "reset", "renumbered", "disk": the reports' and the recording's sidecar's word for it.
const char* gap_kind_name(StreamGap::Kind kind);

// Follows the API's sample numbers across callbacks; lives on the API's callback thread alone.
class SampleNumbering {
public:
    // sample_rate: complex samples/s, > 0.
    explicit SampleNumbering(int sample_rate);

    // One callback's block, before its samples go on. first: its firstSampleNum; count: its samples; reset: the API's flag (on
    // the first block it is no restart); at_sample: the stream index its first sample would get now (samples received and
    // filled before it). Returns the zeros to put before the block's samples: 0 unless a gap is filled.
    std::uint64_t on_block(std::uint32_t first, std::uint32_t count, bool reset, std::uint64_t at_sample);
    // What the last on_block found, if anything: a gap, a reset, a renumbering.
    const std::optional<StreamGap>& event() const { return event_; }

    bool trusted() const { return trusted_; }
    bool ever_trusted() const { return ever_trusted_; }
    // Blocks compared with the one before (every block after the first, but a reset's), and of those, the ones whose number
    // was not the one before's plus its length.
    std::uint64_t steps_checked() const { return checked_; }
    std::uint64_t steps_unmatched() const { return unmatched_; }

    // Consecutive exact steps before a skip is believed. Heuristic: a few blocks, a few ms of stream at most, enough that a
    // number that counts something else, or nothing, does not earn trust by chance.
    static constexpr int kTrustSteps = 4;
    // The largest skip filled, s of stream. Heuristic: under half the source's ring (5.46 s at every rate), so a filler never
    // overflows a ring the pipeline keeps near empty; a larger skip is reported, not filled.
    static constexpr double kMaxFillS = 2.0;

private:
    std::uint64_t max_fill_;
    bool have_ = false;
    std::uint32_t next_ = 0;  // the number the next block should start at
    int run_ = 0;
    bool trusted_ = false;
    bool ever_trusted_ = false;
    std::uint64_t checked_ = 0;
    std::uint64_t unmatched_ = 0;
    std::optional<StreamGap> event_;
};

}  // namespace kz4ap
