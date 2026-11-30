// Runs the engine over a source on a thread of its own, at the source's pace: the entry point for anything that
// streams (the desktop app now, a headless server later). The engine itself stays synchronous; its events reach the
// subscriber on this thread, in order, so a subscriber must not block for long, and a display hands them over.
#pragma once

#include "kz4ap/engine.hpp"
#include "kz4ap/event_bus.hpp"
#include "kz4ap/iq_source.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>

namespace kz4ap {

struct StreamStatus {
    enum class State {
        Starting,  // building the engine
        Running,
        Finished,  // the source ended and the engine was finished: every event has been published
        Stopped,   // stop() before the source ended
        Failed,    // the engine or the source threw; error says why
    };
    State state = State::Starting;
    std::string error;
    double stream_s = 0;         // stream delivered to the engine so far, s
    double wall_s = 0;           // since the pipeline's thread started, s
    double channel_seconds = 0;  // EngineStats: channel output delivered to decoders, summed over channels, s
    double replayed_channel_seconds = 0;  // EngineStats: channel output replays read besides, s
    double longest_replay_wait_s = 0;     // EngineStats, s
    double decoder_seconds = 0;  // EngineStats: CPU inside decoders, s
    EngineStageTimes stages;     // EngineStats: CPU per stage, s
    double thread_cpu_s = 0;     // CPU the pipeline's threads have used (its own, the worker pool's and a tap's reader), user plus kernel, s:
                                 // spectrum, detector, channelizer, decoders, the subscriber's and the tap's own work; about 16 ms
                                 // resolution on Windows
    std::size_t track_budget = 0;  // the most live tracks, while a live source's pipeline is behind (Engine::set_track_budget); 0: none
};

// Sees the stream's samples as they are read, each block before the engine takes it, so that what it does with them never waits
// for the engine (the app's listening, app/core/listen_feed.hpp). With a tap the runner reads the source on a thread of its own,
// which calls the tap and queues the block for the engine's thread (at most 2 s of stream; past that the reader waits, and a live
// source's ring takes the backlog as it does without a tap). The track budget counts the queue in a live source's backlog only: a
// recording (a source with playback()) behind the engine just plays slower, as without a tap. The tap must be quick and must not
// throw. After a rewind (PlaybackControl::rewind) the tap sees the samples read again, the engine does not.
class IqTap {
public:
    virtual ~IqTap() = default;
    // sample_rate: the source's, samples/s; first_sample: the stream index of iq[0] (IqRead::first_sample, or the samples read before
    // these from a source that does not say): a rewind shows as a first_sample below the end of the block before.
    virtual void on_samples(std::span<const Sample> iq, int sample_rate, std::uint64_t first_sample) noexcept = 0;
};

class StreamRunner {
public:
    // Starts the thread at once. config.sample_rate is overwritten by the source's rate. subscriber gets every event,
    // on the pipeline's thread. An engine configuration the Engine refuses ends the stream as Failed, as does a source
    // that throws. tap, if any, sees every block read, before the engine.
    StreamRunner(std::unique_ptr<IqSource> source, EngineConfig config, EventBus::Handler subscriber,
                 std::shared_ptr<IqTap> tap = nullptr);
    // Stops and joins.
    ~StreamRunner();
    StreamRunner(const StreamRunner&) = delete;
    StreamRunner& operator=(const StreamRunner&) = delete;

    // Asks the thread to end and waits for it. The engine is not finished: a character in progress stays unpublished.
    void stop();

    StreamStatus status() const;
    IqSource& source() { return *source_; }

private:
    void run(EngineConfig config, EventBus::Handler subscriber);

    std::unique_ptr<IqSource> source_;
    std::shared_ptr<IqTap> tap_;
    std::atomic<bool> stop_requested_{false};
    mutable std::mutex mutex_;
    StreamStatus status_;
    std::thread thread_;
};

}  // namespace kz4ap
