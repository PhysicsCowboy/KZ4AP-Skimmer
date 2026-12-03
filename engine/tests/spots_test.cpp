// Spots (spots.hpp): the DX-cluster line's columns, the SNR's conversion to 500 Hz, the respot policy, and the level the engine sends
// with the text on a carrier of known SNR.
#include "kz4ap/spots.hpp"

#include "kz4ap/decoder_name.hpp"
#include "kz4ap/engine.hpp"
#include "kz4ap/utc_time.hpp"
#include "test_signals.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::spots;

namespace {

constexpr std::int64_t kNoon = 1795869240000;  // 2026-11-28 12:34:00 UTC, ms since 1970

Spot spot(std::string call, double freq_hz, int snr_db, int wpm, Tag tag, std::int64_t at_ms = kNoon) {
    Spot s;
    s.call = std::move(call);
    s.freq_hz = freq_hz;
    s.snr_db = snr_db;
    s.wpm = wpm;
    s.tag = tag;
    s.time_unix_ms = at_ms;
    return s;
}

callsign::CallRow row(const std::string& call, double freq_hz, double last_s, bool cq = false, bool de = false) {
    callsign::CallRow r;
    r.call = call;
    r.base = call;
    r.freq_hz = freq_hz;
    r.first_s = last_s;
    r.reported_s = last_s;
    r.last_s = last_s;
    r.cq = cq;
    r.de = de;
    return r;
}

TrackEvent born(std::uint32_t id, double freq_hz) {
    TrackEvent e{};
    e.kind = TrackEvent::Kind::Born;
    e.track.id = id;
    e.track.freq_hz = freq_hz;
    return e;
}

TrackEvent died(std::uint32_t id) {
    TrackEvent e{};
    e.kind = TrackEvent::Kind::Died;
    e.track.id = id;
    return e;
}

DecodedTextEvent text(std::uint32_t id, double freq_hz, double end_s, float wpm, float snr_db) {
    DecodedTextEvent e{};
    e.track_id = id;
    e.freq_hz = freq_hz;
    e.chars.push_back(DecodedSymbol{"E", 1.0f, end_s - 0.05, end_s});
    e.wpm = wpm;
    e.snr_500_db = snr_db;
    return e;
}

}  // namespace

// Lines of a local skimmer program's telnet output, copied as they are from its replay of the 2026-11-18 20 m recording
// (build\cwskimmer-replay\out-spare\20m_20261118_1855Z_14050kHz\spots.txt, its timestamps cut; that program ran without a call and
// without the radio's frequency, so its spotter is empty and its frequencies are kHz from the center). The same values give the same
// line, character for character.
TEST(SpotLine, IsTheLocalSkimmersLineCharacterForCharacter) {
    struct Case {
        const char* line;
        const char* call;
        double freq_hz;
        int snr_db, wpm;
        Tag tag;
        std::int64_t at_ms;
    };
    for (const Case& c : {Case{"DX de -#:          -20.5  N4MZ            9 dB  37 WPM  CQ            0000Z", "N4MZ", -20500.0, 9, 37, Tag::Cq, 0},
                          Case{"DX de -#:           10.5  KT9T            3 dB  24 WPM                0001Z", "KT9T", 10500.0, 3, 24, Tag::None, 60000},
                          Case{"DX de -#:           -2.0  W1AW/7         37 dB  22 WPM  DE            0014Z", "W1AW/7", -2000.0, 37, 22, Tag::De, 840000},
                          Case{"DX de -#:          -33.6  PJ5/DL9DRA     19 dB  28 WPM  CQ            0057Z", "PJ5/DL9DRA", -33600.0, 19, 28, Tag::Cq,
                               3420000}}) {
        EXPECT_EQ(format_line(spot(c.call, c.freq_hz, c.snr_db, c.wpm, c.tag, c.at_ms), ""), c.line);
    }
}

TEST(SpotLine, HasTheLocalSkimmersColumns) {
    EXPECT_EQ(unix_ms_from_civil(2026, 11, 28, 12, 34, 0, 0), kNoon);
    const std::string line = format_line(spot("K1ABC", 14025000.0, 12, 25, Tag::Cq), "N0CALL");
    EXPECT_EQ(line, "DX de N0CALL-#:  14025.0  K1ABC          12 dB  25 WPM  CQ            1234Z");
    ASSERT_EQ(line.size(), 75u);
    // 1-based columns: the frequency ends at 24, the call starts at 27, the SNR ends at 43, the speed at 50, the tag at 57, the time
    // at 71.
    EXPECT_EQ(line.substr(16, 8), " 14025.0");
    EXPECT_EQ(line.substr(26, 5), "K1ABC");
    EXPECT_EQ(line.substr(41, 2), "12");
    EXPECT_EQ(line.substr(48, 2), "25");
    EXPECT_EQ(line.substr(56, 2), "CQ");
    EXPECT_EQ(line.substr(70, 5), "1234Z");
}

TEST(SpotLine, KeepsItsColumnsForOtherValues) {
    // A lower band, a one-digit SNR and speed, no tag, DE, a negative SNR, a call with a slash, the minute's end, three digits of speed.
    EXPECT_EQ(format_line(spot("DL1XY/P", 7025100.0, 9, 8, Tag::None), "N0CALL"),
              "DX de N0CALL-#:   7025.1  DL1XY/P         9 dB   8 WPM                1234Z");
    EXPECT_EQ(format_line(spot("K1ABC", 3525049.0, -3, 32, Tag::De, kNoon + 59999), "N0CALL"),
              "DX de N0CALL-#:   3525.0  K1ABC          -3 dB  32 WPM  DE            1234Z");
    EXPECT_EQ(format_line(spot("K1ABC", 1820000.0, 40, 120, Tag::Cq, kNoon - 60000 * 12 * 60), "N0CALL"),
              "DX de N0CALL-#:   1820.0  K1ABC          40 dB 120 WPM  CQ            0034Z");
    for (const char* call : {"K1ABC", "DL1XY/P"}) EXPECT_EQ(format_line(spot(call, 7025100.0, 9, 8, Tag::None), "W1A").size(), 75u);
}

TEST(SpotLine, ALongFieldPushesWhatFollowsOnlyAsFarAsItMust) {
    // The spotter pushes the frequency one space on; the call pushes the SNR one column, and the speed still ends at 50.
    const std::string line = format_line(spot("VP2E/K1ABCDEF", 28025000.0, 12, 25, Tag::Cq), "VE3ABCDEF");
    EXPECT_EQ(line, "DX de VE3ABCDEF-#: 28025.0  VP2E/K1ABCDEF 12 dB 25 WPM  CQ            1234Z");
    EXPECT_EQ(line.size(), 75u);
    EXPECT_EQ(format_line(spot("K1ABC", 14025000.0, -123, 25, Tag::Cq), "VE3ABCDEFGHI").substr(0, 33), "DX de VE3ABCDEFGHI-#: 14025.0  K1");
}

TEST(SpotLine, TakesTheSkimmersCallAsTypedOrSaysWhyNot) {
    EXPECT_EQ(normalized_call(" n0call/p "), "N0CALL/P");
    EXPECT_EQ(normalized_call("kz4ap-2"), "KZ4AP-2");  // an SSID stays: KZ4AP2 would be another call
    EXPECT_FALSE(call_problem("KZ4AP-2"));
    EXPECT_FALSE(call_problem("N0CALL/P"));
    EXPECT_FALSE(call_problem("ABCDEFGHIJ12"));  // 12 characters
    EXPECT_TRUE(call_problem("ABCDEFGHIJK12"));  // 13: refused, never cut
    EXPECT_TRUE(call_problem(""));
    EXPECT_TRUE(call_problem("N0CALL-#"));
    EXPECT_TRUE(call_problem("N0 CALL"));
    EXPECT_TRUE(call_problem("NOCALL"));  // no digit
    EXPECT_NE(call_problem("ABCDEFGHIJK12")->find("12 characters"), std::string::npos);
}

TEST(SpotSnr, ConvertsTheDetectorsLevelTo500Hz) {
    // 20 dB (S + N) / N in a bin of 8.789 Hz noise bandwidth: S / N = 99 there, 99 x 8.789 / 500 in 500 Hz.
    const double b = 1.5 * 48000.0 / 8192.0;
    EXPECT_NEAR(snr_in_500_hz_db(20.0, b), 10.0 * std::log10(99.0 * b / 500.0), 1e-9);
    EXPECT_NEAR(snr_in_500_hz_db(20.0, b), 2.40, 0.01);
    // At 3 dB the carrier and the noise are equal in the bin.
    EXPECT_NEAR(snr_in_500_hz_db(10.0 * std::log10(2.0), 500.0), 0.0, 1e-9);
    EXPECT_TRUE(std::isnan(snr_in_500_hz_db(0.0, b)));
    EXPECT_TRUE(std::isnan(snr_in_500_hz_db(-2.0, b)));
}

TEST(SpotSource, SpotsAReportedCallWithItsTracksLevelAndSpeed) {
    SpotSource source;
    source.apply(born(1, 1000.0));
    source.apply(text(1, 1001.0, 5.0, 24.6f, 8.4f));
    source.apply(text(1, 1002.0, 6.0, 25.2f, 10.6f));
    source.apply(text(1, 1003.0, 7.0, 0.0f, 9.0f));  // a speed of 0 leaves the last one
    const std::vector<Spot> s = source.update({row("K1ABC", 1004.0, 7.0, true)}, 17.0, 7030000.0, kNoon);
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].call, "K1ABC");
    EXPECT_DOUBLE_EQ(s[0].freq_hz, 7031004.0);
    EXPECT_EQ(s[0].snr_db, 15);  // the highest within the window, 10.6 dB, and the key-down offset, 4.05 dB, rounded
    EXPECT_EQ(s[0].wpm, 25);
    EXPECT_EQ(s[0].tag, Tag::Cq);
    EXPECT_EQ(s[0].time_unix_ms, kNoon);
}

TEST(SpotSource, RespotsOnlyAfterTenMinutesAtTheSamePlace) {
    SpotSource source;
    source.apply(born(1, 1000.0));
    source.apply(text(1, 1000.0, 5.0, 25.0f, 10.0f));
    ASSERT_EQ(source.update({row("K1ABC", 1000.0, 5.0)}, 15.0, 7030000.0, kNoon).size(), 1u);
    // Read again, nearby, within 10 min: no spot; nothing read since: no spot, whenever.
    EXPECT_TRUE(source.update({row("K1ABC", 1300.0, 300.0)}, 310.0, 7030000.0, kNoon).empty());
    EXPECT_TRUE(source.update({row("K1ABC", 1300.0, 300.0)}, 900.0, 7030000.0, kNoon).empty());
    // 600 s after the spot and read since it: spotted again.
    source.apply(text(1, 1000.0, 610.0, 25.0f, 10.0f));
    EXPECT_TRUE(source.update({row("K1ABC", 1000.0, 600.0)}, 614.9, 7030000.0, kNoon).empty());
    EXPECT_EQ(source.update({row("K1ABC", 1000.0, 605.0)}, 615.0, 7030000.0, kNoon).size(), 1u);
    EXPECT_TRUE(source.update({row("K1ABC", 1000.0, 606.0)}, 616.0, 7030000.0, kNoon).empty());
}

TEST(SpotSource, RespotsAtOnceWhenTheCallMovesOrItsTagRises) {
    SpotSource source;
    source.apply(born(1, 1000.0));
    source.apply(born(2, 1600.0));
    source.apply(text(1, 1000.0, 5.0, 25.0f, 10.0f));
    source.apply(text(2, 1600.0, 5.0, 30.0f, 20.0f));
    ASSERT_EQ(source.update({row("K1ABC", 1000.0, 5.0)}, 15.0, 7030000.0, kNoon).size(), 1u);
    // DE, then CQ: each a spot; then CQ again, or DE after CQ: none.
    EXPECT_EQ(source.update({row("K1ABC", 1000.0, 6.0, false, true)}, 16.0, 7030000.0, kNoon).size(), 1u);
    const std::vector<Spot> cq = source.update({row("K1ABC", 1000.0, 7.0, true, true)}, 17.0, 7030000.0, kNoon);
    ASSERT_EQ(cq.size(), 1u);
    EXPECT_EQ(cq[0].tag, Tag::Cq);
    EXPECT_TRUE(source.update({row("K1ABC", 1000.0, 8.0, true, true)}, 18.0, 7030000.0, kNoon).empty());
    // 500 Hz is still the same place; 600 Hz is not, and takes the level and speed of the track there.
    EXPECT_TRUE(source.update({row("K1ABC", 1500.0, 9.0, true)}, 19.0, 7030000.0, kNoon).empty());
    const std::vector<Spot> moved = source.update({row("K1ABC", 1600.0, 10.0, true)}, 20.0, 7030000.0, kNoon);
    ASSERT_EQ(moved.size(), 1u);
    EXPECT_EQ(moved[0].snr_db, 24);  // 20 dB and 4.05 dB
    EXPECT_EQ(moved[0].wpm, 30);
}

TEST(SpotSource, WithCqOnlySpotsOnlyCallsReadCallingCq) {
    SpotSource source(SpotConfig{.cq_only = true});
    source.apply(born(1, 1000.0));
    source.apply(text(1, 1000.0, 5.0, 25.0f, 10.0f));
    EXPECT_TRUE(source.update({row("K1ABC", 1000.0, 5.0, false, true)}, 15.0, 7030000.0, kNoon).empty());
    const std::vector<Spot> s = source.update({row("K1ABC", 1000.0, 6.0, true, true)}, 16.0, 7030000.0, kNoon);
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].tag, Tag::Cq);
}

TEST(SpotSource, WaitsForATrackWithALevelAndASpeed) {
    SpotSource source;
    source.apply(born(1, 1000.0));
    EXPECT_TRUE(source.update({row("K1ABC", 1000.0, 5.0)}, 15.0, 7030000.0, kNoon).empty());  // no text yet
    source.apply(text(1, 1000.0, 6.0, 0.0f, 10.0f));
    EXPECT_TRUE(source.update({row("K1ABC", 1000.0, 6.0)}, 16.0, 7030000.0, kNoon).empty());  // no speed
    source.apply(text(1, 1000.0, 7.0, 25.0f, std::numeric_limits<float>::quiet_NaN()));
    EXPECT_TRUE(source.update({row("K1ABC", 1150.0, 7.0)}, 17.0, 7030000.0, kNoon).empty());  // 150 Hz away: no track
    EXPECT_EQ(source.update({row("K1ABC", 1050.0, 7.0)}, 17.0, 7030000.0, kNoon).size(), 1u);
}

TEST(SpotSource, KeepsADeadTracksLevelForTwoMinutes) {
    SpotSource source;
    source.apply(born(1, 1000.0));
    source.apply(text(1, 1000.0, 5.0, 25.0f, 10.0f));
    source.apply(StreamClock{20.0});
    source.apply(died(1));
    EXPECT_EQ(source.update({row("K1ABC", 1000.0, 5.0)}, 140.0, 7030000.0, kNoon).size(), 1u);
    EXPECT_TRUE(source.update({row("W9XYZ", 1000.0, 6.0)}, 140.1, 7030000.0, kNoon).empty());
}

TEST(SpotSource, TheLevelIsTheHighestOfTheLastMinute) {
    SpotSource source;
    source.apply(born(1, 1000.0));
    source.apply(text(1, 1000.0, 5.0, 25.0f, 30.0f));
    source.apply(text(1, 1000.0, 50.0, 25.0f, 12.0f));
    source.apply(text(1, 1000.0, 65.1, 25.0f, 14.0f));  // more than 60 s after the 30 dB
    const std::vector<Spot> s = source.update({row("K1ABC", 1000.0, 65.0)}, 75.0, 7030000.0, kNoon);
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].snr_db, 18);  // 14 dB and 4.05 dB
    // Without the offset, the level itself.
    SpotSource raw(SpotConfig{.key_down_offset_db = 0.0});
    raw.apply(born(1, 1000.0));
    raw.apply(text(1, 1000.0, 5.0, 25.0f, 14.4f));
    EXPECT_EQ(raw.update({row("K1ABC", 1000.0, 5.0)}, 15.0, 7030000.0, kNoon).at(0).snr_db, 14);
}

namespace {

// One run of the measurement: a keyed carrier of known S500 (key-down carrier power over the noise power in 500 Hz) in complex white
// noise, through the engine on the app's path at 48 kHz; the highest level its text events carried, dB SNR in 500 Hz.
double engine_level_db(const std::string& text, double wpm, double s500_db, double carrier_hz, unsigned seed) {
    constexpr int kRate = 48000;
    constexpr double kSigma = 0.02;  // FS
    // S500 = a^2 / (sigma^2 x 500 Hz / rate).
    const double a = kSigma * std::sqrt(std::pow(10.0, s500_db / 10.0) * 500.0 / kRate);
    const std::string message = text + " " + text;
    std::vector<Sample> x = test::keyed_signal(message, wpm, kRate, test::duration_for(message, wpm), carrier_hz, a, 0.0, 1);
    test::add_portable_noise(x, kSigma / std::sqrt(2.0), seed);
    EventBus bus;
    double top = -std::numeric_limits<double>::infinity();
    bus.subscribe([&](const Event& e) {
        if (const auto* d = std::get_if<DecodedTextEvent>(&e); d && std::isfinite(d->snr_500_db)) top = std::max(top, static_cast<double>(d->snr_500_db));
    });
    EngineConfig config = engine_config_for_decoder(kDefaultDecoderName);
    config.sample_rate = kRate;
    Engine engine(config, bus);
    for (std::size_t i = 0; i < x.size(); i += 4096) engine.process(std::span<const Sample>(x).subspan(i, std::min<std::size_t>(4096, x.size() - i)));
    engine.finish();
    return top;
}

struct SnrCase {
    int cell = 0;
    std::string text;
    double offset_hz = 0, wpm = 0, s500_db = 0;
    unsigned seed = 0;
};

// The measurement's jittered grid (the project's rule for test sets, docs/plans/2026-10-06-development-set-redesign.md): 4 cells of
// the carrier's offset from a detector bin's center over one bin, 0 to 5.859 Hz (48 kHz / 8192); 4 of the speed, 15 to 35 WPM; 3 of
// S500, 10 to 30 dB; each value drawn uniformly within its cell (std::mt19937 seed 20261129, its 32-bit outputs scaled, the same on
// every library), the text the cell's index modulo 4 of these 4: 48 cases. The carrier: bin 512 (3000 Hz) plus the offset.
std::vector<SnrCase> snr_grid() {
    const char* texts[] = {"CQ CQ DE K1ABC K1ABC K", "TEST K1ABC K1ABC TEST K1ABC", "K1ABC 5NN 05 TU K1ABC", "DE K1ABC QTH BOSTON NAME JOE"};
    constexpr double kBinHz = 48000.0 / 8192.0;
    std::mt19937 rng(20261129u);
    const auto u = [&] { return static_cast<double>(rng()) / 4294967296.0; };
    std::vector<SnrCase> out;
    int cell = 0;
    for (int f = 0; f < 4; ++f) {
        for (int w = 0; w < 4; ++w) {
            for (int s = 0; s < 3; ++s, ++cell) {
                SnrCase c;
                c.cell = cell;
                c.text = texts[cell % 4];
                c.offset_hz = kBinHz * (f + u()) / 4.0;
                c.wpm = 15.0 + 5.0 * (w + u());
                c.s500_db = 10.0 + (20.0 / 3.0) * (s + u());
                c.seed = 100u + static_cast<unsigned>(cell);
                out.push_back(c);
            }
        }
    }
    return out;
}

}  // namespace

// The engine's level on a keyed carrier of known S500, on the app's path: the averaged power reads below the key-down SNR by the
// keying's duty cycle, by its sidebands outside the detector's 8.8 Hz bin, and by the scalloping of a carrier off the bin's center;
// the spots add SpotConfig::key_down_offset_db, the mean of the 48 cases of snr_grid() (docs/signal-processing.md, A.16). By default
// every 4th case, each corrected within kSpread of S500; SpotSnr.Measurement (ctest label measurement, KZ4AP_MEASUREMENT=1) runs all 48
// and prints each case, the mean and the 5th and 95th percentiles of level re S500, and the means by offset cell.
TEST(SpotSnr, TheEnginesLevelOnAKeyedCarrierOfKnownSnr) {
    const bool full = std::getenv("KZ4AP_MEASUREMENT") != nullptr;
    constexpr double kSpread = 1.1;  // dB: the 48 cases lie within 1.0 dB of the mean once corrected (measured), and a margin
    const double offset_db = SpotConfig{}.key_down_offset_db;
    std::vector<double> bias;
    std::vector<double> by_cell[4];
    for (const SnrCase& c : snr_grid()) {
        if (!full && c.cell % 4 != 0) continue;
        const double top = engine_level_db(c.text, c.wpm, c.s500_db, 3000.0 + c.offset_hz, c.seed);
        ASSERT_TRUE(std::isfinite(top)) << c.cell;
        bias.push_back(top - c.s500_db);
        by_cell[c.cell / 12].push_back(top - c.s500_db);
        if (full)
            std::printf("case %2d  %-28s offset %5.3f Hz  %5.2f WPM  S500 %5.2f dB  level %6.2f dB SNR in 500 Hz  %5.2f dB re S500\n", c.cell,
                        c.text.c_str(), c.offset_hz, c.wpm, c.s500_db, top, top - c.s500_db);
        EXPECT_LT(top, c.s500_db) << c.cell;
        EXPECT_NEAR(top + offset_db, c.s500_db, kSpread) << c.cell << " " << c.offset_hz << " Hz " << c.wpm << " WPM";
    }
    if (full) {
        std::vector<double> sorted = bias;
        std::sort(sorted.begin(), sorted.end());
        double mean = 0;
        for (const double b : bias) mean += b / static_cast<double>(bias.size());
        // Percentiles by linear interpolation between order statistics (position p (n - 1)).
        const auto pct = [&](double p) {
            const double at = p * static_cast<double>(sorted.size() - 1);
            const auto i = static_cast<std::size_t>(at);
            return i + 1 < sorted.size() ? sorted[i] + (at - static_cast<double>(i)) * (sorted[i + 1] - sorted[i]) : sorted[i];
        };
        std::printf("level re S500 over %zu cases: mean %.2f dB, 5th percentile %.2f dB, 95th %.2f dB, range %.2f to %.2f dB\n", bias.size(), mean,
                    pct(0.05), pct(0.95), sorted.front(), sorted.back());
        for (int f = 0; f < 4; ++f) {
            double m = 0;
            for (const double b : by_cell[f]) m += b / static_cast<double>(by_cell[f].size());
            std::printf("offset cell %d (%.3f to %.3f Hz): mean %.2f dB re S500\n", f, 48000.0 / 8192.0 * f / 4.0, 48000.0 / 8192.0 * (f + 1) / 4.0, m);
        }
    }
}

TEST(SpotSource, AnEventThatChangedOnlyTheShownSpacesIsNoNews) {
    // word-gap-2: an event whose search-spaced list did not change (DecodedTextEvent::has_search_text, its search lists empty) carries
    // only the shown spaces' news: its level, speed and frequency are not taken.
    SpotSource source;
    source.apply(born(1, 1000.0));
    source.apply(text(1, 1001.0, 5.0, 24.6f, 8.4f));
    DecodedTextEvent shown_only = text(1, 1050.0, 6.0, 40.0f, 30.0f);
    shown_only.has_search_text = true;
    source.apply(shown_only);
    const std::vector<Spot> s = source.update({row("K1ABC", 1004.0, 7.0, true)}, 17.0, 7030000.0, kNoon);
    ASSERT_EQ(s.size(), 1u);
    EXPECT_EQ(s[0].wpm, 25);     // 24.6, not 40
    EXPECT_EQ(s[0].snr_db, 12);  // 8.4 dB and the key-down offset, 4.05 dB, not 30 dB's
}
