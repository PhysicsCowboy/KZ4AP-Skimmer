#include "kz4ap/signal_detector.hpp"
#include "kz4ap/engine.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace kz4ap;

namespace {

constexpr int kN = 256;
constexpr int kRate = 25600;  // 100 Hz bins
constexpr int kHop = 128;     // 5 ms frames

DetectorConfig config() {
    DetectorConfig c;
    c.sample_rate = kRate;
    c.fft_size = kN;
    c.hop = kHop;
    c.average_s = 0.05;
    c.birth_s = 0.5;
    c.death_s = 2.0;
    // Milestone 1's rules (the Envelope path): attribution by bins, and its +/-2-bin, +/-1-bin and
    // 1-bin neighborhoods, stated in Hz at this test's 100 Hz bins.
    c.attribution = Attribution::Bins;
    c.peak_radius_hz = 200.0;
    c.level_radius_hz = 100.0;
    c.candidate_step_hz = 100.0;
    return c;
}

double frame_time(int i) { return (i + 1) * double(kHop) / kRate; }

SpectrumFrame frame(double t, const std::vector<std::pair<int, float>>& peaks = {}) {
    SpectrumFrame f;
    f.time_s = t;
    f.power_db.assign(kN, -100.0f);
    for (auto [bin, db] : peaks) f.power_db[bin] = db;
    return f;
}

}  // namespace

TEST(SignalDetector, TrackIsBornOnlyAfterSignalPersists) {
    SignalDetector d(config());
    std::vector<Track> born;
    double born_at = -1;
    for (int i = 0; i < 200; ++i) {
        const auto u = d.process(frame(frame_time(i), {{200, -70.0f}}));
        if (!u.born.empty() && born_at < 0) born_at = frame_time(i);
        born.insert(born.end(), u.born.begin(), u.born.end());
    }
    ASSERT_EQ(born.size(), 1u);
    EXPECT_GE(born_at, 0.55);  // 0.05 s of averaging warm-up, then 0.5 s of persistence
    EXPECT_LT(born_at, 0.58);
    EXPECT_EQ(born[0].id, 1u);
    EXPECT_NEAR(born[0].freq_hz, (200 - kN / 2) * 100.0, 1e-6);
    EXPECT_NEAR(born[0].snr_db, 30.0f, 0.5f);
    EXPECT_EQ(d.tracks().size(), 1u);
}

TEST(SignalDetector, NoiseAloneMakesNoTracks) {
    SignalDetector d(config());
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> jitter(-2.0f, 2.0f);
    for (int i = 0; i < 400; ++i) {
        auto f = frame(frame_time(i));
        for (auto& p : f.power_db) p += jitter(rng);
        EXPECT_TRUE(d.process(f).born.empty()) << "frame " << i;
    }
}

TEST(SignalDetector, TrackDiesAfterSilence) {
    SignalDetector d(config());
    int i = 0;
    for (; i < 200; ++i) d.process(frame(frame_time(i), {{200, -70.0f}}));
    ASSERT_EQ(d.tracks().size(), 1u);
    double died_at = -1;
    for (; i < 1000 && died_at < 0; ++i) {
        if (!d.process(frame(frame_time(i))).died.empty()) died_at = frame_time(i);
    }
    EXPECT_GT(died_at, 1.0 + 2.0);
    EXPECT_LT(died_at, 1.0 + 2.0 + 0.5);
    EXPECT_TRUE(d.tracks().empty());
}

TEST(SignalDetector, WideSignalMakesOneTrack) {
    SignalDetector d(config());
    std::size_t born = 0;
    for (int i = 0; i < 200; ++i)
        born += d.process(frame(frame_time(i), {{199, -72.0f}, {200, -70.0f}, {201, -72.0f}})).born.size();
    EXPECT_EQ(born, 1u);
}

TEST(SignalDetector, TwoSignalsMakeTwoTracks) {
    SignalDetector d(config());
    std::size_t born = 0;
    for (int i = 0; i < 200; ++i)
        born += d.process(frame(frame_time(i), {{100, -70.0f}, {150, -75.0f}})).born.size();
    EXPECT_EQ(born, 2u);
}

TEST(SignalDetector, CapKeepsStrongestSignals) {
    auto c = config();
    c.max_tracks = 2;
    SignalDetector d(c);
    std::vector<Track> born;
    for (int i = 0; i < 400; ++i) {
        const auto u = d.process(frame(frame_time(i), {{50, -70.0f}, {100, -80.0f}, {150, -90.0f}}));
        born.insert(born.end(), u.born.begin(), u.born.end());
    }
    ASSERT_EQ(born.size(), 2u);
    EXPECT_NEAR(born[0].freq_hz, (50 - kN / 2) * 100.0, 1e-6);
    EXPECT_NEAR(born[1].freq_hz, (100 - kN / 2) * 100.0, 1e-6);
}

TEST(SignalDetector, StrongerNewSignalReplacesWeakestAtCap) {
    auto c = config();
    c.max_tracks = 1;
    SignalDetector d(c);
    int i = 0;
    for (; i < 200; ++i) d.process(frame(frame_time(i), {{50, -90.0f}}));
    ASSERT_EQ(d.tracks().size(), 1u);
    const auto weak_id = d.tracks()[0].id;
    std::vector<std::uint32_t> died;
    std::vector<Track> born;
    for (; i < 400; ++i) {
        const auto u = d.process(frame(frame_time(i), {{50, -90.0f}, {150, -70.0f}}));
        died.insert(died.end(), u.died.begin(), u.died.end());
        born.insert(born.end(), u.born.begin(), u.born.end());
    }
    ASSERT_EQ(died.size(), 1u);
    EXPECT_EQ(died[0], weak_id);
    ASSERT_EQ(born.size(), 1u);
    EXPECT_NEAR(born[0].freq_hz, (150 - kN / 2) * 100.0, 1e-6);
}

TEST(SignalDetector, RejectsFrameOfWrongSize) {
    SignalDetector d(config());
    SpectrumFrame f;
    f.power_db.assign(100, -100.0f);
    EXPECT_THROW(d.process(f), std::invalid_argument);
}

TEST(SignalDetector, RejectsInvalidConfig) {
    auto bad = [](auto mutate) {
        DetectorConfig c = config();
        mutate(c);
        EXPECT_THROW(SignalDetector d(c), std::invalid_argument);
    };
    bad([](DetectorConfig& c) { c.floor_every_frames = 0; });
    bad([](DetectorConfig& c) { c.sample_rate = 0; });
    bad([](DetectorConfig& c) { c.sample_rate = -1; });
    bad([](DetectorConfig& c) { c.fft_size = 0; });
    bad([](DetectorConfig& c) { c.fft_size = -1; });
    bad([](DetectorConfig& c) { c.hop = 0; });
    bad([](DetectorConfig& c) { c.hop = -1; });
    bad([](DetectorConfig& c) { c.average_s = 0; });
    bad([](DetectorConfig& c) { c.average_s = -1; });
    bad([](DetectorConfig& c) { c.birth_s = -1; });
    bad([](DetectorConfig& c) { c.death_s = 0; });
    bad([](DetectorConfig& c) { c.death_s = -1; });
    bad([](DetectorConfig& c) { c.max_tracks = 0; });
    bad([](DetectorConfig& c) { c.min_separation_bins = 0; });
    bad([](DetectorConfig& c) { c.min_separation_bins = -1; });
}

namespace {

const Track* find_track(const std::vector<Track>& tracks, std::uint32_t id) {
    for (const auto& t : tracks)
        if (t.id == id) return &t;
    return nullptr;
}

}  // namespace

TEST(SignalDetector, TrackFollowsItsOwnPeakWithinTheDistance) {
    // Option 1 (owner decisions 2026-09-29): each track follows its own spectral peak within the
    // attribution distance of its current frequency; a peak farther away is a track of its own.
    // Here the distance is 250 Hz, 2.5 of this test's 100 Hz bins, and the peak neighborhood
    // +/-200 Hz (2 bins). Single-bin peaks on a flat floor interpolate to the bin exactly (derived).
    auto c = config();
    c.attribution = Attribution::Distance;
    c.attribution_distance_hz = 250.0;
    SignalDetector d(c);
    int i = 0;
    for (; i < 200; ++i) d.process(frame(frame_time(i), {{100, -70.0f}}));
    ASSERT_EQ(d.tracks().size(), 1u);
    const auto id = d.tracks()[0].id;
    std::size_t born = 0;
    // The station moves 200 Hz (within the distance), then another 200 Hz, 400 Hz from where the
    // track was born: the track follows it step by step and no second track is born.
    for (; i < 400; ++i) born += d.process(frame(frame_time(i), {{102, -70.0f}})).born.size();
    ASSERT_EQ(d.tracks().size(), 1u);
    EXPECT_DOUBLE_EQ(d.tracks()[0].freq_hz, (102 - kN / 2) * 100.0);
    for (; i < 600; ++i) born += d.process(frame(frame_time(i), {{104, -70.0f}})).born.size();
    EXPECT_EQ(born, 0u);
    ASSERT_EQ(d.tracks().size(), 1u);
    EXPECT_EQ(d.tracks()[0].id, id);
    EXPECT_DOUBLE_EQ(d.tracks()[0].freq_hz, (104 - kN / 2) * 100.0);
    // A station 300 Hz from the track's current frequency is a track of its own; the old track,
    // its peak gone, holds its frequency (it dies only after death_s = 2 s).
    for (; i < 800; ++i) born += d.process(frame(frame_time(i), {{107, -70.0f}})).born.size();
    EXPECT_EQ(born, 1u);
    const auto tracks = d.tracks();
    const auto* old_track = find_track(tracks, id);
    ASSERT_NE(old_track, nullptr);
    EXPECT_DOUBLE_EQ(old_track->freq_hz, (104 - kN / 2) * 100.0);
}

TEST(SignalDetector, MilestoneOneRuleKeepsTheTrackFrequencyFixed) {
    // Attribution::Bins (the Envelope path): the frequency is fixed at birth, and a peak less than
    // 3 bins from the track's bin belongs to it (milestone 1, bit for bit).
    SignalDetector d(config());
    int i = 0;
    for (; i < 200; ++i) d.process(frame(frame_time(i), {{100, -70.0f}}));
    ASSERT_EQ(d.tracks().size(), 1u);
    std::size_t born = 0;
    for (; i < 400; ++i) born += d.process(frame(frame_time(i), {{102, -70.0f}})).born.size();
    EXPECT_EQ(born, 0u);
    ASSERT_EQ(d.tracks().size(), 1u);
    EXPECT_DOUBLE_EQ(d.tracks()[0].freq_hz, (100 - kN / 2) * 100.0);
}

TEST(SignalDetector, RejectsInvalidDistances) {
    auto c = config();
    c.attribution_distance_hz = 0.0;
    EXPECT_THROW(SignalDetector d(c), std::invalid_argument);
    c = config();
    c.peak_radius_hz = 0.0;
    EXPECT_THROW(SignalDetector d(c), std::invalid_argument);
    c = config();
    c.level_radius_hz = -1.0;
    EXPECT_THROW(SignalDetector d(c), std::invalid_argument);
    c = config();
    c.candidate_step_hz = -1.0;
    EXPECT_THROW(SignalDetector d(c), std::invalid_argument);
}

TEST(SignalDetector, HoldsUpToFourHundredTracksByDefault) { EXPECT_EQ(DetectorConfig{}.max_tracks, 400u); }

namespace {

// Frames of a steady signal on one bin until a track is born: how long it took, s, or a negative number within most_s.
double seconds_until_born(SignalDetector& d, int& frame_index, int bin, double most_s) {
    const double started = frame_time(frame_index);
    while (frame_time(frame_index) - started < most_s) {
        const DetectorUpdate u = d.process(frame(frame_time(frame_index), {{bin, -70.0f}}));
        ++frame_index;
        if (!u.born.empty()) return frame_time(frame_index - 1) - started;
    }
    return -1.0;
}

}  // namespace

TEST(SignalDetectorHolds, ARetiredPlaceDoublesOnlyAfterTheHoldBeforeItHasEnded) {
    SignalDetector d(config());
    int i = 0;
    ASSERT_GE(seconds_until_born(d, i, 200, 5.0), 0.0);
    d.retire(d.tracks().at(0).id, frame_time(i), 2.0);
    // Closed 2 s, then its persistence, 0.5 s.
    const double first = seconds_until_born(d, i, 200, 10.0);
    EXPECT_GE(first, 2.0);
    EXPECT_LT(first, 3.0);
    // A retirement after that hold's end is a repeat: twice as long.
    d.retire(d.tracks().at(0).id, frame_time(i), 2.0);
    const double second = seconds_until_born(d, i, 200, 10.0);
    EXPECT_GE(second, 4.0);
    EXPECT_LT(second, 5.0);
}

TEST(SignalDetectorHolds, TheFirstRetirementAtAPlaceLeavesItOpenAndTheNextOnesHoldTwoFourAndEightSeconds) {
    // retire's first_open (EngineConfig::first_retirement_open 2 on the segmental path: every retirement): reborn after the
    // 0.5 s persistence alone, then after holds of 2, 4 and 8 s, each plus the persistence (the review's measurement, 2026-11-04).
    SignalDetector d(config());
    int i = 0;
    ASSERT_GE(seconds_until_born(d, i, 200, 5.0), 0.0);
    for (const double hold_s : {0.0, 2.0, 4.0, 8.0}) {
        d.retire(d.tracks().at(0).id, frame_time(i), 2.0, true);
        const double reborn = seconds_until_born(d, i, 200, 20.0);
        EXPECT_GE(reborn, hold_s + 0.5 - 1e-6) << hold_s << " s";
        EXPECT_LT(reborn, hold_s + 0.6) << hold_s << " s";
    }
}

TEST(SignalDetectorHolds, AFirstOpenPlaceIsForgottenAfterTheLongestHold) {
    SignalDetector d(config());
    int i = 0;
    ASSERT_GE(seconds_until_born(d, i, 200, 5.0), 0.0);
    d.retire(d.tracks().at(0).id, frame_time(i), 2.0, true);
    EXPECT_LT(seconds_until_born(d, i, 200, 20.0), 0.6);
    // 125 s later (more than kLongestHoldS, 120 s): the place is forgotten, and a retirement there leaves it open again.
    for (const double until = frame_time(i) + 125.0; frame_time(i) < until; ++i) d.process(frame(frame_time(i), {{200, -70.0f}}));
    ASSERT_EQ(d.tracks().size(), 1u);
    d.retire(d.tracks().at(0).id, frame_time(i), 2.0, true);
    EXPECT_LT(seconds_until_born(d, i, 200, 20.0), 0.6);
}

TEST(SignalDetectorHolds, AFirstOpenRetirementWhereAPlainOneWasIsARepeat) {
    SignalDetector d(config());
    int i = 0;
    ASSERT_GE(seconds_until_born(d, i, 200, 5.0), 0.0);
    d.retire(d.tracks().at(0).id, frame_time(i), 2.0);
    const double first = seconds_until_born(d, i, 200, 20.0);
    EXPECT_GE(first, 2.5 - 1e-6);
    EXPECT_LT(first, 2.6);
    d.retire(d.tracks().at(0).id, frame_time(i), 2.0, true);
    const double second = seconds_until_born(d, i, 200, 20.0);
    EXPECT_GE(second, 4.5 - 1e-6);
    EXPECT_LT(second, 4.6);
}

TEST(SignalDetectorHolds, OneWideSignalClosesItsRegionFromTheFirstHoldNotTheLongest) {
    // The tracks of one wide signal, retiring together: whatever their number, one closure of the region (the review's F2: three
    // retirements past the fourth took it from 30 s to 120 s at once, and a station in the clear lost 2 min).
    DetectorConfig c = config();
    c.peak_radius_hz = 100.0;
    c.min_separation_bins = 1;
    SignalDetector d(c);
    std::vector<std::pair<int, float>> peaks;
    for (const int bin : {100, 102, 104, 106, 108, 110}) peaks.push_back({bin, -70.0f});
    int i = 0;
    for (; i < 200; ++i) d.process(frame(frame_time(i), peaks));
    const std::vector<Track> tracks = d.tracks();
    ASSERT_EQ(tracks.size(), peaks.size());
    const double at = frame_time(i);
    for (const Track& t : tracks) d.retire(t.id, at, 1.0);
    // A new signal in the region opens after the region's first hold and its persistence.
    const double opened = seconds_until_born(d, i, 105, 130.0);
    EXPECT_GE(opened, SignalDetector::kRegionHoldS);
    EXPECT_LT(opened, SignalDetector::kRegionHoldS + 1.0);
}

namespace {

// The distance rule, a peak the highest within +/-1 bin, and the prominence test over +/-5 bins (100 Hz bins).
DetectorConfig prominence_config(float prominence_db) {
    DetectorConfig c = config();
    c.attribution = Attribution::Distance;
    c.attribution_distance_hz = 150.0;
    c.peak_radius_hz = 100.0;
    c.prominence_db = prominence_db;
    c.prominence_radius_hz = 500.0;
    return c;
}

// The tracks born over 1 s of a strong station at bin 100 with its skirt falling to the right, and at bin 103 `bump` dB re 1 FS^2.
std::vector<Track> born_beside_a_skirt(const DetectorConfig& c, float bump) {
    SignalDetector d(c);
    std::vector<Track> born;
    for (int i = 0; i < 200; ++i) {
        const auto u = d.process(frame(frame_time(i), {{100, -50.0f}, {101, -60.0f}, {102, -70.0f}, {103, bump}, {104, -75.0f}}));
        born.insert(born.end(), u.born.begin(), u.born.end());
    }
    return born;
}

}  // namespace

TEST(SignalDetectorProminence, AWeakerStationOnAStrongOnesSkirtGetsItsOwnTrack) {
    // 8 dB above the valley between it and the strong station: prominent at 6 dB.
    const std::vector<Track> born = born_beside_a_skirt(prominence_config(6.0f), -62.0f);
    ASSERT_EQ(born.size(), 2u);
    EXPECT_NEAR(std::abs(born[1].freq_hz - born[0].freq_hz), 300.0, 50.0);
}

TEST(SignalDetectorProminence, ARippleOnTheSkirtIsNotAStation) {
    // 2 dB above the valley: a ripple, no second track; without the test it is one.
    EXPECT_EQ(born_beside_a_skirt(prominence_config(6.0f), -68.0f).size(), 1u);
    EXPECT_EQ(born_beside_a_skirt(prominence_config(0.0f), -68.0f).size(), 2u);
}

TEST(SignalDetectorProminence, RefusesValuesThatAreNotAMeasure) {
    DetectorConfig c = config();
    c.prominence_db = -1.0f;
    EXPECT_THROW(SignalDetector{c}, std::invalid_argument);
    c = config();
    c.prominence_radius_hz = -1.0;
    EXPECT_THROW(SignalDetector{c}, std::invalid_argument);
    c = config();
    c.fft_factor = 3;
    EXPECT_THROW(SignalDetector{c}, std::invalid_argument);
    c = config();
    c.fft_factor = 0;
    EXPECT_THROW(SignalDetector{c}, std::invalid_argument);
}

namespace {

// The tracks born over 1 s of a carrier at bin 100 with a symmetric skirt, and peaks at bins 97 and 103 of the given dB re 1 FS^2;
// the sideband test over +/-5 bins, 10 dB, mirror within 3 dB (100 Hz bins).
std::vector<Track> born_with_sidebands(float sideband_db, float low_db, float high_db) {
    DetectorConfig c = prominence_config(0.0f);
    c.sideband_db = sideband_db;
    c.sideband_radius_hz = 500.0;
    SignalDetector d(c);
    std::vector<Track> born;
    for (int i = 0; i < 200; ++i) {
        const auto u = d.process(frame(frame_time(i), {{96, -75.0f}, {97, low_db}, {98, -70.0f}, {99, -60.0f}, {100, -50.0f},
                                                       {101, -60.0f}, {102, -70.0f}, {103, high_db}, {104, -75.0f}}));
        born.insert(born.end(), u.born.begin(), u.born.end());
    }
    return born;
}

}  // namespace

TEST(SignalDetectorSidebands, AKeyedCarriersMirroredSidebandsAreNotStations) {
    EXPECT_EQ(born_with_sidebands(10.0f, -65.0f, -65.0f).size(), 1u);
    EXPECT_EQ(born_with_sidebands(0.0f, -65.0f, -65.0f).size(), 3u);  // without the test, two more tracks
}

TEST(SignalDetectorSidebands, AStationWithoutAMirrorIsOne) {
    // At bin 103, 8 dB above what stands at its mirror: a station of its own.
    const std::vector<Track> born = born_with_sidebands(10.0f, -70.0f, -62.0f);
    ASSERT_EQ(born.size(), 2u);
    EXPECT_NEAR(born[1].freq_hz - born[0].freq_hz, 300.0, 50.0);
}

TEST(SignalDetector, ReadsAFrameThatCarriesLinearPowerOnly) {
    SignalDetector d(config());
    std::size_t born = 0;
    for (int i = 0; i < 200; ++i) {
        SpectrumFrame f = frame(frame_time(i), {{200, -70.0f}});
        f.power_fs2.resize(f.power_db.size());
        for (std::size_t b = 0; b < f.power_db.size(); ++b) f.power_fs2[b] = std::pow(10.0f, f.power_db[b] / 10.0f);
        f.power_db.clear();
        born += d.process(f).born.size();
    }
    EXPECT_EQ(born, 1u);
}

TEST(SignalDetectorSkirt, AWeakerPeakInsideAStrongerTracksSkirtKeepsNoTrackWithTheVariant) {
    // The level-scaled exclusion (off by default): a peak 300 Hz from one 20 dB stronger lies inside d = 100 Hz x 10^((20 - 6) / 20)
    // = 501 Hz at 100 Hz and 6 dB; without the variant it keeps a track. The noise stands at -100 dB re 1 FS^2.
    DetectorConfig c = prominence_config(0.0f);
    for (const bool on : {false, true}) {
        if (on) {
            c.skirt_exclusion_db = 6.0f;
            c.skirt_exclusion_hz = 100.0;
            c.skirt_exclusion_radius_hz = 1000.0;
        }
        SignalDetector d(c);
        std::size_t copies = 0;
        for (int i = 0; i < 200; ++i) copies += d.process(frame(frame_time(i), {{100, -50.0f}, {103, -70.0f}})).copies.size();
        EXPECT_EQ(d.tracks().size(), on ? 1u : 2u) << on;
        EXPECT_EQ(copies, on ? 1u : 0u) << on;
        if (on) EXPECT_NEAR(d.tracks().front().freq_hz, (100 - kN / 2) * 100.0, 50.0);
    }
}

// Receiver audio (SignalDetector::set_floor_fs2): a floor per bin in place of the median. Here the median is the near-silence outside
// a receiver's filter (bins 90-110 at -60 dB re 1 FS^2, the rest at -100): against it the filter's noise itself stands 40 dB up and
// makes tracks; against the filter's own floor only the station does.
TEST(SignalDetectorReceiverFloor, AFloorPerBinFindsTheStationAndNotTheFilter) {
    auto filter = [](double t, bool station) {
        SpectrumFrame f = frame(t);
        for (int b = 90; b <= 110; ++b) f.power_db[static_cast<std::size_t>(b)] = (b % 3 == 0) ? -59.0f : -60.0f;  // ripple
        if (station) f.power_db[100] = -40.0f;
        return f;
    };
    std::size_t median_born = 0, floor_born = 0;
    SignalDetector median(config()), per_bin(config());
    std::vector<double> floor(kN, 1e-10);  // -100 dB re 1 FS^2 per bin
    for (int b = 90; b <= 110; ++b) floor[static_cast<std::size_t>(b)] = 1e-6;  // -60
    per_bin.set_floor_fs2(floor);
    std::vector<Track> born;
    for (int i = 0; i < 400; ++i) {
        median_born += median.process(filter(frame_time(i), true)).born.size();
        const auto u = per_bin.process(filter(frame_time(i), true));
        floor_born += u.born.size();
        born.insert(born.end(), u.born.begin(), u.born.end());
    }
    EXPECT_GT(median_born, 1u);  // the filter's ripple peaks too (the defect the floor per bin removes)
    ASSERT_EQ(floor_born, 1u);
    EXPECT_NEAR(born[0].freq_hz, (100 - kN / 2) * 100.0, 50.0);  // the parabola leans to the ripple beside it
    EXPECT_NEAR(born[0].snr_db, 20.0f, 0.5f);  // re the filter's floor, not the silence's
    EXPECT_THROW(per_bin.set_floor_fs2(std::vector<double>(3, 1.0)), std::invalid_argument);
    per_bin.set_floor_fs2({});  // the median again
}

// A QSO's turnover on one track (DetectorConfig::turnover_jump_db): the station a track follows falls silent and the other answers
// 300 Hz away, within the attribution distance (400 Hz here) but beyond follow_radius_hz (150 Hz): with the jump the track moves to
// it, without it the track holds its silent place.
TEST(SignalDetectorReceiverFloor, ATrackMovesToTheAnsweringStationAtATurnover) {
    for (const float jump : {0.0f, 6.0f}) {
        auto c = config();
        c.attribution = Attribution::Distance;
        c.attribution_distance_hz = 400.0;
        c.follow_radius_hz = 150.0;
        c.turnover_jump_db = jump;
        SignalDetector d(c);
        int i = 0;
        for (; i < 200; ++i) d.process(frame(frame_time(i), {{100, -70.0f}}));
        ASSERT_EQ(d.tracks().size(), 1u);
        std::size_t born = 0;
        for (; i < 300; ++i) born += d.process(frame(frame_time(i), {{103, -70.0f}})).born.size();
        EXPECT_EQ(born, 0u);  // within the distance: no track of its own
        ASSERT_EQ(d.tracks().size(), 1u);
        EXPECT_DOUBLE_EQ(d.tracks()[0].freq_hz, ((jump > 0.0f ? 103 : 100) - kN / 2) * 100.0) << jump;
    }
}

// receiver_detector_floor: each detector bin reads its band bin's floor, a quarter of it at 4 detector bins a band bin, and a bin
// beside a custom band's edge the edge's floor: none reads 0, which would let any peak there through.
TEST(SignalDetectorReceiverFloor, ADetectorBinBesideTheBandsEdgeReadsTheEdgesFloor) {
    std::vector<double> band(64, 0.0);
    for (int k = 40; k <= 50; ++k) band[static_cast<std::size_t>(k)] = 1e-6 * (k - 39);
    const std::vector<double> floor = receiver_detector_floor(band, 40, 50, 4);
    ASSERT_EQ(floor.size(), 256u);
    for (const double f : floor) EXPECT_GT(f, 0.0);
    EXPECT_DOUBLE_EQ(floor[4 * (45 - 32) + 128], 1e-6 * 6 / 4);  // band bin 45
    EXPECT_DOUBLE_EQ(floor[0], 1e-6 * 1 / 4);                    // below the band: its first bin's
    EXPECT_DOUBLE_EQ(floor[255], 1e-6 * 11 / 4);                 // above it: its last bin's
    EXPECT_THROW(receiver_detector_floor(band, 50, 40, 4), std::invalid_argument);
    EXPECT_THROW(receiver_detector_floor(band, 40, 50, 0), std::invalid_argument);
}
