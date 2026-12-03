// The model behind the track list, free of Qt: what the engine's track and text events add up to. One thread only (the
// GUI's). Rows are kept in order of frequency; a track that dies stays, marked as ended, for a while so its text can
// still be read. A table that keeps to plausible text (set_plausible_only) lists a track only once its text has read as
// plausible (text_evidence, track_evidence.hpp), and a new track at the place of a recently ended one goes on with its text.
#pragma once

#include "kz4ap/callsign.hpp"
#include "kz4ap/event_bus.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace kz4ap::app {

// The symbols a row has moved out of its head when its table keeps whole rows (TrackTable::set_keep_whole), kept compactly for the
// --decoded file only: per symbol its text's bytes, a byte of length, a byte of flags and two times of 4 bytes, about 11 bytes for a
// symbol of one character against the row's 53 (a std::string of 32, heard_from 4, left_out 1, two doubles 16). In order of the row's
// symbols; the times rounded to 1 ms, as the file writes them (stream times within ±24.8 days: an int32 of ms).
class SymbolStore {
public:
    static constexpr std::uint8_t kLeftOut = 1;  // the row left it out (TrackRow::left_out) when it was stored
    static constexpr std::uint8_t kUntimed = 2;  // a word space the table put in, stored with start and end both 0.0: none in the file

    void push(std::string_view text, bool left_out, double start_s, double end_s);
    // Keeps the first n symbols (a correction reaching into the store).
    void truncate(std::size_t n);
    std::size_t size() const { return length_.size(); }
    bool empty() const { return length_.empty(); }
    // Calls f(text, j) for each symbol j in order.
    template <typename F>
    void for_each(F f) const {
        std::size_t at = 0;
        for (std::size_t j = 0; j < length_.size(); ++j) {
            f(std::string_view(text_).substr(at, length_[j]), j);
            at += length_[j];
        }
    }
    std::uint8_t flags(std::size_t j) const { return flags_[j]; }
    // Symbol j's start and end, s of stream, to 1 ms.
    double start_s(std::size_t j) const { return start_ms_[j] / 1000.0; }
    double end_s(std::size_t j) const { return end_ms_[j] / 1000.0; }
    // The heap it holds, bytes, by capacity.
    std::size_t bytes() const;

private:
    std::string text_;  // the symbols' texts, concatenated
    std::vector<std::uint8_t> length_, flags_;
    std::vector<std::int32_t> start_ms_, end_ms_;
};

struct TrackRow {
    std::uint32_t id = 0;
    double freq_hz = 0;               // Hz from the span's center, as last reported
    float wpm = 0;                    // the latest nonzero speed sent with the text, WPM (segmental: its last 16 letters',
                                      // SegmentalDecoder::text_wpm); 0 until there is one, and for a decoder that gives none
    float level_db = 0;               // Track::snr_db at birth: dB above the noise floor, per FFT bin
    double start_s = 0;               // stream time the signal was first seen, s
    std::optional<double> ended_at_s; // stream time the track died or the stream ended, s; none while live
    std::vector<std::string> symbols; // the decoder's character list, with its corrections applied
    // For each symbol, the neighbor's track whose keying it is (DecodedSymbol::heard_from), or 0 for the track's own; whether the row
    // leaves it out (1): a stretch of such symbols goes whole once the neighbors' listed rows hold every symbol of it at the same times
    // (TrackTable::kTwinS, refresh), so that the text is shown there and only there; and the symbol's start and end, s of stream.
    std::vector<std::uint32_t> heard_from;
    std::vector<char> left_out;
    std::vector<double> starts, ends;
    std::vector<std::uint32_t> track_ids;  // the tracks whose text this row holds, in order (id is the last)
    std::size_t base = 0;             // symbols from the tracks at this place before this one: its corrections start after them;
                                      // counted from the row's first symbol, trimmed or not
    std::size_t trimmed = 0;          // symbols out of the vectors above from the front (TrackTable::kMaxRowSymbols): the latest of them
                                      // in `stored` when the table keeps whole rows, the rest dropped
    SymbolStore stored;               // the symbols just before the vectors' first, in order: the row's head (set_keep_whole)
    std::uint32_t tracks = 1;         // tracks this row's text has come from
    std::uint64_t revision = 0;       // moves whenever what the row shows may have changed: what a list repaints by
    // Where the call stage read calls it reports, on this row's tracks (TrackTable::set_call_spans_of): the row shows each as that
    // call, one whole word (callsign::call_word_edits; the owner, 2026-12-02: a reported call must be found in the text). Empty when no
    // call stage runs.
    std::vector<callsign::CallSpan> call_spans;
    // Those edits over the vectors from symbol `from` on (indexed from `from`), or nullptr without spans: worked out from a little
    // before `from` with the spans that reach it (call_spans is kept in order of end), once per revision, size and `from`, and kept, so
    // that a repaint of the row's tail costs as the tail, not as the row or its age.
    const callsign::CallWordEdits* call_edits(std::size_t from) const;
    mutable std::uint64_t edits_revision = static_cast<std::uint64_t>(-1);
    mutable std::size_t edits_size = static_cast<std::size_t>(-1), edits_from = 0;
    mutable callsign::CallWordEdits edits;

    bool live() const { return !ended_at_s; }
    // The text among its last max_symbols symbols, concatenated ("<SK>" is one symbol, " " a word space), but what it leaves out
    // (left_out), one word space in place of each such stretch.
    std::string text_tail(std::size_t max_symbols) const;
    std::string text() const { return text_tail(symbols.size()); }
    // The symbols it shows, as text_tail does.
    std::vector<std::string> shown_symbols() const;
    // The same, each with its index in symbols (and so in starts and ends), or kAdded for the word space put in place of a
    // left-out stretch, which has no index.
    static constexpr std::size_t kAdded = static_cast<std::size_t>(-1);
    std::vector<std::pair<std::string, std::size_t>> shown_indexed() const;
    // What the row shows from its very first symbol, the store's and then the vectors', by the rule of text_tail as if no symbol had
    // left the vectors: each with its start and end, s of stream, or none for a word space the table puts in (in place of a left-out
    // stretch, or stored with start and end both 0.0 between two tracks at one place). The store's times are to 1 ms. For --decoded.
    struct Timed {
        std::string text;
        std::optional<double> start_s, end_s;
    };
    std::vector<Timed> whole_shown() const;
    // Symbols out of the vectors and not in the store: lost to every reader.
    std::size_t dropped() const { return trimmed - stored.size(); }
};

class TrackTable {
public:
    // How long an ended track with text stays listed, s of stream. Heuristic. An ended track that never produced text
    // leaves at once: it was a false track or a carrier, and there is nothing to read.
    static constexpr double kRetainEndedS = 60.0;
    // Within this of an ended row's frequency, Hz, a new track goes on with that row. The segmental path's distance between tracks
    // (DetectorConfig::attribution_distance_hz, apply_path_defaults): closer than that they could be one station.
    static constexpr double kSamePlaceHz = 30.0;
    // A row keeps at most about this many symbols, its latest; the list shows 400 at most. Heuristic: at 30 WPM, about 2.5 symbols/s,
    // 27 min of text in about 210 kB (53 bytes a symbol). The report then holds a long row's end only; the --decoded file holds it
    // whole when the table keeps whole rows (set_keep_whole: the symbols that leave go to the row's store).
    static constexpr std::size_t kMaxRowSymbols = 4000;
    // A neighbor's row shows a symbol a row heard from it when it holds one of the same text whose start and end each lie within this,
    // s: two decoders behind like filters read one keying's character at the same times (the duplicate rule's 25 ms, about half a dot
    // at 25 WPM; heuristic, docs/signal-processing.md A.11).
    static constexpr double kTwinS = 0.025;
    // When a track's text comes, the symbols its neighbors heard from it within this of its newest one, s, and within this many Hz of
    // it, are looked at again (heuristic: past the decoders' corrections' reach of 20 s; the stage's 300 Hz).
    static constexpr double kRecheckS = 30.0;
    static constexpr double kRecheckHz = 300.0;

    void apply(const TrackEvent& event);
    // Appends the event's characters, then applies its corrections in order, clipping from_index to the list's length
    // (the consumer's rule, decoder.hpp). An event for an unknown track is ignored.
    void apply(const DecodedTextEvent& event);
    // Its retention runs on advance(); nothing here reads the clock in the events' order.
    void apply(const StreamClock&) {}
    // One track's reported calls' spans now (callsign::CallSearch::take_span_changes, which gives only the tracks that changed): the row
    // holding the track shows them as the calls read, one whole word each, its earlier text included; a track no row holds is let be.
    // Text already written elsewhere stays as written.
    // from_s: the spans given are all the track's that end at or after it (callsign::CallSearch::SpanChange): the row's older ones stay.
    void set_call_spans_of(std::uint32_t track_id, double from_s, std::vector<callsign::CallSpan> spans);
    // The stream's clock, s: removes ended tracks past their retention.
    void advance(double now_s);
    // The stream ended: every track that is still live ends now. Nothing leaves.
    void end_of_stream();

    const std::vector<TrackRow>& rows() const { return rows_; }
    std::size_t live_count() const;
    // Row index of a track, if it is listed.
    std::optional<std::size_t> row_of(std::uint32_t id) const;
    // Changes whenever rows are added, removed or reordered: a view must then redo its layout, otherwise only redraw.
    std::uint64_t structure_version() const { return structure_version_; }

    // Keep tracks that leave the list in retired() (for the run's report). Off by default: a long live run would grow
    // without bound.
    void set_keep_retired(bool keep) { keep_retired_ = keep; }
    const std::vector<TrackRow>& retired() const { return retired_; }
    // Keep the symbols a row trims from its head in its store (TrackRow::stored), for the --decoded file. Off by default: the list and
    // the report read only the vectors, and nothing else needs them. A row's vectors, and so what the list, the report and the pane
    // show, are the same either way. A correction reaching into the store keeps its symbols before the corrected one (the decoder
    // compares its whole text at a channel's end and when its leading stream changes, so a correction can reach any depth); a hidden
    // row that retires (retired_hidden) leaves its store behind, since no file holds it.
    void set_keep_whole(bool keep) { keep_whole_ = keep; }
    bool keep_whole() const { return keep_whole_; }
    // Which of retired() were ever listed: the others read nothing plausible, and hidden() holds those still waiting.
    const std::vector<TrackRow>& retired_hidden() const { return retired_hidden_; }
    const std::vector<TrackRow>& hidden() const { return hidden_; }
    // The list as above; off by default (every track listed from its birth).
    void set_plausible_only(bool on) { plausible_only_ = on; }
    // Tracks born so far.
    std::uint64_t opened() const { return opened_; }

private:
    static constexpr std::size_t kTrimStep = 256;  // symbols
    void restore_order();
    TrackRow* find(std::uint32_t id);
    // An ended row at this place to go on with, listed or hidden.
    TrackRow* ended_at(double freq_hz);
    // These tracks' rows are listed now: what other rows heard from them is left out there.
    void now_listed(const std::vector<std::uint32_t>& ids);
    // Leaves out what rows (within kRecheckHz of near_hz, if given) heard from these tracks after since_s, where shown_by.
    void leave_out_heard(const std::vector<std::uint32_t>& ids, std::optional<double> near_hz, double since_s);
    // Decides left_out from symbol `from` on (back to the start of a stretch heard from neighbors): a stretch is left out whole when
    // every symbol of it is shown_by its neighbor, else not at all.
    void refresh(TrackRow& r, std::size_t from);
    // Whether the listed row of track `source` holds this symbol (kTwinS).
    bool shown_by(std::uint32_t source, const std::string& text, double start_s, double end_s) const;
    std::unordered_set<std::uint32_t> listed_;  // the tracks of the rows listed now (a row leaving takes its own out)
public:
    // How many tracks listed_ holds (tests: it does not grow with the run).
    std::size_t listed_tracks() const { return listed_.size(); }
private:

    std::vector<TrackRow> rows_;
    std::vector<TrackRow> hidden_;  // tracks whose text has not read as plausible, live or ended (plausible_only_)
    std::vector<TrackRow> retired_;
    std::vector<TrackRow> retired_hidden_;
    // The retired rows by track (set_call_spans_of), indexed as they come: retired rows are only ever appended.
    std::unordered_map<std::uint32_t, std::pair<int, std::size_t>> retired_at_;
    std::size_t retired_indexed_ = 0, retired_hidden_indexed_ = 0;
    bool keep_retired_ = false;
    bool keep_whole_ = false;
    bool plausible_only_ = false;
    std::uint64_t opened_ = 0;
    double now_s_ = 0;
    std::uint64_t structure_version_ = 0;
};

}  // namespace kz4ap::app
