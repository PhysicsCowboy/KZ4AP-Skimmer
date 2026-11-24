#include "kz4ap/birth_screen.hpp"
#include "kz4ap/signal_detector.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <random>
#include <stdexcept>
#include <vector>

using namespace kz4ap;

namespace {

// The engine's band analyzer at 192 kHz: 8 192 bins of 23.4375 Hz, a frame every 4 096 samples (21.33 ms).
constexpr int kRate = 192000;
constexpr int kN = 8192;
constexpr int kHop = 4096;
constexpr double kBinHz = static_cast<double>(kRate) / kN;
constexpr double kN0 = 1e-12;                   // FS^2/Hz
constexpr double kNoiseBin = kN0 * 1.5 * kBinHz;  // FS^2 a bin (ENBW 1.5 bins)

// A frame of noise alone: each bin's power exponential of mean kNoiseBin (independent bins; the Hann window's correlate, which
// only narrows the sum's spread less than this assumes).
std::vector<float> noise_frame(std::mt19937& rng) {
    std::exponential_distribution<double> e(1.0);
    std::vector<float> f(kN);
    for (float& p : f) p = static_cast<float>(kNoiseBin * e(rng));
    return f;
}

// The bin of freq_hz in a frame.
int bin_of(double freq_hz) { return static_cast<int>(std::lround(freq_hz / kBinHz)) + kN / 2; }

}  // namespace

TEST(BirthScreen, NoiseAloneReadsKeyed) {
    BirthScreen s(kRate, kN, kHop, 1.5, 23.0, 6.0, 2, 0.5, 0.0);
    std::mt19937 rng(1);
    for (int k = 0; k < 200; ++k) {
        s.push(noise_frame(rng));
        for (double f : {-50000.0, 0.0, 1234.0, 70000.0}) EXPECT_TRUE(s.keyed(f, kN0)) << "frame " << k << " at " << f << " Hz";
    }
}

TEST(BirthScreen, ASteadyStrongSignalIsHeldAndAKeyedOneIsNot) {
    BirthScreen s(kRate, kN, kHop, 1.5, 23.0, 6.0, 2, 0.5, 0.0);
    EXPECT_EQ(s.half_bins(), 1);
    EXPECT_EQ(s.window_frames(), 70u);  // round(1.5 s / 21.33 ms)
    std::mt19937 rng(2);
    const double steady_hz = 3000.0, keyed_hz = -8000.0;
    EXPECT_TRUE(s.keyed(steady_hz, kN0));  // nothing held yet: nothing is held back
    for (int k = 0; k < 140; ++k) {
        std::vector<float> f = noise_frame(rng);
        f[static_cast<std::size_t>(bin_of(steady_hz))] += static_cast<float>(100.0 * kNoiseBin);  // +20 dB re a bin's noise, always
        if ((k / 4) % 2 == 1) f[static_cast<std::size_t>(bin_of(keyed_hz))] += static_cast<float>(100.0 * kNoiseBin);  // 85 ms off, 85 on
        s.push(f);
        EXPECT_TRUE(s.keyed(keyed_hz, kN0)) << "frame " << k;
    }
    EXPECT_FALSE(s.keyed(steady_hz, kN0));
    // The steady one's bins a bin away read its power too: held there as well; three bins away it is not in the sum.
    EXPECT_FALSE(s.keyed(steady_hz + kBinHz, kN0));
    EXPECT_TRUE(s.keyed(steady_hz + 3 * kBinHz, kN0));
    // No noise estimate yet: nothing is held back.
    EXPECT_TRUE(s.keyed(steady_hz, 0.0));
}

TEST(BirthScreen, OneGapLeavesASignalSteadyAndKeyingWithinTheWindowDoesNot) {
    BirthScreen s(kRate, kN, kHop, 1.0, 23.0, 6.0, 2, 0.5, 0.0);  // 47 frames, lit 23 frames at a stretch
    std::mt19937 rng(3);
    const double f_hz = 500.0;
    const auto frame = [&](bool on) {
        std::vector<float> f = noise_frame(rng);
        if (on) f[static_cast<std::size_t>(bin_of(f_hz))] += static_cast<float>(1000.0 * kNoiseBin);
        s.push(f);
    };
    for (int k = 0; k < 60; ++k) frame(true);
    EXPECT_FALSE(s.keyed(f_hz, kN0));
    for (int k = 0; k < 5; ++k) frame(false);  // one gap, as between two FT8 transmissions: two changes
    EXPECT_FALSE(s.keyed(f_hz, kN0));
    for (int k = 0; k < 30; ++k) frame(true);
    EXPECT_FALSE(s.keyed(f_hz, kN0));
    frame(false);  // two key-ups more: six changes within the window
    frame(true);
    frame(false);
    EXPECT_TRUE(s.keyed(f_hz, kN0));
    for (int k = 0; k < 40; ++k) {
        frame(true);
        EXPECT_TRUE(s.keyed(f_hz, kN0)) << "frame " << k;  // still within the last 47
    }
    for (int k = 0; k < 10; ++k) frame(true);
    EXPECT_FALSE(s.keyed(f_hz, kN0));
    // Every frame dark, as a weak station's at the noise: nothing lit at a stretch, never held.
    for (int k = 0; k < 60; ++k) frame(false);
    EXPECT_TRUE(s.keyed(f_hz, kN0));
}

TEST(BirthScreen, NoChangeAllowedHoldsOnlyASignalLitThroughout) {
    BirthScreen s(kRate, kN, kHop, 1.0, 23.0, 6.0, 0, 1.0, 0.0);
    std::mt19937 rng(6);
    const double f_hz = 500.0;
    for (int k = 0; k < 60; ++k) {
        std::vector<float> f = noise_frame(rng);
        if (k != 30) f[static_cast<std::size_t>(bin_of(f_hz))] += static_cast<float>(1000.0 * kNoiseBin);
        s.push(f);
    }
    EXPECT_TRUE(s.keyed(f_hz, kN0));  // the key-up at frame 30 is within the last 47
    for (int k = 0; k < 30; ++k) {
        std::vector<float> f = noise_frame(rng);
        f[static_cast<std::size_t>(bin_of(f_hz))] += static_cast<float>(1000.0 * kNoiseBin);
        s.push(f);
    }
    EXPECT_FALSE(s.keyed(f_hz, kN0));
}

TEST(BirthScreen, AStrongStationsShortGapsReadDarkWithinTheDropOfItsMarks) {
    // Marks at +36 dB re a bin's noise, gaps at +7 dB (a window's skirt still on a mark): above dark_db, so without the drop the gaps
    // read lit and the station steady; 10 dB under its marks they read dark.
    std::mt19937 rng(7);
    BirthScreen without(kRate, kN, kHop, 1.5, 23.0, 6.0, 2, 0.5, 0.0), with(kRate, kN, kHop, 1.5, 23.0, 6.0, 2, 0.5, 10.0);
    const double f_hz = 1500.0;
    for (int k = 0; k < 100; ++k) {
        std::vector<float> f(kN, static_cast<float>(kNoiseBin));
        f[static_cast<std::size_t>(bin_of(f_hz))] = static_cast<float>(kNoiseBin * (k % 5 == 4 ? 15.0 : 4000.0));
        without.push(f);
        with.push(f);
    }
    EXPECT_FALSE(without.keyed(f_hz, kN0));
    EXPECT_TRUE(with.keyed(f_hz, kN0));
    // A steady signal whose bins move by 6 dB (an FT8 signal's tones across them) stays lit within 10 dB: held either way.
    BirthScreen steady(kRate, kN, kHop, 1.5, 23.0, 6.0, 2, 0.5, 10.0);
    for (int k = 0; k < 100; ++k) {
        std::vector<float> f = noise_frame(rng);
        f[static_cast<std::size_t>(bin_of(f_hz))] += static_cast<float>(kNoiseBin * (k % 3 == 0 ? 250.0 : 1000.0));
        steady.push(f);
    }
    EXPECT_FALSE(steady.keyed(f_hz, kN0));
}

TEST(BirthScreen, AWeakSteadySignalIsNotHeld) {
    // +1 dB re a bin's noise, steady: the noise brings the three bins' sum below 6 dB re their noise often.
    BirthScreen s(kRate, kN, kHop, 1.5, 23.0, 6.0, 2, 0.5, 0.0);
    std::mt19937 rng(4);
    const double f_hz = -2000.0;
    for (int k = 0; k < 300; ++k) {
        std::vector<float> f = noise_frame(rng);
        f[static_cast<std::size_t>(bin_of(f_hz))] += static_cast<float>(1.26 * kNoiseBin);
        s.push(f);
        if (k >= 70) EXPECT_TRUE(s.keyed(f_hz, kN0)) << "frame " << k;
    }
}

TEST(BirthScreen, KeepsMoreThanTheWindowWhenAsked) {
    BirthScreen s(kRate, kN, kHop, 0.5, 0.0, 6.0, 2, 0.5, 0.0, 4.0);
    std::mt19937 rng(5);
    for (int k = 0; k < 300; ++k) s.push(noise_frame(rng));
    EXPECT_EQ(s.frames_held(), 188u);  // round(4 s / 21.33 ms)
    EXPECT_EQ(s.window_frames(), 23u);
    EXPECT_EQ(s.half_bins(), 0);
    EXPECT_EQ(s.band_power(0.0, 0, 188), 0.0);  // older than held
}

TEST(BirthScreen, RefusesValuesThatAreNotAMeasure) {
    EXPECT_THROW(BirthScreen(kRate, kN, kHop, 0.0, 23.0, 6.0, 2, 0.0, 0.0), std::invalid_argument);
    EXPECT_THROW(BirthScreen(kRate, kN, kHop, 1.0, -1.0, 6.0, 2, 0.5, 0.0), std::invalid_argument);
    EXPECT_THROW(BirthScreen(kRate, kN, kHop, 1.0, 23.0, std::nan(""), 2, 0.5, 0.0), std::invalid_argument);
    EXPECT_THROW(BirthScreen(kRate, kN, 0, 1.0, 23.0, 6.0, 2, 0.5, 0.0), std::invalid_argument);
    EXPECT_THROW(BirthScreen(kRate, kN, kHop, 1.0, 23.0, 6.0, -1, 0.5, 0.0), std::invalid_argument);
    EXPECT_THROW(BirthScreen(kRate, kN, kHop, 1.0, 23.0, 6.0, 2, 1.5, 0.0), std::invalid_argument);
    EXPECT_THROW(BirthScreen(kRate, kN, kHop, 1.0, 23.0, 6.0, 2, 0.5, -1.0), std::invalid_argument);
    BirthScreen s(kRate, kN, kHop, 1.0, 23.0, 6.0, 2, 0.5, 0.0);
    EXPECT_THROW(s.push(std::vector<float>(kN - 1)), std::invalid_argument);
}

namespace {

DetectorConfig small_detector() {
    DetectorConfig c;
    c.sample_rate = 25600;
    c.fft_size = 256;  // 100 Hz bins
    c.hop = 128;       // 5 ms frames
    c.average_s = 0.05;
    c.birth_s = 0.5;
    c.death_s = 2.0;
    return c;
}

SpectrumFrame peak_frame(double t) {
    SpectrumFrame f;
    f.time_s = t;
    f.power_db.assign(256, -100.0f);
    f.power_db[200] = -70.0f;
    return f;
}

}  // namespace

TEST(BirthScreen, TheDetectorHoldsAScreenedCandidateAndBearsItOnceItPasses) {
    bool pass = false;
    int asked = 0;
    SignalDetector d(small_detector());
    d.set_birth_screen([&](double freq_hz) {
        ++asked;
        EXPECT_NEAR(freq_hz, (200 - 128) * 100.0, 50.0);
        return pass;
    });
    double born_at = -1.0, first_seen = -1.0;
    for (int i = 0; i < 400; ++i) {
        const double t = (i + 1) * 128.0 / 25600.0;
        if (t >= 1.5) pass = true;
        const DetectorUpdate u = d.process(peak_frame(t));
        if (t > 0.6 && t < 1.5) {
            EXPECT_EQ(d.screened(), 1u) << t;
        }
        if (!u.born.empty()) {
            ASSERT_LT(born_at, 0.0) << "born twice";
            born_at = t;
            first_seen = u.born.front().start_time_s;
        }
    }
    // Held from 0.55 s (warm-up and persistence) to 1.5 s, asked each frame, then born on the first frame it passed, at once.
    EXPECT_NEAR(born_at, 1.5, 0.006);
    EXPECT_LT(first_seen, 0.1);  // when the candidate was first seen
    EXPECT_GT(asked, 150);
    EXPECT_EQ(d.screened(), 0u);
}

TEST(BirthScreen, TheDetectorWithoutAScreenIsUnchanged) {
    SignalDetector a(small_detector()), b(small_detector());
    b.set_birth_screen([](double) { return true; });
    for (int i = 0; i < 300; ++i) {
        const double t = (i + 1) * 128.0 / 25600.0;
        const DetectorUpdate ua = a.process(peak_frame(t)), ub = b.process(peak_frame(t));
        ASSERT_EQ(ua.born.size(), ub.born.size()) << t;
        for (std::size_t k = 0; k < ua.born.size(); ++k) {
            EXPECT_EQ(ua.born[k].id, ub.born[k].id);
            EXPECT_EQ(ua.born[k].freq_hz, ub.born[k].freq_hz);
            EXPECT_EQ(ua.born[k].start_time_s, ub.born[k].start_time_s);
        }
    }
}
