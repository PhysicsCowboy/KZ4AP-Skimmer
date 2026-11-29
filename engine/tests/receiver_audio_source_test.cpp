// Receiver audio live (receiver_audio_source.hpp), with no sound device: an AudioCapture fed from generated audio, as a device's
// thread would feed it, read through a ReceiverAudioSource, alone and under the stream runner with the segmental decoder.
// docs/signal-processing.md, section 1 and A.1, "Receiver audio".
#include "kz4ap/receiver_audio_source.hpp"

#include "kz4ap/cpu_time.hpp"
#include "kz4ap/decoder_name.hpp"
#include "kz4ap/engine.hpp"
#include "kz4ap/listen.hpp"
#include "kz4ap/recording_reader.hpp"
#include "kz4ap/stream_runner.hpp"
#include "kz4ap/wav_reader.hpp"

#include "temp_dir.hpp"
#include "test_signals.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <variant>
#include <vector>

using namespace kz4ap;

namespace {

// Audio a 16-bit WAV holds exactly: each value a whole number of 2^-15 FS, so that a file and a capture see the same samples.
std::vector<float> quantized(std::vector<float> x) {
    for (float& v : x) v = static_cast<float>(std::clamp(std::lround(static_cast<double>(v) * 32768.0), -32768L, 32767L) / 32768.0);
    return x;
}

// Real white noise of sigma FS and, optionally, a station keyed with text at 25 WPM on tone_hz, s500_db dB SNR in 500 Hz: the
// analytic signal's density of real white noise is N0 = 4 sigma^2 / rate FS^2/Hz, and a real tone of amplitude a FS reads a^2 FS^2,
// so a^2 = 10^(s500_db / 10) N0 x 500 Hz (docs/signal-processing.md, A.1, "Levels").
std::vector<float> station_audio(int rate, double duration_s, double tone_hz, double s500_db, const std::string& text, unsigned seed,
                                 double sigma = 0.02) {
    const auto n = static_cast<std::size_t>(duration_s * rate);
    std::mt19937 rng(seed);
    std::normal_distribution<double> gauss(0.0, sigma);
    std::vector<float> audio(n);
    for (float& v : audio) v = static_cast<float>(gauss(rng));
    if (!text.empty()) {
        const double a = std::sqrt(std::pow(10.0, s500_db / 10.0) * 4.0 * sigma * sigma / rate * 500.0);
        const std::vector<Sample> carrier = test::keyed_signal(text, 25.0, rate, duration_s, tone_hz, a);
        for (std::size_t i = 0; i < n; ++i) audio[i] += carrier[i].real();
    }
    return quantized(std::move(audio));
}

// Reads the source until `want` samples have come, or `limit` of wall clock has passed.
std::vector<Sample> read_samples(IqSource& source, std::size_t want, std::chrono::milliseconds limit = std::chrono::seconds(20)) {
    std::vector<Sample> out, block(4096);
    const auto until = std::chrono::steady_clock::now() + limit;
    while (out.size() < want && std::chrono::steady_clock::now() < until) {
        const IqRead r = source.read(block, std::chrono::milliseconds(50));
        out.insert(out.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(r.count));
    }
    return out;
}

// Pushes audio into the capture in pieces of piece_s from a thread, as a device would, waiting while more than max_waiting_s of
// audio waits (a device does not wait: this only keeps a test that runs faster than real time from overflowing the ring).
std::thread feeder(std::shared_ptr<AudioCapture> capture, std::vector<float> audio, double piece_s, double max_waiting_s = 1.0,
                   std::atomic<bool>* stop = nullptr) {
    return std::thread([capture, audio = std::move(audio), piece_s, max_waiting_s, stop] {
        const auto piece = std::max<std::size_t>(1, static_cast<std::size_t>(piece_s * capture->audio_rate()));
        const auto most = static_cast<std::size_t>(max_waiting_s * capture->audio_rate());
        for (std::size_t i = 0; i < audio.size(); i += piece) {
            while (capture->waiting() > most) {
                if (stop && stop->load()) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            capture->push(std::span<const float>(audio).subspan(i, std::min(piece, audio.size() - i)));
        }
    });
}

}  // namespace

TEST(ReceiverAudioRate, TakesTheRatesSoundCardsOffer) {
    for (const int rate : {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000, 176400, 192000})
        EXPECT_TRUE(receiver_audio_rate_ok(rate)) << rate;
    for (const int rate : {0, 7999, 47999, 192001, 384000}) EXPECT_FALSE(receiver_audio_rate_ok(rate)) << rate;
    EXPECT_THROW(AudioCapture(47999), std::invalid_argument);
}

// A full ring loses what does not fit and counts it; the reader then empties the ring: one gap, counted as one overrun, and the audio
// pushed after it comes through whole.
TEST(AudioCapture, AnOverflowIsOneGapAndIsCounted) {
    AudioCapture capture(8000);
    const std::size_t cap = capture.capacity();
    EXPECT_EQ(cap, 32768u);  // 4 s at 8 kHz rounded up to a power of two: 4.10 s
    std::vector<float> first(cap + 100, 0.25f);
    capture.push(std::span<const float>(first).first(cap));
    EXPECT_EQ(capture.overruns(), 0u);
    capture.push(std::span<const float>(first).subspan(cap));
    capture.push(std::span<const float>(first).subspan(cap));  // still full: the same gap
    EXPECT_EQ(capture.dropped(), 200u);
    EXPECT_EQ(capture.overruns(), 1u);
    std::vector<float> out(1000);
    EXPECT_EQ(capture.pop(out), 0u);  // emptied
    EXPECT_EQ(capture.dropped(), 200u + cap);
    std::vector<float> after(50);
    for (std::size_t i = 0; i < after.size(); ++i) after[i] = static_cast<float>(i) / 64.0f;
    capture.push(after);
    ASSERT_EQ(capture.pop(out), 50u);
    for (std::size_t i = 0; i < after.size(); ++i) EXPECT_EQ(out[i], after[i]);
    EXPECT_EQ(capture.received(), cap + 250u);
    EXPECT_EQ(capture.overruns(), 1u);
    EXPECT_TRUE(capture.start_unix_ms().has_value());
}

TEST(ReceiverAudioSource, TheTuningSetsTheCenterAndThePassband) {
    auto capture = std::make_shared<AudioCapture>(48000);
    ReceiverTuning usb{.dial_hz = 7030000.0, .pitch_hz = 600.0};
    EXPECT_EQ(ReceiverAudioSource(capture, usb, "card").center_frequency_hz(), 7029400.0);  // RF = dial + (audio - pitch)
    ReceiverTuning lsb = usb;
    lsb.lower_sideband = true;
    EXPECT_EQ(ReceiverAudioSource(capture, lsb, "card").center_frequency_hz(), 7030600.0);  // RF = dial - (audio - pitch)
    EXPECT_EQ(engine_passband_hz(lsb), (std::pair{-3000.0, -100.0}));  // the range searched, 100-3000 Hz (not the receiver's filter)
    EXPECT_EQ(engine_passband_hz(usb), (std::pair{100.0, 3000.0}));
    EXPECT_FALSE(ReceiverAudioSource(capture, ReceiverTuning{}, "card").center_frequency_hz().has_value());
    EXPECT_EQ(ReceiverAudioSource(capture, usb, "K3 line in").description(), "K3 line in");
    EXPECT_EQ(ReceiverAudioSource(capture, usb, "card").sample_rate(), 48000);
    for (const ReceiverTuning bad : {ReceiverTuning{.passband_lo_hz = 3000.0, .passband_hi_hz = 300.0}, ReceiverTuning{.passband_hi_hz = 30000.0},
                                     ReceiverTuning{.pitch_hz = 0.0}, ReceiverTuning{.dial_hz = -1.0}})
        EXPECT_THROW(ReceiverAudioSource(capture, bad, "card"), std::invalid_argument);
}

// The live source gives the samples the file reader gives for the same audio, however the device cuts it into pieces: at the rates
// that are resampled and at 48 kHz, on either sideband.
TEST(ReceiverAudioSource, GivesTheSamplesOfTheFileReaderForTheSameAudio) {
    for (const int rate : {8000, 44100, 48000}) {
        for (const bool lower : {false, true}) {
            SCOPED_TRACE(std::to_string(rate) + " samples/s" + (lower ? ", lower sideband" : ""));
            const std::vector<float> audio = station_audio(rate, 3.0, 1000.0, 20.0, "TEST", 3);
            const auto path = test::temp_path("rx_live_" + std::to_string(rate) + ".wav");
            write_mono_wav16(path, rate, audio, 1.0);
            RecordingReader file(path, RecordingOptions{.mirror = lower});
            std::vector<Sample> expected(static_cast<std::size_t>(file.total_samples()));
            ASSERT_EQ(file.read(expected), expected.size());

            auto capture = std::make_shared<AudioCapture>(rate);
            ReceiverAudioSource live(capture, ReceiverTuning{.lower_sideband = lower}, "fake");
            std::thread feed = feeder(capture, audio, 0.0107);  // 10.7 ms pieces: not a divisor of any block
            // The analytic filter gives whole blocks: everything but the last part block of the file's samples comes.
            const std::size_t want = expected.size() - 2 * static_cast<std::size_t>(live.analytic().fft_size());
            const std::vector<Sample> got = read_samples(live, want);
            feed.join();
            ASSERT_GE(got.size(), want);
            for (std::size_t i = 0; i < want; ++i) ASSERT_EQ(got[i], expected[i]) << i;
            EXPECT_EQ(live.dropped_samples(), 0u);
        }
    }
}

// A device that stops ends the stream as failed, after the audio it delivered has been read; an interrupted read returns at once.
TEST(ReceiverAudioSource, AFailedDeviceEndsTheStreamAfterItsAudio) {
    auto capture = std::make_shared<AudioCapture>(48000);
    ReceiverAudioSource live(capture, ReceiverTuning{}, "fake");
    const std::vector<float> audio(48000, 0.1f);
    capture->push(audio);
    capture->fail("the sound device was unplugged");
    capture->fail("a second reason is not kept");
    std::size_t got = 0;
    std::vector<Sample> block(4096);
    try {
        for (;;) got += live.read(block, std::chrono::milliseconds(10)).count;
        FAIL() << "no failure";
    } catch (const std::runtime_error& e) {
        EXPECT_STREQ(e.what(), "the sound device was unplugged");
    }
    EXPECT_GT(got, 40000u);  // the whole blocks of 1 s of audio
    auto quiet = std::make_shared<AudioCapture>(48000);
    ReceiverAudioSource idle(quiet, ReceiverTuning{}, "fake");
    idle.interrupt();
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_EQ(idle.read(block, std::chrono::seconds(5)).count, 0u);
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(1));
}

// The review's race (2026-11-29), made deterministic: the device's last audio and its failure arrive between the read's look at the
// failure and its pop of the ring (the hook). Read in that order, the audio is popped and every output it completes comes before the
// failure ends the stream. In the first order written (the ring popped, then the failure looked at; the hook between them), the
// reader found the ring empty, then saw the failure and threw: this test failed on it with 0 samples of 7 952 (run 2026-11-29).
TEST(ReceiverAudioSource, ADevicesLastAudioArrivingWithItsFailureIsRead) {
    const std::size_t block = 2857;  // the analytic filter's new samples a block at 48 kHz (A.1)
    auto capture = std::make_shared<AudioCapture>(48000);
    ReceiverAudioSource live(capture, ReceiverTuning{}, "fake");
    const std::size_t total = 3 * block + 619 + 1239;
    live.set_race_hook_for_test([&] {
        const std::vector<float> audio(total, 0.25f);
        capture->push(audio);
        capture->fail("gone");
    });
    std::size_t got = 0;
    std::vector<Sample> out(512);
    try {
        for (;;) got += live.read(out, std::chrono::milliseconds(20)).count;
    } catch (const std::runtime_error& e) {
        EXPECT_STREQ(e.what(), "gone");
    }
    EXPECT_EQ(got, 3 * block - 619);
}

TEST(AudioCapture, CountsTheZerosSinceTheLastSampleThatWasNot) {
    AudioCapture capture(8000);
    capture.push(std::vector<float>(800, 0.0f));
    EXPECT_EQ(capture.trailing_zeros(), 800u);  // nothing but zeros yet
    std::vector<float> some(100, 0.0f);
    some[39] = 1e-6f;
    capture.push(some);
    EXPECT_EQ(capture.trailing_zeros(), 60u);
    capture.push(std::vector<float>(40000, 0.0f));  // more than the ring holds: lost audio counts too
    EXPECT_EQ(capture.trailing_zeros(), 40060u);
    capture.push(std::vector<float>{0.0f, -0.5f});
    EXPECT_EQ(capture.trailing_zeros(), 0u);
}

// The same race left to the threads: 300 runs of a device thread pushing three blocks' worth and failing while the reader reads, each
// delivering every output the audio completes. A smoke test: the threads seldom hit the window (the test above puts them in it).
TEST(ReceiverAudioSource, ADevicesLastAudioIsReadBeforeItsFailure) {
    const std::size_t block = 2857;  // the analytic filter's new samples a block at 48 kHz (A.1)
    for (int run = 0; run < 300; ++run) {
        auto capture = std::make_shared<AudioCapture>(48000);
        ReceiverAudioSource live(capture, ReceiverTuning{}, "fake");
        const std::size_t total = 3 * block + 619 + 1239;  // the delay taken out (619) and the filter's history (1 239): 3 blocks out
        std::thread device([&] {
            const std::vector<float> audio(total, 0.25f);
            for (std::size_t i = 0; i < total; i += 1000) {
                capture->push(std::span<const float>(audio).subspan(i, std::min<std::size_t>(1000, total - i)));
                if (run % 3 == 0) std::this_thread::yield();
            }
            capture->fail("gone");
        });
        std::size_t got = 0;
        std::vector<Sample> out(512);
        try {
            for (;;) got += live.read(out, std::chrono::milliseconds(20)).count;
        } catch (const std::runtime_error&) {
        }
        device.join();
        ASSERT_EQ(got, 3 * block - 619) << "run " << run;
    }
}

TEST(ReceiverAudioSource, LostAudioIsCountedInTheEnginesSamples) {
    auto capture = std::make_shared<AudioCapture>(12000);
    ReceiverAudioSource live(capture, ReceiverTuning{}, "fake");
    std::vector<float> audio(capture->capacity() + 1200, 0.0f);
    capture->push(audio);  // 1 200 samples over: 0.1 s
    EXPECT_EQ(live.dropped_samples(), 4800u);  // 0.1 s at 48 kHz
    EXPECT_NEAR(live.backlog_s(), static_cast<double>(capture->capacity()) / 12000.0, 1e-9);
}

namespace {

struct LiveRun {
    std::map<std::uint32_t, std::string> text;
    std::map<std::uint32_t, double> freq_hz;
    StreamStatus status;
    std::optional<double> center_hz;
    std::uint64_t dropped = 0;
};

// The app's path: the stream runner over a live source fed from a thread, the segmental decoder on the detector's path, the engine's
// passband from the tuning. Runs until the capture's audio is all read and tail_s more of wall clock has passed.
LiveRun run_live(int rate, const std::vector<float>& audio, const ReceiverTuning& tuning) {
    LiveRun r;
    auto capture = std::make_shared<AudioCapture>(rate);
    auto source = std::make_unique<ReceiverAudioSource>(capture, tuning, "fake");
    r.center_hz = source->center_frequency_hz();
    ReceiverAudioSource* live = source.get();
    EngineConfig config = engine_config_for_decoder("segmental");
    std::tie(config.passband_lo_hz, config.passband_hi_hz) = engine_passband_hz(tuning);
    std::mutex mutex;
    std::map<std::uint32_t, std::vector<std::string>> symbols;
    std::atomic<bool> stop{false};
    {
        StreamRunner runner(std::move(source), config, [&](const Event& e) {
            std::lock_guard lock(mutex);
            if (const auto* t = std::get_if<TrackEvent>(&e); t && t->kind == TrackEvent::Kind::Born) r.freq_hz[t->track.id] = t->track.freq_hz;
            if (const auto* d = std::get_if<DecodedTextEvent>(&e)) {
                std::vector<std::string>& list = symbols[d->track_id];
                for (const auto& c : d->chars) list.push_back(c.text);
                for (const auto& k : d->corrections) {
                    list.resize(std::min(k.from_index, list.size()));
                    for (const auto& c : k.chars) list.push_back(c.text);
                }
            }
        });
        std::thread feed = feeder(capture, audio, 0.01, 1.0, &stop);
        // Until the stream has taken all the audio, or a minute of wall clock.
        const double total_s = static_cast<double>(audio.size()) / rate;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (runner.status().stream_s < total_s - 0.1 && std::chrono::steady_clock::now() < until &&
               runner.status().state != StreamStatus::State::Failed)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        stop = true;
        feed.join();
        r.status = runner.status();
        r.dropped = live->dropped_samples();
        runner.stop();
    }
    for (const auto& [id, list] : symbols)
        for (const std::string& s : list) r.text[id] += s;
    return r;
}

}  // namespace

// A station in live receiver audio decodes to its text through the stream runner, at its audio tone, and its RF is the dial's rule:
// 44.1 kHz (resampled) on the upper sideband, 8 kHz on the lower.
TEST(ReceiverAudioLive, AStationDecodesThroughTheStreamRunner) {
    const std::string text = "CQ TEST DE K1ABC K1ABC K";
    const double duration = test::duration_for(text, 25.0, 4.0);
    {
        SCOPED_TRACE("44.1 kHz, upper sideband");
        const LiveRun r = run_live(44100, station_audio(44100, duration, 750.0, 12.0, text, 21),
                                   ReceiverTuning{.dial_hz = 7030000.0, .pitch_hz = 600.0});
        EXPECT_NE(r.status.state, StreamStatus::State::Failed) << r.status.error;
        EXPECT_EQ(r.dropped, 0u);
        ASSERT_EQ(r.text.size(), 1u);
        EXPECT_NEAR(r.freq_hz.begin()->second, 750.0, 6.0);  // Hz of the audio: within a detector bin (5.86 Hz)
        // RF = dial + (audio - pitch): 7 030.150 kHz.
        EXPECT_NEAR(*r.center_hz + r.freq_hz.begin()->second, 7030150.0, 6.0);
        EXPECT_NE(r.text.begin()->second.find("TEST DE K1ABC K1ABC"), std::string::npos) << r.text.begin()->second;
    }
    {
        SCOPED_TRACE("8 kHz, lower sideband");
        const LiveRun r = run_live(8000, station_audio(8000, duration, 1100.0, 12.0, text, 22),
                                   ReceiverTuning{.dial_hz = 3550000.0, .pitch_hz = 700.0, .lower_sideband = true});
        ASSERT_EQ(r.text.size(), 1u);
        EXPECT_NEAR(r.freq_hz.begin()->second, -1100.0, 6.0);
        // RF = dial - (audio - pitch): 3 549.600 kHz.
        EXPECT_NEAR(*r.center_hz + r.freq_hz.begin()->second, 3549600.0, 6.0);
        EXPECT_NE(r.text.begin()->second.find("TEST DE K1ABC K1ABC"), std::string::npos) << r.text.begin()->second;
    }
}

// The live path's CPU per second of stream, printed (docs/signal-processing.md, A.1, "Receiver audio", limitations): the source alone
// (resampling, the analytic filter) at four rates on 60 s of noise, one thread; and the whole pipeline (spectrum, detector, channels,
// segmental decoders) over the stream runner, on generated audio, or on KZ4AP_RX_AUDIO_WAV (a one-channel receiver-audio WAV) when set.
// Labeled measurement: without KZ4AP_MEASUREMENT it skips.
TEST(ReceiverAudioCpu, MsPerSecondOfStream) {
    if (!std::getenv("KZ4AP_MEASUREMENT")) GTEST_SKIP() << "a measurement: set KZ4AP_MEASUREMENT=1";
    for (const int rate : {8000, 12000, 44100, 48000}) {
        const std::vector<float> audio = station_audio(rate, 60.0, 1000.0, 0.0, "", 5, 0.05);
        auto capture = std::make_shared<AudioCapture>(rate);
        ReceiverAudioSource live(capture, ReceiverTuning{}, "fake");
        std::vector<Sample> block(4096);
        double best = 1e300;
        for (int run = 0; run < 3; ++run) {
            const double t0 = thread_cpu_precise_seconds();
            std::size_t got = 0;
            // 10 ms pieces, each read through at once, as the pipeline reads a device's blocks.
            const auto piece = static_cast<std::size_t>(rate / 100);
            for (std::size_t i = 0; i < audio.size(); i += piece) {
                capture->push(std::span<const float>(audio).subspan(i, std::min(piece, audio.size() - i)));
                for (IqRead r; (r = live.read(block, std::chrono::milliseconds(0))).count > 0;) got += r.count;
            }
            best = std::min(best, (thread_cpu_precise_seconds() - t0) / (static_cast<double>(got) / kAudioEngineRate));
        }
        std::printf("source alone at %d samples/s: %.2f ms per s of stream (best of 3, one thread)\n", rate, 1000.0 * best);
    }
    std::vector<float> audio;
    int rate = 12000;
    std::string what = "generated: a station at +12 dB S500 in noise, 60 s at 12 kHz";
    if (const char* path = std::getenv("KZ4AP_RX_AUDIO_WAV")) {
        WavAudioReader reader(path);
        rate = reader.sample_rate();
        audio.resize(static_cast<std::size_t>(reader.total_samples()));
        audio.resize(reader.read(audio));
        what = path;
    } else {
        audio = station_audio(rate, 60.0, 700.0, 12.0, "CQ TEST DE K1ABC K1ABC K CQ TEST DE K1ABC K1ABC K CQ TEST DE K1ABC K", 6);
    }
    const LiveRun r = run_live(rate, audio, ReceiverTuning{});
    std::printf("whole pipeline (%s), one thread: %.2f ms per s of stream over %.1f s; channel output %.1f channel-s, tracks %zu\n",
                what.c_str(), 1000.0 * r.status.thread_cpu_s / r.status.stream_s,
                r.status.stream_s, r.status.channel_seconds, r.freq_hz.size());
}
