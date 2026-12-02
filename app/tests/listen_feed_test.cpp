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
#include <optional>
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
        feed.on_samples(x, kIn, fed);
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

// The plain decoder's "Receiver audio": the stream's real part at the volume re the recording's level, no AGC, no filter. At equal
// rates (receiver audio's 48 kHz to a 48 kHz output) the samples played are exactly Re(x) x 10^(V/20) once the start's ramp is over.
TEST(ListenFeed, PlaysReceiverAudioAsRecorded) {
    ListenFeed feed;
    ListenSettings s;
    s.on = true;
    s.source = ListenSource::ReceiverAudio;
    s.receiver_volume_db = -6.0;
    feed.set_settings(s);
    feed.start_output(kOut, 0.01);
    std::vector<Sample> x(kOut);  // 1 s of a real-looking signal at 48 kHz
    for (std::size_t i = 0; i < x.size(); ++i)
        x[i] = Sample(static_cast<float>(0.3 * std::sin(2.0 * std::numbers::pi * 700.0 * static_cast<double>(i) / kOut)), 0.123f);
    std::vector<float> all;
    std::optional<std::size_t> lead;  // where the first pull with audio began: the stream's sample 0 plays there
    for (std::size_t at = 0; at < x.size(); at += 960) {
        feed.on_samples(std::span<const Sample>(x).subspan(at, 960), kOut, at);
        std::vector<float> out(960);
        if (feed.pull(out) > 0 && !lead) lead = all.size();
        all.insert(all.end(), out.begin(), out.end());
    }
    // The buffer starts playing once it holds 60 ms (3 or 4 blocks of 20 ms, as the rounding falls).
    ASSERT_TRUE(lead && *lead <= 3 * 960);
    const double g = std::pow(10.0, -6.0 / 20.0);
    const auto ramp = static_cast<std::size_t>(LiveListener::kRampS * kOut);
    for (std::size_t i = ramp + 1; *lead + i < all.size(); ++i) ASSERT_NEAR(all[*lead + i], g * x[i].real(), 1e-6) << i;
    const ListenStats stats = feed.stats();
    EXPECT_DOUBLE_EQ(stats.dsp_delay_s, 0.0);
    EXPECT_EQ(stats.clipped, 0u);
    EXPECT_DOUBLE_EQ(stats.position_s, 1.0);
}

// The tap follows the stream's position, and a block that does not follow on (a rewind) is a jump: the buffer empties, the chain
// starts afresh, the position goes back with it. Listening off, the position is still kept.
TEST(ListenFeed, FollowsThePositionAndRestartsAtAJump) {
    Rig r;
    for (int i = 0; i < 10; ++i) {
        r.block();
        r.pull();
    }
    EXPECT_NEAR(r.feed.stats().position_s, 10.0 * kBlock / kIn, 1e-12);
    EXPECT_EQ(r.feed.stats().jumps, 0u);
    EXPECT_EQ(r.pull(), kPull);  // playing
    r.fed -= 5 * kBlock;         // back 100 ms
    r.block();
    EXPECT_NEAR(r.feed.stats().position_s, 6.0 * kBlock / kIn, 1e-12);
    EXPECT_EQ(r.feed.stats().jumps, 1u);
    // Cut with a fade: the next 5 ms play, then it waits for its margin again, which is no underrun.
    const auto fade = static_cast<std::size_t>(ListenFeed::kFadeOutS * kOut);
    EXPECT_EQ(r.pull(), fade);
    EXPECT_EQ(r.pull(), 0u);
    EXPECT_EQ(r.feed.stats().underruns, 0u);
    for (int i = 0; i < 4; ++i) r.block();
    EXPECT_EQ(r.pull(), kPull);
    ListenSettings s = r.feed.settings();
    s.on = false;
    r.feed.set_settings(s);
    r.block();
    EXPECT_NEAR(r.feed.stats().position_s, 11.0 * kBlock / kIn, 1e-12);
}

// A cut never stops the sound mid-waveform: at a pause's start (and a rewind, a change of what is heard, listening off) the next
// 5 ms play under a linear fade to 0 and the rest goes; at the stream's end the whole buffer plays out, its last 5 ms faded. Shown on
// receiver audio at 48 kHz, where what plays is the stream itself: a 0.5 FS tone at 700 Hz.
TEST(ListenFeed, CutsAndTheEndFadeOut) {
    for (const bool at_end : {false, true}) {
        ListenFeed feed;
        ListenSettings s;
        s.on = true;
        s.source = ListenSource::ReceiverAudio;
        feed.set_settings(s);
        feed.start_output(kOut, 0.01);
        std::vector<Sample> x(kOut / 2);
        for (std::size_t i = 0; i < x.size(); ++i)
            x[i] = Sample(static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 700.0 * static_cast<double>(i) / kOut)), 0.0f);
        for (std::size_t at = 0; at < 10 * 960; at += 960) {
            feed.on_samples(std::span<const Sample>(x).subspan(at, 960), kOut, at);
            std::vector<float> out(960);
            feed.pull(out);
        }
        const auto fade = static_cast<std::size_t>(ListenFeed::kFadeOutS * kOut);
        double tail_s = 0.0;
        if (at_end) {
            tail_s = feed.finish();
            EXPECT_GT(tail_s, ListenFeed::kFadeOutS);  // the whole buffer, a margin's worth
        } else {
            feed.set_realtime(false);  // a pause's start
        }
        EXPECT_TRUE(feed.fading());
        std::vector<float> out(kOut / 2, 1.0f);
        const std::size_t played = feed.pull(out);
        EXPECT_FALSE(feed.fading());
        EXPECT_EQ(played, at_end ? static_cast<std::size_t>(std::lround(tail_s * kOut)) : fade);
        // The last 5 ms played lie under the fade's envelope 0.5 (n - i - 0.5) / n, and end near 0; then silence.
        for (std::size_t i = 0; i < fade; ++i)
            EXPECT_LE(std::abs(out[played - fade + i]), 0.5f * (static_cast<float>(fade - i) - 0.5f) / static_cast<float>(fade) + 1e-6f) << i;
        EXPECT_LT(std::abs(out[played - 1]), 0.5f / static_cast<float>(fade) + 1e-6f);
        for (std::size_t i = played; i < out.size(); ++i) ASSERT_EQ(out[i], 0.0f) << i;
        EXPECT_EQ(feed.stats().underruns, 0u);
    }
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
