#include "plain_decoder.hpp"

#include <algorithm>
#include <cmath>

namespace kz4ap::app {

std::optional<std::uint32_t> live_row_near(const TrackTable& table, double freq_hz, double reach_hz) {
    const TrackRow* best = nullptr;
    for (const TrackRow& r : table.rows()) {
        if (!r.live() || std::abs(r.freq_hz - freq_hz) > reach_hz) continue;
        if (best == nullptr || std::abs(r.freq_hz - freq_hz) < std::abs(best->freq_hz - freq_hz)) best = &r;
    }
    return best ? std::optional<std::uint32_t>(best->id) : std::nullopt;
}

std::optional<std::uint32_t> auto_pick(const TrackTable& table, const SignalFollow& follow, double pitch_hz) {
    const std::optional<std::uint32_t> best = live_row_near(table, pitch_hz, kNearPitchHz);
    if (!best) return std::nullopt;
    if (follow.active() && follow.row_id() == best) return std::nullopt;
    if (follow.active() && follow.live() && follow.row_id()) {
        const double now = std::abs(follow.freq_hz() - pitch_hz);
        const auto row = table.row_of(*best);
        const double other = row ? std::abs(table.rows()[*row].freq_hz - pitch_hz) : now;
        if (now <= kNearPitchHz && now <= other + kSwitchMarginHz) return std::nullopt;
    }
    return best;
}

std::optional<std::uint32_t> turnover_pick(const TrackTable& table, const SignalFollow& follow, double pitch_hz) {
    if (!follow.active()) return std::nullopt;
    const TrackRow* best = nullptr;
    double best_end = 0.0;
    for (const TrackRow& r : table.rows()) {
        if (!r.live() || follow.is_row(r) || r.ends.empty() || !(std::abs(r.freq_hz - pitch_hz) <= kNearPitchHz)) continue;
        if (!(std::abs(r.freq_hz - follow.freq_hz()) <= kTurnoverHz)) continue;  // another conversation
        std::size_t after = 0;
        const std::size_t n = std::min(r.symbols.size(), r.starts.size());
        for (std::size_t i = n; i-- > 0 && after < kTurnoverChars;) {
            if (r.symbols[i] == " ") continue;  // a word space (the table's own have no time)
            if (r.starts[i] < follow.last_heard_s()) break;  // a row's symbols come in the order of their times
            if (i < r.heard_from.size() && r.heard_from[i] != 0) continue;  // a neighbor's keying the row holds (heard_from)
            ++after;
        }
        if (after < kTurnoverChars) continue;
        const double end = *std::max_element(r.ends.begin(), r.ends.end());
        if (best == nullptr || end > best_end) {
            best = &r;
            best_end = end;
        }
    }
    return best ? std::optional<std::uint32_t>(best->id) : std::nullopt;
}

WaterfallRow PassbandView::cut(const WaterfallRow& row) const {
    WaterfallRow out;
    out.time_s = row.time_s;
    if (static_cast<int>(row.dbfs.size()) != fft_size) return out;
    out.dbfs.resize(static_cast<std::size_t>(columns));
    const int sign = lower_sideband ? -1 : 1;
    for (int j = 0; j < columns; ++j) {
        const int bin = fft_size / 2 + sign * (first_audio_bin + j);
        out.dbfs[static_cast<std::size_t>(j)] = row.dbfs[static_cast<std::size_t>(std::clamp(bin, 0, fft_size - 1))];
    }
    return out;
}

PassbandView passband_view(int sample_rate, int fft_size, double lo_hz, double hi_hz, bool lower_sideband, double floor_hz) {
    PassbandView v;
    v.fft_size = fft_size;
    v.bin_hz = static_cast<double>(sample_rate) / fft_size;
    v.lower_sideband = lower_sideband;
    const int top = fft_size / 2 - 1;  // the highest bin on either side
    const int bottom = std::max(-fft_size / 2, static_cast<int>(std::ceil(floor_hz / v.bin_hz)));
    const int first = std::clamp(static_cast<int>(std::ceil((lo_hz - kPassbandMarginHz) / v.bin_hz)), bottom, top);
    const int last = std::clamp(static_cast<int>(std::floor((hi_hz + kPassbandMarginHz) / v.bin_hz)), first, top);
    v.first_audio_bin = first;
    v.columns = last - first + 1;
    v.center_audio_hz = (first + v.columns / 2.0) * v.bin_hz;
    return v;
}

}  // namespace kz4ap::app

namespace kz4ap::app {

void TextLagMeter::observe(const TrackRow* row, double heard_s) {
    if (row == nullptr) {
        row_.reset();
        return;
    }
    const bool first_look = row_ != row->id;
    row_ = row->id;
    double newest = first_look ? -1e300 : newest_end_s_;
    for (std::size_t i = 0; i < row->ends.size(); ++i) {
        const double end = row->ends[i];
        if (end <= newest_end_s_ && !first_look) continue;
        if (!first_look && row->symbols[i] != " " && (i >= row->left_out.size() || row->left_out[i] == 0)) lags_.push_back(heard_s - end);
        newest = std::max(newest, end);
    }
    newest_end_s_ = std::max(first_look ? -1e300 : newest_end_s_, newest);
}

std::optional<double> TextLagMeter::quantile(double q) const {
    if (lags_.empty()) return std::nullopt;
    std::vector<double> sorted = lags_;
    std::sort(sorted.begin(), sorted.end());
    const auto rank = static_cast<std::size_t>(std::clamp(std::ceil(q * static_cast<double>(sorted.size())), 1.0, static_cast<double>(sorted.size())));
    return sorted[rank - 1];
}

}  // namespace kz4ap::app
