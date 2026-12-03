#include "kz4ap/spots.hpp"

#include "kz4ap/utc_time.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstdio>

namespace kz4ap::spots {

double snr_in_500_hz_db(double level_db, double noise_bandwidth_hz) {
    if (!(level_db > 0.0) || !(noise_bandwidth_hz > 0.0)) return std::numeric_limits<double>::quiet_NaN();
    const double s_over_n = std::pow(10.0, level_db / 10.0) - 1.0;  // (S + N) / N less 1, in one bin
    return 10.0 * std::log10(s_over_n) + 10.0 * std::log10(noise_bandwidth_hz / 500.0);
}

std::string normalized_call(std::string_view call) {
    while (!call.empty() && std::isspace(static_cast<unsigned char>(call.front()))) call.remove_prefix(1);
    while (!call.empty() && std::isspace(static_cast<unsigned char>(call.back()))) call.remove_suffix(1);
    std::string out;
    for (const char c : call) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return out;
}

std::optional<std::string> call_problem(std::string_view call) {
    if (call.empty()) return std::string("no call");
    if (call.size() > kMaxCallChars) return "longer than " + std::to_string(kMaxCallChars) + " characters";
    bool letter = false, digit = false;
    for (const char c : call) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalpha(u)) {
            letter = true;
        } else if (std::isdigit(u)) {
            digit = true;
        } else if (c != '/' && c != '-') {
            return std::string("only letters, digits, / and - may be in it");
        }
    }
    if (!letter || !digit) return std::string("a call has a letter and a digit");
    return std::nullopt;
}

namespace {

// Pads s with spaces to end at column `end` (1-based, inclusive), or adds one space when it already reaches it.
void pad_to(std::string& s, std::size_t end) {
    if (s.size() < end) {
        s.append(end - s.size(), ' ');
    } else {
        s.push_back(' ');
    }
}

// Appends text right-aligned to end at column `end`, with at least one space before it.
void right_to(std::string& s, const std::string& text, std::size_t end) {
    const std::size_t room = end > s.size() ? end - s.size() : 0;
    if (room > text.size()) {
        s.append(room - text.size(), ' ');
    } else if (s.empty() || s.back() != ' ') {
        s.push_back(' ');
    }
    s += text;
}

}  // namespace

std::string format_line(const Spot& spot, std::string_view spotter) {
    // Columns, 1-based, as measured on a local skimmer program's lines (A.16): "DX de " 1-6; the spotter and "-#:" from 7; the
    // frequency, kHz to 0.1, right-aligned to end at 24; the call from 27; the SNR right-aligned to end at 43, " dB" 44-46; the speed
    // right-aligned to end at 50, " WPM" 51-54; the tag at 57-58; the time, hhmm and Z, at 71-75. No mode: that program writes none.
    std::string s = "DX de ";
    s += spotter;
    s += "-#:";
    char number[32];
    std::snprintf(number, sizeof number, "%.1f", spot.freq_hz / 1000.0);
    right_to(s, number, 24);
    s += "  ";
    s += spot.call;
    right_to(s, std::to_string(spot.snr_db), 43);
    s += " dB";
    right_to(s, std::to_string(spot.wpm), 50);
    s += " WPM";
    s += "  ";
    switch (spot.tag) {
        case Tag::Cq: s += "CQ"; break;
        case Tag::De: s += "DE"; break;
        case Tag::None: s += "  "; break;
    }
    pad_to(s, 70);
    const CivilTime t = civil_from_unix_ms(spot.time_unix_ms);
    std::snprintf(number, sizeof number, "%02d%02dZ", t.hour, t.minute);
    s += number;
    return s;
}

SpotSource::SpotSource(SpotConfig config) : config_(config) {}

void SpotSource::apply(const TrackEvent& event) {
    if (event.kind == TrackEvent::Kind::Born) {
        TrackInfo& info = tracks_[event.track.id];
        info.freq_hz = event.track.freq_hz;
        info.died_s.reset();
    } else if (const auto it = tracks_.find(event.track.id); it != tracks_.end()) {
        it->second.died_s = now_s_;
    }
}

void SpotSource::apply(const DecodedTextEvent& event) {
    // As the call stage (CallSearch::apply): the text as the search spaced it where the decoder gives it, and an event that changed only
    // the word spaces read again for what is shown is no news (word-gap-2).
    const std::vector<DecodedSymbol>& chars = event.has_search_text ? event.search_chars : event.chars;
    if (event.has_search_text && chars.empty() && event.search_corrections.empty()) return;
    const auto it = tracks_.find(event.track_id);
    if (it == tracks_.end()) return;
    TrackInfo& info = it->second;
    info.freq_hz = event.freq_hz;
    if (event.wpm > 0.0f) info.wpm = event.wpm;
    // Its time: its newest symbol's end, or the clock for an event of corrections only.
    double t_s = now_s_;
    if (!chars.empty()) t_s = std::max(t_s, chars.back().end_s);
    if (std::isfinite(event.snr_500_db)) info.levels.emplace_back(t_s, static_cast<double>(event.snr_500_db));
    while (!info.levels.empty() && info.levels.front().first < t_s - config_.level_window_s) info.levels.pop_front();
}

void SpotSource::apply(const StreamClock& clock) { now_s_ = std::max(now_s_, clock.time_s); }

const SpotSource::TrackInfo* SpotSource::nearest(double freq_hz) const {
    const TrackInfo* best = nullptr;
    std::uint32_t best_id = 0;
    double best_hz = config_.track_hz;
    for (const auto& [id, info] : tracks_) {
        const double d = std::abs(info.freq_hz - freq_hz);
        if (d > best_hz || info.levels.empty() || info.wpm <= 0.0f) continue;
        if (best && d == best_hz && id > best_id) continue;  // of two as near, the one born first, whatever the map's order
        best = &info;
        best_id = id;
        best_hz = d;
    }
    return best;
}

void SpotSource::prune() {
    for (auto it = tracks_.begin(); it != tracks_.end();) {
        if (it->second.died_s && now_s_ - *it->second.died_s > config_.track_keep_s) {
            it = tracks_.erase(it);
        } else {
            ++it;
        }
    }
}

std::vector<Spot> SpotSource::update(const std::vector<callsign::CallRow>& rows, double now_s, double center_hz, std::int64_t time_unix_ms) {
    now_s_ = std::max(now_s_, now_s);
    prune();
    std::vector<Spot> out;
    for (const callsign::CallRow& row : rows) {
        if (config_.cq_only && !row.cq) continue;
        const Tag tag = row.cq ? Tag::Cq : row.de ? Tag::De : Tag::None;
        const auto seen = spotted_.find(row.base);
        if (seen != spotted_.end()) {
            const Spotted& s = seen->second;
            if (!(row.last_s > s.last_s)) continue;  // nothing new read of it since its spot
            const bool moved = std::abs(row.freq_hz - s.freq_hz) > config_.respot_hz;
            const bool due = row.last_s - s.last_s >= config_.respot_s;
            const bool rose = static_cast<int>(tag) > static_cast<int>(s.tag);
            if (!moved && !due && !rose) continue;
        }
        const TrackInfo* track = nearest(row.freq_hz);
        if (!track) continue;  // no level or speed yet: a later update
        double best_db = -std::numeric_limits<double>::infinity();
        for (const auto& [t, db] : track->levels) best_db = std::max(best_db, db);
        Spot spot;
        spot.call = row.call;
        spot.freq_hz = center_hz + row.freq_hz;
        spot.snr_db = static_cast<int>(std::lround(best_db + config_.key_down_offset_db));
        spot.wpm = static_cast<int>(std::lround(track->wpm));
        spot.tag = tag;
        spot.time_unix_ms = time_unix_ms;
        out.push_back(std::move(spot));
        Spotted& s = spotted_[row.base];
        s.last_s = row.last_s;
        s.freq_hz = row.freq_hz;
        s.tag = static_cast<int>(tag) > static_cast<int>(s.tag) ? tag : s.tag;
    }
    return out;
}

}  // namespace kz4ap::spots
