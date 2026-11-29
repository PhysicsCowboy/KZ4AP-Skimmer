// The hiss estimator's receiver profile (ReceiverProfileConfig, HissEstimator::set_receiver_profile): receiver audio's noise floor
// learned per frequency, in place of the percentile across +/-2 kHz that a narrow CW filter's near-silence pulls tens of dB low.
#include "kz4ap/viterbi/hiss.hpp"

#include "kz4ap/spectrum.hpp"
#include "kz4ap/viterbi/config.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <array>
#include <functional>
#include <utility>
#include <random>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::viterbi;

namespace {

constexpr int kRate = 48000;
constexpr int kFft = 2048;
constexpr double kBinHz = 23.4375;
constexpr double kEnbwHz = 1.5 * kBinHz;
constexpr double kHopS = 1024.0 / 48000.0;

// The frame bin of audio frequency f, Hz (bin i at (i - N / 2) x 23.4375 Hz).
int bin_of(double f_hz) { return kFft / 2 + static_cast<int>(std::lround(f_hz / kBinHz)); }

// A receiver's audio as frames: in every bin, exponential noise of mean `noise(k, t)` FS^2 (a Hann bin of white noise is a complex
// Gaussian), and a carrier of `carrier(t)` FS^2 in bin `carrier_bin`; frames every hop from 0 s for `seconds`.
void feed(HissEstimator& hiss, double seconds, const std::function<double(int, double)>& noise, int carrier_bin,
          const std::function<double(double)>& carrier, std::mt19937& rng) {
    std::exponential_distribution<double> exp1(1.0);
    for (double t = 0.0; t < seconds; t += kHopS) {
        SpectrumFrame f;
        f.time_s = t;
        f.power_fs2.resize(kFft);
        f.power_db.resize(kFft);
        for (int k = 0; k < kFft; ++k) {
            double p = noise(k, t) * exp1(rng);
            if (k == carrier_bin) p += carrier(t);
            f.power_fs2[static_cast<std::size_t>(k)] = static_cast<float>(p);
            f.power_db[static_cast<std::size_t>(k)] = static_cast<float>(10.0 * std::log10(p + 1e-20));
        }
        hiss.push(f);
    }
}

ViterbiConfig config() { return ViterbiConfig{}; }

// The receiver's filter: 450-750 Hz (a 300 Hz CW filter) at `in` FS^2 per bin, `out` FS^2 elsewhere (70 dB down).
double filter_noise(int k, double in, double out) {
    const double f = (k - kFft / 2) * kBinHz;
    return f >= 450.0 && f <= 750.0 ? in : out;
}

// Keyed: on for 0.24 s, off for 0.24 s (a 15 WPM dash and letter gap), from 1 s on.
double keyed(double t, double power) { return t >= 1.0 && std::fmod(t - 1.0, 0.48) < 0.24 ? power : 0.0; }

}  // namespace

TEST(ReceiverProfile, ReadsTheNoiseInsideANarrowFilter) {
    constexpr double kIn = 1e-6, kOut = 1e-13;  // FS^2 per bin
    const int carrier = bin_of(610.0);
    std::mt19937 rng(7);
    HissEstimator percentile(kRate, kFft, config());
    percentile.set_band(100.0, 3000.0);
    HissEstimator profile(kRate, kFft, config());
    profile.set_band(100.0, 3000.0);
    profile.set_receiver_profile(ReceiverProfileConfig{});
    std::mt19937 rng2(7);
    const auto noise = [&](int k, double) { return filter_noise(k, kIn, kOut); };
    const auto station = [](double t) { return keyed(t, 1e-4); };  // 20 dB over the noise per bin
    feed(percentile, 12.0, noise, carrier, station, rng);
    feed(profile, 12.0, noise, carrier, station, rng2);
    const int center = carrier - kFft / 2;
    // The percentile across the passband reads the near-silence outside the filter: tens of dB low (the defect).
    EXPECT_LT(percentile.noise_density_fs2_per_hz(center) * kEnbwHz, kIn * 1e-3);
    // The profile reads the filter's noise at the station's own frequency, its carrier and sidebands left out (within 1 dB).
    const double n0 = profile.noise_density_fs2_per_hz(center) * kEnbwHz;
    EXPECT_NEAR(10.0 * std::log10(n0 / kIn), 0.0, 1.0) << n0;
    // And outside the filter its own near-silence, within 1 dB.
    EXPECT_NEAR(10.0 * std::log10(profile.level_fs2(bin_of(1500.0)) / kOut), 0.0, 1.0);
    // A keyed carrier's own floor (c S, c = 0.5) holds the noise of its key-ups, high by its key-down share: with key-up frames a
    // share f, P(p < S) = f (1 - e^(-S / mean)) = q gives S = -ln(1 - q / f) x the mean, 0.223 at f = 0.5 (derived): -9.5 dB re
    // the noise, under it, so the detector's floor there is the noise's.
    const double own_db = 10.0 * std::log10(profile.own_floor_fs2(carrier) / kIn);
    // The station starts at 1 s, after the start's quantile took the noise's; S rises toward its keyed value at eta q a frame, so
    // after 11 s of keying it is still a little under it (within 2 dB, and under the noise: the floor stays the noise's).
    EXPECT_NEAR(own_db, 10.0 * std::log10(0.5 * -std::log(1.0 - 0.1 / 0.5)), 2.0) << own_db;
    EXPECT_LT(own_db, 0.0);
}

TEST(ReceiverProfile, FollowsAnAgcThatMovesTheFilterNoise) {
    // An AGC halves the filter's noise power (-3 dB) from 8 s on: the level follows within about 2 s (the 1 s average).
    constexpr double kIn = 1e-6, kOut = 1e-13;
    const int carrier = bin_of(600.0);
    std::mt19937 rng(11);
    HissEstimator hiss(kRate, kFft, config());
    hiss.set_band(100.0, 3000.0);
    hiss.set_receiver_profile(ReceiverProfileConfig{});
    const auto noise = [&](int k, double t) { return filter_noise(k, t < 8.0 ? kIn : kIn / 2.0, kOut); };
    feed(hiss, 8.0, noise, carrier, [](double t) { return keyed(t, 1e-4); }, rng);
    const double before = hiss.level_fs2(carrier);
    std::mt19937 rng2(12);
    HissEstimator* h = &hiss;
    // Go on from 8 s: feed with times shifted, as one stream.
    std::exponential_distribution<double> exp1(1.0);
    double fast_soon = 0.0;
    for (double t = 8.0; t < 12.0; t += kHopS) {
        if (fast_soon == 0.0 && t >= 8.3) fast_soon = hiss.fast_level_fs2(carrier);
        SpectrumFrame f;
        f.time_s = t;
        f.power_fs2.resize(kFft);
        f.power_db.resize(kFft);
        for (int k = 0; k < kFft; ++k) {
            double p = noise(k, t) * exp1(rng2) + (k == carrier ? keyed(t, 0.5e-4) : 0.0);
            f.power_fs2[static_cast<std::size_t>(k)] = static_cast<float>(p);
            f.power_db[static_cast<std::size_t>(k)] = static_cast<float>(10.0 * std::log10(p + 1e-20));
        }
        h->push(f);
    }
    const double after = hiss.level_fs2(carrier);
    EXPECT_NEAR(10.0 * std::log10(before / kIn), 0.0, 1.0);
    EXPECT_NEAR(10.0 * std::log10(after / (kIn / 2.0)), 0.0, 1.0);
    // N0's level, of a 64 ms average, has followed within 0.3 s, within 1.5 dB (its 3-hop average is noisier).
    EXPECT_NEAR(10.0 * std::log10(fast_soon / (kIn / 2.0)), 0.0, 1.5) << fast_soon;
    EXPECT_NEAR(10.0 * std::log10(hiss.noise_density_fs2_per_hz(carrier - kFft / 2) * kEnbwHz / hiss.fast_level_fs2(carrier)), 0.0, 1e-9);
}

TEST(ReceiverProfile, LeavesThePercentileAsItWasWithoutAProfile) {
    // Without set_receiver_profile the estimator is the percentile's, value for value (I/Q's path unchanged).
    std::mt19937 a(3), b(3);
    HissEstimator one(kRate, kFft, config()), two(kRate, kFft, config());
    const auto noise = [](int, double) { return 1e-6; };
    feed(one, 3.0, noise, bin_of(600.0), [](double) { return 0.0; }, a);
    feed(two, 3.0, noise, bin_of(600.0), [](double) { return 0.0; }, b);
    for (int c : {-500, -20, 0, 26, 400}) EXPECT_EQ(one.noise_density_fs2_per_hz(c), two.noise_density_fs2_per_hz(c));
    EXPECT_FALSE(one.receiver_profile());
    EXPECT_EQ(one.own_floor_fs2(bin_of(600.0)), 0.0);
}

TEST(ReceiverProfile, RefusesBadSettings) {
    HissEstimator hiss(kRate, kFft, config());
    ReceiverProfileConfig c;
    c.quantile = 1.0;
    EXPECT_THROW(hiss.set_receiver_profile(c), std::invalid_argument);
    c = ReceiverProfileConfig{};
    c.time_s = 0.0;
    EXPECT_THROW(hiss.set_receiver_profile(c), std::invalid_argument);
    c = ReceiverProfileConfig{};
    c.smooth_bins = -1;
    EXPECT_THROW(hiss.set_receiver_profile(c), std::invalid_argument);
    c = ReceiverProfileConfig{};
    c.region_db = 0.0;
    EXPECT_THROW(hiss.set_receiver_profile(c), std::invalid_argument);
}

namespace {

// A keyed station through a 300 Hz filter 70 dB above its surroundings, silence (the receiver muted: every bin at the sound card's
// floor, not exact zeros) from 10 s for `silence_s`, then the station again for 10 s. Returns N0 x ENBW at the carrier and the
// detector's level there 1.5 s after the audio returns, FS^2.
std::pair<double, double> after_silence(double silence_s, const ReceiverProfileConfig& c) {
    constexpr double kIn = 1e-6, kOut = 1e-13;
    const int carrier = bin_of(610.0);
    HissEstimator hiss(kRate, kFft, config());
    hiss.set_band(100.0, 3000.0);
    hiss.set_receiver_profile(c);
    std::mt19937 rng(21);
    const double back = 10.0 + silence_s;
    const auto noise = [&](int k, double t) { return t >= 10.0 && t < back ? kOut : filter_noise(k, kIn, kOut); };
    const auto station = [&](double t) { return t >= 10.0 && t < back ? 0.0 : keyed(t, 1e-4); };
    feed(hiss, back + 1.5, noise, carrier, station, rng);
    return {hiss.noise_density_fs2_per_hz(carrier - kFft / 2) * kEnbwHz, hiss.level_fs2(carrier)};
}

}  // namespace

// Silence of 20 s and 60 s (stage 1b: the whole band near the card's floor): the profile holds, so 1.5 s after the audio returns N0
// and the detector's level read the filter's noise again (within 1 and 2 dB).
TEST(ReceiverProfile, HoldsThroughSilenceAndReadsTheFilterAtOnceWhenItReturns) {
    constexpr double kIn = 1e-6;
    for (const double silence_s : {20.0, 60.0}) {
        const auto [n0, level] = after_silence(silence_s, ReceiverProfileConfig{});
        EXPECT_NEAR(10.0 * std::log10(n0 / kIn), 0.0, 1.0) << silence_s;
        EXPECT_NEAR(10.0 * std::log10(level / kIn), 0.0, 2.0) << silence_s;

    }
}

// The detector's own floor c S(k) (own_factor 0.5): a steady tone present from the start stands only 3 dB over it (under the
// detector's 7 dB), while a keyed station's own floor stays under the noise level L, so its floor, max(L, c S), is L.
TEST(ReceiverProfile, TheOwnFloorStopsASteadyToneAndCostsAKeyedStationNothing) {
    constexpr double kIn = 1e-6, kOut = 1e-13;
    const int tone = bin_of(520.0), carrier = bin_of(650.0);
    HissEstimator hiss(kRate, kFft, config());
    hiss.set_band(100.0, 3000.0);
    hiss.set_receiver_profile(ReceiverProfileConfig{});
    std::mt19937 rng(5);
    std::exponential_distribution<double> exp1(1.0);
    for (double t = 0.0; t < 12.0; t += kHopS) {
        SpectrumFrame f;
        f.power_fs2.resize(kFft);
        f.power_db.resize(kFft);
        for (int k = 0; k < kFft; ++k) {
            double p = filter_noise(k, kIn, kOut) * exp1(rng);
            if (k == tone) p += 1e-4;                       // a steady tone 20 dB over the noise per bin
            if (k == carrier) p += keyed(t + 1.0, 1e-4);    // keyed from the start, half the frames
            f.power_fs2[static_cast<std::size_t>(k)] = static_cast<float>(p);
            f.power_db[static_cast<std::size_t>(k)] = static_cast<float>(10.0 * std::log10(p + 1e-20));
        }
        hiss.push(f);
        if (t > 1.1 && t < 1.2) EXPECT_GT(hiss.own_floor_fs2(tone), 1e-4 * 0.5 * 0.9);  // at once from the start's quantile
    }
    const double tone_over_floor_db = 10.0 * std::log10(1e-4 / std::max(hiss.own_floor_fs2(tone), hiss.level_fs2(tone)));
    EXPECT_LT(tone_over_floor_db, 7.0 - 3.0);
    // The keyed station: c S = 0.5 x 0.223 x the noise (key-up share 0.5; derived), 6.5 dB under L.
    EXPECT_LT(hiss.own_floor_fs2(carrier), 0.5 * hiss.level_fs2(carrier));
    EXPECT_NEAR(10.0 * std::log10(hiss.own_floor_fs2(carrier) / (0.5 * -std::log(0.8) * kIn)), 0.0, 1.0);
}

namespace {

// A filter of [lo, hi] Hz at `in` FS^2 per bin, `out` elsewhere.
double band_noise(int k, double lo, double hi, double in, double out) {
    const double f = (k - kFft / 2) * kBinHz;
    return f >= lo && f <= hi ? in : out;
}

struct Reading {
    double n0_db;     // N0 x ENBW at the carrier, dB re the noise there now
    double floor_db;  // the detector's floor there, max(L, own), dB re the noise there now
};

// Runs `noise` and a carrier keyed 0.24 s on, 0.24 s off at 600 Hz (20 dB over the noise per bin), to `until` s; reads at the end
// against `truth`, the noise per bin at the carrier then.
Reading scenario(const std::function<double(int, double)>& noise, double until, double truth, int* restarts = nullptr) {
    const int carrier = bin_of(600.0);
    HissEstimator hiss(kRate, kFft, config());
    hiss.set_band(100.0, 3000.0);
    hiss.set_receiver_profile(ReceiverProfileConfig{});
    std::mt19937 rng(31);
    feed(hiss, until, noise, carrier, [&](double t) { return keyed(t, 100.0 * noise(carrier, t)); }, rng);
    if (restarts) *restarts = static_cast<int>(hiss.profile_restarts());
    const double floor = std::max(hiss.level_fs2(carrier), hiss.own_floor_fs2(carrier));
    return {10.0 * std::log10(hiss.noise_density_fs2_per_hz(carrier - kFft / 2) * kEnbwHz / truth),
            10.0 * std::log10(floor / truth)};
}

}  // namespace

// A filter switched (SSB 300-2700 Hz to a 100 Hz or 200 Hz CW filter at 600 Hz, and back) is a new shape: the profile starts afresh
// (stage 1d) and N0 and the floor read the new filter's noise within 8 s (2 dB): about 1.5 s to see the mismatch, 1 s to start afresh, and the rest for
// the fresh quantile and the detector's 1 s average to settle. Before, the silence hold froze the old shape and N0
// read about 69 dB low for 20-60 s.
TEST(ReceiverProfile, LearnsANewFilterWithinSeconds) {
    constexpr double kIn = 1e-6, kOut = 1e-13;
    for (const double width : {100.0, 200.0}) {
        for (const bool to_cw : {true, false}) {
            const auto noise = [&](int k, double t) {
                const bool cw = (t >= 15.0) == to_cw;
                return cw ? band_noise(k, 600.0 - width / 2, 600.0 + width / 2, kIn, kOut) : band_noise(k, 300.0, 2700.0, kIn, kOut);
            };
            int restarts = 0;
            const Reading r = scenario(noise, 23.0, kIn, &restarts);
            EXPECT_NEAR(r.n0_db, 0.0, 2.0) << width << (to_cw ? " to CW" : " to SSB") << " restarts " << restarts;
            EXPECT_NEAR(r.floor_db, 0.0, 2.0) << width << (to_cw ? " to CW" : " to SSB");
            EXPECT_GE(restarts, 1);
        }
    }
}

// A gain step of -20 dB or +20 dB (AF or RF gain, an attenuator) moves the filter's noise, not the card's floor: a scale, not a shape.
// N0 and the floor follow within 6 s (2 dB; the detector's floor reads its 1 s average, 100 x e^-6 = +1 dB of the old noise
// left after a 20 dB step down; derived); the own floor never stands over the new noise.
TEST(ReceiverProfile, FollowsAGainStepWithinSeconds) {
    constexpr double kOut = 1e-13;
    for (const double step_db : {-20.0, 20.0}) {
        const double after = 1e-6 * std::pow(10.0, step_db / 10.0);
        const auto noise = [&](int k, double t) { return band_noise(k, 450.0, 750.0, t < 15.0 ? 1e-6 : after, kOut); };
        const Reading r = scenario(noise, 21.0, after);
        EXPECT_NEAR(r.n0_db, 0.0, 2.0) << step_db;
        EXPECT_NEAR(r.floor_db, 0.0, 2.0) << step_db;
    }
}

// A radio silent at the start (the card's floor only for 15 s), then a 300 Hz filter's noise and a station: within 6 s N0 and the
// floor read the filter's noise (2 dB). Before, 60-68 dB low for 18 s.
TEST(ReceiverProfile, LearnsTheFilterWhenTheRadioComesOn) {
    constexpr double kIn = 1e-6, kOut = 1e-13;
    const auto noise = [&](int k, double t) { return t < 15.0 ? kOut : band_noise(k, 450.0, 750.0, kIn, kOut); };
    const Reading r = scenario(noise, 21.0, kIn);
    EXPECT_NEAR(r.n0_db, 0.0, 2.0);
    EXPECT_NEAR(r.floor_db, 0.0, 2.0);
}

// A keyed station's own bins (stage 1c): its key-down frames lift the bins' 10% quantile by 1 / f (3.3 dB at f = 0.5), which,
// through S~, lifted N0 at the station itself and the floor there; tracked over the bin's key-up frames only, N0 at the carrier reads
// the noise within 1 dB with two stations 31 Hz apart on an SSB filter.
TEST(ReceiverProfile, AStationsOwnKeyingDoesNotLiftItsNoise) {
    constexpr double kIn = 1e-6, kOut = 1e-13;
    const int a = bin_of(575.0), b = bin_of(544.0);
    HissEstimator hiss(kRate, kFft, config());
    hiss.set_band(100.0, 3000.0);
    hiss.set_receiver_profile(ReceiverProfileConfig{});
    std::mt19937 rng(41);
    std::exponential_distribution<double> exp1(1.0);
    for (double t = 0.0; t < 30.0; t += kHopS) {
        SpectrumFrame f;
        f.power_fs2.resize(kFft);
        f.power_db.resize(kFft);
        for (int k = 0; k < kFft; ++k) {
            double p = band_noise(k, 300.0, 2700.0, kIn, kOut) * exp1(rng);
            for (const int c : {a, b})  // each station over its bin and, 6 dB down, the two beside (a Hann main lobe)
                if (std::abs(k - c) <= 1) p += keyed(t + (c == b ? 0.24 : 0.0) + 1.0, (k == c ? 1e-4 : 2.5e-5));
            f.power_fs2[static_cast<std::size_t>(k)] = static_cast<float>(p);
            f.power_db[static_cast<std::size_t>(k)] = static_cast<float>(10.0 * std::log10(p + 1e-20));
        }
        hiss.push(f);
    }
    EXPECT_NEAR(10.0 * std::log10(hiss.noise_density_fs2_per_hz(a - kFft / 2) * kEnbwHz / kIn), 0.0, 1.0);
    EXPECT_NEAR(10.0 * std::log10(hiss.level_fs2(a) / kIn), 0.0, 1.0);
}

namespace {

// Transmitting (the owner, 2026-11-29: the receiver's audio then carries the sidetone): from 10 s for `over_s`, semi break-in mutes
// the receiver (every bin at the card's floor) but for the sidetone keyed at the pitch, 40 dB over the receiver's noise per bin; QSK
// mutes it only during the key-downs, its noise back in the key-ups. A 300 Hz filter 70 dB above its surroundings, a station
// keyed at 650 Hz while receiving. Returns N0 and the floor at the station 1.5 s and 4 s after reception resumes, dB re its noise.
std::array<double, 4> transmitting(double over_s, bool qsk) {
    constexpr double kIn = 1e-6, kOut = 1e-13;
    const int station = bin_of(650.0), pitch = bin_of(600.0);
    HissEstimator hiss(kRate, kFft, config());
    hiss.set_band(100.0, 3000.0);
    hiss.set_receiver_profile(ReceiverProfileConfig{});
    std::mt19937 rng(51);
    std::exponential_distribution<double> exp1(1.0);
    const double back = 10.0 + over_s;
    std::array<double, 4> out{};
    for (double t = 0.0; t < back + 4.0; t += kHopS) {
        const bool sending = t >= 10.0 && t < back;
        const bool key_down = sending && std::fmod(t - 10.0, 0.20) < 0.10;  // the sidetone: 12 WPM dots
        const bool muted = sending && (!qsk || key_down);
        SpectrumFrame f;
        f.power_fs2.resize(kFft);
        f.power_db.resize(kFft);
        for (int k = 0; k < kFft; ++k) {
            double p = (muted ? kOut : filter_noise(k, kIn, kOut)) * exp1(rng);
            if (key_down && std::abs(k - pitch) <= 1) p += (k == pitch ? 1e-2 : 2.5e-3);
            if (!sending && k == station) p += keyed(t, 1e-4);
            f.power_fs2[static_cast<std::size_t>(k)] = static_cast<float>(p);
            f.power_db[static_cast<std::size_t>(k)] = static_cast<float>(10.0 * std::log10(p + 1e-20));
        }
        hiss.push(f);
        for (const auto [after, at] : {std::pair{1.5, 0}, std::pair{4.0, 2}}) {
            if (out[static_cast<std::size_t>(at)] == 0.0 && t >= back + after) {
                out[static_cast<std::size_t>(at)] = 10.0 * std::log10(hiss.noise_density_fs2_per_hz(station - kFft / 2) * kEnbwHz / kIn);
                out[static_cast<std::size_t>(at) + 1] =
                    10.0 * std::log10(std::max(hiss.level_fs2(station), hiss.own_floor_fs2(station)) / kIn);
            }
        }
    }
    return out;
}

}  // namespace

// Semi break-in (15 s and 60 s overs): the sidetone's key-ups are silence and its key-downs are bridged (stage 1b), so nothing of
// the transmission is learned: N0 and the floor at a station read its noise 1.5 s after reception resumes (within 2 dB), and the
// sidetone leaves no own floor behind. QSK (the noise back between the elements): the shape changes and is learned afresh when
// reception resumes, N0 and the floor right within 4 s (2 dB).
TEST(ReceiverProfile, ASidetoneWhileTransmittingIsNotLearned) {
    for (const double over_s : {15.0, 60.0}) {
        const auto semi = transmitting(over_s, false);
        EXPECT_NEAR(semi[0], 0.0, 2.0) << "semi break-in, " << over_s << " s: N0 at 1.5 s";
        EXPECT_NEAR(semi[1], 0.0, 2.0) << "semi break-in, " << over_s << " s: floor at 1.5 s";
    }
    const auto qsk = transmitting(20.0, true);
    EXPECT_NEAR(qsk[2], 0.0, 2.0) << "QSK: N0 at 4 s";
    EXPECT_NEAR(qsk[3], 0.0, 2.0) << "QSK: floor at 4 s";
}
