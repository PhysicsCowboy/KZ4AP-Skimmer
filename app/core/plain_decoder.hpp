// The plain decoder's window (app/src/plain_window.hpp), free of Qt: the passband's part of the waterfall, and which signals its few
// text panes follow. The owner (2026-11-19): "far more spartan and would focus only on decoding one or a very small number of
// signals", on receiver audio. docs/user-guide.md, "The plain decoder"; docs/decision-log.md has the reasons for the heuristics.
#pragma once

#include "signal_follow.hpp"
#include "track_table.hpp"
#include "waterfall.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace kz4ap::app {

// Text panes at most: the owner's "one or a very small number". Heuristic.
inline constexpr int kMaxPlainPanes = 3;
// The first pane, on automatic, follows the live signal nearest the pitch within this, Hz: half of a 500 Hz CW filter's width, so a
// station the operator has tuned into his receiver's CW filter is taken. Heuristic.
inline constexpr double kNearPitchHz = 250.0;
// It moves to another signal only when that one is nearer the pitch by more than this, Hz, so two stations near the pitch do not
// make it swap at each wobble of their frequencies; a retuned radio moves it at once. Heuristic.
inline constexpr double kSwitchMarginHz = 50.0;
// A turnover: the automatic pane goes on with another live signal within kNearPitchHz once that one has sent this many characters
// (symbols other than word spaces, and its own: not a neighbor's, DecodedSymbol::heard_from) that started after the followed signal
// was last heard, keeping the text shown so far
// (SignalFollow::follow_on): the other station of a QSO, a few Hz off, answering. Heuristic: a stray character or two that a channel
// makes of its neighbor's keying or of noise does not move it; four is a call's worth.
inline constexpr std::size_t kTurnoverChars = 4;
// A turnover's reach from the followed signal, Hz: the other station of a QSO is a few Hz to tens of Hz off (zero-beating by ear
// leaves a few to tens of Hz; the generated set's 0-50 Hz); a station farther off is another conversation, whose text the pane must
// not splice in, and an automatic move to it starts the pane afresh. Heuristic.
inline constexpr double kTurnoverHz = 60.0;
// The waterfall shows the passband and this much beyond each edge, Hz. Heuristic: the edges' roll-off in view.
inline constexpr double kPassbandMarginHz = 100.0;

// The live listed row nearest freq_hz (Hz from the span's center) within reach_hz; none if none is.
std::optional<std::uint32_t> live_row_near(const TrackTable& table, double freq_hz, double reach_hz);

// What the automatic pane should follow now, given what it follows: the live row nearest the pitch (pitch_hz, Hz from the span's
// center: the pitch, negated on the lower sideband) within kNearPitchHz, unless the followed signal is live, within that reach and no
// more than kSwitchMarginHz farther from the pitch than it. None: go on as it is.
std::optional<std::uint32_t> auto_pick(const TrackTable& table, const SignalFollow& follow, double pitch_hz);
// A turnover (kTurnoverChars): the live row within kNearPitchHz of the pitch and within kTurnoverHz of the followed signal, other than
// the followed one, with kTurnoverChars or more
// characters that started after the followed signal was last heard, the one whose latest symbol ended last if several. None while
// nothing is followed.
std::optional<std::uint32_t> turnover_pick(const TrackTable& table, const SignalFollow& follow, double pitch_hz);

// The passband's part of a waterfall row (the plain decoder's waterfall; the skimmer's on receiver audio), in audio frequency rising
// left to right on either sideband: column j is the bin of audio frequency (first_audio_bin + j) x bin_hz, which is the engine's bin N/2 + sign x (first_audio_bin + j), sign -1 on the lower
// sideband (whose analytic signal is conjugated). A WaterfallWidget started at columns x bin_hz samples/s and `columns` bins
// draws it; its frequency h (Hz, as the widget counts from its center) stands for the audio frequency h + center_audio_hz.
struct PassbandView {
    int fft_size = 2048;
    double bin_hz = 23.4375;
    int first_audio_bin = 0;
    int columns = 0;
    bool lower_sideband = false;
    double center_audio_hz = 0.0;  // (first_audio_bin + columns / 2) x bin_hz

    // The audio frequency of an engine frequency (Hz from the span's center), and the widget's frequency for it.
    double audio_hz(double engine_hz) const { return lower_sideband ? -engine_hz : engine_hz; }
    double widget_hz(double engine_hz) const { return audio_hz(engine_hz) - center_audio_hz; }
    // The engine frequency (Hz from the span's center) the widget's frequency stands for: widget_hz's inverse.
    double engine_hz(double widget_hz) const { return lower_sideband ? -(widget_hz + center_audio_hz) : widget_hz + center_audio_hz; }
    // The row cut to the view (a row of fft_size columns, as the feed gives it at 48 kHz); a row of another size gives an empty row.
    WaterfallRow cut(const WaterfallRow& row) const;
};
// The view of [lo_hz - kPassbandMarginHz, hi_hz + kPassbandMarginHz] of the audio (Hz), clipped to floor_hz and to the span. The
// skimmer's window takes the engine's passband in the engine's order instead (lower_sideband false, negative frequencies on the lower
// sideband, floor_hz -sample_rate / 2), so that RF rises to the right on either sideband.
PassbandView passband_view(int sample_rate, int fft_size, double lo_hz, double hi_hz, bool lower_sideband, double floor_hz = 0.0);

// How far a pane's text lags the audio heard (the user guide's figure; the plain decoder's --report): at each refresh of the pane,
// each symbol of its followed row that is new since the last refresh (its end later than any seen before; not a word space, not left
// out) gives lag = heard_s - its end, s, heard_s the stream time being heard then. A row newly followed gives nothing at its first
// refresh (its symbols were decoded before it was followed).
class TextLagMeter {
public:
    // row: the pane's followed row now, or nullptr.
    void observe(const TrackRow* row, double heard_s);
    std::size_t count() const { return lags_.size(); }
    // The q-quantile of the lags, s (the nearest rank); none before any.
    std::optional<double> quantile(double q) const;

private:
    std::optional<std::uint32_t> row_;
    double newest_end_s_ = -1e300;
    std::vector<double> lags_;
};

}  // namespace kz4ap::app
