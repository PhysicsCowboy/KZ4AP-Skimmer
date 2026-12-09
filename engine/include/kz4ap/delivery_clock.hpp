// Whether a live radio lost samples before they reached this program: the samples delivered, held against the computer's
// performance counter (the clock check; docs/signal-processing.md, A.9b). The radio makes samples at its rate whatever happens on
// the computer, so a loss of d samples leaves every later block d / rate later, by the counter, than the blocks before it; a late
// block that is only waiting (the driver's queue, a host stall the driver rides out) is followed by others that catch up. The
// SDRplay API's own sample numbers proved untrustworthy (2026-12-09: false skips at the stream's start and in clusters, and a
// 28-bit wrap), so they only corroborate (SampleNumbering).
//
// The statistic, for each block k: x_k = (D_k / rate − t_k) × 1000 ms, D_k the samples delivered through it and t_k its arrival by
// the counter. x is the negative of the block's latency, plus a constant, plus the crystal's offset times t. On the first radio
// trace (build/trace-1, 1 800 s at 192 kHz, measured) the latency is a sawtooth of about ±12 ms with a period of 1 to 2 s (the
// driver's thread wakes on the system's timer ticks), so single blocks say little. The check therefore
//   1. reduces each kWindowS of counter time to one value: the mean of its blocks' x within kWindowTrimMs of their median;
//   2. at each window boundary b, compares the kCompareWindows windows before it with as many after it (each set's mean of the
//      values within kSetTrimMs of its median, the crystal's drift between the sets' centers taken out):
//      s_b = before − after, ms;
//   3. takes a run of boundaries with s_b above kThresholdMs, ended by kEndWindows below it, for one step (the trimmed sets
//      hold a step's level until it passes their median, so a step gives a run about kCompareWindows long, not a peak);
//   4. places it at the boundary c that best splits the windows around the run into those above and below the midpoint of the
//      levels before and after the run (a count: a stalled window costs one), and sizes it from the sets on either side of c
//      without the two windows next to it (one of them holds the loss): ms = before − after, drift taken out.
// A loss is found about 1.5 kCompareWindows windows after it, and placed to within a window. Its windows then count as shifted back by its
// size, so the check goes on from the new level.
#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace kz4ap {

// One loss the clock check found.
struct ClockLoss {
    std::uint64_t at_received = 0;  // samples delivered before the window it is placed at (to within kWindowS of stream)
    double at_clock_s = 0.0;        // the counter's time of that window's start, s since the first block
    std::uint64_t samples = 0;      // the shortfall, samples
    double ms = 0.0;                // the shortfall, ms
    // Whether the API's numbers skipped forward by as much (within kSizeToleranceMs) within kMatchWindows windows of it.
    bool confirmed = false;
    double numbering_ms = 0.0;  // what the numbers skipped there, ms; 0 if nothing
};

// Lives on the API's callback thread alone. Allocates only as its window's block list first grows (about rate / 63 blocks).
class DeliveryClock {
public:
    // sample_rate: complex samples/s, > 0.
    explicit DeliveryClock(int sample_rate);

    // A block as it arrives. t_s: the performance counter's time, s (any origin, never decreasing); count: its samples.
    void on_block(double t_s, std::uint64_t count);
    // A forward skip of the API's numbers, noted with the block it came at (t_s as for on_block; before on_block for it).
    void on_numbering_skip(double t_s, std::uint64_t samples);
    // The losses the last on_block found (mostly none).
    const std::vector<ClockLoss>& found() const { return found_; }

    // Whether a boundary has been compared yet (kMinCompareWindows windows of the stream).
    bool armed() const { return armed_; }
    // The radio's rate against the counter's, ppm (the crystal's offset, the counter's too), once kRateFitMinS of windows have left
    // the comparison: the least-squares slope of the window values (after the losses found) over time.
    std::optional<double> rate_offset_ppm() const;
    // The largest s_b compared so far, ms (none before the first comparison): how near the threshold the stream has come.
    std::optional<double> largest_s_ms() const { return largest_s_ms_; }

    static constexpr double kWindowS = 1.0;  // s of counter time; heuristic, about one sawtooth period
    // Windows on each side of a boundary. Measured: on build/trace-1 the largest |s_b| over all boundaries, no loss, is 4.3 ms with
    // 10, 3.1 ms with 20 and 2.6 ms with 30; 20 is the compromise between noise and the delay before a loss is found (20 s).
    static constexpr int kCompareWindows = 20;
    static constexpr int kMinCompareWindows = 10;  // the fewest windows with blocks on a side for a comparison (the stream's start)
    static constexpr double kWindowTrimMs = 20.0;  // heuristic: past the sawtooth's ±12 ms, so it trims only stalls and bursts
    static constexpr double kSetTrimMs = 10.0;     // heuristic: a window that far from its set's median (a stall's) is left out
    // A loss is called above this. Heuristic: about twice the largest |s_b| with no loss on build/trace-1 (3.1 ms, measured).
    static constexpr double kThresholdMs = 6.0;
    // A loss's size is good to about this, and the numbers confirm one within it. Heuristic: the largest |s_b| with no loss on
    // build/trace-1 (3.1 ms, measured), rounded up.
    static constexpr double kSizeToleranceMs = 4.0;
    static constexpr int kMatchWindows = 2;      // numbering skips this many windows either side of a loss's two windows count
    static constexpr int kEndWindows = 3;        // boundaries below the threshold that end a run; heuristic
    static constexpr double kRateFitMinS = 60.0;  // heuristic: the sawtooth averages out over this

private:
    struct Window {
        std::int64_t index = 0;           // floor(t / kWindowS), t from the first block
        double value = 0.0;               // ms
        std::uint64_t start_received = 0;  // samples delivered before its first block
        bool excluded = false;            // next to a loss: holds part of it
    };
    struct Skip {
        double t_s = 0.0;  // from the first block
        double ms = 0.0;
    };
    void close_window();
    void compare_boundaries();
    void compare(std::int64_t boundary);
    void take_loss();
    // The boundary where the run of boundaries [first, last] puts the step.
    std::int64_t locate(std::int64_t first, std::int64_t last) const;
    // Each set's value: the mean of the windows in [from, to) within kSetTrimMs of their median, and the mean of their centers (s);
    // none with fewer than kMinCompareWindows.
    struct SetValue {
        double ms = 0.0;
        double center_s = 0.0;
    };
    std::optional<SetValue> set_value(std::int64_t from, std::int64_t to) const;
    double drift_ms_per_s() const;

    double rate_;
    bool have_first_ = false;
    double t0_ = 0.0;
    std::uint64_t received_ = 0;
    double compensation_ms_ = 0.0;  // the losses found so far, ms, added to x
    std::int64_t window_ = 0;       // the open window's index
    std::uint64_t window_start_received_ = 0;
    std::vector<double> xs_;  // the open window's x, ms
    mutable std::vector<double> scratch_;  // set_value's
    std::deque<Window> windows_;  // the closed windows still compared, oldest first
    std::int64_t next_boundary_ = kMinCompareWindows;
    struct Candidate {
        std::int64_t first = 0;  // the run's first and last boundaries above the threshold
        std::int64_t last = 0;
        int below = 0;  // boundaries below it since the last
    };
    std::optional<Candidate> candidate_;
    std::deque<Skip> skips_;
    bool armed_ = false;
    std::optional<double> largest_s_ms_;
    // The rate fit, over windows that have left the comparison (Welford): their count, mean time and value, co-moments.
    std::uint64_t fit_n_ = 0;
    double fit_t_ = 0.0, fit_x_ = 0.0, fit_tt_ = 0.0, fit_tx_ = 0.0, fit_first_t_ = 0.0, fit_last_t_ = 0.0;
    std::vector<ClockLoss> found_;
};

}  // namespace kz4ap
