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

TEST(SpotLine, HasTheRbnsColumns) {
    EXPECT_EQ(unix_ms_from_civil(2026, 11, 28, 12, 34, 0, 0), kNoon);
    const std::string line = format_line(spot("K1ABC", 14025000.0, 12, 25, Tag::Cq), "N0CALL");
    EXPECT_EQ(line, "DX de N0CALL-#:  14025.0  K1ABC        CW    12 dB  25 WPM  CQ        1234Z");
    ASSERT_EQ(line.size(), 75u);
    // 1-based columns: the frequency ends at 24, the call starts at 27, CW at 40, the SNR ends at 47, the speed at 54, the tag at
    // 61, the time at 71.
    EXPECT_EQ(line.substr(16, 8), " 14025.0");
    EXPECT_EQ(line.substr(26, 5), "K1ABC");
    EXPECT_EQ(line.substr(39, 2), "CW");
    EXPECT_EQ(line.substr(45, 2), "12");
    EXPECT_EQ(line.substr(52, 2), "25");
    EXPECT_EQ(line.substr(60, 2), "CQ");
    EXPECT_EQ(line.substr(70, 5), "1234Z");
}

TEST(SpotLine, KeepsItsColumnsForOtherValues) {
    // A lower band, a one-digit SNR and speed, no tag, DE, a negative SNR, a call with a slash, the minute's end.
    EXPECT_EQ(format_line(spot("DL1XY/P", 7025100.0, 9, 8, Tag::None), "N0CALL"),
              "DX de N0CALL-#:   7025.1  DL1XY/P      CW     9 dB   8 WPM            1234Z");
    EXPECT_EQ(format_line(spot("K1ABC", 3525049.0, -3, 32, Tag::De, kNoon + 59999), "N0CALL"),
              "DX de N0CALL-#:   3525.0  K1ABC        CW    -3 dB  32 WPM  DE        1234Z");
    EXPECT_EQ(format_line(spot("K1ABC", 1820000.0, 40, 120, Tag::Cq, kNoon - 60000 * 12 * 60), "N0CALL"),
              "DX de N0CALL-#:   1820.0  K1ABC        CW    40 dB 120 WPM  CQ        0034Z");
    for (const char* call : {"K1ABC", "DL1XY/P"}) EXPECT_EQ(format_line(spot(call, 7025100.0, 9, 8, Tag::None), "W1A").size(), 75u);
}

TEST(SpotLine, ALongFieldPushesWhatFollowsOnlyAsFarAsItMust) {
    // The spotter pushes the frequency one space on; the call pushes CW one column, and the SNR still ends at 47.
    const std::string line = format_line(spot("VP2E/K1ABCDEF", 28025000.0, 12, 25, Tag::Cq), "VE3ABCDEF");
    EXPECT_EQ(line, "DX de VE3ABCDEF-#: 28025.0  VP2E/K1ABCDEF CW 12 dB  25 WPM  CQ        1234Z");
    EXPECT_EQ(line.size(), 75u);
    EXPECT_EQ(format_line(spot("K1ABC", 14025000.0, -123, 25, Tag::Cq), "VE3ABCDEFGHI").substr(0, 33), "DX de VE3ABCDEFGHI-#: 14025.0  K1");
}

TEST(SpotLine, NormalizesTheSkimmersCall) {
    EXPECT_EQ(normalized_call(" n0call/p "), "N0CALL/P");
    EXPECT_EQ(normalized_call("N0CALL-#"), "N0CALL");
    EXPECT_EQ(normalized_call("ABCDEFGHIJKLMNOP"), "ABCDEFGHIJKL");
    EXPECT_EQ(normalized_call(" -: "), "");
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
    EXPECT_EQ(s[0].snr_db, 14);  // the highest within the window, 10.6 dB, and the key-down offset, 3.7 dB, rounded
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
    EXPECT_EQ(moved[0].snr_db, 24);  // 20 dB and 3.7 dB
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
    EXPECT_EQ(s[0].snr_db, 18);  // 14 dB and 3.7 dB
    // Without the offset, the level itself.
    SpotSource raw(SpotConfig{.key_down_offset_db = 0.0});
    raw.apply(born(1, 1000.0));
    raw.apply(text(1, 1000.0, 5.0, 25.0f, 14.4f));
    EXPECT_EQ(raw.update({row("K1ABC", 1000.0, 5.0)}, 15.0, 7030000.0, kNoon).at(0).snr_db, 14);
}

// The engine's level on a keyed carrier of known S500 (key-down carrier power over the noise power in 500 Hz), on the app's path: the
// averaged power reads below the key-down SNR by the keying's duty cycle and its sidebands outside the detector's 8.8 Hz bin, and the
// spots add SpotConfig::key_down_offset_db for it. Measured on 4 texts at 15, 25 and 35 WPM and 10, 20 and 30 dB S500 (36 runs,
// docs/signal-processing.md, A.16): 2.8 to 4.5 dB below, 3.7 dB on average. Here 2 of the texts, the 3 speeds and 2 of the levels,
// each within 1 dB once corrected. KZ4AP_SPOT_SNR_PRINT=1 prints each run.
TEST(SpotSnr, TheEnginesLevelOnAKeyedCarrierOfKnownSnr) {
    constexpr int kRate = 48000;
    constexpr double kSigma = 0.02;  // FS, complex white noise
    const bool print = std::getenv("KZ4AP_SPOT_SNR_PRINT") != nullptr;
    const double offset_db = SpotConfig{}.key_down_offset_db;
    for (const char* text : {"CQ CQ DE K1ABC K1ABC K", "K1ABC 5NN 05 TU K1ABC"}) {
        for (const double wpm : {15.0, 25.0, 35.0}) {
            for (const double s500_db : {10.0, 30.0}) {
                // S500 = a^2 / (sigma^2 x 500 Hz / rate).
                const double a = kSigma * std::sqrt(std::pow(10.0, s500_db / 10.0) * 500.0 / kRate);
                const std::string message = std::string(text) + " " + text;
                std::vector<Sample> x = test::keyed_signal(message, wpm, kRate, test::duration_for(message, wpm), 3000.0, a, 0.0, 1);
                test::add_portable_noise(x, kSigma / std::sqrt(2.0), 7);
                EventBus bus;
                double top = -std::numeric_limits<double>::infinity();  // dB SNR in 500 Hz, the highest of the text's events
                bus.subscribe([&](const Event& e) {
                    if (const auto* d = std::get_if<DecodedTextEvent>(&e); d && std::isfinite(d->snr_500_db))
                        top = std::max(top, static_cast<double>(d->snr_500_db));
                });
                EngineConfig config = engine_config_for_decoder(kDefaultDecoderName);
                config.sample_rate = kRate;
                Engine engine(config, bus);
                for (std::size_t i = 0; i < x.size(); i += 4096)
                    engine.process(std::span<const Sample>(x).subspan(i, std::min<std::size_t>(4096, x.size() - i)));
                engine.finish();
                ASSERT_TRUE(std::isfinite(top)) << text << " " << wpm << " " << s500_db;
                if (print)
                    std::printf("%-24s %4.0f WPM, S500 %4.1f dB: level %6.2f dB SNR in 500 Hz, %5.2f dB re S500\n", text, wpm, s500_db, top,
                                top - s500_db);
                EXPECT_LT(top, s500_db) << text << " " << wpm;
                EXPECT_NEAR(top + offset_db, s500_db, 1.0) << text << " " << wpm;
            }
        }
    }
}
