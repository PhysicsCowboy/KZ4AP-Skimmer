// The streaming entry point: the file source's pacing (PlaybackPacer, on given times), FileIqSource on a real file, and
// StreamRunner, whose events must be exactly what the engine gives when run directly on the same samples.
#include "kz4ap/decoder_name.hpp"
#include "kz4ap/file_iq_source.hpp"
#include "kz4ap/iq_recorder.hpp"
#include "kz4ap/stream_runner.hpp"

#include "temp_dir.hpp"
#include "test_signals.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

using namespace kz4ap;
using namespace std::chrono_literals;

namespace {

constexpr double kRate = 48000.0;

// A source over samples in memory, in blocks of a fixed size, optionally throwing at the end.
class MemorySource final : public IqSource {
public:
    MemorySource(std::vector<Sample> samples, std::size_t block, bool fail_at_end = false)
        : samples_(std::move(samples)), block_(block), fail_at_end_(fail_at_end) {}

    int sample_rate() const override { return static_cast<int>(kRate); }
    std::string description() const override { return "memory"; }
    IqRead read(std::span<Sample> out, std::chrono::milliseconds) override {
        if (next_ == samples_.size() && fail_at_end_) throw std::runtime_error("the radio went away");
        const std::size_t n = std::min({out.size(), block_, samples_.size() - next_});
        std::copy_n(samples_.begin() + static_cast<std::ptrdiff_t>(next_), n, out.begin());
        next_ += n;
        return IqRead{n, next_ == samples_.size() && !fail_at_end_};
    }
    void interrupt() override {}

private:
    std::vector<Sample> samples_;
    std::size_t block_;
    bool fail_at_end_;
    std::size_t next_ = 0;
};

// A live source behind by a time that changes by a fixed step with each read (0.1 s of stream).
class BehindSource final : public IqSource {
public:
    BehindSource(std::vector<Sample> samples, double backlog_s, double step_s = 0.0)
        : inner_(std::move(samples), 4800), backlog_s_(backlog_s), step_s_(step_s) {}
    int sample_rate() const override { return inner_.sample_rate(); }
    std::string description() const override { return "behind"; }
    IqRead read(std::span<Sample> out, std::chrono::milliseconds timeout) override {
        backlog_s_ = std::max(0.0, backlog_s_ + step_s_);
        return inner_.read(out, timeout);
    }
    void interrupt() override {}
    double backlog_s() const override { return backlog_s_; }

private:
    MemorySource inner_;
    double backlog_s_;
    double step_s_;
};

// A live source whose backlog is one jump, as a stall leaves: a little noise, the jump after jump_after_s of stream, then draining.
class StalledOnceSource final : public IqSource {
public:
    StalledOnceSource(std::vector<Sample> samples, double jump_after_s, double jump_s)
        : inner_(std::move(samples), 4800), jump_after_reads_(static_cast<int>(jump_after_s / 0.1)), jump_s_(jump_s) {}
    int sample_rate() const override { return inner_.sample_rate(); }
    std::string description() const override { return "stalled once"; }
    IqRead read(std::span<Sample> out, std::chrono::milliseconds timeout) override {
        ++reads_;
        if (reads_ < jump_after_reads_) backlog_s_ = 0.001 * reads_;  // grows, by milliseconds, every read
        else if (reads_ == jump_after_reads_) backlog_s_ = jump_s_;
        else backlog_s_ = std::max(0.0, backlog_s_ - 0.05);
        return inner_.read(out, timeout);
    }
    void interrupt() override {}
    double backlog_s() const override { return backlog_s_; }

private:
    MemorySource inner_;
    int jump_after_reads_;
    double jump_s_;
    int reads_ = 0;
    double backlog_s_ = 0.0;
};

// A source that never has samples, as a live one between blocks: read waits until interrupted.
class SilentSource final : public IqSource {
public:
    int sample_rate() const override { return static_cast<int>(kRate); }
    std::string description() const override { return "silent"; }
    IqRead read(std::span<Sample>, std::chrono::milliseconds timeout) override {
        std::this_thread::sleep_for(std::min(timeout, 5ms));
        return {};
    }
    void interrupt() override {}
};

std::vector<Sample> test_band() {
    return test::keyed_signal("CQ TEST DE W1AW W1AW K", 25, kRate, 12.0, 6000.0, 0.02, 0.02, 11);
}

std::map<std::uint32_t, std::string> direct_text(const std::vector<Sample>& samples, std::string_view decoder) {
    EventBus bus;
    std::map<std::uint32_t, std::string> text;
    bus.subscribe([&](const Event& e) {
        if (const auto* d = std::get_if<DecodedTextEvent>(&e)) {
            for (const auto& c : d->chars) text[d->track_id] += c.text;
        }
    });
    EngineConfig config = engine_config_for_decoder(decoder);
    config.sample_rate = static_cast<int>(kRate);
    Engine engine(config, bus);
    engine.process(samples);
    engine.finish();
    return text;
}

// Waits for the stream to reach a final state; fails the test past the limit.
StreamStatus wait_until_over(const StreamRunner& runner) {
    const auto limit = std::chrono::steady_clock::now() + 120s;
    for (;;) {
        const StreamStatus s = runner.status();
        if (s.state == StreamStatus::State::Finished || s.state == StreamStatus::State::Failed) return s;
        if (std::chrono::steady_clock::now() > limit) {
            ADD_FAILURE() << "the stream did not end in time";
            return s;
        }
        std::this_thread::sleep_for(5ms);
    }
}

std::filesystem::path write_wav(const std::string& name, std::size_t samples, int rate = 48000) {
    const auto path = kz4ap::test::temp_path(name);
    std::ofstream f(path, std::ios::binary);
    const auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const auto data_bytes = static_cast<std::uint32_t>(samples * 4);
    f.write("RIFF", 4);
    u32(36 + data_bytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(2);
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate) * 4);
    u16(4);
    u16(16);
    f.write("data", 4);
    u32(data_bytes);
    for (std::size_t i = 0; i < samples; ++i) {
        u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(i % 1000)));
        u16(0);
    }
    return path;
}

}  // namespace

TEST(PlaybackPacer, DeliversNothingBeforeItStarts) {
    PlaybackPacer pacer(1000.0);
    EXPECT_EQ(pacer.available(100.0), 0u);
    EXPECT_TRUE(std::isinf(pacer.seconds_until(1, 100.0)));
}

TEST(PlaybackPacer, PacesAtTheSpeed) {
    PlaybackPacer pacer(1000.0);
    pacer.start(10.0);
    EXPECT_EQ(pacer.available(10.0), 0u);
    EXPECT_NEAR(static_cast<double>(pacer.available(10.1)), 100.0, 1.0);
    pacer.delivered(100);
    EXPECT_EQ(pacer.available(10.1), 0u);
    EXPECT_NEAR(pacer.seconds_until(50, 10.1), 0.05, 1e-6);
    pacer.set_speed(10.0, 10.1);
    EXPECT_NEAR(static_cast<double>(pacer.available(10.2)), 1000.0, 1.0);
}

TEST(PlaybackPacer, APauseHoldsThePositionAndForgivesNothingElse) {
    PlaybackPacer pacer(1000.0);
    pacer.start(0.0);
    pacer.delivered(100);
    pacer.set_paused(true, 0.2);  // 100 were due and undelivered: a pause stops the stream where it is
    EXPECT_EQ(pacer.available(50.0), 0u);
    EXPECT_TRUE(std::isinf(pacer.seconds_until(1, 50.0)));
    pacer.set_paused(false, 50.0);
    EXPECT_EQ(pacer.available(50.0), 0u);
    EXPECT_NEAR(static_cast<double>(pacer.available(50.1)), 100.0, 1.0);
}

TEST(PlaybackPacer, ForgivesADebtBeyondTheLagLimit) {
    PlaybackPacer pacer(1000.0);
    pacer.start(0.0);
    const auto cap = static_cast<std::uint64_t>(PlaybackPacer::kMaxLagWallS * 1000.0);
    EXPECT_EQ(pacer.available(100.0), cap);  // 100 s late: only the limit is owed
    pacer.delivered(cap);
    EXPECT_EQ(pacer.available(100.0), 0u);
    EXPECT_NEAR(static_cast<double>(pacer.available(100.1)), 100.0, 1.0);
}

TEST(PlaybackPacer, AsFastAsPossibleHasNoLimitAndLeavesItCleanly) {
    PlaybackPacer pacer(1000.0);
    pacer.start(0.0);
    pacer.set_speed(kAsFastAsPossible, 0.0);
    EXPECT_GT(pacer.available(0.0), 1000000000u);
    pacer.delivered(5000);
    pacer.set_speed(1.0, 1.0);
    EXPECT_EQ(pacer.available(1.0), 0u);
    EXPECT_NEAR(static_cast<double>(pacer.available(1.1)), 100.0, 1.0);
}

TEST(PlaybackPacer, RefusesASpeedThatIsNotPositive) {
    PlaybackPacer pacer(1000.0);
    EXPECT_THROW(pacer.set_speed(0.0, 0.0), std::invalid_argument);
    EXPECT_THROW(pacer.set_speed(-1.0, 0.0), std::invalid_argument);
}

TEST(FileIqSource, ReadsAWholeFileAsFastAsPossible) {
    const auto path = write_wav("kz4ap_file_iq_source_all.wav", 5000);
    {
        FileIqSource source(path);
        EXPECT_EQ(source.sample_rate(), 48000);
        EXPECT_EQ(source.total_samples(), 5000u);
        EXPECT_EQ(source.description(), "kz4ap_file_iq_source_all.wav");
        ASSERT_NE(source.playback(), nullptr);
        source.set_speed(kAsFastAsPossible);
        std::vector<Sample> out(1024);
        std::size_t total = 0;
        IqRead r;
        do {
            r = source.read(out, 100ms);
            total += r.count;
        } while (!r.end_of_stream);
        EXPECT_EQ(total, 5000u);
        EXPECT_TRUE(source.read(out, 0ms).end_of_stream);
    }
    std::filesystem::remove(path);
}

// Back 10 s's source side: a rewind takes effect at the next read, which reads the same samples again from the stream index it says;
// the end comes once the reading has passed the end again; a rewind is clipped to the stream's start.
TEST(FileIqSource, ARewindReadsTheSameSamplesAgain) {
    const auto path = write_wav("kz4ap_file_iq_source_rewind.wav", 5000);
    {
        FileIqSource source(path, 1000.0 / 48000.0);  // the stream starts at the recording's sample 1000
        source.set_speed(kAsFastAsPossible);
        std::vector<Sample> first(4000);
        IqRead r = source.read(std::span<Sample>(first).first(3000), 100ms);
        ASSERT_EQ(r.count, 3000u);
        EXPECT_EQ(r.first_sample, 0u);
        EXPECT_DOUBLE_EQ(source.replay_behind_s(), 0.0);
        EXPECT_DOUBLE_EQ(source.rewind(1000.0 / 48000.0), 1000.0 / 48000.0);
        EXPECT_NEAR(source.replay_behind_s(), 1000.0 / 48000.0, 1e-12);
        std::vector<Sample> again(4000);
        r = source.read(again, 100ms);
        ASSERT_EQ(r.count, 2000u);  // to the stream's end, 4000 samples
        EXPECT_EQ(r.first_sample, 2000u);
        EXPECT_TRUE(r.end_of_stream);
        for (std::size_t i = 0; i < 1000; ++i) EXPECT_EQ(again[i], first[2000 + i]) << i;
        EXPECT_DOUBLE_EQ(source.replay_behind_s(), 0.0);
        // Back past the start: clipped to it.
        EXPECT_DOUBLE_EQ(source.rewind(1.0), 4000.0 / 48000.0);
        r = source.read(std::span<Sample>(again).first(10), 100ms);
        EXPECT_EQ(r.first_sample, 0u);
        EXPECT_FALSE(r.end_of_stream);
    }
    std::filesystem::remove(path);
}

// Two rewinds in a row, before the read that takes them, add up (clipped to the start), and so do two with a read between.
TEST(FileIqSource, TwoRewindsInARowAddUp) {
    const auto path = write_wav("kz4ap_file_iq_source_rewind2.wav", 5000);
    {
        FileIqSource source(path);
        source.set_speed(kAsFastAsPossible);
        std::vector<Sample> out(1000);
        ASSERT_EQ(source.read(out, 100ms).count, 1000u);
        ASSERT_EQ(source.read(out, 100ms).count, 1000u);  // read to 2000
        EXPECT_DOUBLE_EQ(source.rewind(500.0 / 48000.0), 500.0 / 48000.0);
        EXPECT_DOUBLE_EQ(source.rewind(700.0 / 48000.0), 700.0 / 48000.0);
        EXPECT_NEAR(source.replay_behind_s(), 1200.0 / 48000.0, 1e-12);
        EXPECT_DOUBLE_EQ(source.rewind(1.0), 800.0 / 48000.0);  // the rest, to the start
        IqRead r = source.read(std::span<Sample>(out).first(100), 100ms);
        EXPECT_EQ(r.first_sample, 0u);
        EXPECT_DOUBLE_EQ(source.rewind(50.0 / 48000.0), 50.0 / 48000.0);
        r = source.read(std::span<Sample>(out).first(100), 100ms);
        EXPECT_EQ(r.first_sample, 50u);
        EXPECT_NEAR(source.replay_behind_s(), 1850.0 / 48000.0, 1e-12);
        // A rewind while paused, taken by a read that then times out: the next read still starts there, with the samples of there.
        std::vector<Sample> before(100);
        source.set_paused(true);
        EXPECT_DOUBLE_EQ(source.rewind(100.0 / 48000.0), 100.0 / 48000.0);  // from 150 to 50
        EXPECT_EQ(source.read(out, 20ms).count, 0u);
        source.set_paused(false);
        r = source.read(std::span<Sample>(out).first(100), 100ms);
        EXPECT_EQ(r.first_sample, 50u);
        FileIqSource fresh(path, 50.0 / 48000.0);
        fresh.set_speed(kAsFastAsPossible);
        ASSERT_EQ(fresh.read(before, 100ms).count, 100u);
        for (std::size_t i = 0; i < 100; ++i) EXPECT_EQ(out[i], before[i]) << i;
    }
    std::filesystem::remove(path);
}

TEST(FileIqSource, APausedReadTimesOutAndAnInterruptEndsTheWait) {
    const auto path = write_wav("kz4ap_file_iq_source_paused.wav", 5000);
    {
        FileIqSource source(path);
        source.set_paused(true);
        EXPECT_TRUE(source.paused());
        std::vector<Sample> out(1024);
        const IqRead r = source.read(out, 20ms);
        EXPECT_EQ(r.count, 0u);
        EXPECT_FALSE(r.end_of_stream);

        std::thread stopper([&] {
            std::this_thread::sleep_for(20ms);
            source.interrupt();
        });
        const auto started = std::chrono::steady_clock::now();
        const IqRead woken = source.read(out, 30s);
        stopper.join();
        EXPECT_EQ(woken.count, 0u);
        EXPECT_LT(std::chrono::steady_clock::now() - started, 10s);
    }
    std::filesystem::remove(path);
}

TEST(FileIqSource, RealTimeTakesRealTime) {
    // 0.2 s of stream at 1x: at least the stream's length, within a wide margin (this is a test machine, not a clock).
    const auto path = write_wav("kz4ap_file_iq_source_paced.wav", 9600);
    {
        FileIqSource source(path);
        std::vector<Sample> out(4096);
        const auto started = std::chrono::steady_clock::now();
        IqRead r;
        do {
            r = source.read(out, 100ms);
        } while (!r.end_of_stream);
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        EXPECT_GE(elapsed, 0.19);
        EXPECT_LT(elapsed, 5.0);
    }
    std::filesystem::remove(path);
}

TEST(StreamRunner, GivesTheEventsOfADirectRunWhateverTheBlocks) {
    const std::vector<Sample> samples = test_band();
    const auto expected = direct_text(samples, kDefaultDecoderName);
    ASSERT_FALSE(expected.empty());

    std::mutex mutex;
    std::map<std::uint32_t, std::string> text;
    auto source = std::make_unique<MemorySource>(samples, 777);
    StreamRunner runner(std::move(source), engine_config_for_decoder(kDefaultDecoderName), [&](const Event& e) {
        if (const auto* d = std::get_if<DecodedTextEvent>(&e)) {
            std::lock_guard lock(mutex);
            for (const auto& c : d->chars) text[d->track_id] += c.text;
        }
    });
    const StreamStatus status = wait_until_over(runner);
    runner.stop();
    EXPECT_EQ(status.state, StreamStatus::State::Finished);
    EXPECT_EQ(text, expected);
    EXPECT_DOUBLE_EQ(status.stream_s, static_cast<double>(samples.size()) / kRate);
    EXPECT_GT(status.channel_seconds, 0.0);
    EXPECT_GT(status.thread_cpu_s, 0.0);
}

// The tap (the app's listening) sees every sample in order, each block whole, at the source's rate; the events stay the direct run's.
TEST(StreamRunner, ATapSeesEveryBlockAndChangesNoEvent) {
    const std::vector<Sample> samples = test_band();
    const auto expected = direct_text(samples, kDefaultDecoderName);
    struct Tap final : IqTap {
        std::vector<Sample> seen;
        std::vector<std::size_t> blocks;
        int rate = 0;
        void on_samples(std::span<const Sample> iq, int sample_rate, std::uint64_t) noexcept override {
            seen.insert(seen.end(), iq.begin(), iq.end());
            blocks.push_back(iq.size());
            rate = sample_rate;
        }
    };
    auto tap = std::make_shared<Tap>();
    std::mutex mutex;
    std::map<std::uint32_t, std::string> text;
    StreamRunner runner(std::make_unique<MemorySource>(samples, 777), engine_config_for_decoder(kDefaultDecoderName),
                        [&](const Event& e) {
                            if (const auto* d = std::get_if<DecodedTextEvent>(&e)) {
                                std::lock_guard lock(mutex);
                                for (const auto& c : d->chars) text[d->track_id] += c.text;
                            }
                        },
                        tap);
    EXPECT_EQ(wait_until_over(runner).state, StreamStatus::State::Finished);
    runner.stop();
    EXPECT_EQ(text, expected);
    EXPECT_EQ(tap->rate, static_cast<int>(kRate));
    ASSERT_EQ(tap->seen.size(), samples.size());
    EXPECT_TRUE(std::equal(samples.begin(), samples.end(), tap->seen.begin()));
    EXPECT_EQ(tap->blocks.front(), 777u);
}

namespace {

// A recording read in blocks of 4800 samples that, after `back_at` samples, goes back `back` samples once (as a rewind does) and reads
// on to the end, each read saying where it lies.
class RewindingSource final : public IqSource {
public:
    RewindingSource(std::vector<Sample> samples, std::size_t back_at, std::size_t back)
        : samples_(std::move(samples)), back_at_(back_at), back_(back) {}
    int sample_rate() const override { return static_cast<int>(kRate); }
    std::string description() const override { return "rewinding"; }
    IqRead read(std::span<Sample> out, std::chrono::milliseconds) override {
        if (!rewound_ && next_ >= back_at_) {
            next_ -= back_;
            rewound_ = true;
        }
        const std::size_t first = next_;
        const std::size_t n = std::min({out.size(), std::size_t{4800}, samples_.size() - next_});
        std::copy_n(samples_.begin() + static_cast<std::ptrdiff_t>(next_), n, out.begin());
        next_ += n;
        return IqRead{n, next_ == samples_.size(), first};
    }
    void interrupt() override {}

private:
    std::vector<Sample> samples_;
    std::size_t back_at_, back_;
    std::size_t next_ = 0;
    bool rewound_ = false;
};

}  // namespace

// Back 10 s's runner side: samples read again after a rewind go to the tap, at their stream index, and not to the engine, whose text and
// stream time are a direct run's; with or without a tap.
TEST(StreamRunner, SamplesReadAgainReachTheTapButNotTheEngine) {
    const std::vector<Sample> samples = test_band();
    const auto expected = direct_text(samples, kDefaultDecoderName);
    ASSERT_GT(samples.size(), 60000u);
    struct Tap final : IqTap {
        std::vector<std::pair<std::uint64_t, std::size_t>> blocks;  // (first sample, count)
        std::vector<Sample> seen;
        void on_samples(std::span<const Sample> iq, int, std::uint64_t first) noexcept override {
            blocks.emplace_back(first, iq.size());
            seen.insert(seen.end(), iq.begin(), iq.end());
        }
    };
    for (const bool with_tap : {true, false}) {
        auto tap = std::make_shared<Tap>();
        std::mutex mutex;
        std::map<std::uint32_t, std::string> text;
        StreamRunner runner(std::make_unique<RewindingSource>(samples, 48000, 30000), engine_config_for_decoder(kDefaultDecoderName),
                            [&](const Event& e) {
                                if (const auto* d = std::get_if<DecodedTextEvent>(&e)) {
                                    std::lock_guard lock(mutex);
                                    for (const auto& c : d->chars) text[d->track_id] += c.text;
                                }
                            },
                            with_tap ? std::shared_ptr<IqTap>(tap) : nullptr);
        const StreamStatus status = wait_until_over(runner);
        runner.stop();
        EXPECT_EQ(status.state, StreamStatus::State::Finished);
        EXPECT_EQ(text, expected) << with_tap;
        EXPECT_DOUBLE_EQ(status.stream_s, static_cast<double>(samples.size()) / kRate) << with_tap;
        if (!with_tap) continue;
        // The tap saw the stream to 48 000, then from 18 000 again to the end, each block at its index.
        ASSERT_EQ(tap->seen.size(), samples.size() + 30000);
        std::uint64_t expect_first = 0;
        std::size_t at = 0;
        for (const auto& [first, count] : tap->blocks) {
            if (expect_first == 48000) expect_first = 18000;
            EXPECT_EQ(first, expect_first);
            EXPECT_TRUE(std::equal(tap->seen.begin() + static_cast<std::ptrdiff_t>(at), tap->seen.begin() + static_cast<std::ptrdiff_t>(at + count),
                                   samples.begin() + static_cast<std::ptrdiff_t>(first)));
            expect_first = first + count;
            at += count;
        }
    }
}

// With a tap the source is read on the reader's thread: its failure still ends the stream as Failed with its message, after the
// blocks before it; stop() still ends a live stream; and the reader's CPU is in the status.
TEST(StreamRunner, WithATapFailuresAndStopsAreAsWithout) {
    struct Count final : IqTap {
        std::atomic<std::size_t> samples{0};
        void on_samples(std::span<const Sample> iq, int, std::uint64_t) noexcept override { samples += iq.size(); }
    };
    auto tap = std::make_shared<Count>();
    StreamRunner failing(std::make_unique<MemorySource>(std::vector<Sample>(4096), 512, true), engine_config_for_decoder(kDefaultDecoderName),
                         [](const Event&) {}, tap);
    const StreamStatus status = wait_until_over(failing);
    EXPECT_EQ(status.state, StreamStatus::State::Failed);
    EXPECT_EQ(status.error, "the radio went away");
    EXPECT_EQ(tap->samples.load(), 4096u);

    StreamRunner live(std::make_unique<SilentSource>(), engine_config_for_decoder(kDefaultDecoderName), [](const Event&) {}, tap);
    std::this_thread::sleep_for(20ms);
    live.stop();
    EXPECT_EQ(live.status().state, StreamStatus::State::Stopped);
}

TEST(StreamRunner, ASourceThatThrowsEndsTheStreamAsFailed) {
    StreamRunner runner(std::make_unique<MemorySource>(std::vector<Sample>(4096), 512, true),
                        engine_config_for_decoder(kDefaultDecoderName), [](const Event&) {});
    const StreamStatus status = wait_until_over(runner);
    EXPECT_EQ(status.state, StreamStatus::State::Failed);
    EXPECT_EQ(status.error, "the radio went away");
}

TEST(StreamRunner, AnEngineThatRefusesTheConfigurationEndsTheStreamAsFailed) {
    EngineConfig config = engine_config_for_decoder(kDefaultDecoderName);
    config.channel_distance_hz = -1.0;
    StreamRunner runner(std::make_unique<SilentSource>(), config, [](const Event&) {});
    const StreamStatus status = wait_until_over(runner);
    EXPECT_EQ(status.state, StreamStatus::State::Failed);
    EXPECT_FALSE(status.error.empty());
}

TEST(StreamRunner, StopEndsALiveStream) {
    StreamRunner runner(std::make_unique<SilentSource>(), engine_config_for_decoder(kDefaultDecoderName), [](const Event&) {});
    std::this_thread::sleep_for(20ms);
    runner.stop();
    EXPECT_EQ(runner.status().state, StreamStatus::State::Stopped);
    runner.stop();  // and again, harmlessly
}

TEST(DecoderName, MapsTheNamesAndRefusesOthers) {
    for (const FrontEnd f : {FrontEnd::Envelope, FrontEnd::Matched, FrontEnd::Bank, FrontEnd::Viterbi})
        EXPECT_EQ(front_end_from_name(front_end_name(f)), f);
    EXPECT_FALSE(front_end_from_name("neural"));
    EXPECT_THROW(engine_config_for_decoder("neural"), std::invalid_argument);
    EXPECT_EQ(engine_config_for_decoder("bank").decoder.front_end, FrontEnd::Bank);
    EXPECT_EQ(engine_config_for_decoder("envelope").detector.attribution, Attribution::Bins);
}

namespace {

// Stations on separate frequencies, a keyed one every 400 Hz.
std::vector<Sample> many_stations(int count, double duration_s) {
    std::vector<Sample> x(static_cast<std::size_t>(duration_s * kRate));
    for (int i = 0; i < count; ++i) {
        const std::vector<Sample> one = test::keyed_signal("CQ CQ DE KQ2RP KQ2RP K CQ CQ DE KQ2RP KQ2RP K", 20, kRate, duration_s, -8000.0 + 400.0 * i, 0.01);
        for (std::size_t k = 0; k < x.size(); ++k) x[k] += one[k];
    }
    return x;
}

// A recording: samples in memory with a transport, in blocks of 0.1 s of stream, each due at its time at real time (a recording
// played at 1x), or with paced false as fast as the reader asks.
class RecordingLikeSource final : public IqSource, public PlaybackControl {
public:
    explicit RecordingLikeSource(std::vector<Sample> samples, bool paced = false, bool transport = true)
        : inner_(std::move(samples), 4800), paced_(paced), transport_(transport) {}
    int sample_rate() const override { return inner_.sample_rate(); }
    std::string description() const override { return "recording"; }
    IqRead read(std::span<Sample> out, std::chrono::milliseconds timeout) override {
        if (paced_) {
            if (reads_ == 0) start_ = std::chrono::steady_clock::now();
            std::this_thread::sleep_until(start_ + std::chrono::milliseconds(100 * reads_));
            ++reads_;
        }
        return inner_.read(out, timeout);
    }
    void interrupt() override {}
    PlaybackControl* playback() override { return transport_ ? this : nullptr; }  // none: a live radio's stand-in
    void set_speed(double) override {}
    void set_paused(bool) override {}
    bool paused() const override { return false; }
    double speed() const override { return 1.0; }

private:
    MemorySource inner_;
    bool paced_;
    bool transport_;
    int reads_ = 0;
    std::chrono::steady_clock::time_point start_;
};

struct NoTap final : IqTap {
    void on_samples(std::span<const Sample>, int, std::uint64_t) noexcept override {}
};

// slow_per_frame: the engine's thread waits that long at each spectrum frame (21.33 ms of stream at 48 kHz), so that it cannot keep
// up with a source at real time.
StreamStatus run_to_end(std::unique_ptr<IqSource> source, std::shared_ptr<IqTap> tap = nullptr,
                        std::chrono::milliseconds slow_per_frame = 0ms) {
    EngineConfig config;
    config.decoder.front_end = FrontEnd::Segmental;
    std::size_t most = 0, live = 0;
    StreamRunner runner(std::move(source), config, [&](const Event& e) {
        if (slow_per_frame > 0ms && std::holds_alternative<SpectrumFrame>(e)) std::this_thread::sleep_for(slow_per_frame);
        if (const auto* t = std::get_if<TrackEvent>(&e)) {
            live += t->kind == TrackEvent::Kind::Born ? 1 : static_cast<std::size_t>(-1);
            most = std::max(most, live);
        }
    }, std::move(tap));
    while (runner.status().state != StreamStatus::State::Finished && runner.status().state != StreamStatus::State::Failed)
        std::this_thread::sleep_for(5ms);
    return runner.status();
}

}  // namespace

TEST(StreamRunnerBudget, ABacklogThatDoesNotGrowCostsNoTracks) {
    // Left by a stall or by the engine's own construction: it stands, or drains, and goes by itself.
    const StreamStatus standing = run_to_end(std::make_unique<BehindSource>(many_stations(24, 8.0), 2.0));
    ASSERT_EQ(standing.state, StreamStatus::State::Finished) << standing.error;
    EXPECT_EQ(standing.track_budget, 0u);
    const StreamStatus draining = run_to_end(std::make_unique<BehindSource>(many_stations(24, 8.0), 4.0, -0.05));
    ASSERT_EQ(draining.state, StreamStatus::State::Finished) << draining.error;
    EXPECT_EQ(draining.track_budget, 0u);
}

TEST(StreamRunnerBudget, OneStallCostsNoTracksAfterABacklogThatWanderedUp) {
    // Milliseconds of growth just before the jump are not the first of two growths.
    const StreamStatus stalled = run_to_end(std::make_unique<StalledOnceSource>(many_stations(24, 8.0), 3.0, 3.0));
    ASSERT_EQ(stalled.state, StreamStatus::State::Finished) << stalled.error;
    EXPECT_EQ(stalled.track_budget, 0u);
}

TEST(StreamRunnerBudget, WithNoTracksLiveTheBudgetStaysOff) {
    const StreamStatus few = run_to_end(std::make_unique<BehindSource>(many_stations(0, 8.0), 0.0, 0.1));
    ASSERT_EQ(few.state, StreamStatus::State::Finished) << few.error;
    EXPECT_EQ(few.track_budget, 0u);
}

TEST(StreamRunnerBudget, APipelineBehindALiveSourceGivesUpTracks) {
    const StreamStatus behind = run_to_end(std::make_unique<BehindSource>(many_stations(24, 8.0), 0.0, 0.1));
    ASSERT_EQ(behind.state, StreamStatus::State::Finished) << behind.error;
    EXPECT_GT(behind.track_budget, 0u);
    const StreamStatus caught_up = run_to_end(std::make_unique<BehindSource>(many_stations(24, 8.0), 0.0));
    ASSERT_EQ(caught_up.state, StreamStatus::State::Finished) << caught_up.error;
    EXPECT_EQ(caught_up.track_budget, 0u);
    EXPECT_LT(behind.channel_seconds, caught_up.channel_seconds);
}

// With a tap, the reader queues up to 2 s ahead of an engine that cannot keep up with a recording; that queue is no backlog of a
// recording (it plays slower instead), so it sheds no track. A live source behind still gives up tracks through the tap's reader.
TEST(StreamRunnerBudget, ATapsQueueShedsNoTrackFromARecording) {
    // At 1x against an engine slowed to about 0.7 of real time (30 ms a 21.33 ms frame): the queue grows by about 0.4 s a second of
    // stream, past 1 s by the third check and growing at each, as a live backlog that sheds; it must not here.
    const StreamStatus paced =
        run_to_end(std::make_unique<RecordingLikeSource>(many_stations(24, 8.0), true), std::make_shared<NoTap>(), 30ms);
    ASSERT_EQ(paced.state, StreamStatus::State::Finished) << paced.error;
    EXPECT_GT(paced.wall_s, 1.2 * paced.stream_s);  // the engine was behind
    EXPECT_EQ(paced.track_budget, 0u);
    // The same stream with no transport, a live radio's stand-in: its queue is backlog, and tracks go.
    const StreamStatus live =
        run_to_end(std::make_unique<RecordingLikeSource>(many_stations(24, 8.0), true, false), std::make_shared<NoTap>(), 30ms);
    ASSERT_EQ(live.state, StreamStatus::State::Finished) << live.error;
    EXPECT_GT(live.track_budget, 0u);
    const StreamStatus recording = run_to_end(std::make_unique<RecordingLikeSource>(many_stations(24, 8.0)), std::make_shared<NoTap>());
    ASSERT_EQ(recording.state, StreamStatus::State::Finished) << recording.error;
    EXPECT_EQ(recording.track_budget, 0u);
    const StreamStatus untapped = run_to_end(std::make_unique<RecordingLikeSource>(many_stations(24, 8.0)));
    EXPECT_DOUBLE_EQ(recording.channel_seconds, untapped.channel_seconds);
    const StreamStatus behind = run_to_end(std::make_unique<BehindSource>(many_stations(24, 8.0), 0.0, 0.1), std::make_shared<NoTap>());
    ASSERT_EQ(behind.state, StreamStatus::State::Finished) << behind.error;
    EXPECT_GT(behind.track_budget, 0u);
}

TEST(FileIqSource, OpensAFileNamedOutsideTheSystemsCodePage) {
    const std::filesystem::path path = kz4ap::test::temp_path(std::filesystem::path(u8"kz4ap_\u03a9\u4e2d_test.wav"));
    {
        IqRecorder recorder(48000);
        recorder.start(path);
        const std::vector<short> i(4800, 8000), q(4800, -8000);
        recorder.push(i.data(), q.data(), i.size());
        recorder.stop();
    }
    {
        FileIqSource source(path);
        EXPECT_EQ(source.sample_rate(), 48000);
        EXPECT_NE(source.description().find("kz4ap_"), std::string::npos);
        EXPECT_NE(source.description().find(reinterpret_cast<const char*>(u8"\u03a9")), std::string::npos);
    }
    std::filesystem::remove(path);
}
