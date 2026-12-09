#include "kz4ap/sample_numbering.hpp"

#include <cmath>
#include <stdexcept>

namespace kz4ap {

const char* gap_kind_name(StreamGap::Kind kind) {
    switch (kind) {
        case StreamGap::Kind::Skipped: return "skipped";
        case StreamGap::Kind::Reset: return "reset";
        case StreamGap::Kind::Renumbered: return "renumbered";
        case StreamGap::Kind::Disk: return "disk";
    }
    return "?";
}

SampleNumbering::SampleNumbering(int sample_rate) {
    if (sample_rate <= 0) throw std::invalid_argument("sample numbering: the sample rate must be positive (samples/s)");
    max_fill_ = static_cast<std::uint64_t>(std::llround(kMaxFillS * sample_rate));
}

std::uint64_t SampleNumbering::on_block(std::uint32_t first, std::uint32_t count, bool reset, std::uint64_t at_sample) {
    event_.reset();
    // Unsigned 32-bit arithmetic throughout: the numbers wrap at 2^32 (5 592 s at 768 kHz), and so does this.
    const std::uint32_t expected = next_;
    next_ = first + count;
    if (!have_) {
        have_ = true;
        return 0;
    }
    if (reset) {
        // Whether the numbers restart at a reset the specification does not say: take up the new ones, and trust them only
        // when they have earned it again.
        trusted_ = false;
        run_ = 0;
        event_ = StreamGap{StreamGap::Kind::Reset, at_sample, 0, false};
        return 0;
    }
    ++checked_;
    const std::uint32_t step = first - expected;  // mod 2^32: how far this block starts past where the last one ended
    if (step == 0) {
        if (run_ < kTrustSteps) ++run_;  // saturates: no overflow on a stream of any length
        if (run_ >= kTrustSteps) trusted_ = ever_trusted_ = true;
        return 0;
    }
    ++unmatched_;
    run_ = 0;
    if (step >= 0x80000000u) {
        // Backward, by 2^32 − step: no loss of samples gives that. The numbering broke.
        if (trusted_) event_ = StreamGap{StreamGap::Kind::Renumbered, at_sample, 0, false};
        trusted_ = false;
        return 0;
    }
    if (!trusted_) return 0;  // not believed: counted in steps_unmatched only
    const bool fill = step <= max_fill_;
    event_ = StreamGap{StreamGap::Kind::Skipped, at_sample, step, fill};
    return fill ? step : 0;
}

}  // namespace kz4ap
