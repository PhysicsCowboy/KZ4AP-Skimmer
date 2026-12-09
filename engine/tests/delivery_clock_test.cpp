#include "kz4ap/delivery_clock.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace kz4ap;

namespace {

constexpr int kRate = 192000;
constexpr std::uint64_t kBlock = 63;      // samples, as the RSP1A's at 192 kHz
constexpr std::uint64_t kTransfer = 96;   // blocks per USB transfer, as on the first radio trace (31.5 ms of samples)
constexpr double kTickS = 0.015625;       // the system timer's period the driver's thread wakes on, s

struct Arrival {
    double t_s;
    std::uint64_t count;
};

// A stream as the RSP1A delivered it on build/trace-1: 96-block transfers, each handed over at the first timer tick 2 ms after the
// radio finished it (so the latency is a sawtooth of one tick), its blocks 15 µs apart, plus up to 0.2 ms of jitter. ppm: the
// radio's rate offset against the counter. lost: [from, to) s of radio time whose blocks never arrive. stall: [from, to) s of counter
// time in which nothing arrives; what the radio made meanwhile comes in a burst at its end.
struct StreamShape {
    double seconds = 200.0;
    double ppm = 0.0;
    double lost_from_s = -1.0, lost_to_s = -1.0;
    double lost2_from_s = -1.0, lost2_to_s = -1.0;
    double stall_from_s = -1.0, stall_to_s = -1.0;
};

std::vector<Arrival> make_stream(const StreamShape& shape, unsigned seed = 1) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> jitter(0.0, 0.0002);
    const double rate = kRate * (1.0 + shape.ppm * 1e-6);
    std::vector<Arrival> out;
    const std::uint64_t transfers = static_cast<std::uint64_t>(shape.seconds * rate / (kTransfer * kBlock));
    for (std::uint64_t k = 0; k < transfers; ++k) {
        const double made_s = static_cast<double>((k + 1) * kTransfer * kBlock) / rate;  // radio time the transfer ends
        double t = std::ceil((made_s + 0.002) / kTickS) * kTickS + jitter(rng);
        if (t >= shape.stall_from_s && t < shape.stall_to_s) t = shape.stall_to_s + 1e-6 * static_cast<double>(k % 1000);
        for (std::uint64_t b = 0; b < kTransfer; ++b) {
            const double block_s = static_cast<double>(k * kTransfer + b) * kBlock / rate;
            if (block_s >= shape.lost_from_s && block_s < shape.lost_to_s) continue;
            if (block_s >= shape.lost2_from_s && block_s < shape.lost2_to_s) continue;
            out.push_back({t + 15e-6 * static_cast<double>(b), kBlock});
        }
    }
    return out;
}

std::vector<ClockLoss> run(const std::vector<Arrival>& stream, DeliveryClock& clock,
                           const std::vector<std::pair<double, std::uint64_t>>& skips = {}) {
    std::vector<ClockLoss> losses;
    std::size_t next_skip = 0;
    for (const Arrival& a : stream) {
        while (next_skip < skips.size() && skips[next_skip].first <= a.t_s) clock.on_numbering_skip(a.t_s, skips[next_skip++].second);
        clock.on_block(a.t_s, a.count);
        for (const ClockLoss& loss : clock.found()) losses.push_back(loss);
    }
    return losses;
}

// Blocks dropped from `from_s` on for at least `ms`, as make_stream drops them: the loss in ms, whole blocks.
double dropped_ms(double ms) { return std::ceil(ms * kRate / 1000.0 / kBlock) * kBlock * 1000.0 / kRate; }

}  // namespace

TEST(DeliveryClock, FindsNoLossInARegularStreamAndMeasuresTheRateOffset) {
    StreamShape shape;
    shape.seconds = 300.0;
    shape.ppm = 20.0;
    DeliveryClock clock(kRate);
    EXPECT_TRUE(run(make_stream(shape), clock).empty());
    EXPECT_TRUE(clock.armed());
    ASSERT_TRUE(clock.largest_s_ms().has_value());
    EXPECT_LT(*clock.largest_s_ms(), DeliveryClock::kThresholdMs);
    ASSERT_TRUE(clock.rate_offset_ppm().has_value());
    EXPECT_NEAR(*clock.rate_offset_ppm(), 20.0, 1.0);
}

TEST(DeliveryClock, FindsALossOfEachSizeAndSizesItAndPlacesIt) {
    for (const double ms : {10.0, 50.0, 500.0, 1000.0}) {
        SCOPED_TRACE(ms);
        StreamShape shape;
        shape.lost_from_s = 120.0;
        shape.lost_to_s = 120.0 + ms / 1000.0;
        const std::vector<Arrival> stream = make_stream(shape);
        DeliveryClock clock(kRate);
        const std::vector<ClockLoss> losses = run(stream, clock);
        ASSERT_EQ(losses.size(), 1u);
        EXPECT_NEAR(losses[0].ms, dropped_ms(ms), DeliveryClock::kSizeToleranceMs);
        EXPECT_EQ(losses[0].samples, static_cast<std::uint64_t>(std::llround(losses[0].ms * kRate / 1000.0)));
        // Within a window of where it was, by the counter (the stream's first block arrives about 33 ms in) and in samples.
        EXPECT_NEAR(losses[0].at_clock_s, 120.0, 1.0 + DeliveryClock::kWindowS);
        EXPECT_NEAR(static_cast<double>(losses[0].at_received), 120.0 * kRate, 2.0 * kRate);
        EXPECT_FALSE(losses[0].confirmed);
        EXPECT_EQ(losses[0].numbering_ms, 0.0);
    }
}

TEST(DeliveryClock, AStallTheDriverRidesOutIsNoLoss) {
    // 1.5 s with nothing, then everything made meanwhile at once: late, not lost.
    StreamShape shape;
    shape.stall_from_s = 100.0;
    shape.stall_to_s = 101.5;
    DeliveryClock clock(kRate);
    EXPECT_TRUE(run(make_stream(shape), clock).empty());
}

TEST(DeliveryClock, FindsTwoLossesFortySecondsApart) {
    StreamShape shape;
    shape.seconds = 250.0;
    shape.lost_from_s = 100.0;
    shape.lost_to_s = 100.05;
    shape.lost2_from_s = 140.0;
    shape.lost2_to_s = 140.2;
    DeliveryClock clock(kRate);
    const std::vector<ClockLoss> losses = run(make_stream(shape), clock);
    ASSERT_EQ(losses.size(), 2u);
    EXPECT_NEAR(losses[0].ms, dropped_ms(50.0), DeliveryClock::kSizeToleranceMs);
    EXPECT_NEAR(losses[1].ms, dropped_ms(200.0), DeliveryClock::kSizeToleranceMs);
    EXPECT_NEAR(losses[0].at_clock_s, 100.0, 2.0);
    EXPECT_NEAR(losses[1].at_clock_s, 140.0, 2.0);
}

TEST(DeliveryClock, NumbersThatSkipAsMuchNearALossConfirmItAndOthersDoNot) {
    StreamShape shape;
    shape.lost_from_s = 120.0;
    shape.lost_to_s = 120.1;
    const std::vector<Arrival> stream = make_stream(shape);
    const std::uint64_t lost = static_cast<std::uint64_t>(std::llround(dropped_ms(100.0) * kRate / 1000.0));
    {
        DeliveryClock clock(kRate);
        const std::vector<ClockLoss> losses = run(stream, clock, {{120.2, lost}});
        ASSERT_EQ(losses.size(), 1u);
        EXPECT_TRUE(losses[0].confirmed);
        EXPECT_NEAR(losses[0].numbering_ms, dropped_ms(100.0), 1e-9);
    }
    {
        // The numbers skipped as much, but far from it: clock-only.
        DeliveryClock clock(kRate);
        const std::vector<ClockLoss> losses = run(stream, clock, {{60.0, lost}});
        ASSERT_EQ(losses.size(), 1u);
        EXPECT_FALSE(losses[0].confirmed);
        EXPECT_EQ(losses[0].numbering_ms, 0.0);
    }
    {
        // Near it, but by far less: clock-only, and what they skipped is said.
        DeliveryClock clock(kRate);
        const std::vector<ClockLoss> losses = run(stream, clock, {{120.2, 842}});
        ASSERT_EQ(losses.size(), 1u);
        EXPECT_FALSE(losses[0].confirmed);
        EXPECT_NEAR(losses[0].numbering_ms, 842.0 * 1000.0 / kRate, 1e-9);
    }
}

TEST(DeliveryClock, NumbersThatSkipWithNoShortfallAreNoLoss) {
    DeliveryClock clock(kRate);
    StreamShape shape;
    EXPECT_TRUE(run(make_stream(shape), clock, {{50.0, 193536}, {80.0, 842}}).empty());
}

TEST(DeliveryClock, RefusesARateThatIsNotPositive) { EXPECT_THROW(DeliveryClock(0), std::invalid_argument); }

// The clock check replayed over a real radio's callback trace (RadioTrace's CSV; KZ4AP_RADIO_TRACE, by default the first one,
// build/trace-1/trace.csv: 1 800 s at 192 kHz, 2026-12-09), as it came and with blocks taken out for losses of 10, 50, 500 and
// 1 000 ms at three places each. Labeled measurement (without KZ4AP_MEASUREMENT the test skips); prints what it found.
TEST(DeliveryClock, TraceReplay) {
    if (std::getenv("KZ4AP_MEASUREMENT") == nullptr) GTEST_SKIP() << "KZ4AP_MEASUREMENT not set";
    const char* path_env = std::getenv("KZ4AP_RADIO_TRACE");
    const std::filesystem::path path = path_env != nullptr ? path_env : "build/trace-1/trace.csv";
    std::ifstream in(path);
    if (!in) GTEST_SKIP() << "no trace at " << path.string();
    std::vector<Arrival> blocks;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("block,", 0) != 0) continue;
        const std::size_t a = line.find(',', 6);
        const std::size_t b = line.find(',', a + 1);
        const std::size_t c = line.find(',', b + 1);
        blocks.push_back({std::stod(line.substr(6, a - 6)), std::stoull(line.substr(b + 1, c - b - 1))});
    }
    ASSERT_GT(blocks.size(), 1000000u);
    {
        DeliveryClock clock(kRate);
        const std::vector<ClockLoss> losses = run(blocks, clock);
        std::printf("trace %s: %zu blocks, %.1f s; no drops: %zu losses; largest s %.2f ms; rate offset %.2f ppm\n", path.string().c_str(),
                    blocks.size(), blocks.back().t_s - blocks.front().t_s, losses.size(), clock.largest_s_ms().value_or(0.0),
                    clock.rate_offset_ppm().value_or(0.0));
        for (const ClockLoss& loss : losses) std::printf("  loss %.3f ms at %.1f s\n", loss.ms, loss.at_clock_s);
        EXPECT_TRUE(losses.empty());
    }
    for (const double at_s : {300.0, 900.0, 1500.0}) {
        for (const double ms : {10.0, 50.0, 500.0, 1000.0}) {
            SCOPED_TRACE(std::to_string(ms) + " ms at " + std::to_string(at_s) + " s");
            // Take out whole blocks from the first one past at_s, as many as make at least ms; the rest keep their times.
            const double t0 = blocks.front().t_s;
            std::size_t from = 0;
            while (blocks[from].t_s - t0 < at_s) ++from;
            const std::size_t n = static_cast<std::size_t>(std::ceil(ms * kRate / 1000.0 / kBlock));
            std::vector<Arrival> cut(blocks.begin(), blocks.begin() + static_cast<std::ptrdiff_t>(from));
            cut.insert(cut.end(), blocks.begin() + static_cast<std::ptrdiff_t>(from + n), blocks.end());
            const double true_ms = static_cast<double>(n * kBlock) * 1000.0 / kRate;
            DeliveryClock clock(kRate);
            const std::vector<ClockLoss> losses = run(cut, clock);
            std::printf("drop %.2f ms at %.0f s: %zu losses", true_ms, at_s, losses.size());
            for (const ClockLoss& loss : losses) std::printf("; %.2f ms (error %+.2f ms) at %.1f s", loss.ms, loss.ms - true_ms, loss.at_clock_s);
            std::printf("\n");
            ASSERT_EQ(losses.size(), 1u);
            EXPECT_NEAR(losses[0].ms, true_ms, DeliveryClock::kSizeToleranceMs);
            EXPECT_NEAR(losses[0].at_clock_s, at_s, 1.0 + DeliveryClock::kWindowS);
        }
    }
}
