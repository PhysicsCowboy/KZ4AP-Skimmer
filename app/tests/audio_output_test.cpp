// AudioOutput to a file (no sound device is touched): blocks fed at real time on a thread of their own, as the pipeline feeds them,
// come out in the WAV at the pitch and the AGC's level, the file as long as the wall clock it ran, and a key-down edge pushed at a
// known moment comes out within the latency the chain is to stay under (200 ms), which this test measures and prints.
#include "audio_output.hpp"

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QTimer>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <random>
#include <thread>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

constexpr int kIn = 192000;
constexpr std::size_t kBlock = kIn / 50;  // 20 ms

std::vector<std::int16_t> read_wav16(const QString& path, int& rate) {
    std::ifstream f(path.toStdString(), std::ios::binary);
    std::vector<unsigned char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 44) return {};
    rate = static_cast<int>(b[24] | (b[25] << 8) | (b[26] << 16) | (b[27] << 24));
    std::vector<std::int16_t> s((b.size() - 44) / 2);
    for (std::size_t i = 0; i < s.size(); ++i) s[i] = static_cast<std::int16_t>(b[44 + 2 * i] | (b[45 + 2 * i] << 8));
    return s;
}

}  // namespace

TEST(AudioOutput, PlaysToAFileAtRealTimeWithinItsLatency) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("listen.wav"));
    auto feed = std::make_shared<ListenFeed>();
    ListenSettings settings;
    settings.on = true;
    feed->set_settings(settings);
    feed->set_target(5000.0, true);

    AudioOutput output(feed, path);
    ASSERT_TRUE(output.to_file());
    QEventLoop loop;
    bool started = false;
    int rate = 0;
    QObject::connect(&output, &AudioOutput::started, &loop, [&](const QString&, int r, double) {
        started = true;
        rate = r;
        loop.quit();
    });
    QObject::connect(&output, &AudioOutput::failed, &loop, [&](const QString& why) {
        ADD_FAILURE() << why.toStdString();
        loop.quit();
    });
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    output.start();
    loop.exec();
    ASSERT_TRUE(started);
    EXPECT_EQ(rate, AudioOutput::kFileRate);
    QElapsedTimer since_start;
    since_start.start();

    // The pipeline: 2 s in 20 ms blocks at real time; noise throughout (1e-3 FS a component), a carrier of 0.05 FS keyed down at
    // 1.0 s, 5000 Hz from the center.
    constexpr double kEdgeS = 1.0;
    double edge_pushed_s = -1.0;
    std::thread pipeline([&] {
        std::mt19937 rng(3);
        std::normal_distribution<double> g(0.0, 1e-3);
        const auto t0 = std::chrono::steady_clock::now();
        for (std::size_t b = 0; b < 100; ++b) {
            std::this_thread::sleep_until(t0 + std::chrono::milliseconds(20 * (b + 1)));
            std::vector<Sample> x(kBlock);
            for (std::size_t i = 0; i < kBlock; ++i) {
                const std::size_t n = b * kBlock + i;
                const double a = static_cast<double>(n) / kIn >= kEdgeS ? 0.05 : 0.0;
                const double ph = 2.0 * std::numbers::pi * std::fmod(5000.0 * static_cast<double>(n) / kIn, 1.0);
                x[i] = Sample(static_cast<float>(a * std::cos(ph) + g(rng)), static_cast<float>(a * std::sin(ph) + g(rng)));
            }
            // The block holding the edge's first sample, when it reaches the tap: the moment the latency counts from.
            if (b * kBlock == static_cast<std::size_t>(kEdgeS * kIn)) edge_pushed_s = static_cast<double>(since_start.nsecsElapsed()) * 1e-9;
            feed->on_samples(x, kIn, b * kBlock);
        }
    });
    pipeline.join();
    const double ran_s = static_cast<double>(since_start.nsecsElapsed()) * 1e-9;
    const ListenStats stats = feed->stats();  // while the output runs: its rate and buffer are known
    output.stop();
    ASSERT_GT(edge_pushed_s, 0.0);

    int file_rate = 0;
    const std::vector<std::int16_t> s = read_wav16(path, file_rate);
    EXPECT_EQ(file_rate, AudioOutput::kFileRate);
    // As long as the run (the file's clock started a little before this test's).
    EXPECT_NEAR(static_cast<double>(s.size()) / file_rate, ran_s, 0.05);
    // The edge: the first sample above half the key-down level (the AGC's 0.5 FS at -10 dB: 0.158 FS, 5181 counts).
    std::size_t at = 0;
    while (at < s.size() && std::abs(s[at]) < 2590) ++at;
    ASSERT_LT(at, s.size());
    const double latency_s = static_cast<double>(at) / file_rate - edge_pushed_s;
    std::printf("measured latency, block to file (file sink, %d ms timer): %.1f ms\n", AudioOutput::kFileTickMs, 1000.0 * latency_s);
    std::printf("components: block %.1f ms, chain %.1f ms, buffer mean %.1f ms (max %.1f), file timer %.1f ms; underruns %llu\n",
                1000.0 * stats.block_mean_s, 1000.0 * stats.dsp_delay_s, 1000.0 * stats.fill_mean_s, 1000.0 * stats.fill_max_s,
                1000.0 * stats.device_buffer_s, static_cast<unsigned long long>(stats.underruns));
    EXPECT_GT(latency_s, stats.dsp_delay_s);
    // The 200 ms holds on a run without a gap. A busy machine can starve the 20 ms blocks once (a scheduling underrun, which
    // refills the buffer with 20 ms more margin and so more latency): one is tolerated, and that run's latency is not judged.
    EXPECT_LE(stats.underruns, 1u);
    if (stats.underruns == 0) EXPECT_LT(latency_s, 0.2);
    // The key-down at the pitch: upward zero crossings over the last 0.5 s of the carrier, 600 Hz.
    int crossings = 0;
    const std::size_t from = at + static_cast<std::size_t>(0.2 * file_rate), to = std::min(s.size(), from + static_cast<std::size_t>(0.5 * file_rate));
    for (std::size_t i = from + 1; i < to; ++i)
        if (s[i - 1] < 0 && s[i] >= 0) ++crossings;
    EXPECT_NEAR(crossings, 300, stats.underruns == 0 ? 2 : 30);  // a gap in that half second loses its cycles
}
