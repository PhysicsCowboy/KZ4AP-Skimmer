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
    if (finished_) return;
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
    release(false);
}

void DeliveryClock::finish() {
    found_.clear();
    if (finished_ || !have_first_) {
        finished_ = true;
        return;
    }
    finished_ = true;
    close_window();  // the open window, however short, and the boundaries with whole sets after them
    // The last boundaries, with what windows there are after them: kMinCompareWindows at least, as at the stream's start.
    if (!windows_.empty()) {
        const std::int64_t newest = windows_.back().index;
        while (next_boundary_ + kMinCompareWindows - 1 <= newest) {
            compare(next_boundary_);
            ++next_boundary_;
        }
    }
    if (candidate_) take_step();
    release(true);  // what is still held is judged on the evidence there is (release: only a confirmed one can be a loss)
}

void DeliveryClock::release(bool all) {
    // A shortfall is held until the boundaries up to kReverseWindows past it have been compared and no catch-up that could undo
    // it is still being followed; then it is a loss if what is left of it is over its threshold.
    const std::int64_t compared = next_boundary_ - 1;
    while (!pending_.empty()) {
        const Pending& p = pending_.front();
        if (!all) {
            if (compared < p.boundary + kReverseWindows) break;
            if (candidate_ && candidate_->sign < 0 && candidate_->first <= p.boundary + kReverseWindows) break;
        }
        ClockLoss loss = p.loss;
        const bool held = compared >= p.boundary + kReverseWindows;
        pending_.pop_front();
        loss.confirmed = loss.numbering_ms > 0.0 && std::abs(loss.numbering_ms - loss.ms) <= kSizeToleranceMs;
        if (!held && !loss.confirmed && loss.ms > kClockOnlyThresholdMs) {
            // The stream ended before a catch-up could undo it (a process starved up to the end looks the same): not a loss.
            ++unjudged_;
            unjudged_ms_ += loss.ms;
            continue;
        }
        if (loss.ms <= (loss.confirmed ? kThresholdMs : kClockOnlyThresholdMs)) {
            ++dismissed_;
            continue;
        }
        loss.samples = static_cast<std::uint64_t>(std::llround(loss.ms * rate_ / 1000.0));
        found_.push_back(loss);
    }
}

std::optional<DeliveryClock::SetValue> DeliveryClock::set_value(std::int64_t from, std::int64_t to, int min_windows) const {
    std::vector<double>& values = scratch_;  // reserved for every window kept: no allocation here
    values.clear();
    double centers = 0.0;
    for (const Window& w : windows_) {
        if (w.index < from || w.index >= to || w.excluded) continue;
        values.push_back(w.value);
    }
    if (values.empty() || static_cast<int>(values.size()) < min_windows) return std::nullopt;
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
    int sign = 0;
    if (before && after) {
        armed_ = true;
        const double s = before->ms - after->ms + drift_ms_per_s() * (after->center_s - before->center_s);
        if (!largest_s_ms_ || std::abs(s) > *largest_s_ms_) largest_s_ms_ = std::abs(s);
        sign = s > kThresholdMs ? 1 : (s < -kThresholdMs ? -1 : 0);
    }
    // A step makes a run of boundaries past the threshold (the trimmed sets hold the step's level until it is past their median:
    // about kCompareWindows of them): positive for a shortfall, negative for a catch-up. The step is taken once its run has ended,
    // or a run of the other sign begins.
    if (candidate_ && sign != 0 && sign != candidate_->sign) take_step();
    if (sign != 0) {
        if (!candidate_) candidate_ = Candidate{boundary, boundary, 0, sign};
        candidate_->last = boundary;
        candidate_->below = 0;
    } else if (candidate_ && ++candidate_->below >= kEndWindows) {
        take_step();
    }
    if (candidate_ && boundary - candidate_->first >= 3 * kCompareWindows) take_step();
}

std::int64_t DeliveryClock::locate(std::int64_t first, std::int64_t last, int sign) const {
    // The levels well before and well after the run, and the boundary that best splits the windows between them: the one with the
    // most windows above their midpoint before it and below it from it on (a count, so a stalled window costs one).
    // The levels take what windows there are (at the stream's end, finish() compares with fewer than kCompareWindows after).
    const std::optional<SetValue> early = set_value(first - kCompareWindows, first, kLevelMinWindows);
    const std::optional<SetValue> late = set_value(last + 1, last + 1 + kCompareWindows, kLevelMinWindows);
    if (!early || !late) return (first + last + 1) / 2;
    const double mid = 0.5 * (early->ms + late->ms);
    const std::int64_t from = first - kCompareWindows / 2;
    const std::int64_t to = last + 1 + kCompareWindows / 2;
    int best = -1;
    std::vector<std::int64_t> ties;
    for (std::int64_t c = first; c <= last + 1; ++c) {
        int score = 0;
        for (const Window& w : windows_) {
            if (w.index < from || w.index >= to || w.excluded) continue;
            if ((w.index < c) == (sign > 0 ? w.value > mid : w.value < mid)) ++score;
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

void DeliveryClock::take_step() {
    const Candidate run = *candidate_;
    candidate_.reset();
    const std::int64_t boundary = locate(run.first, run.last, run.sign);
    // The size without the windows next to the boundary, one of which holds the loss.
    const std::optional<SetValue> before = set_value(boundary - kCompareWindows, boundary - 1);
    const std::optional<SetValue> after = set_value(boundary + 1, boundary + kCompareWindows);
    if (!before || !after) return;
    const double ms = before->ms - after->ms + drift_ms_per_s() * (after->center_s - before->center_s);
    if (ms * run.sign <= kThresholdMs) return;  // the run was the trimming's doing, not a step
    // From here on the stream is ms later (earlier, for a catch-up): the windows after it, the open one's blocks and every later
    // block count it back.
    for (Window& w : windows_) {
        if (w.index == boundary - 1 || w.index == boundary) w.excluded = true;
        if (w.index >= boundary) w.value += ms;
    }
    for (double& x : xs_) x += ms;
    compensation_ms_ += ms;
    if (run.sign < 0) {
        // A catch-up: what was late arrives, or the latency falls. It undoes the latest shortfall still held within kReverseWindows
        // before it (a stall that caught up, a latency that rose and fell back), as far as it goes.
        for (auto p = pending_.rbegin(); p != pending_.rend(); ++p) {
            if (p->boundary >= boundary - kReverseWindows && p->boundary < boundary) {
                p->loss.ms += ms;
                break;
            }
        }
        return;
    }
    ClockLoss loss;
    loss.ms = ms;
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
    pending_.push_back(Pending{loss, boundary});  // judged once kReverseWindows more boundaries have been compared (release)
}

}  // namespace kz4ap
