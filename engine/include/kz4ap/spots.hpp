// Spots for a DX-cluster telnet feed (design section 3, feature D): the calls the callsign stage reports, each made a spot with its
// absolute frequency, a signal-to-noise ratio and a speed from the track it was read on, under a respot policy; and a spot's line in
// the DX-cluster form a local skimmer program writes. No sockets here: the session's protocol is cluster_session.hpp, the app's TCP
// server app/src/spot_server.hpp. docs/signal-processing.md, section 5 and A.16, describes it. RBN: the Reverse Beacon Network.
#pragma once

#include "kz4ap/callsign.hpp"
#include "kz4ap/event_bus.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kz4ap::spots {

// What the line's tag says: CQ, the station read calling CQ (CallRow::cq); DE, read as the sender after DE and never calling CQ
// (CallRow::de); none otherwise. Ordered: a respot comes early when the tag rises (SpotConfig).
enum class Tag { None = 0, De = 1, Cq = 2 };

struct Spot {
    std::string call;              // as the list shows it (CallRow::call): the base call, or its usual form with a slash
    double freq_hz = 0;            // absolute, Hz
    // dB SNR in 500 Hz, an estimate of the key-down carrier's (S500, the RBN's convention): the track's averaged power's
    // (snr_in_500_hz_db) and SpotConfig::key_down_offset_db, rounded to 1 dB.
    int snr_db = 0;
    int wpm = 0;                   // WPM, rounded
    Tag tag = Tag::None;
    std::int64_t time_unix_ms = 0;  // the spot's time, ms since 1970-01-01 00:00 UTC
};

// The detector's level for a track (Track::snr_db: its averaged power over the noise floor in one detector bin, 10 log10((S + N) / N),
// dB), as dB SNR in 500 Hz: 10 log10(10^(L / 10) - 1) + 10 log10(B / 500 Hz), B the bin's noise bandwidth, Hz (a Hann window's 1.5
// bins). NaN when level_db <= 0 dB (no power above the floor). Derived for white noise and a carrier inside the bin; it is the averaged
// power's ratio, not the key-down carrier's (docs/signal-processing.md, A.16).
double snr_in_500_hz_db(double level_db, double noise_bandwidth_hz);

// The spot's line without its line end: the 75 columns of a local skimmer program's telnet lines, as measured on its output
// (docs/signal-processing.md, A.16, the exact layout and its source).
//   DX de N0CALL-#:  14025.0  K1ABC          12 dB  25 WPM  CQ            1234Z
// spotter: the skimmer's call (normalized_call), "-#" added as skimmers have it. A field longer than its columns pushes what follows
// only as far as it must, one space kept between fields.
std::string format_line(const Spot& spot, std::string_view spotter);

// A call the user typed, as the lines carry it: without the spaces around it, in upper case, nothing else changed (KZ4AP-2 stays
// KZ4AP-2).
std::string normalized_call(std::string_view call);
// Why a normalized call cannot sign the spots, for the user; none when it can: 1 to kMaxCallChars letters, digits, '/' or '-', with a
// letter and a digit among them. kMaxCallChars a heuristic: a spotter of up to 12 characters keeps the frequency in its columns.
inline constexpr std::size_t kMaxCallChars = 12;
std::optional<std::string> call_problem(std::string_view call);

struct SpotConfig {
    // Only calls the stage read calling CQ (CallRow::cq). Off by default: every call the list reports, as the list shows them.
    bool cq_only = false;
    // s: a call is spotted again near where it was last spotted (within respot_hz) only on a reading this long after the reading it
    // was last spotted on (CallRow::last_s), the RBN's skimmers' 10 minutes (docs/research/2026-11-28-rbn-spot-tagging.md, finding 7).
    // Sooner, on any new reading, when its tag rises (none to DE to CQ) or it has moved more than respot_hz.
    double respot_s = 600.0;
    // Hz: the window that research note measured the RBN's 10 minutes in (heuristic).
    double respot_hz = 500.0;
    // Hz: a spot's SNR and speed come from the nearest track within this of the call's frequency (heuristic: tracks are at least
    // 30 Hz apart on the app's path, and a station drifts far less in a minute).
    double track_hz = 100.0;
    // s: the SNR is the highest level the track's text carried within this before its latest text (heuristic: a station's last over
    // or two, the level read while it sends rather than in the pause after).
    double level_window_s = 60.0;
    // s: a track's level and speed are kept this long after it dies (heuristic: the stage reads text 10 s old, CallSearchConfig::settle_s,
    // and a call is reported up to a few overs later).
    double track_keep_s = 120.0;
    // dB: added to the level (an averaged power's SNR) for the key-down carrier's, the RBN's convention. Measured on synthetic CW in
    // white noise on a jittered grid (48 cases: the carrier anywhere within a detector bin, 15 to 35 WPM, 10 to 30 dB S500, 4 texts;
    // spots_test.cpp, SpotSnr.Measurement): the level read 4.05 dB below S500 on average, 3.18 to 4.92 dB from the 5th to the 95th
    // percentile, lower for faster keying and for a carrier off the bin's center (docs/signal-processing.md, A.16). A heuristic for
    // the air: real fists' duty cycles and fading move it.
    double key_down_offset_db = 4.05;
};

// From the callsign stage's list to spots. Feed it the events the stage takes (it reads the tracks' levels and speeds), then
// update() with the stage's rows. One thread.
class SpotSource {
public:
    explicit SpotSource(SpotConfig config = {});

    void apply(const TrackEvent& event);
    void apply(const DecodedTextEvent& event);
    void apply(const StreamClock& clock);

    // The spots due now for these rows (CallSearch::calls()), in the rows' order. now_s: the stream's clock, s; center_hz: the radio's
    // frequency at 0 Hz of the span, Hz; time_unix_ms: the spots' time. A row with no track near it (track_hz) or no speed yet is left
    // for a later call.
    std::vector<Spot> update(const std::vector<callsign::CallRow>& rows, double now_s, double center_hz, std::int64_t time_unix_ms);

    const SpotConfig& config() const { return config_; }
    void set_cq_only(bool on) { config_.cq_only = on; }
    // Calls spotted at least once (tests).
    std::size_t calls_spotted() const { return spotted_.size(); }

private:
    struct TrackInfo {
        double freq_hz = 0;
        float wpm = 0;  // the latest nonzero speed its text gave, WPM
        std::deque<std::pair<double, double>> levels;  // (s of stream, dB SNR in 500 Hz) of its text events, within level_window_s
        std::optional<double> died_s;
    };
    struct Spotted {
        double last_s = 0;      // the row's CallRow::last_s when spotted: the reading it was spotted on, s of stream
        double freq_hz = 0;     // the row's CallRow::freq_hz then, Hz from the center
        Tag tag = Tag::None;
    };
    const TrackInfo* nearest(double freq_hz) const;
    void prune();

    SpotConfig config_;
    double now_s_ = 0;
    std::unordered_map<std::uint32_t, TrackInfo> tracks_;
    std::unordered_map<std::string, Spotted> spotted_;
};

}  // namespace kz4ap::spots
