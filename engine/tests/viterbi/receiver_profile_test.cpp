// The hiss estimator's receiver profile (ReceiverProfileConfig, HissEstimator::set_receiver_profile): receiver audio's noise floor
// learned per frequency, in place of the percentile across +/-2 kHz that a narrow CW filter's near-silence pulls tens of dB low.
#include "kz4ap/viterbi/hiss.hpp"

#include "kz4ap/spectrum.hpp"
#include "kz4ap/viterbi/config.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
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
    // A keyed carrier's own floor (S / xi) is the noise of its key-ups, high by its key-down share: with key-up frames a share f of
    // the frames, P(p < S) = f (1 - e^(-S / mean)) = q gives S / xi = -ln(1 - q / f) / xi x the mean, +3.3 dB at f = 0.5 (derived).
    const double own_db = 10.0 * std::log10(profile.own_floor_fs2(carrier) / kIn);
    EXPECT_NEAR(own_db, 10.0 * std::log10(-std::log(1.0 - 0.1 / 0.5) / -std::log(0.9)), 1.0) << own_db;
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
