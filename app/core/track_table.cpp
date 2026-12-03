#include "track_table.hpp"

#include "kz4ap/track_evidence.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

namespace kz4ap::app {

namespace {

bool lower(const TrackRow& a, const TrackRow& b) {
    if (a.freq_hz != b.freq_hz) return a.freq_hz < b.freq_hz;
    return a.id < b.id;
}

}  // namespace

namespace {

// The rule of what a row shows, fed its symbols in order: a stretch left out (heard from a listed neighbor) becomes one word space
// between the row's own words, none at the start; a row with nothing left out shows every symbol as it is. `add` takes each shown
// symbol with the index it was fed with, or kAdded for a word space put in place of a stretch.
template <typename Add>
class Shown {
public:
    explicit Shown(Add& add) : add_(add) {}
    void feed(std::string_view s, bool left_out, std::size_t i) {
        if (left_out) {
            gap_ = true;
            return;
        }
        if (gap_) {
            gap_ = false;
            const bool space_here = any_ && !after_space_;
            if (s == " ") {
                // The stretch and this word space: one space.
                if (space_here) {
                    add_(s, i);
                    after_space_ = true;
                }
                return;
            }
            if (space_here) add_(std::string_view(" "), TrackRow::kAdded);
        }
        add_(s, i);
        any_ = true;
        after_space_ = s == " ";
    }

private:
    Add& add_;
    bool gap_ = false, any_ = false, after_space_ = false;
};

// The symbols [first, end) of a row's vectors that it shows, in order, into `add`, each with its index in the vectors.
// With the row's call spans (TrackRow::call_spans) each reported call reads as itself, one whole word: a space it joins across is not
// shown, and one is put in (kAdded) where it is glued to a neighbor (callsign::call_word_edits).
template <typename Add>
void shown(const TrackRow& row, std::size_t first, Add add) {
    Shown<Add> rule(add);
    if (row.call_spans.empty()) {
        for (std::size_t i = first; i < row.symbols.size(); ++i) rule.feed(row.symbols[i], i < row.left_out.size() && row.left_out[i], i);
        return;
    }
    const callsign::CallWordEdits& e = *row.call_edits(first);  // indexed from `first`
    bool after_space = true;
    for (std::size_t i = first; i < row.symbols.size(); ++i) {
        if (e.drop[i - first]) continue;
        if (e.space_before[i - first] && !after_space && i > first) rule.feed(" ", false, TrackRow::kAdded);
        rule.feed(row.symbols[i], i < row.left_out.size() && row.left_out[i], i);
        after_space = row.symbols[i] == " ";
    }
}

}  // namespace

void SymbolStore::push(std::string_view text, bool left_out, double start_s, double end_s) {
    const auto ms = [](double s) { return static_cast<std::int32_t>(std::clamp(std::round(s * 1000.0), -2147483647.0, 2147483647.0)); };
    const std::size_t n = std::min<std::size_t>(text.size(), 255);  // a decoder's symbol is a few bytes ("<SK>")
    text_.append(text.substr(0, n));
    length_.push_back(static_cast<std::uint8_t>(n));
    flags_.push_back(static_cast<std::uint8_t>((left_out ? kLeftOut : 0) | (text == " " && start_s == 0.0 && end_s == 0.0 ? kUntimed : 0)));
    start_ms_.push_back(ms(start_s));
    end_ms_.push_back(ms(end_s));
}

void SymbolStore::truncate(std::size_t n) {
    if (n >= length_.size()) return;
    std::size_t at = 0;
    for (std::size_t j = 0; j < n; ++j) at += length_[j];
    text_.resize(at);
    length_.resize(n);
    flags_.resize(n);
    start_ms_.resize(n);
    end_ms_.resize(n);
}

std::size_t SymbolStore::bytes() const {
    return text_.capacity() + length_.capacity() + flags_.capacity() + sizeof(std::int32_t) * (start_ms_.capacity() + end_ms_.capacity());
}

std::string TrackRow::text_tail(std::size_t max_symbols) const {
    const std::size_t first = symbols.size() - std::min(max_symbols, symbols.size());
    std::string out;
    shown(*this, first, [&](std::string_view s, std::size_t) { out += s; });
    return out;
}

std::vector<std::string> TrackRow::shown_symbols() const {
    std::vector<std::string> out;
    shown(*this, 0, [&](std::string_view s, std::size_t) { out.emplace_back(s); });
    return out;
}

std::vector<std::pair<std::string, std::size_t>> TrackRow::shown_indexed() const {
    std::vector<std::pair<std::string, std::size_t>> out;
    shown(*this, 0, [&](std::string_view s, std::size_t i) { out.emplace_back(std::string(s), i); });
    return out;
}

std::vector<TrackRow::Timed> TrackRow::whole_shown() const {
    // One rule over the store's symbols, indexed 0 to n − 1, and then the vectors', indexed n + their own index.
    const std::size_t n = stored.size();
    std::vector<Timed> out;
    const auto add = [&](std::string_view s, std::size_t w) {
        Timed t{std::string(s), std::nullopt, std::nullopt};
        if (w < n) {
            if ((stored.flags(w) & SymbolStore::kUntimed) == 0) {
                t.start_s = stored.start_s(w);
                t.end_s = stored.end_s(w);
            }
        } else if (w != kAdded) {
            const std::size_t i = w - n;
            if (i < starts.size() && i < ends.size() && !(s == " " && starts[i] == 0.0 && ends[i] == 0.0)) {
                t.start_s = starts[i];
                t.end_s = ends[i];
            }
        }
        out.push_back(std::move(t));
    };
    Shown<decltype(add)> rule(add);
    if (call_spans.empty()) {
        stored.for_each([&](std::string_view s, std::size_t j) { rule.feed(s, (stored.flags(j) & SymbolStore::kLeftOut) != 0, j); });
        for (std::size_t i = 0; i < symbols.size(); ++i) rule.feed(symbols[i], i < left_out.size() && left_out[i], n + i);
        return out;
    }
    // The call spans over the whole row, the store's head as well as the vectors (its times to 1 ms, as call_word_edits allows), so
    // that a call in the head or across the boundary is whole in the file too.
    std::vector<std::string> texts;
    std::vector<double> st, en;
    std::vector<char> out_left;
    texts.reserve(n + symbols.size());
    stored.for_each([&](std::string_view s, std::size_t j) {
        const bool timed = (stored.flags(j) & SymbolStore::kUntimed) == 0;
        texts.emplace_back(s);
        st.push_back(timed ? stored.start_s(j) : 0.0);
        en.push_back(timed ? stored.end_s(j) : 0.0);
        out_left.push_back((stored.flags(j) & SymbolStore::kLeftOut) != 0);
    });
    for (std::size_t i = 0; i < symbols.size(); ++i) {
        texts.push_back(symbols[i]);
        st.push_back(i < starts.size() ? starts[i] : 0.0);
        en.push_back(i < ends.size() ? ends[i] : 0.0);
        out_left.push_back(i < left_out.size() && left_out[i]);
    }
    const callsign::CallWordEdits e = callsign::call_word_edits(texts, st, en, call_spans);
    bool after_space = true;
    for (std::size_t w = 0; w < texts.size(); ++w) {
        if (e.drop[w]) continue;
        if (e.space_before[w] && !after_space) rule.feed(" ", false, kAdded);
        rule.feed(texts[w], out_left[w] != 0, w);
        after_space = texts[w] == " ";
    }
    return out;
}

void TrackTable::apply(const TrackEvent& event) {
    if (event.kind == TrackEvent::Kind::Born) {
        ++opened_;
        if (plausible_only_) {
            if (TrackRow* ended = ended_at(event.track.freq_hz)) {
                // The same place: the text goes on, after a word space.
                ended->id = event.track.id;
                ended->track_ids.push_back(event.track.id);
                ended->ended_at_s.reset();
                ++ended->tracks;
                if (!ended->symbols.empty() && ended->symbols.back() != " ") {
                    ended->symbols.push_back(" ");
                    ended->heard_from.push_back(0);
                    ended->left_out.push_back(0);
                    ended->starts.push_back(0.0);
                    ended->ends.push_back(0.0);
                }
                ended->base = ended->trimmed + ended->symbols.size();
                if (std::any_of(rows_.begin(), rows_.end(), [&](const TrackRow& r) { return &r == ended; })) listed_.insert(event.track.id);
                ++structure_version_;
                return;
            }
        }
        TrackRow row;
        row.id = event.track.id;
        row.track_ids = {event.track.id};
        row.freq_hz = event.track.freq_hz;
        row.level_db = event.track.snr_db;
        row.start_s = event.track.start_time_s;
        if (plausible_only_) {
            hidden_.push_back(std::move(row));
            return;
        }
        listed_.insert(event.track.id);
        rows_.push_back(std::move(row));
        restore_order();
        ++structure_version_;
        return;
    }
    if (const auto h = std::find_if(hidden_.begin(), hidden_.end(), [&](const TrackRow& r) { return r.id == event.track.id; });
        h != hidden_.end()) {
        // Nothing plausible yet. A duplicate's or an empty one's text is of no use; another's waits a while for a track here. A copy's
        // own text (what was not heard from a neighbor) waits too: a caller's track that read its own call and then its runner is
        // retired as a copy.
        bool own_text = false;
        for (std::size_t i = 0; i < h->symbols.size() && !own_text; ++i)
            own_text = h->symbols[i] != " " && (i >= h->heard_from.size() || h->heard_from[i] == 0);
        if (h->symbols.empty() || event.end == TrackEnd::Merged || (event.end == TrackEnd::Copy && !own_text)) {
            if (keep_retired_) {
                retired_hidden_.push_back(std::move(*h));
                retired_hidden_.back().stored = SymbolStore{};  // no file holds it
            }
            hidden_.erase(h);
        } else {
            h->ended_at_s = now_s_;
        }
        return;
    }
    const auto it = std::find_if(rows_.begin(), rows_.end(), [&](const TrackRow& r) { return r.id == event.track.id; });
    if (it == rows_.end()) return;
    if (it->symbols.empty()) {
        if (keep_retired_) retired_.push_back(std::move(*it));
        rows_.erase(it);
        ++structure_version_;
        return;
    }
    ++it->revision;
    it->ended_at_s = now_s_;
}

void TrackTable::apply(const DecodedTextEvent& event) {
    TrackRow* row = find(event.track_id);
    if (row == nullptr) return;
    ++row->revision;
    const std::size_t n0 = row->symbols.size();
    std::size_t first_changed = n0;
    row->heard_from.resize(n0, 0);
    row->left_out.resize(n0, 0);
    row->starts.resize(n0, 0.0);
    row->ends.resize(n0, 0.0);
    double latest_s = -1e300;
    const auto push = [&](const DecodedSymbol& c) {
        row->symbols.push_back(c.text);
        row->heard_from.push_back(c.heard_from);
        row->starts.push_back(c.start_s);
        row->ends.push_back(c.end_s);
        latest_s = std::max(latest_s, c.end_s);
        row->left_out.push_back(0);  // decided below (refresh)
    };
    for (const DecodedSymbol& c : event.chars) push(c);
    for (const TextCorrection& k : event.corrections) {
        // A correction reaching into what has been trimmed keeps what comes before it: the store's symbols before the corrected one,
        // and the vectors then start at it (the decoder's corrected text begins there), so that the next correction lands where the
        // decoder means it.
        const std::size_t from = row->base + k.from_index;
        if (from < row->trimmed) {
            const std::size_t dropped = row->dropped();
            row->stored.truncate(from > dropped ? from - dropped : 0);
            row->trimmed = from;
        }
        row->symbols.resize(std::min(from > row->trimmed ? from - row->trimmed : 0, row->symbols.size()));
        first_changed = std::min(first_changed, row->symbols.size());
        row->heard_from.resize(row->symbols.size());
        row->left_out.resize(row->symbols.size());
        row->starts.resize(row->symbols.size());
        row->ends.resize(row->symbols.size());
        for (const DecodedSymbol& c : k.chars) push(c);
    }
    // A step at a time, so that a row at its limit does not move all its symbols for each new one.
    if (row->symbols.size() >= kMaxRowSymbols + kTrimStep) {
        const auto step = static_cast<std::ptrdiff_t>(kTrimStep);
        // Kept, or dropped with the store, which must end where the vectors start.
        if (keep_whole_)
            for (std::size_t i = 0; i < kTrimStep; ++i) row->stored.push(row->symbols[i], row->left_out[i] != 0, row->starts[i], row->ends[i]);
        else
            row->stored = SymbolStore{};
        row->symbols.erase(row->symbols.begin(), row->symbols.begin() + step);
        row->heard_from.erase(row->heard_from.begin(), row->heard_from.begin() + step);
        row->left_out.erase(row->left_out.begin(), row->left_out.begin() + step);
        row->starts.erase(row->starts.begin(), row->starts.begin() + step);
        row->ends.erase(row->ends.begin(), row->ends.begin() + step);
        row->trimmed += kTrimStep;
        first_changed = first_changed > kTrimStep ? first_changed - kTrimStep : 0;
    }
    if (event.wpm > 0) row->wpm = event.wpm;
    const bool moved = row->freq_hz != event.freq_hz;
    row->freq_hz = event.freq_hz;
    // Left out where the neighbor's own listed row shows the same stretch: the text is then shown there, and only there.
    refresh(*row, first_changed);
    // What its neighbors heard of this track before its own symbols came is left out now, where they match.
    if (latest_s > -1e300 && listed_.count(event.track_id) != 0) leave_out_heard({event.track_id}, event.freq_hz, latest_s - kRecheckS);
    if (const auto h = std::find_if(hidden_.begin(), hidden_.end(), [&](const TrackRow& r) { return r.id == event.track_id; });
        h != hidden_.end()) {
        // Its text has come to read as plausible: it joins the list.
        if (text_evidence(h->shown_symbols()).plausible()) {
            const std::vector<std::uint32_t> ids = h->track_ids;
            rows_.push_back(std::move(*h));
            hidden_.erase(h);
            restore_order();
            ++structure_version_;
            now_listed(ids);
        }
        return;
    }
    if (moved && !std::is_sorted(rows_.begin(), rows_.end(), lower)) {
        restore_order();
        ++structure_version_;
    }
}

void TrackTable::now_listed(const std::vector<std::uint32_t>& ids) {
    listed_.insert(ids.begin(), ids.end());
    // What other rows heard from these tracks is shown on their row now, not on theirs.
    leave_out_heard(ids, std::nullopt, -1e300);
}

void TrackTable::leave_out_heard(const std::vector<std::uint32_t>& ids, std::optional<double> near_hz, double since_s) {
    const auto pass = [&](TrackRow& r) {
        if (near_hz && std::abs(r.freq_hz - *near_hz) > kRecheckHz) return;
        // From the oldest symbol the recheck reaches; only rows that heard from these tracks there.
        const std::size_t n = std::min({r.symbols.size(), r.heard_from.size(), r.ends.size()});
        std::size_t from = n;
        bool heard = false;
        while (from > 0 && (r.ends[from - 1] >= since_s || r.symbols[from - 1] == " ")) {
            --from;
            heard = heard || std::find(ids.begin(), ids.end(), r.heard_from[from]) != ids.end();
        }
        if (heard) refresh(r, from);
    };
    for (TrackRow& r : rows_) pass(r);
    for (TrackRow& r : hidden_) pass(r);
}

void TrackTable::refresh(TrackRow& r, std::size_t from) {
    const std::size_t n = std::min({r.symbols.size(), r.heard_from.size(), r.left_out.size(), r.starts.size(), r.ends.size()});
    if (from > n) from = n;
    const auto heard = [&](std::size_t i) { return r.heard_from[i] != 0 && r.symbols[i] != " "; };
    while (from > 0 && from < n && heard(from - 1)) --from;  // back to the start of the stretch
    bool changed = false;
    const auto set = [&](std::size_t i, char v) {
        if (r.left_out[i] != v) {
            r.left_out[i] = v;
            changed = true;
        }
    };
    for (std::size_t i = from; i < n;) {
        if (!heard(i)) {
            set(i, 0);
            ++i;
            continue;
        }
        // A stretch of symbols heard from neighbors, between word spaces or the track's own: left out whole, or not at all, so that a
        // reading of it the neighbor's row does not hold whole stays readable here.
        std::size_t j = i;
        bool all = true;
        bool gone = false;  // a source whose row has left the list: what was decided stays
        for (; j < n && heard(j); ++j) {
            all = all && shown_by(r.heard_from[j], r.symbols[j], r.starts[j], r.ends[j]);
            gone = gone || listed_.count(r.heard_from[j]) == 0;
        }
        if (gone && r.left_out[i]) {
            i = j;
            continue;
        }
        for (std::size_t k = i; k < j; ++k) set(k, all ? 1 : 0);
        i = j;
    }
    if (changed) ++r.revision;
}
bool TrackTable::shown_by(std::uint32_t source, const std::string& text, double start_s, double end_s) const {
    if (listed_.count(source) == 0) return false;
    for (const TrackRow& r : rows_) {
        if (std::find(r.track_ids.begin(), r.track_ids.end(), source) == r.track_ids.end()) continue;
        const std::size_t n = std::min({r.symbols.size(), r.starts.size(), r.ends.size()});
        for (std::size_t i = n; i-- > 0;) {
            if (r.symbols[i] == " ") continue;
            if (r.ends[i] < start_s - kTwinS) break;  // a row's symbols come in the order of their times
            // The neighbor's own symbol, not one it heard from yet another and leaves out.
            if (r.symbols[i] == text && std::abs(r.starts[i] - start_s) <= kTwinS && std::abs(r.ends[i] - end_s) <= kTwinS)
                return !(i < r.left_out.size() && r.left_out[i]);
        }
        return false;
    }
    return false;
}
void TrackTable::advance(double now_s) {
    now_s_ = now_s;
    const auto expired = [&](const TrackRow& r) { return r.ended_at_s && now_s_ - *r.ended_at_s > kRetainEndedS; };
    if (keep_retired_) {
        for (TrackRow& r : hidden_) {
            if (expired(r)) {
                retired_hidden_.push_back(r);
                retired_hidden_.back().stored = SymbolStore{};  // no file holds it
            }
        }
    }
    std::erase_if(hidden_, expired);
    if (std::none_of(rows_.begin(), rows_.end(), expired)) return;
    if (keep_retired_) {
        for (TrackRow& r : rows_) {
            if (expired(r)) retired_.push_back(r);
        }
    }
    // A row that leaves takes its tracks out of listed_, which then holds no more than the list does; what other rows left out as
    // theirs stays left out (refresh).
    for (const TrackRow& r : rows_)
        if (expired(r))
            for (const std::uint32_t id : r.track_ids) listed_.erase(id);
    std::erase_if(rows_, expired);
    ++structure_version_;
}

TrackRow* TrackTable::find(std::uint32_t id) {
    for (TrackRow& r : rows_)
        if (r.id == id) return &r;
    for (TrackRow& r : hidden_)
        if (r.id == id) return &r;
    return nullptr;
}

TrackRow* TrackTable::ended_at(double freq_hz) {
    const auto near = [&](const TrackRow& r) { return r.ended_at_s && std::abs(r.freq_hz - freq_hz) < kSamePlaceHz; };
    for (TrackRow& r : rows_)
        if (near(r)) return &r;
    for (TrackRow& r : hidden_)
        if (near(r)) return &r;
    return nullptr;
}

void TrackTable::end_of_stream() {
    for (TrackRow& r : rows_) {
        if (r.live()) {
            r.ended_at_s = now_s_;
            ++r.revision;
        }
    }
    for (TrackRow& r : hidden_) {
        if (r.live()) r.ended_at_s = now_s_;
    }
}

std::size_t TrackTable::live_count() const {
    const auto live = [](const TrackRow& r) { return r.live(); };
    return static_cast<std::size_t>(std::count_if(rows_.begin(), rows_.end(), live) + std::count_if(hidden_.begin(), hidden_.end(), live));
}

std::optional<std::size_t> TrackTable::row_of(std::uint32_t id) const {
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        if (rows_[i].id == id) return i;
    }
    return std::nullopt;
}

void TrackTable::restore_order() { std::sort(rows_.begin(), rows_.end(), lower); }

const callsign::CallWordEdits* TrackRow::call_edits(std::size_t from) const {
    if (call_spans.empty()) return nullptr;
    from = std::min(from, symbols.size());
    if (edits_revision != revision || edits_size != symbols.size() || edits_from != from) {
        // A call shown at the tail's first symbols may begin a little before it: 64 symbols of context (heuristic, past the longest
        // call and its spaces). Only the spans that end at or after that context's first timed symbol, found by bisection.
        const std::size_t lo = from > 64 ? from - 64 : 0;
        double t_lo = 0.0;
        for (std::size_t i = lo; i < symbols.size(); ++i)
            if (starts[i] > 0.0 || ends[i] > 0.0) {
                t_lo = starts[i];
                break;
            }
        const auto first = std::lower_bound(call_spans.begin(), call_spans.end(), t_lo - 1.0,
                                            [](const callsign::CallSpan& s, double t) { return s.end_s < t; });
        const std::span<const callsign::CallSpan> reaching(call_spans.data() + (first - call_spans.begin()), static_cast<std::size_t>(call_spans.end() - first));
        const std::size_t n = symbols.size() - lo;
        const callsign::CallWordEdits sub = callsign::call_word_edits(std::span<const std::string>(symbols).subspan(lo, n),
                                                                      std::span<const double>(starts).subspan(lo, n),
                                                                      std::span<const double>(ends).subspan(lo, n), reaching);
        // Indexed from `from`.
        edits.drop.assign(sub.drop.begin() + static_cast<std::ptrdiff_t>(from - lo), sub.drop.end());
        edits.space_before.assign(sub.space_before.begin() + static_cast<std::ptrdiff_t>(from - lo), sub.space_before.end());
        edits.applied = sub.applied;
        edits.skipped = sub.skipped;
        edits_revision = revision;
        edits_size = symbols.size();
        edits_from = from;
    }
    return &edits;
}

void TrackTable::set_call_spans_of(std::uint32_t track_id, double from_s, std::vector<callsign::CallSpan> spans) {
    // The row holding the track: listed or hidden (live or lately ended), else the latest retired one (kept for --report and
    // --decoded). Its spans of other tracks stay, and this track's that end before from_s (the stage let them go); its revision moves,
    // so the list repaints it once.
    const auto holds = [&](const TrackRow& r) { return std::find(r.track_ids.begin(), r.track_ids.end(), track_id) != r.track_ids.end(); };
    TrackRow* row = nullptr;
    for (std::vector<TrackRow>* rows : {&rows_, &hidden_})
        for (TrackRow& r : *rows)
            if (row == nullptr && holds(r)) row = &r;
    if (row == nullptr) {
        // The retired rows, indexed by track as they came (a later row of the same track wins); the work goes with the new rows.
        for (; retired_indexed_ < retired_.size(); ++retired_indexed_)
            for (const std::uint32_t id : retired_[retired_indexed_].track_ids) retired_at_[id] = {0, retired_indexed_};
        for (; retired_hidden_indexed_ < retired_hidden_.size(); ++retired_hidden_indexed_)
            for (const std::uint32_t id : retired_hidden_[retired_hidden_indexed_].track_ids) retired_at_[id] = {1, retired_hidden_indexed_};
        if (const auto at = retired_at_.find(track_id); at != retired_at_.end())
            row = at->second.first == 0 ? &retired_[at->second.second] : &retired_hidden_[at->second.second];
    }
    if (row == nullptr) return;
    std::erase_if(row->call_spans, [&](const callsign::CallSpan& s) { return s.track_id == track_id && s.end_s >= from_s; });
    for (callsign::CallSpan& s : spans) row->call_spans.push_back(std::move(s));
    std::stable_sort(row->call_spans.begin(), row->call_spans.end(),
                     [](const callsign::CallSpan& a, const callsign::CallSpan& b) { return a.end_s < b.end_s; });
    ++row->revision;
}

}  // namespace kz4ap::app
