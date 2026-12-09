#include "kz4ap/delivery_clock.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kz4ap {

namespace {

// The mean of the values within `trim` of their median; `values` is reordered. Not empty.
double trimmed_mean(std::vector<double>& values, double trim) {
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    const double median = *middle;
    double sum = 0.0;
    std::size_t n = 0;
    for (double v : values) {
        if (std::abs(v - median) <= trim) {
            sum += v;
            ++n;
        }
    }
    return n > 0 ? sum / static_cast<double>(n) : median;
}

}  // namespace

DeliveryClock::DeliveryClock(int sample_rate) : rate_(sample_rate) {
    if (sample_rate <= 0) throw std::invalid_argument("delivery clock: the sample rate must be positive (samples/s)");
    // A window's blocks: 63-sample blocks at the rate, with room (the RSP's are 63 samples at every rate it offers).
    xs_.reserve(static_cast<std::size_t>(2.0 * kWindowS * sample_rate / 63.0) + 64);
    scratch_.reserve(4 * kCompareWindows);
}

void DeliveryClock::on_block(double t_s, std::uint64_t count) {
    found_.clear();
    if (!have_first_) {
        have_first_ = true;
        t0_ = t_s;
        window_ = 0;
        window_start_received_ = 0;
    }
    const double t = t_s - t0_;
    const std::int64_t index = std::max<std::int64_t>(window_, static_cast<std::int64_t>(std::floor(t / kWindowS)));
    if (index != window_) {
        close_window();
        window_ = index;
        window_start_received_ = received_;
    }
    received_ += count;
    xs_.push_back((static_cast<double>(received_) / rate_ - t) * 1000.0 + compensation_ms_);
}

void DeliveryClock::on_numbering_skip(double t_s, std::uint64_t samples) {
    const double t = have_first_ ? t_s - t0_ : 0.0;
    skips_.push_back(Skip{t, static_cast<double>(samples) * 1000.0 / rate_});
}

std::optional<double> DeliveryClock::rate_offset_ppm() const {
    if (fit_n_ < 2 || fit_last_t_ - fit_first_t_ < kRateFitMinS || fit_tt_ <= 0.0) return std::nullopt;
    return drift_ms_per_s() * 1000.0;  // ms/s of x is 1000 × the rate's fractional offset; ppm is 10^6 × it
}

double DeliveryClock::drift_ms_per_s() const {
    if (fit_n_ < 2 || fit_last_t_ - fit_first_t_ < kRateFitMinS || fit_tt_ <= 0.0) return 0.0;
    return fit_tx_ / fit_tt_;
}

void DeliveryClock::close_window() {
    if (xs_.empty()) return;
    windows_.push_back(Window{window_, trimmed_mean(xs_, kWindowTrimMs), window_start_received_, false});
    xs_.clear();
    compare_boundaries();
    // Windows no boundary still to compare can reach go to the rate fit; by then every loss before them has been taken out.
    std::int64_t keep_from = next_boundary_ - kCompareWindows - 2;
    if (candidate_) keep_from = std::min(keep_from, candidate_->first - kCompareWindows - 1);
    while (!windows_.empty() && windows_.front().index < keep_from) {
        const Window& w = windows_.front();
        if (!w.excluded) {
            const double tc = (static_cast<double>(w.index) + 0.5) * kWindowS;
            ++fit_n_;
            if (fit_n_ == 1) fit_first_t_ = tc;
            fit_last_t_ = tc;
            const double dt = tc - fit_t_;
            fit_t_ += dt / static_cast<double>(fit_n_);
            const double dx = w.value - fit_x_;
            fit_x_ += dx / static_cast<double>(fit_n_);
            fit_tt_ += dt * (tc - fit_t_);
            fit_tx_ += dt * (w.value - fit_x_);
        }
        windows_.pop_front();
    }
    // Numbering skips older than any loss still to be placed.
    while (!skips_.empty() && skips_.front().t_s < static_cast<double>(keep_from - kMatchWindows - 2) * kWindowS) skips_.pop_front();
}

void DeliveryClock::compare_boundaries() {
    const std::int64_t newest = windows_.back().index;
    while (next_boundary_ + kCompareWindows - 1 <= newest) {
        compare(next_boundary_);
        ++next_boundary_;
    }
}

std::optional<DeliveryClock::SetValue> DeliveryClock::set_value(std::int64_t from, std::int64_t to) const {
    std::vector<double>& values = scratch_;  // reserved for every window kept: no allocation here
    values.clear();
    double centers = 0.0;
    for (const Window& w : windows_) {
        if (w.index < from || w.index >= to || w.excluded) continue;
        values.push_back(w.value);
    }
    if (static_cast<int>(values.size()) < kMinCompareWindows) return std::nullopt;
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::nth_element(values.begin(), middle, values.end());
    const double median = *middle;
    double sum = 0.0;
    std::size_t n = 0;
    for (const Window& w : windows_) {
        if (w.index < from || w.index >= to || w.excluded || std::abs(w.value - median) > kSetTrimMs) continue;
        sum += w.value;
        centers += (static_cast<double>(w.index) + 0.5) * kWindowS;
        ++n;
    }
    if (n == 0) return std::nullopt;
    return SetValue{sum / static_cast<double>(n), centers / static_cast<double>(n)};
}

void DeliveryClock::compare(std::int64_t boundary) {
    const std::optional<SetValue> before = set_value(boundary - kCompareWindows, boundary);
    const std::optional<SetValue> after = set_value(boundary, boundary + kCompareWindows);
    double s = -1.0e300;
    if (before && after) {
        armed_ = true;
        s = before->ms - after->ms + drift_ms_per_s() * (after->center_s - before->center_s);
        if (!largest_s_ms_ || s > *largest_s_ms_) largest_s_ms_ = s;
    }
    // A step makes a run of boundaries above the threshold (the trimmed sets hold the step's level until it is past their
    // median: about kCompareWindows of them); the loss is taken once the run has ended.
    if (s > kThresholdMs) {
        if (!candidate_) candidate_ = Candidate{boundary, boundary, 0};
        candidate_->last = boundary;
        candidate_->below = 0;
    } else if (candidate_ && ++candidate_->below >= kEndWindows) {
        take_loss();
    }
    if (candidate_ && boundary - candidate_->first >= 3 * kCompareWindows) take_loss();
}

std::int64_t DeliveryClock::locate(std::int64_t first, std::int64_t last) const {
    // The levels well before and well after the run, and the boundary that best splits the windows between them: the one with the
    // most windows above their midpoint before it and below it from it on (a count, so a stalled window costs one).
    const std::optional<SetValue> high = set_value(first - kCompareWindows, first);
    const std::optional<SetValue> low = set_value(last + 1, last + 1 + kCompareWindows);
    if (!high || !low) return (first + last + 1) / 2;
    const double mid = 0.5 * (high->ms + low->ms);
    const std::int64_t from = first - kCompareWindows / 2;
    const std::int64_t to = last + 1 + kCompareWindows / 2;
    int best = -1;
    std::vector<std::int64_t> ties;
    for (std::int64_t c = first; c <= last + 1; ++c) {
        int score = 0;
        for (const Window& w : windows_) {
            if (w.index < from || w.index >= to || w.excluded) continue;
            if ((w.index < c) == (w.value > mid)) ++score;
        }
        if (score > best) {
            best = score;
            ties.assign(1, c);
        } else if (score == best) {
            ties.push_back(c);
        }
    }
    return ties[ties.size() / 2];
}

void DeliveryClock::take_loss() {
    const Candidate run = *candidate_;
    candidate_.reset();
    const std::int64_t boundary = locate(run.first, run.last);
    // The size without the windows next to the boundary, one of which holds the loss.
    const std::optional<SetValue> before = set_value(boundary - kCompareWindows, boundary - 1);
    const std::optional<SetValue> after = set_value(boundary + 1, boundary + kCompareWindows);
    if (!before || !after) return;
    const double ms = before->ms - after->ms + drift_ms_per_s() * (after->center_s - before->center_s);
    if (ms <= kThresholdMs) return;  // the run was the trimming's doing, not a step
    ClockLoss loss;
    loss.ms = ms;
    loss.samples = static_cast<std::uint64_t>(std::llround(ms * rate_ / 1000.0));
    loss.at_clock_s = static_cast<double>(boundary) * kWindowS;
    // Placed at the first window from the boundary on (its first block), or the open window's if none has closed since.
    loss.at_received = window_start_received_;
    for (const Window& w : windows_) {
        if (w.index >= boundary) {
            loss.at_received = w.start_received;
            break;
        }
    }
    // The numbers' skips near it: a loss in window boundary − 1 or boundary, kMatchWindows windows either side.
    const double from_s = static_cast<double>(boundary - 1 - kMatchWindows) * kWindowS;
    const double to_s = static_cast<double>(boundary + 1 + kMatchWindows) * kWindowS;
    for (const Skip& skip : skips_)
        if (skip.t_s >= from_s && skip.t_s < to_s) loss.numbering_ms += skip.ms;
    loss.confirmed = loss.numbering_ms > 0.0 && std::abs(loss.numbering_ms - ms) <= kSizeToleranceMs;
    found_.push_back(loss);
    // From here on the stream is ms later: the windows after it, the open one's blocks and every later block count it back.
    for (Window& w : windows_) {
        if (w.index == boundary - 1 || w.index == boundary) w.excluded = true;
        if (w.index >= boundary) w.value += ms;
    }
    for (double& x : xs_) x += ms;
    compensation_ms_ += ms;
}

}  // namespace kz4ap
