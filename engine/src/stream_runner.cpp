#include "kz4ap/stream_runner.hpp"

#include "kz4ap/cpu_time.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace kz4ap {

namespace {

// The longest wait in one read, ms: how long a stop() can take on a source that ignores interrupt(). Heuristic.
constexpr std::chrono::milliseconds kReadTimeout{100};
// The read buffer, s of stream: the most the engine takes at once, so how stale the status can be when unpaced.
// Heuristic.
constexpr double kBufferS = 0.1;

// A pipeline that falls behind a live source gives up tracks rather than lose samples. All heuristics, against the source's ring
// (5.46 s at every rate the radio offers: SdrplaySource::kRingS). Behind by more than this much, s of stream, with the backlog grown
// over kGrowingChecks successive checks kShedEveryS of stream apart and more than kFewestTracks live, the budget becomes three
// quarters of the live tracks. A backlog that is draining (left by a stall, or by the engine's own construction at a high rate) goes
// by itself, and shedding would lose stations for nothing. Caught up to kCaughtUpS, the budget grows by kRestoreTracks each
// kRestoreEveryS and in the end goes away.
constexpr double kShedAboveS = 1.0;
constexpr int kGrowingChecks = 2;
constexpr double kGrowthFromNothingS = 0.05;  // below kCaughtUpS, growth smaller than this, s of stream per check, is not growth
constexpr double kCaughtUpS = 0.25;
constexpr double kShedEveryS = 1.0;
constexpr double kRestoreEveryS = 5.0;
constexpr std::size_t kRestoreTracks = 5;
constexpr std::size_t kFewestTracks = 8;

// With a tap, the source is read on a thread of its own, which hands each block to the tap and queues it for the engine: so the
// tap sees blocks at the source's pace even while the engine takes longer than a block on one (listening's audio then arrives
// evenly, A.15). The queue holds at most kQueueS of stream; past it the reader waits and the source's own ring takes the backlog,
// as without a tap. Heuristic: twice the live source's 1 s backlog threshold for shedding tracks.
constexpr double kQueueS = 2.0;

class TapReader {
public:
    TapReader(IqSource& source, IqTap& tap, double rate, std::size_t block)
        : source_(source), tap_(tap), rate_(rate), block_(block), thread_([this] { loop(); }) {}
    ~TapReader() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        changed_.notify_all();
        source_.interrupt();
        thread_.join();
    }
    TapReader(const TapReader&) = delete;
    TapReader& operator=(const TapReader&) = delete;

    // The next block into out, waiting at most timeout; end_of_stream once the source's end has been taken. Rethrows the source's
    // failure, after the blocks read before it.
    IqRead next(std::vector<Sample>& out, std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, timeout, [this] { return !chunks_.empty() || ended_; });
        if (chunks_.empty()) {
            if (!error_.empty()) throw std::runtime_error(error_);
            return IqRead{0, ended_};
        }
        out.swap(chunks_.front().samples);
        const std::uint64_t first = chunks_.front().first;
        chunks_.pop_front();
        queued_ -= out.size();
        changed_.notify_all();
        return IqRead{out.size(), ended_ && chunks_.empty() && error_.empty(), first};  // a failure is thrown at the next call
    }
    // The source's backlog as of its last read, s of stream, and with_queue the queue's besides: for a live source only, whose
    // samples come whether the engine keeps up or not. A recording is read at a set pace, and an engine behind it only plays it
    // slower (as without a tap): its queue is no backlog, and counting it would shed tracks from a recording.
    double backlog_s(bool with_queue) const {
        std::lock_guard lock(mutex_);
        return source_backlog_s_ + (with_queue ? static_cast<double>(queued_) / rate_ : 0.0);
    }
    double cpu_s() const { return cpu_s_.load(); }

private:
    void loop() {
        const double cpu_from = thread_cpu_seconds();
        std::vector<Sample> buffer(block_);
        const auto most = static_cast<std::size_t>(kQueueS * rate_);
        try {
            for (;;) {
                {
                    std::unique_lock lock(mutex_);
                    changed_.wait(lock, [&] { return stop_ || queued_ < most; });
                    if (stop_) break;
                }
                const IqRead got = source_.read(buffer, kReadTimeout);
                // Where the block lies in the stream: the source's word, else the samples read before it.
                const std::uint64_t first = got.first_sample.value_or(read_);
                if (got.count > 0) tap_.on_samples(std::span<const Sample>(buffer).first(got.count), static_cast<int>(rate_), first);
                read_ = first + got.count;
                const double backlog = source_.backlog_s();
                cpu_s_ = thread_cpu_seconds() - cpu_from;
                std::lock_guard lock(mutex_);
                if (got.count > 0) {
                    chunks_.push_back({first, std::vector<Sample>(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(got.count))});
                    queued_ += got.count;
                }
                source_backlog_s_ = backlog;
                if (got.end_of_stream) ended_ = true;
                changed_.notify_all();
                if (ended_ || stop_) break;
            }
        } catch (const std::exception& e) {
            std::lock_guard lock(mutex_);
            error_ = e.what();
            ended_ = true;
            changed_.notify_all();
        }
        cpu_s_ = thread_cpu_seconds() - cpu_from;
    }

    IqSource& source_;
    IqTap& tap_;
    double rate_;
    std::size_t block_;
    struct Chunk {
        std::uint64_t first;  // the stream index of samples[0]
        std::vector<Sample> samples;
    };
    std::uint64_t read_ = 0;  // the reader's thread only: the stream index after the last block read
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<Chunk> chunks_;
    std::size_t queued_ = 0;
    double source_backlog_s_ = 0.0;
    bool ended_ = false;
    bool stop_ = false;
    std::string error_;
    std::atomic<double> cpu_s_{0.0};
    std::thread thread_;  // last: it starts once everything above is built
};

}  // namespace

StreamRunner::StreamRunner(std::unique_ptr<IqSource> source, EngineConfig config, EventBus::Handler subscriber,
                           std::shared_ptr<IqTap> tap)
    : source_(std::move(source)), tap_(std::move(tap)) {
    config.sample_rate = source_->sample_rate();
    thread_ = std::thread([this, config = std::move(config), subscriber = std::move(subscriber)]() mutable {
        run(std::move(config), std::move(subscriber));
    });
}

StreamRunner::~StreamRunner() { stop(); }

void StreamRunner::stop() {
    stop_requested_ = true;
    source_->interrupt();
    if (thread_.joinable()) thread_.join();
}

StreamStatus StreamRunner::status() const {
    std::lock_guard lock(mutex_);
    return status_;
}

void StreamRunner::run(EngineConfig config, EventBus::Handler subscriber) {
    const auto started = std::chrono::steady_clock::now();
    const double cpu_started = thread_cpu_seconds();
    const double rate = static_cast<double>(config.sample_rate);
    std::uint64_t delivered = 0;
    std::size_t budget = 0;  // tracks; 0: none
    const std::size_t block = std::max<std::size_t>(1024, static_cast<std::size_t>(kBufferS * rate));
    // With a tap, the source's reader on its own thread (TapReader); without, this thread reads, as always.
    std::unique_ptr<TapReader> reader;
    const auto report = [&](const Engine* engine, StreamStatus::State state, std::string error = {}) {
        StreamStatus s;
        s.state = state;
        s.error = std::move(error);
        s.stream_s = static_cast<double>(delivered) / rate;
        s.wall_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        s.thread_cpu_s = thread_cpu_seconds() - cpu_started + (engine ? engine->worker_cpu_seconds() : 0.0) + (reader ? reader->cpu_s() : 0.0);
        if (engine) {
            const EngineStats stats = engine->stats();
            s.channel_seconds = stats.channel_seconds;
            s.replayed_channel_seconds = stats.replayed_channel_seconds;
            s.longest_replay_wait_s = stats.longest_replay_wait_s;
            s.decoder_seconds = stats.decoder_seconds;
            s.stages = stats.stages;
            s.track_budget = budget;
        }
        std::lock_guard lock(mutex_);
        status_ = std::move(s);
    };
    try {
        EventBus bus;
        bus.subscribe(std::move(subscriber));
        Engine engine(config, bus);
        report(&engine, StreamStatus::State::Running);
        std::vector<Sample> buffer(block);
        if (tap_) reader = std::make_unique<TapReader>(*source_, *tap_, rate, block);
        const bool live = source_->playback() == nullptr;  // a radio; a recording has a transport
        double budget_changed_s = 0.0;
        double backlog_checked_s = 0.0, checked_at_s = 0.0;  // s of stream
        int growing_checks = 0;
        while (!stop_requested_) {
            const IqRead got = reader ? reader->next(buffer, kReadTimeout) : source_->read(buffer, kReadTimeout);
            // After a rewind (PlaybackControl::rewind) the samples the engine has had already are read again for the tap: the engine
            // takes only those past them, so the decoding holds and then goes on where it was.
            std::size_t skip = 0;
            if (got.first_sample && *got.first_sample < delivered) skip = static_cast<std::size_t>(std::min<std::uint64_t>(got.count, delivered - *got.first_sample));
            if (got.count > skip) {
                engine.process(std::span<const Sample>(buffer).subspan(skip, got.count - skip));
                delivered += got.count - skip;
                const double stream_s = static_cast<double>(delivered) / rate;
                const double backlog_s = reader ? reader->backlog_s(live) : source_->backlog_s();
                bool shed = false;
                if (stream_s - checked_at_s >= kShedEveryS) {
                    // Near no backlog at all it wanders by milliseconds, read to read, and a stall's one jump would then be the
                    // second "growth" in a row.
                    const double margin_s = backlog_checked_s > kCaughtUpS ? 0.0 : kGrowthFromNothingS;
                    growing_checks = backlog_s > backlog_checked_s + margin_s ? growing_checks + 1 : 0;
                    shed = backlog_s > kShedAboveS && growing_checks >= kGrowingChecks && engine.live_tracks() > kFewestTracks;
                    backlog_checked_s = backlog_s;
                    checked_at_s = stream_s;
                }
                if (shed) {
                    budget = std::max(kFewestTracks, engine.live_tracks() * 3 / 4);
                    engine.set_track_budget(budget);
                    budget_changed_s = stream_s;
                } else if (budget > 0 && backlog_s < kCaughtUpS && stream_s - budget_changed_s >= kRestoreEveryS) {
                    budget += kRestoreTracks;
                    if (budget >= config.detector.max_tracks) budget = 0;
                    engine.set_track_budget(budget);
                    budget_changed_s = stream_s;
                }
            }
            if (got.end_of_stream) {
                engine.finish();
                report(&engine, StreamStatus::State::Finished);
                return;
            }
            report(&engine, StreamStatus::State::Running);
        }
        report(&engine, StreamStatus::State::Stopped);
    } catch (const std::exception& e) {
        report(nullptr, StreamStatus::State::Failed, e.what());
    }
}

}  // namespace kz4ap
