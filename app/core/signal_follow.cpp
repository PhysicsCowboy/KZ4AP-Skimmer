#include "signal_follow.hpp"

#include <algorithm>
#include <cmath>

namespace kz4ap::app {

std::optional<std::uint32_t> row_near(const TrackTable& table, double freq_hz, double max_hz) {
    const TrackRow* best = nullptr;
    const auto better = [&](const TrackRow& r) {
        if (best == nullptr) return true;
        if (r.live() != best->live()) return r.live();
        return std::abs(r.freq_hz - freq_hz) < std::abs(best->freq_hz - freq_hz);
    };
    for (const TrackRow& r : table.rows()) {
        if (std::abs(r.freq_hz - freq_hz) <= max_hz && better(r)) best = &r;
    }
    return best ? std::optional<std::uint32_t>(best->id) : std::nullopt;
}

std::optional<std::uint32_t> live_row_near(const TrackTable& table, double freq_hz, double max_hz) {
    const TrackRow* best = nullptr;
    for (const TrackRow& r : table.rows()) {
        const double distance = std::abs(r.freq_hz - freq_hz);
        if (r.live() && distance <= max_hz && (best == nullptr || distance < std::abs(best->freq_hz - freq_hz))) best = &r;
    }
    return best ? std::optional<std::uint32_t>(best->id) : std::nullopt;
}

double click_reach_hz(double pixel_hz) { return std::max(TrackTable::kSamePlaceHz, pixel_hz); }

bool SignalFollow::follow(const TrackTable& table, std::uint32_t track_id) {
    // Looked up first: a track no listed row holds leaves what is followed as it was.
    SignalFollow next;
    next.key_ = track_id;
    const TrackRow* row = next.find(table);
    if (row == nullptr) return false;
    next.take(*row);
    next.rows_followed_ = 1;
    *this = std::move(next);
    return true;
}

bool SignalFollow::follow_on(const TrackTable& table, std::uint32_t track_id) {
    if (!active()) return follow(table, track_id);
    SignalFollow next;
    next.key_ = track_id;
    const TrackRow* row = next.find(table);
    if (row == nullptr) return false;
    carry_current();
    next.earlier_ = std::move(earlier_);
    next.given_ = std::move(given_);
    next.last_heard_s_ = last_heard_s_;
    next.rows_followed_ = rows_followed_ + 1;
    // The new row adds only what ended after the signal followed so far was last heard: what it holds from before is the same
    // stretch of time the pane has shown (a neighbor's keying it read too, a station's own over it read again).
    const std::uint32_t first = row->track_ids.empty() ? row->id : row->track_ids.front();
    const auto it = std::find_if(next.given_.begin(), next.given_.end(), [&](const auto& g) { return g.first == first; });
    if (it != next.given_.end()) it->second = std::max(it->second, last_heard_s_); else next.given_.emplace_back(first, last_heard_s_);
    next.take(*row);
    *this = std::move(next);
    return true;
}

void SignalFollow::carry_current() {
    // The followed row's text so far goes to the earlier text, and the row remembers how much of it was given.
    if (!current_.empty()) {
        earlier_ += current_;
        if (earlier_.back() != ' ') earlier_ += ' ';
    }
    if (first_track_ != 0) {
        const double given = std::max(given_until_s_, row_last_end_s_);
        const auto it = std::find_if(given_.begin(), given_.end(), [&](const auto& g) { return g.first == first_track_; });
        if (it != given_.end()) it->second = given; else given_.emplace_back(first_track_, given);
    }
    current_.clear();
    if (earlier_.size() > kMaxEarlierBytes) {
        // Its oldest part goes, at a word space where there is one.
        std::size_t cut = earlier_.size() - kMaxEarlierBytes;
        const std::size_t space = earlier_.find(' ', cut);
        if (space != std::string::npos) cut = space + 1;
        earlier_.erase(0, cut);
    }
}

void SignalFollow::clear() { *this = SignalFollow{}; }

void SignalFollow::wait_at(double freq_hz, double reach_hz) {
    clear();
    waiting_hz_ = freq_hz;
    waiting_reach_hz_ = std::max(reach_hz, TrackTable::kSamePlaceHz);
}

bool SignalFollow::is_row(const TrackRow& r) const {
    return key_ && (r.id == *key_ || std::find(r.track_ids.begin(), r.track_ids.end(), *key_) != r.track_ids.end());
}

const TrackRow* SignalFollow::find(const TrackTable& table) const {
    for (const TrackRow& r : table.rows()) {
        if (is_row(r)) return &r;
    }
    return nullptr;
}

void SignalFollow::take(const TrackRow& row) {
    key_ = row.id;
    for (const std::uint32_t id : row.track_ids) newest_track_ = std::max(newest_track_, id);
    newest_track_ = std::max(newest_track_, row.id);
    listed_ = true;
    const std::uint32_t first = row.track_ids.empty() ? row.id : row.track_ids.front();
    if (first != first_track_) {
        first_track_ = first;
        const auto it = std::find_if(given_.begin(), given_.end(), [&](const auto& g) { return g.first == first; });
        given_until_s_ = it == given_.end() ? -1e300 : it->second;
    }
    row_last_end_s_ = -1e300;
    for (const double end_s : row.ends) row_last_end_s_ = std::max(row_last_end_s_, end_s);
    if (given_until_s_ <= -1e299) {
        current_ = row.text();
    } else {
        // Only what the row added since it was left: its last symbols that ended after given_until_s_ (a word space the table adds
        // has no time and goes with them), from the first that is not a space.
        const std::size_t n = std::min(row.symbols.size(), row.ends.size());
        std::size_t from = n;
        while (from > 0 && (row.ends[from - 1] > given_until_s_ || (row.symbols[from - 1] == " " && row.ends[from - 1] == 0.0))) --from;
        while (from < n && row.symbols[from] == " ") ++from;
        current_ = from < n ? row.text_tail(n - from) : std::string();
    }
    freq_hz_ = row.freq_hz;
    if (row.wpm > 0) wpm_ = row.wpm;
    live_ = row.live();
    revision_ = row.revision;
    // When the signal was last heard: its latest symbol's end (a word space the table adds has none), else its start.
    double last = row.start_s;
    for (const double end_s : row.ends) last = std::max(last, end_s);
    last_heard_s_ = std::max(last_heard_s_, last);
}

bool SignalFollow::update(const TrackTable& table) {
    if (waiting_hz_) {
        // The first row listed near the frequency waited at: followed as a click on it would (follow() ends the wait).
        const std::optional<std::uint32_t> id = live_row_near(table, *waiting_hz_, waiting_reach_hz_);
        return id && follow(table, *id);
    }
    if (!key_) return false;
    bool changed = false;
    if (const TrackRow* row = find(table)) {
        changed = !listed_ || row->id != *key_ || row->revision != revision_ || row->live() != live_ || row->freq_hz != freq_hz_;
        take(*row);
    } else if (listed_) {
        // It has left the table: its last text, frequency and speed stay.
        listed_ = false;
        live_ = false;
        changed = true;
    }
    if (live_) return changed;
    // Ended or gone: a live row at its place whose first track was born after the followed signal's newest and which started when the
    // signal had fallen silent (kSuccessorOverlapS) goes on with it; a neighbor that started while the signal was still keyed does not.
    const TrackRow* next = nullptr;
    for (const TrackRow& r : table.rows()) {
        if (!r.live() || r.track_ids.empty() || r.track_ids.front() <= newest_track_) continue;
        if (r.start_s < last_heard_s_ - kSuccessorOverlapS) continue;
        const double distance = std::abs(r.freq_hz - freq_hz_);
        if (distance < TrackTable::kSamePlaceHz && (next == nullptr || distance < std::abs(next->freq_hz - freq_hz_))) next = &r;
    }
    if (next == nullptr) return changed;
    carry_current();
    wpm_ = 0;
    take(*next);
    ++rows_followed_;
    return true;
}

std::string SignalFollow::text() const { return earlier_ + current_; }

}  // namespace kz4ap::app
