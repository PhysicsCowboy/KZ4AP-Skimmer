// The one-signal pane's rule, free of Qt: which signal it follows through the track table, and the text it shows. The pane follows the
// row that holds the chosen track. A table that keeps to plausible text already goes on in the same row when a new track starts within
// TrackTable::kSamePlaceHz of an ended one (TrackTable::apply), so the row's tracks change under the same row. Every other table lists
// the new track as a row of its own: then, once the followed row has ended, the pane moves on to a live row whose first track was born
// after the followed signal's newest and which started once that signal had fallen silent (kSuccessorOverlapS), within kSamePlaceHz of
// its last frequency, the nearest if several, and keeps the text it had before that row's.
#pragma once

#include "track_table.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace kz4ap::app {

// The listed row nearest to freq_hz, Hz from the span's center, within max_hz: a live one if any is that near, else an ended one. For a
// click on a call (CallRow::freq_hz) or the transport's follow=KHZ.
std::optional<std::uint32_t> row_near(const TrackTable& table, double freq_hz, double max_hz);
// The live listed row nearest to freq_hz within max_hz; none if no live row is that near (an ended one is not taken). For the plain
// decoder's pane at the pitch (plain_decoder.hpp) and a wait at a
// click on the waterfall (SignalFollow::wait_at): the station clicked is live.
std::optional<std::uint32_t> live_row_near(const TrackTable& table, double freq_hz, double max_hz);
// The reach of a click on the waterfall's picture, Hz: TrackTable::kSamePlaceHz, or one pixel of the picture at its zoom (pixel_hz,
// Hz) if that is wider: a click on a trace's pixel lands up to half a pixel from its frequency, so at a coarse zoom 30 Hz alone would
// often miss it (a pixel is about 108 Hz at 192 kHz on a plot about 1 780 pixels wide). Heuristic, decided in early-click-1's review
// (decision log, 2026-12-08).
double click_reach_hz(double pixel_hz);

class SignalFollow {
public:
    // The text kept from rows followed before the current one, bytes at most (heuristic: about 20 min at 30 WPM); its oldest part goes.
    static constexpr std::size_t kMaxEarlierBytes = 16384;
    // A successor row must have started (TrackRow::start_s) no earlier than this before the followed signal was last heard (its latest
    // symbol's end), s. Heuristic: the engine's replay, 2 s (EngineConfig::replay_s), lets a new track's text begin up to that much
    // before its birth, so one station's old and new tracks can overlap by about that; a neighbor keyed alongside it overlaps by more.
    // The followed row's end (TrackRow::ended_at_s) is not used: a track is retired seconds to tens of seconds after its station
    // stops (the judge's quiet tests), and a new track of that station is often born before.
    static constexpr double kSuccessorOverlapS = 2.0;

    // Follows the row holding this track from now on, forgetting the signal followed before. False if no listed row holds it: then what
    // was followed stays as it was.
    bool follow(const TrackTable& table, std::uint32_t track_id);
    // The same, but the text shown so far stays, followed by the new row's (a turnover in a QSO, as the plain decoder's automatic pane
    // takes it): the new row adds only its symbols that ended after the signal followed so far was last heard (and after the last it
    // gave before, by its first track), so that a stretch the pane has shown is not shown again from another row. Not active: as
    // follow().
    bool follow_on(const TrackTable& table, std::uint32_t track_id);
    void clear();
    // Waits for a signal at freq_hz, Hz from the span's center (a click on the waterfall where no marker is near: a station's track is
    // listed only seconds after it starts, once its text reads as plausible): forgets what was followed and follows nothing, and
    // update() then follows the live row live_row_near() finds within reach_hz (at least TrackTable::kSamePlaceHz; click_reach_hz), the
    // nearest, at the first update that finds one (one already listed is taken at the next). follow(), follow_on() and clear() end
    // the wait.
    void wait_at(double freq_hz, double reach_hz = TrackTable::kSamePlaceHz);
    // The frequency waited at, Hz from the span's center, while waiting.
    std::optional<double> waiting_hz() const { return waiting_hz_; }
    // How far from it a row is taken, Hz, while waiting.
    double waiting_reach_hz() const { return waiting_reach_hz_; }
    bool active() const { return key_.has_value(); }
    // Whether this is the followed row (it holds the followed track): a selection restored after the list's layout changed.
    bool is_row(const TrackRow& row) const;

    // Looks the signal up again, after the table took new events: moves on to a successor row as above. True if what the pane shows
    // may have changed (text, frequency, speed, live or ended, or the row).
    bool update(const TrackTable& table);

    // The followed row's id now (TrackRow::id), while it is listed; none once it has left the table.
    std::optional<std::uint32_t> row_id() const { return listed_ ? key_ : std::nullopt; }
    // What the pane shows: the text of the rows followed before, then the current row's; the last frequency, Hz from the span's center;
    // the last speed, WPM (0 for none yet); whether it is live; and how many rows it has followed.
    std::string text() const;
    double freq_hz() const { return freq_hz_; }
    float wpm() const { return wpm_; }
    bool live() const { return live_; }
    std::size_t rows_followed() const { return rows_followed_; }
    // When the followed signal was last heard: its latest symbol's end, s of stream (else its start); -1e300 when none.
    double last_heard_s() const { return last_heard_s_; }

private:
    const TrackRow* find(const TrackTable& table) const;
    void take(const TrackRow& row);
    void carry_current();

    std::optional<double> waiting_hz_;  // wait_at's frequency, Hz from the span's center, until a row is found near it
    double waiting_reach_hz_ = TrackTable::kSamePlaceHz;  // Hz
    std::optional<std::uint32_t> key_;  // a track of the followed row, the newest known
    std::uint32_t newest_track_ = 0;    // the newest track id the followed signal has had
    double last_heard_s_ = -1e300;      // s of stream: its latest symbol's end, or its start before any
    bool listed_ = false;
    std::string earlier_;
    std::string current_;
    double freq_hz_ = 0;
    float wpm_ = 0;
    bool live_ = false;
    std::uint64_t revision_ = 0;
    std::size_t rows_followed_ = 0;
    // follow_on: for each row left (by its first track id), the end of the last of its symbols the earlier text holds, s of stream.
    std::vector<std::pair<std::uint32_t, double>> given_;
    std::uint32_t first_track_ = 0;     // the followed row's first track id
    double given_until_s_ = -1e300;     // its symbols ending at or before this were given before (given_)
    double row_last_end_s_ = -1e300;    // the latest end of the followed row's symbols
};

}  // namespace kz4ap::app
