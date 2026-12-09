#include "kz4ap/sample_numbering.hpp"

#include <cmath>
#include <stdexcept>

namespace kz4ap {

const char* gap_kind_name(StreamGap::Kind kind) {
    switch (kind) {
        case StreamGap::Kind::Lost: return "lost";
        case StreamGap::Kind::Numbering: return "numbering";
        case StreamGap::Kind::NumberingBack: return "numbering_back";
        case StreamGap::Kind::Reset: return "reset";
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
    constexpr std::uint32_t kMask = kModulus - 1;
    const std::uint32_t expected = next_;
    next_ = (first + count) & kMask;
    if (!have_ || reset) {
        // The stream's start, or a restart: take up the numbers, pass over the start-up transfers, and trust only what is earned
        // after them. Whether the numbers restart at a reset the specification does not say.
        if (have_) event_ = StreamGap{StreamGap::Kind::Reset, at_sample, 0, false, false};
        have_ = true;
        trusted_ = false;
        run_ = 0;
        ignore_left_ = kIgnoreBlocks - 1;  // this block is the first of them
        return 0;
    }
    if (ignore_left_ > 0) {
        --ignore_left_;
        return 0;
    }
    ++checked_;
    const std::uint32_t step = (first - expected) & kMask;  // how far this block starts past where the last one ended, mod 2^28
    if (step == 0) {
        if (run_ < kTrustSteps) ++run_;  // saturates: no overflow on a stream of any length
        if (run_ >= kTrustSteps) trusted_ = ever_trusted_ = true;
        return 0;
    }
    ++unmatched_;
    run_ = 0;
    if (step >= kModulus / 2) {
        // Backward, by 2^28 − step: no loss of samples gives that.
        if (trusted_) event_ = StreamGap{StreamGap::Kind::NumberingBack, at_sample, kModulus - step, false, false};
        trusted_ = false;
        return 0;
    }
    if (!trusted_) return 0;  // not believed: counted in steps_unmatched only
    const bool fill = step <= max_fill_;
    event_ = StreamGap{StreamGap::Kind::Numbering, at_sample, step, fill, false};
    return fill ? step : 0;
}

}  // namespace kz4ap
