// Listening live (live_listen.hpp): the chain's frequency response (the CW filter's passband and stopband, the decimator's
// aliases), the pitch, the resamplers at the device rates, the delay it states, tuning (drift, a new station, silence), the
// volume, and the AGC's levels: a tone held at the target, an edge's overshoot under the look-ahead, the hang and the decay, and
// the noise brought to its stated level below the target.
#include "kz4ap/live_listen.hpp"

#include "test_signals.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdio>
#include <numbers>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace kz4ap;

namespace {

constexpr int kIn = 192000;
constexpr int kOut = 48000;

double db20(double ratio) { return 20.0 * std::log10(ratio); }

// A complex tone A exp(j 2 pi f n / rate), n from `first`.
std::vector<Sample> tone(int rate, double f_hz, double amplitude, std::size_t count, std::size_t first = 0) {
    std::vector<Sample> x(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double ph = 2.0 * std::numbers::pi * std::fmod(f_hz * static_cast<double>(first + i) / rate, 1.0);
        x[i] = Sample(static_cast<float>(amplitude * std::cos(ph)), static_cast<float>(amplitude * std::sin(ph)));
    }
    return x;
}

// The listener over x in blocks of `block` samples (20 ms at 192 kHz, a file's read at 1x).
std::vector<float> run(LiveListener& l, const std::vector<Sample>& x, std::size_t block = 3840) {
    std::vector<float> out;
    for (std::size_t at = 0; at < x.size(); at += block)
        l.push(std::span<const Sample>(x).subspan(at, std::min(block, x.size() - at)), out);
    return out;
}

// sqrt(2 mean y^2) over [from, to): a real tone's amplitude.
double amplitude_of(const std::vector<float>& y, std::size_t from, std::size_t to) {
    double p = 0.0;
    for (std::size_t i = from; i < to; ++i) p += static_cast<double>(y[i]) * y[i];
    return std::sqrt(2.0 * p / static_cast<double>(to - from));
}

// A real tone's frequency over [from, to) from its upward zero crossings (interpolated linearly), Hz.
double frequency_of(const std::vector<float>& y, int rate, std::size_t from, std::size_t to) {
    double first = -1.0, last = -1.0;
    int crossings = 0;
    for (std::size_t i = from + 1; i < to; ++i)
        if (y[i - 1] < 0.0f && y[i] >= 0.0f) {
            const double t = (static_cast<double>(i - 1) + y[i - 1] / (y[i - 1] - y[i])) / rate;
            if (first < 0.0) first = t;
            last = t;
            ++crossings;
        }
    return (crossings - 1) / (last - first);
}

LiveListenConfig fixed_gain(double pitch = 600.0, double bandwidth = 500.0, int out_rate = kOut, int in_rate = kIn) {
    LiveListenConfig c;
    c.input_rate = in_rate;
    c.output_rate = out_rate;
    c.pitch_hz = pitch;
    c.bandwidth_hz = bandwidth;
    c.volume_db = 0.0;
    c.agc.enabled = false;  // 0 dB
    return c;
}

// The chain's gain for a complex tone delta_hz from the station, dB re unity, AGC off: the output's amplitude over the input's,
// over 0.3 s after 0.2 s of settling.
double gain_db(const LiveListenConfig& c, double station_hz, double delta_hz) {
    LiveListener l(c);
    l.tune(station_hz, true);
    const std::vector<float> y = run(l, tone(c.input_rate, station_hz + delta_hz, 0.5, static_cast<std::size_t>(0.5 * c.input_rate)));
    const auto from = static_cast<std::size_t>(0.2 * c.output_rate);
    return db20(amplitude_of(y, from, y.size()) / 0.5);
}

}  // namespace

// The CW filter as stated (listen_filter_taps at the baseband rate) through the whole chain: within 0.05 dB of unity for
// |delta| <= 0.3 B, 6.02 dB down (within 0.15 dB) at B / 2, at least 80 dB down for |delta| >= 0.7 B, both sides, at three widths.
TEST(LiveListener, PassesTheCwFiltersBandAndStopsTheRest) {
    for (const double b : {100.0, 500.0, 1000.0}) {
        const LiveListenConfig c = fixed_gain(std::max(600.0, 0.7 * b + 100.0), b);  // a pitch the filter is centered on (no shift)
        for (const double sign : {-1.0, 1.0}) {
            for (const double d : {0.0, 0.15 * b, 0.3 * b}) EXPECT_NEAR(gain_db(c, 7000.0, sign * d), 0.0, 0.05) << b << " " << sign * d;
            EXPECT_NEAR(gain_db(c, 7000.0, sign * 0.5 * b), -6.02, 0.15) << b;
            for (const double d : {0.7 * b, 0.7 * b + 50.0, 1500.0, 2900.0}) EXPECT_LT(gain_db(c, 7000.0, sign * d), -80.0) << b << " " << sign * d;
        }
    }
}

// The decimator's aliases: tones near the baseband rate's multiples away (where its stopband folds onto the station) are at
// least 80 dB down.
TEST(LiveListener, StopsTheDecimatorsAliases) {
    const LiveListenConfig c = fixed_gain();
    for (const double d : {3000.0, 4500.0, 6000.0, 6100.0, 12000.0, 24000.0, 60000.0}) {
        EXPECT_LT(gain_db(c, -20000.0, d), -80.0) << d;
        EXPECT_LT(gain_db(c, -20000.0, -d), -80.0) << -d;
    }
}

// The station comes out at the pitch (within 0.02 Hz: the zero-crossing count's own error at 8000 samples/s is about 0.01 Hz); a
// tone delta_hz off it at pitch + delta_hz, at every device rate offered and the radio's
// rates.
TEST(LiveListener, PutsTheStationAtThePitch) {
    for (const int out_rate : {8000, 44100, 48000, 96000})
        for (const int in_rate : {96000, 192000, 768000})
            for (const double pitch : {400.0, 600.0, 1000.0})
                for (const double delta : {0.0, 100.0, -60.0}) {
                    LiveListener l(fixed_gain(pitch, 500.0, out_rate, in_rate));
                    l.tune(-31250.0, true);
                    const std::vector<float> y = run(l, tone(in_rate, -31250.0 + delta, 0.1, static_cast<std::size_t>(0.4 * in_rate)), in_rate / 50);
                    const auto from = static_cast<std::size_t>(0.1 * out_rate);
                    EXPECT_NEAR(frequency_of(y, out_rate, from, y.size()), pitch + delta, 0.02) << out_rate << " " << in_rate << " " << pitch;
                    EXPECT_NEAR(db20(amplitude_of(y, from, y.size()) / 0.1), 0.0, 0.05) << out_rate << " " << in_rate << " " << pitch;
                }
}

// A wide filter at a low pitch is moved up so that the band stays above 0 Hz, the station still at the pitch and in the flat
// passband; one too wide for the pitch is refused.
TEST(LiveListener, ShiftsAWideFilterAboveZeroHz) {
    const LiveListenConfig c = fixed_gain(300.0, 750.0);
    LiveListener l(c);
    EXPECT_DOUBLE_EQ(l.filter_center_hz(), 525.0);
    EXPECT_NEAR(gain_db(c, 1000.0, 0.0), 0.0, 0.05);
    // The image below 0 Hz: a tone 300 + 225 Hz below the station would come out at -225 Hz of audio, folded onto +225 Hz; it is
    // in the stopband (750 Hz from the filter's center at baseband, its stopband from 525 Hz).
    EXPECT_LT(gain_db(c, 1000.0, -525.0), -80.0);
    EXPECT_THROW(LiveListener(fixed_gain(300.0, 800.0)), std::invalid_argument);
    EXPECT_THROW(LiveListener(fixed_gain(150.0, 300.0)), std::invalid_argument);
    EXPECT_THROW(LiveListener(fixed_gain(600.0, 50.0)), std::invalid_argument);
    EXPECT_THROW(LiveListener(fixed_gain(600.0, 1100.0)), std::invalid_argument);
    EXPECT_DOUBLE_EQ(LiveListener::max_bandwidth_hz(200.0), 500.0);
    EXPECT_DOUBLE_EQ(LiveListener::max_bandwidth_hz(600.0), 1000.0);
}

// delay_s() is the chain's delay: a key-down edge's half-amplitude point comes out that much after it went in (within 0.2 ms).
TEST(LiveListener, StatesItsDelay) {
    for (const double b : {100.0, 200.0, 500.0}) {
        const LiveListenConfig c = fixed_gain(600.0, b);
        LiveListener l(c);
        l.tune(5000.0, true);
        // Silence to 0.3 s, then the carrier; the output's envelope by |analytic| is not needed: the edge is slow against the
        // pitch's cycle, so its half-amplitude point is found from a cycle-by-cycle peak.
        std::vector<Sample> x(static_cast<std::size_t>(0.3 * kIn), Sample(0.0f, 0.0f));
        const std::vector<Sample> on = tone(kIn, 5000.0, 0.5, static_cast<std::size_t>(0.4 * kIn), x.size());
        x.insert(x.end(), on.begin(), on.end());
        const std::vector<float> y = run(l, x);
        // The edge is a step through the linear-phase chain: its envelope crosses half its height at the chain's delay (derived).
        // The envelope: 2 y exp(-j 2 pi 600 t) under a Hann window of 320 samples (eight cycles of the 1200 Hz term it removes;
        // a plain average leaves that term at |z'| / (2 omega) while the edge rises, a box's slope at 1200 Hz), symmetric, so it
        // stands for the time of its middle, 159.5 samples before its last.
        const std::size_t w = 320;
        std::vector<double> hann(w);
        double hann_sum = 0.0;
        for (std::size_t k = 0; k < w; ++k) {
            hann[k] = std::pow(std::sin(std::numbers::pi * (static_cast<double>(k) + 0.5) / w), 2.0);
            hann_sum += hann[k];
        }
        double crossing = -1.0, last = 0.0;
        for (std::size_t i = w - 1; i < y.size() && crossing < 0.0; ++i) {
            std::complex<double> sum = 0.0;
            for (std::size_t k = 0; k < w; ++k) {
                const std::size_t n = i + 1 - w + k;
                sum += hann[k] * 2.0 * y[n] * std::polar(1.0, -2.0 * std::numbers::pi * 600.0 * static_cast<double>(n) / kOut);
            }
            const double e = std::abs(sum) / hann_sum;
            if (e >= 0.25 && last < 0.25) crossing = (static_cast<double>(i) - 1.0 + (0.25 - last) / (e - last) - 159.5) / kOut;
            last = e;
        }
        std::printf("B = %.0f Hz: edge measured %.3f ms after it went in, delay_s() %.3f ms\n", b, 1000.0 * (crossing - 0.3),
                    1000.0 * l.delay_s());
        EXPECT_NEAR(crossing - 0.3, l.delay_s(), 0.00005) << b;
    }
}

// A drift within the deadband leaves the pitch; past it the mixer moves, phase-continuous: no gap, the level unchanged.
TEST(LiveListener, FollowsADriftWithoutAGap) {
    LiveListener l(fixed_gain());
    l.tune(2000.0, true);
    const std::vector<Sample> x = tone(kIn, 2020.0, 0.5, static_cast<std::size_t>(1.2 * kIn));
    std::vector<float> y;
    const std::size_t half = static_cast<std::size_t>(0.6 * kIn);
    l.push(std::span<const Sample>(x).first(half), y);
    l.tune(2004.0, false);  // within the deadband: still tuned to 2000 Hz
    ASSERT_TRUE(l.tuned_hz());
    EXPECT_DOUBLE_EQ(*l.tuned_hz(), 2000.0);
    const std::size_t before = y.size();
    l.tune(2020.0, false);
    l.push(std::span<const Sample>(x).subspan(half), y);
    EXPECT_NEAR(frequency_of(y, kOut, static_cast<std::size_t>(0.2 * kOut), before), 620.0, 0.01);
    EXPECT_NEAR(frequency_of(y, kOut, before + static_cast<std::size_t>(0.1 * kOut), y.size()), 600.0, 0.01);
    // No sample of the move dips: the amplitude stays 0.5 FS through it (every cycle's peak within 0.5 dB).
    const std::size_t cycle = static_cast<std::size_t>(kOut / 600.0) + 1;
    const auto through = before + static_cast<std::size_t>(l.delay_s() * kOut) + 8 * cycle;
    for (std::size_t i = before - 4 * cycle; i < through; i += cycle) {
        float peak = 0.0f;
        for (std::size_t k = i; k < i + cycle; ++k) peak = std::max(peak, std::abs(y[k]));
        EXPECT_NEAR(db20(peak / 0.5), 0.0, 0.5) << i;
    }
}

// A new station: the output ramps down over kRampS, starts again fresh, and ramps up at the new station's level, with no sample
// above either station's amplitude; the gap is under one block plus the chain's delay and the ramp.
TEST(LiveListener, SwitchesToANewStationWithoutAClick) {
    LiveListener l(fixed_gain());
    l.tune(1000.0, true);
    std::vector<Sample> x = tone(kIn, 1000.0, 0.4, static_cast<std::size_t>(1.0 * kIn));
    const std::vector<Sample> other = tone(kIn, 9000.0, 0.2, x.size());
    for (std::size_t i = 0; i < x.size(); ++i) x[i] += other[i];
    std::vector<float> y;
    const std::size_t half = static_cast<std::size_t>(0.5 * kIn);
    for (std::size_t at = 0; at < half; at += 3840) l.push(std::span<const Sample>(x).subspan(at, 3840), y);
    const std::size_t before = y.size();
    l.tune(9100.0, true);  // the other station, 100 Hz off: heard at 500 Hz
    for (std::size_t at = half; at < x.size(); at += 3840) l.push(std::span<const Sample>(x).subspan(at, std::min<std::size_t>(3840, x.size() - at)), y);
    EXPECT_NEAR(frequency_of(y, kOut, static_cast<std::size_t>(0.2 * kOut), before), 600.0, 0.01);
    EXPECT_NEAR(frequency_of(y, kOut, before + static_cast<std::size_t>(0.1 * kOut), y.size()), 500.0, 0.01);
    EXPECT_NEAR(db20(amplitude_of(y, before + static_cast<std::size_t>(0.1 * kOut), y.size()) / 0.2), 0.0, 0.05);
    float most = 0.0f;
    for (std::size_t i = before - 1000; i < y.size(); ++i) most = std::max(most, std::abs(y[i]));
    EXPECT_LE(most, 0.4f * 1.001f);
    // The gap: from the switch until the new station is back at half its amplitude.
    std::size_t quiet = before;
    while (quiet < y.size() && y[quiet] != 0.0f) ++quiet;
    EXPECT_LT(static_cast<double>(quiet - before) / kOut, LiveListener::kRampS + 0.0005);  // the old station ramps out first
    std::size_t back = quiet;
    while (back < y.size() && std::abs(y[back]) < 0.1f) ++back;
    EXPECT_LT(static_cast<double>(back - before) / kOut, 0.020 + l.delay_s() + LiveListener::kRampS + 0.002);
}

// The same with the AGC on, from a strong station to one 40 dB weaker, and a change of width on the strong one: the AGC starts
// afresh with an empty look-ahead, so no sample after the switch passes the target by more than 1 dB (the review found the old
// station's look-ahead played at the new gain: up to 13.9 FS).
TEST(LiveListenerAgc, SwitchesWithoutABurst) {
    LiveListenConfig c;
    c.volume_db = 0.0;
    std::vector<Sample> x = tone(kIn, 1000.0, 0.4, static_cast<std::size_t>(2.0 * kIn));
    const std::vector<Sample> weak = tone(kIn, 9000.0, 0.004, x.size());
    // Both keyed in dits of 60 ms, so the noise estimate sees the gaps.
    const auto dit = static_cast<std::size_t>(0.06 * kIn);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = (i / dit) % 2 == 0 ? x[i] + weak[i] : Sample(0.0f, 0.0f);
    test::add_portable_noise(x, 1e-5, 13);
    const double limit = c.agc.target_fs * std::pow(10.0, 1.0 / 20.0);
    const auto after = [&](const auto& change) {
        LiveListener l(c);
        l.tune(1000.0, true);
        std::vector<float> y;
        const std::size_t half = x.size() / 2;
        for (std::size_t at = 0; at < half; at += 3840) l.push(std::span<const Sample>(x).subspan(at, 3840), y);
        const std::size_t before = y.size();
        change(l);
        for (std::size_t at = half; at < x.size(); at += 3840) l.push(std::span<const Sample>(x).subspan(at, std::min<std::size_t>(3840, x.size() - at)), y);
        float most = 0.0f, late = 0.0f;
        for (std::size_t i = before; i < y.size(); ++i) most = std::max(most, std::abs(y[i]));
        for (std::size_t i = y.size() - kOut / 4; i < y.size(); ++i) late = std::max(late, std::abs(y[i]));
        return std::pair(static_cast<double>(most), static_cast<double>(late));  // the key-down level at the end, its peak
    };
    const auto [switch_peak, switch_level] = after([](LiveListener& l) { l.tune(9000.0, true); });
    std::printf("switch to a station 40 dB weaker: peak %.4f FS after it, level %.4f FS\n", switch_peak, switch_level);
    EXPECT_LT(switch_peak, limit);
    EXPECT_NEAR(db20(switch_level / c.agc.target_fs), 0.0, 1.0);
    const auto [width_peak, width_level] = after([](LiveListener& l) { l.set_pitch_and_bandwidth(600.0, 500.0); });
    std::printf("a change of width: peak %.4f FS after it, level %.4f FS\n", width_peak, width_level);
    EXPECT_LT(width_peak, limit);
    EXPECT_NEAR(db20(width_level / c.agc.target_fs), 0.0, 1.0);
}

// Whatever the gain, no sample passes the safety clip, kSafetyClipFs (a fixed gain of +40 dB on a 0.1 FS carrier: 10 FS asked).
TEST(LiveListener, ClipsEverySampleToItsSafetyLevel) {
    LiveListenConfig c = fixed_gain();
    c.agc.fixed_gain_db = 40.0;
    LiveListener l(c);
    l.tune(1000.0, true);
    const std::vector<float> y = run(l, tone(kIn, 1000.0, 0.1, kIn / 2));
    float most = 0.0f;
    for (const float v : y) most = std::max(most, std::abs(v));
    EXPECT_FLOAT_EQ(most, static_cast<float>(LiveListener::kSafetyClipFs));
    EXPECT_GT(l.clipped(), y.size() / 4);  // counted: most of a carrier 21 dB over the clip
}

// None tuned: silence; out of the stream's band: silence, said.
TEST(LiveListener, IsSilentUntunedAndOutOfBand) {
    LiveListener l(fixed_gain());
    std::vector<float> y = run(l, tone(kIn, 0.0, 0.5, kIn / 5));
    EXPECT_EQ(*std::max_element(y.begin(), y.end()), 0.0f);
    l.tune(95900.0, true);
    y = run(l, tone(kIn, 95900.0, 0.5, kIn / 5));
    EXPECT_TRUE(l.out_of_band());
    EXPECT_EQ(*std::max_element(y.begin(), y.end()), 0.0f);
    l.tune(1000.0, true);
    y = run(l, tone(kIn, 1000.0, 0.5, kIn / 5));
    EXPECT_FALSE(l.out_of_band());
    EXPECT_GT(*std::max_element(y.begin(), y.end()), 0.4f);
    l.tune(std::nullopt, false);
    y = run(l, tone(kIn, 1000.0, 0.5, kIn / 5));
    EXPECT_EQ(y.back(), 0.0f);
}

// The volume, dB re the AGC's level: -20 dB is 20 dB down (within 0.01 dB), reached by a ramp.
TEST(LiveListener, SetsTheVolume) {
    LiveListener l(fixed_gain());
    l.tune(1000.0, true);
    const std::vector<Sample> x = tone(kIn, 1000.0, 0.5, kIn);
    std::vector<float> y;
    l.push(std::span<const Sample>(x).first(kIn / 2), y);
    const std::size_t before = y.size();
    l.set_volume_db(-20.0);
    l.push(std::span<const Sample>(x).subspan(kIn / 2), y);
    EXPECT_NEAR(db20(amplitude_of(y, before + kOut / 10, y.size()) / amplitude_of(y, kOut / 5, before)), -20.0, 0.01);
    EXPECT_THROW(l.set_volume_db(1.0), std::invalid_argument);
    EXPECT_THROW(l.set_volume_db(-61.0), std::invalid_argument);
}

// A new pitch or width is taken at the next push after the ramp, as a new station.
TEST(LiveListener, TakesANewPitch) {
    LiveListener l(fixed_gain());
    l.tune(1000.0, true);
    const std::vector<Sample> x = tone(kIn, 1000.0, 0.5, kIn);
    std::vector<float> y;
    l.push(std::span<const Sample>(x).first(kIn / 2), y);
    const std::size_t before = y.size();
    l.set_pitch_and_bandwidth(800.0, 300.0);
    for (std::size_t at = kIn / 2; at < x.size(); at += 3840) l.push(std::span<const Sample>(x).subspan(at, std::min<std::size_t>(3840, x.size() - at)), y);
    EXPECT_NEAR(frequency_of(y, kOut, before + kOut / 10, y.size()), 800.0, 0.01);
    EXPECT_DOUBLE_EQ(l.config().bandwidth_hz, 300.0);
}

// ---- The AGC ----

// Dits at 20 WPM (60 ms on, 60 ms off) from -100 to 0 dBFS over a little noise: every key-down comes out at the target (0.5 FS:
// the largest sample of the last second within 0.3 dB of it), the hang holding the gain through the gaps.
TEST(LiveListenerAgc, HoldsKeyingAtTheTarget) {
    for (const double level_dbfs : {-100.0, -60.0, -20.0, 0.0}) {
        LiveListenConfig c;
        c.volume_db = 0.0;
        LiveListener l(c);
        l.tune(3000.0, true);
        const double a = std::pow(10.0, level_dbfs / 20.0);
        std::vector<Sample> x = tone(kIn, 3000.0, a, 3 * kIn);
        const auto dit = static_cast<std::size_t>(0.06 * kIn);
        for (std::size_t i = 0; i < x.size(); ++i)
            if ((i / dit) % 2 == 1) x[i] = Sample(0.0f, 0.0f);
        test::add_portable_noise(x, a * 1e-3, 7);  // 60 dB below in a sample, about 78 dB in the band
        const std::vector<float> y = run(l, x);
        float most = 0.0f;
        for (std::size_t i = y.size() - kOut; i < y.size(); ++i) most = std::max(most, std::abs(y[i]));
        EXPECT_NEAR(db20(most / c.agc.target_fs), 0.0, 0.3) << level_dbfs;
    }
}

// A steady carrier with no gaps is taken for the noise once it fills more than 80% of the noise window: the cap then holds it
// noise_below_target_db below the target, less the quantile's correction (the stated limitation, A.15).
TEST(LiveListenerAgc, TakesAGaplessCarrierForNoise) {
    LiveListenConfig c;
    c.volume_db = 0.0;
    LiveListener l(c);
    l.tune(3000.0, true);
    std::vector<Sample> x = tone(kIn, 3000.0, 0.01, 5 * kIn);
    test::add_portable_noise(x, 1e-6, 7);
    const std::vector<float> y = run(l, x);
    const double out_db = db20(amplitude_of(y, 4 * kOut, y.size()) / c.agc.target_fs);
    // -20 dB and the quantile's correction for k = 2 B_n x 20 ms degrees of freedom (k about 7.7 at the default 200 Hz: -2.5 dB).
    const double bn = LiveListener::noise_bandwidth_hz(LiveListener::cw_filter_taps(c.bandwidth_hz));
    const double expected = -c.agc.noise_below_target_db + 10.0 * std::log10(CwAgc::noise_quantile_ratio(2.0 * bn * CwAgc::kNoiseBlockS));
    std::printf("gapless carrier at %.0f Hz: %.2f dB re the target (expected %.2f)\n", c.bandwidth_hz, out_db, expected);
    EXPECT_NEAR(out_db, expected, 1.0);
}

// A key-down edge 60 dB above the noise: with the look-ahead the gain has fallen before the edge reaches the output, so no cycle
// overshoots the target by more than 1 dB.
TEST(LiveListenerAgc, AnEdgeDoesNotOvershoot) {
    LiveListenConfig c;
    c.volume_db = 0.0;
    LiveListener l(c);
    l.tune(3000.0, true);
    std::vector<Sample> x(static_cast<std::size_t>(1.0 * kIn), Sample(0.0f, 0.0f));
    const std::vector<Sample> on = tone(kIn, 3000.0, 0.1, static_cast<std::size_t>(0.5 * kIn), x.size());
    x.insert(x.end(), on.begin(), on.end());
    test::add_portable_noise(x, 1e-4, 3);
    const std::vector<float> y = run(l, x);
    float most = 0.0f;
    for (const float v : y) most = std::max(most, std::abs(v));
    EXPECT_LT(db20(most / c.agc.target_fs), 1.0);
    // The CW filter's own step response overshoots by 7.9% (0.108 FS for a 0.1 FS carrier, measured with the AGC off at 200 and
    // 500 Hz), and at 200 Hz the hump lasts long enough for the peak to follow it; the hang then holds that gain, so the steady
    // key-down after an edge sits up to 0.67 dB (20 log10 1.079) under the target until the hang ends.
    const double steady_db = db20(amplitude_of(y, static_cast<std::size_t>(1.2 * kOut), y.size()) / c.agc.target_fs);
    EXPECT_LE(steady_db, 0.05);
    EXPECT_GE(steady_db, -0.7);
}

// After the carrier stops, the gain holds for hang_s (within 0.1 dB), then rises at 20 log10(e) / decay_s dB/s, 17.37 dB/s, until
// the noise cap.
TEST(LiveListenerAgc, HangsThenDecays) {
    CwAgcConfig c;
    const double rate = LiveListener::kBasebandRate;
    CwAgc agc(c, rate, 500.0);
    // 2 s of faint noise first, so that the noise estimate is of noise when the carrier comes.
    std::vector<Sample> x(static_cast<std::size_t>(2.0 * rate), Sample(0.0f, 0.0f));
    test::add_portable_noise(x, 1e-4, 5);
    agc.process(x);
    x.assign(static_cast<std::size_t>(rate), Sample(0.1f, 0.0f));
    agc.process(x);
    const double held = agc.gain();
    EXPECT_NEAR(db20(held / (c.target_fs / 0.1)), 0.0, 0.01);
    // Then 1e-6 FS: far below; the cap (from a noise estimate of the carrier itself, then of this) does not bind within 1 s.
    const auto step = [&](double s) {
        std::vector<Sample> z(static_cast<std::size_t>(s * rate), Sample(1e-6f, 0.0f));
        agc.process(z);
        return db20(agc.gain() / held);
    };
    EXPECT_NEAR(step(0.4), 0.0, 0.1);              // 0.4 s: within the hang
    const double rise = step(0.6);                  // 1.0 s: 0.5 s past the hang
    EXPECT_NEAR(rise, 0.5 * 20.0 * std::log10(std::exp(1.0)) / c.decay_s, 0.2);
}

// White noise alone comes up to noise_below_target_db below the target (the envelope's power against a tone at the target),
// within 1.5 dB, at three widths: the quantile's chi-squared correction holds across them (measured here).
TEST(LiveListenerAgc, BringsNoiseToItsLevelBelowTheTarget) {
    for (const double b : {100.0, 500.0, 1000.0}) {
        LiveListenConfig c;
        c.volume_db = 0.0;
        c.bandwidth_hz = b;
        LiveListener l(c);
        l.tune(0.0, true);
        std::vector<Sample> x(static_cast<std::size_t>(8.0 * kIn), Sample(0.0f, 0.0f));
        test::add_portable_noise(x, 0.01, 11);
        const std::vector<float> y = run(l, x);
        // Real output: half the envelope's power; a tone at the target reads target^2 / 2.
        double p = 0.0;
        const auto from = static_cast<std::size_t>(4.0 * kOut);
        for (std::size_t i = from; i < y.size(); ++i) p += static_cast<double>(y[i]) * y[i];
        p /= static_cast<double>(y.size() - from);
        const double below_db = 10.0 * std::log10(p / (0.5 * c.agc.target_fs * c.agc.target_fs));
        EXPECT_NEAR(below_db, -c.agc.noise_below_target_db, 1.5) << b;
    }
}

// The quantile's ratio by Wilson-Hilferty against chi-squared's exact 20th percentiles over k (k = 2: -ln(0.8); tables for 10, 40).
TEST(LiveListenerAgc, CorrectsTheQuantileForNoise) {
    EXPECT_NEAR(CwAgc::noise_quantile_ratio(2.0), -std::log(0.8), 0.01);
    EXPECT_NEAR(CwAgc::noise_quantile_ratio(10.0), 6.179 / 10.0, 0.005);
    EXPECT_NEAR(CwAgc::noise_quantile_ratio(40.0), 32.345 / 40.0, 0.003);
}

// The plain decoder's "Receiver audio": the real part of the stream at the gain, re the recording's level. A real tone of a FS in the
// file is a complex tone of a FS in the analytic stream (audio_input.hpp), so it plays at a FS at 0 dB: exactly at the stream's own
// rate, within 0.05 dB and 0.05 Hz resampled to 44.1 and 96 kHz; the gain in dB as set; clipped at full scale, counted.
TEST(AudioPassThrough, PlaysTheRecordingAtItsLevel) {
    constexpr int kAudio = 48000;
    const std::vector<Sample> x = tone(kAudio, 700.0, 0.25, kAudio);  // 1 s
    {
        AudioPassThrough p(kAudio, kAudio, 0.0);
        EXPECT_DOUBLE_EQ(p.delay_s(), 0.0);
        std::vector<float> y;
        p.push(x, y);
        ASSERT_EQ(y.size(), x.size());
        const auto ramp = static_cast<std::size_t>(LiveListener::kRampS * kAudio);
        EXPECT_LT(std::abs(y[0]), 0.01f);  // the ramp's start
        for (std::size_t i = ramp + 1; i < y.size(); ++i) ASSERT_FLOAT_EQ(y[i], x[i].real()) << i;
    }
    for (const int out_rate : {44100, 96000}) {
        AudioPassThrough p(kAudio, out_rate, 0.0);
        EXPECT_GT(p.delay_s(), 0.0);
        std::vector<float> y;
        for (std::size_t at = 0; at < x.size(); at += 960) p.push(std::span<const Sample>(x).subspan(at, 960), y);
        const auto from = static_cast<std::size_t>(0.1 * out_rate);
        EXPECT_NEAR(db20(amplitude_of(y, from, y.size() - 100) / 0.25), 0.0, 0.05) << out_rate;
        EXPECT_NEAR(frequency_of(y, out_rate, from, y.size() - 100), 700.0, 0.05) << out_rate;
    }
    {
        AudioPassThrough p(kAudio, kAudio, -20.0);
        std::vector<float> y;
        p.push(x, y);
        EXPECT_NEAR(db20(amplitude_of(y, 4800, y.size()) / 0.25), -20.0, 0.01);
        p.set_gain_db(20.0);  // 2.5 FS asked: held at full scale
        y.clear();
        p.push(x, y);
        EXPECT_LE(*std::max_element(y.begin(), y.end()), 1.0f);
        EXPECT_GT(p.clipped(), 0u);
    }
    EXPECT_THROW(AudioPassThrough(kAudio, kAudio, 21.0), std::invalid_argument);
    EXPECT_THROW(AudioPassThrough(kAudio, kAudio, -41.0), std::invalid_argument);
}

// A jump in the stream (a rewind, a pause's end) restarts it: the output ramps up from 0 over kRampS, with no click.
TEST(AudioPassThrough, ARestartRampsUpFromZero) {
    constexpr int kAudio = 48000;
    const std::vector<Sample> x = tone(kAudio, 700.0, 0.5, kAudio / 2);
    AudioPassThrough p(kAudio, kAudio, 0.0);
    std::vector<float> y;
    p.push(x, y);
    p.restart();
    y.clear();
    p.push(x, y);
    const auto ramp = static_cast<std::size_t>(LiveListener::kRampS * kAudio);
    for (std::size_t i = 0; i < ramp; ++i) EXPECT_LE(std::abs(y[i]), 0.5f * static_cast<float>(i + 1) / static_cast<float>(ramp) + 1e-6f) << i;
    EXPECT_FLOAT_EQ(y[ramp + 10], x[ramp + 10].real());
}
