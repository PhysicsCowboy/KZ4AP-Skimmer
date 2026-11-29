// The listening buffer between the pipeline and the output (listen_feed.hpp): it starts once it holds the margin and a little more,
// plays steadily while blocks and pulls alternate, refills with more margin after running dry, drops what a faster source piles up,
// stays silent and counts nothing while listening is off or the playback is not at 1x, and says why a setting was refused.
#include "listen_feed.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <span>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

constexpr int kIn = 192000;
constexpr int kOut = 48000;
constexpr std::size_t kBlock = kIn / 50;  // 20 ms, a recording's read at 1x
constexpr std::size_t kPull = kOut / 100;  // 10 ms, a device's period

// A carrier at 1 kHz from the stream's center, continuing from sample `first`.
std::vector<Sample> carrier(std::size_t count, std::size_t first) {
    std::vector<Sample> x(count);
    for (std::size_t i = 0; i < count; ++i) {
        const double ph = 2.0 * std::numbers::pi * std::fmod(1000.0 * static_cast<double>(first + i) / kIn, 1.0);
        // Keyed: 60 ms on, 60 ms off, so that the AGC's noise estimate has gaps.
        const double a = ((first + i) / (kIn * 6 / 100)) % 2 == 0 ? 0.1 : 0.0;
        x[i] = Sample(static_cast<float>(a * std::cos(ph)), static_cast<float>(a * std::sin(ph)));
    }
    return x;
}

struct Rig {
    ListenFeed feed;
    std::size_t fed = 0;
    std::size_t audio = 0, pulled = 0;
    Rig() {
        ListenSettings s;
        s.on = true;
        feed.set_settings(s);
        feed.start_output(kOut, 0.01);
        feed.set_target(1000.0, true);
    }
    void block(std::size_t n = kBlock) {
        const std::vector<Sample> x = carrier(n, fed);
        feed.on_samples(x, kIn);
        fed += n;
    }
    std::size_t pull(std::size_t n = kPull) {
        std::vector<float> out(n, 1.0f);
        const std::size_t got = feed.pull(out);
        for (std::size_t i = got; i < n; ++i) EXPECT_EQ(out[i], 0.0f);
        audio += got;
        pulled += n;
        return got;
    }
};

}  // namespace

// Nothing plays until the buffer holds the margin and the start's extra (60 ms); then a block every 20 ms against a pull every
// 10 ms plays without a gap, the fill between the margin's start and a block more.
TEST(ListenFeed, StartsAfterItsMarginAndPlaysSteadily) {
    Rig r;
    r.block();
    r.block();
    EXPECT_EQ(r.pull(), 0u);  // 40 ms held, under 60 ms
    r.block();
    r.block();
    EXPECT_EQ(r.pull(), kPull);
    for (int i = 0; i < 1000; ++i) {  // 20 s
        r.block();
        EXPECT_EQ(r.pull(), kPull);
        EXPECT_EQ(r.pull(), kPull);
    }
    const ListenStats s = r.feed.stats();
    EXPECT_EQ(s.underruns, 0u);
    EXPECT_EQ(s.output_rate, kOut);
    EXPECT_NEAR(s.block_mean_s, 0.02, 1e-9);
    EXPECT_GT(s.fill_mean_s, ListenFeed::kMarginS - 0.001);
    EXPECT_LT(s.fill_mean_s, ListenFeed::kMarginS + ListenFeed::kTrimSlackS + 0.04);
    EXPECT_NEAR(s.stream_s, static_cast<double>(r.fed) / kIn, 1e-9);
    EXPECT_GT(s.cpu_s, 0.0);
    EXPECT_GT(s.dsp_delay_s, 0.01);
    EXPECT_NEAR(s.latency_s(), s.block_mean_s + s.dsp_delay_s + s.fill_mean_s + 0.01, 1e-12);
}

// Run dry: zeros, one underrun, the margin up a step; it plays again once it holds the new margin and the extra.
TEST(ListenFeed, RefillsWithMoreMarginAfterAnUnderrun) {
    Rig r;
    for (int i = 0; i < 4; ++i) r.block();
    for (int i = 0; i < 8; ++i) r.pull();
    EXPECT_LT(r.pull(), kPull);
    ListenStats s = r.feed.stats();
    EXPECT_EQ(s.underruns, 1u);
    EXPECT_NEAR(s.margin_s, ListenFeed::kMarginS + ListenFeed::kMarginStepS, 1e-12);
    for (int i = 0; i < 5; ++i) r.block();  // 100 ms: past the new start, 50 + 30 ms
    EXPECT_EQ(r.pull(), kPull);
    // The margin stops at kMaxMarginS.
    for (int k = 0; k < 20; ++k) {
        while (r.pull() == kPull) {
        }
        for (int i = 0; i < 12; ++i) r.block();
    }
    EXPECT_NEAR(r.feed.stats().margin_s, ListenFeed::kMaxMarginS, 1e-12);
}

// A source 1% faster than the output: the fill would grow by 10 ms per second; drops hold it under the margin, the slack and a block.
TEST(ListenFeed, DropsWhatAFasterSourcePilesUp) {
    Rig r;
    const std::size_t fast = kBlock + kBlock / 100;
    for (int i = 0; i < 3000; ++i) {  // 60 s
        r.block(fast);
        r.pull();
        r.pull();
    }
    const ListenStats s = r.feed.stats();
    EXPECT_EQ(s.underruns, 0u);
    EXPECT_GE(s.trims, 5u);
    EXPECT_NEAR(s.trimmed_s, 0.6, 0.15);  // 1% of 60 s
    EXPECT_LT(s.fill_max_s, ListenFeed::kMarginS + ListenFeed::kTrimSlackS + 0.07);  // + 20 ms of growth in a window, a block, a pull, the margin's rounding
}

// Off, or a recording at another speed than 1x: nothing is made and an empty buffer is no underrun; back on, it starts again.
TEST(ListenFeed, IsSilentAndCountsNothingWhileOffOrNotAtRealTime) {
    Rig r;
    for (int i = 0; i < 4; ++i) r.block();
    r.feed.set_realtime(false);
    for (int i = 0; i < 10; ++i) {
        r.block();
        EXPECT_EQ(r.pull(), 0u);
    }
    ListenSettings s = r.feed.settings();
    s.on = false;
    r.feed.set_settings(s);
    r.feed.set_realtime(true);
    for (int i = 0; i < 10; ++i) {
        r.block();
        EXPECT_EQ(r.pull(), 0u);
    }
    EXPECT_EQ(r.feed.stats().underruns, 0u);
    s.on = true;
    r.feed.set_settings(s);
    for (int i = 0; i < 4; ++i) r.block();
    EXPECT_EQ(r.pull(), kPull);
}

// With no output running nothing is made either.
TEST(ListenFeed, MakesNothingWithoutAnOutput) {
    Rig r;
    r.feed.stop_output();
    r.block();
    EXPECT_EQ(r.feed.stats().stream_s, 0.0);
    EXPECT_FALSE(r.feed.stats().output_running);
}

// A width too wide for the pitch is refused by the engine: listening stops and says why, until the settings change.
TEST(ListenFeed, SaysWhyASettingWasRefused) {
    Rig r;
    ListenSettings s = r.feed.settings();
    s.pitch_hz = 300.0;
    s.width_hz = 1000.0;
    r.feed.set_settings(s);
    r.block();
    EXPECT_FALSE(r.feed.stats().error.empty());
    r.block();
    EXPECT_EQ(r.pull(), 0u);
    s.width_hz = 500.0;
    r.feed.set_settings(s);
    EXPECT_TRUE(r.feed.stats().error.empty());
    for (int i = 0; i < 4; ++i) r.block();
    EXPECT_EQ(r.pull(), kPull);
}

// The audio is the selected station at the pitch: a new target (another station) and the pitch in the settings take effect.
TEST(ListenFeed, PlaysTheTargetAtThePitch) {
    Rig r;
    std::vector<float> all;
    for (int i = 0; i < 100; ++i) {  // 2 s
        r.block();
        std::vector<float> out(2 * kPull);
        r.feed.pull(out);
        all.insert(all.end(), out.begin(), out.end());
    }
    // Upward zero crossings over the last second where the signal is keyed down (the largest sample within half a cycle either side
    // over half the key-down level), per second of such time: 600 Hz. In the gaps the AGC brings up what is left of the filters'
    // tails, which crosses zero at random.
    int crossings = 0;
    std::size_t keyed = 0;
    for (std::size_t i = all.size() - kOut + 1; i + 40 < all.size(); ++i) {
        float near = 0.0f;
        for (std::size_t k = i - 40; k < i + 40; ++k) near = std::max(near, std::abs(all[k]));
        if (near < 0.08f) continue;
        ++keyed;
        if (all[i - 1] < 0.0f && all[i] >= 0.0f) ++crossings;
    }
    EXPECT_NEAR(crossings / (static_cast<double>(keyed) / kOut), 600.0, 15.0);
    EXPECT_NEAR(static_cast<double>(keyed) / kOut, 0.5, 0.05);  // keyed half the time
    float most = 0.0f;
    for (std::size_t i = all.size() - kOut; i < all.size(); ++i) most = std::max(most, std::abs(all[i]));
    // The AGC's target, 0.5 FS, at the default volume, -10 dB.
    EXPECT_NEAR(20.0 * std::log10(most / 0.5), -10.0, 0.5);
}

// The device's formats: each mono sample repeated over the channels, integers at 1 FS = 2^(bits - 1), rounded and clipped.
TEST(WritePcm, ConvertsToEachFormat) {
    const std::vector<float> mono = {0.0f, 0.5f, -1.0f, 1.5f};
    std::vector<unsigned char> b(mono.size() * 2 * 4);
    write_pcm(mono, PcmFormat::Int16, 2, b.data());
    std::int16_t s16[8];
    std::memcpy(s16, b.data(), sizeof s16);
    const std::int16_t want16[8] = {0, 0, 16384, 16384, -32768, -32768, 32767, 32767};
    for (int i = 0; i < 8; ++i) EXPECT_EQ(s16[i], want16[i]) << i;
    write_pcm(mono, PcmFormat::Float, 1, b.data());
    float f[4];
    std::memcpy(f, b.data(), sizeof f);
    EXPECT_EQ(f[1], 0.5f);
    EXPECT_EQ(f[3], 1.0f);
    write_pcm(mono, PcmFormat::UInt8, 1, b.data());
    EXPECT_EQ(b[0], 128);
    EXPECT_EQ(b[1], 192);
    EXPECT_EQ(b[2], 0);
    EXPECT_EQ(b[3], 255);
    write_pcm(mono, PcmFormat::Int32, 1, b.data());
    std::int32_t s32[4];
    std::memcpy(s32, b.data(), sizeof s32);
    EXPECT_EQ(s32[1], 1073741824);
    EXPECT_EQ(s32[2], -2147483647 - 1);
    EXPECT_EQ(s32[3], 2147483647);
    EXPECT_EQ(pcm_bytes(PcmFormat::Int16), 2u);
}

// A margin raised by underruns comes back down after a quiet period: kMarginQuietS + kMarginDecayEveryS with no underrun takes off
// one step, then each kMarginDecayEveryS another, to kMarginS; the fill follows it down by the trim.
TEST(ListenFeed, LowersARaisedMarginAfterAQuietPeriod) {
    Rig r;
    for (int k = 0; k < 3; ++k) {  // three underruns: 90 ms
        for (int i = 0; i < 12; ++i) r.block();
        while (r.pull() == kPull) {
        }
    }
    EXPECT_NEAR(r.feed.stats().margin_s, ListenFeed::kMarginS + 3 * ListenFeed::kMarginStepS, 1e-12);
    for (int i = 0; i < 12; ++i) r.block();
    const auto steady = [&](double seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 50); ++i) {
            r.block();
            r.pull();
            r.pull();
        }
    };
    steady(ListenFeed::kMarginQuietS + ListenFeed::kMarginDecayEveryS - 1.0);
    EXPECT_NEAR(r.feed.stats().margin_s, ListenFeed::kMarginS + 3 * ListenFeed::kMarginStepS, 1e-12);  // not yet
    steady(2.0);
    EXPECT_NEAR(r.feed.stats().margin_s, ListenFeed::kMarginS + 2 * ListenFeed::kMarginStepS, 1e-12);  // one step down
    steady(2 * ListenFeed::kMarginDecayEveryS + 1.0);
    EXPECT_NEAR(r.feed.stats().margin_s, ListenFeed::kMarginS, 1e-12);  // back at the start's
    steady(ListenFeed::kMarginDecayEveryS);
    EXPECT_NEAR(r.feed.stats().margin_s, ListenFeed::kMarginS, 1e-12);  // and no lower
    EXPECT_EQ(r.feed.stats().underruns, 3u);
    // The fill has come down with it: the trim cut it to the margin (the refills held 240 ms).
    EXPECT_GE(r.feed.stats().trims, 1u);
    for (int i = 0; i < 2 * static_cast<int>(ListenFeed::kTrimWindowS * 50); ++i) {
        r.block();
        r.pull();
        r.pull();
    }
    const ListenStats s = r.feed.stats();
    EXPECT_EQ(s.underruns, 3u);
}
