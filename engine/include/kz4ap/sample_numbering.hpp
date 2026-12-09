// The SDRplay API's own sample numbers, as corroboration of the clock check (DeliveryClock, delivery_clock.hpp), which is what finds
// losses. The API gives each stream callback the number of its first sample (sdrplay_api_StreamCbParamsT::firstSampleNum, an
// unsigned int); its specification (v3.15, sections 2.10.2 and 3.21) gives the field's name and type and nothing more. What two
// runs on a real RSP1A showed (2026-12-09, 32 min and 30 min at 192 kHz; docs/decision-log.md):
//   - the numbers count samples modulo 2^28, not 2^32: 268 435 420 + 63 was followed by 27 (build/trace-1, at 1 398.4 s);
//   - in the first two USB transfers of a stream (192 blocks of 63 samples, 63 ms) they skip 621 to 867 samples every 26 or 27
//     blocks, 8 times in all, and never again in the next 1 800 s;
//   - the first run also showed skips of exactly 193 536 (3 072 blocks, 1.008 s) undone by steps back, and skips of 1 to 4 blocks,
//     while the samples received kept up with the wall clock to 0.66 s.
// So SampleNumbering takes the numbers modulo 2^28, passes over the first kIgnoreBlocks blocks of a stream and after a reset, and
// believes them only once they have stepped by exactly each block's length for kTrustSteps blocks running. A forward step of d
// samples while trusted is a numbering skip of d (unverified: reported as such, and a loss only if the clock check agrees); a step
// backward a numbering step back. on_block returns d for a skip up to kMaxFillS, the zeros a caller that fills puts in
// (SdrplaySettings::fill_gaps, off by default).
#pragma once

#include <cstdint>
#include <optional>

namespace kz4ap {

// A place where a stream, or a recording of it, departs from wall time, or where the radio's numbers say it might.
struct StreamGap {
    enum class Kind {
        Lost,           // the clock check found `samples` missing (DeliveryClock); `confirmed` if the numbers skipped as much there
        Numbering,      // the API's sample numbers skipped forward `samples`: unverified, not known to be lost samples
        NumberingBack,  // trusted numbers stepped backward `samples`: no loss of samples gives that
        Reset,          // the API restarted its stream (the callback's reset flag after the first block): a loss of unknown size
        Disk,           // a recording's own ring was full (the disk fell behind): `samples` missing from the file, never filled
    };
    Kind kind = Kind::Numbering;
    std::uint64_t at_sample = 0;  // the stream's (or file's) sample index where it falls: the first filler sample, if filled
    std::uint64_t samples = 0;    // the samples missing or skipped; 0 when unknown (Reset)
    bool filled = false;          // that many exact zeros stand in their place (only if the caller fills)
    bool confirmed = false;       // Lost only: the numbers agree
};

// "lost", "numbering", "numbering_back", "reset", "disk": the reports' and the recording's sidecar's word for it.
const char* gap_kind_name(StreamGap::Kind kind);

// Follows the API's sample numbers across callbacks; lives on the API's callback thread alone.
class SampleNumbering {
public:
    // sample_rate: complex samples/s, > 0.
    explicit SampleNumbering(int sample_rate);

    // One callback's block, before its samples go on. first: its firstSampleNum; count: its samples; reset: the API's flag (on
    // the first block it is no restart); at_sample: the stream index its first sample would get now (samples received and
    // filled before it). Returns the zeros to put before the block's samples: 0 unless a skip is to be filled.
    std::uint64_t on_block(std::uint32_t first, std::uint32_t count, bool reset, std::uint64_t at_sample);
    // What the last on_block found, if anything: a numbering skip, a step back, a reset.
    const std::optional<StreamGap>& event() const { return event_; }

    bool trusted() const { return trusted_; }
    bool ever_trusted() const { return ever_trusted_; }
    // Blocks compared with the one before (every block after the first kIgnoreBlocks of a stream or a reset), and of those, the
    // ones whose number was not the one before's plus its length.
    std::uint64_t steps_checked() const { return checked_; }
    std::uint64_t steps_unmatched() const { return unmatched_; }

    // The numbers' modulus. Measured: build/trace-1's numbers went from 268 435 420 (block of 63) to 27. A counter of 32 bits taken
    // modulo 2^28 still steps right, since 2^32 is a multiple of it.
    static constexpr std::uint32_t kModulus = 1u << 28;
    // Blocks passed over at a stream's start and after a reset: two USB transfers of 96 blocks. Measured: every start-up skip on
    // both radio runs came within the first 187 blocks; whether they were real losses the clock cannot tell (the first transfer
    // has no earlier one to compare with).
    static constexpr int kIgnoreBlocks = 192;
    // Consecutive exact steps before a skip is believed. Heuristic: a few blocks, a few ms of stream at most, enough that a
    // number that counts something else, or nothing, does not earn trust by chance.
    static constexpr int kTrustSteps = 4;
    // The largest skip filled, s of stream. Heuristic: under half the source's ring (5.46 s at every rate), so a filler never
    // overflows a ring the pipeline keeps near empty; a larger skip is reported, not filled.
    static constexpr double kMaxFillS = 2.0;

private:
    std::uint64_t max_fill_;
    bool have_ = false;
    int ignore_left_ = 0;
    std::uint32_t next_ = 0;  // the number the next block should start at, modulo kModulus
    int run_ = 0;
    bool trusted_ = false;
    bool ever_trusted_ = false;
    std::uint64_t checked_ = 0;
    std::uint64_t unmatched_ = 0;
    std::optional<StreamGap> event_;
};

}  // namespace kz4ap
