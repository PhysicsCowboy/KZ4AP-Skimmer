// SoundCardInput with stand-ins for the sound card, no device opened or listed: a WAV file played as a device plays (WavAudioInputBackend)
// through the input's thread, the capture, the engine's receiver-audio source and the stream runner to decoded text; a device that
// fails; the choices refused (a name not there, a channel the device does not have).
#include "sound_card_input.hpp"

#include "kz4ap/decoder_name.hpp"
#include "kz4ap/stream_runner.hpp"

#include "test_signals.hpp"

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QTimer>

#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

void put(std::string& b, std::uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

// A 32-bit float WAV of interleaved channels.
void write_float_wav(const std::string& path, int rate, int channels, const std::vector<float>& interleaved) {
    std::string data;
    for (const float v : interleaved) {
        std::uint32_t u;
        std::memcpy(&u, &v, 4);
        put(data, u, 4);
    }
    std::string b = "RIFF";
    put(b, static_cast<std::uint32_t>(36 + data.size()), 4);
    b += "WAVEfmt ";
    put(b, 16, 4);
    put(b, 3, 2);
    put(b, static_cast<std::uint32_t>(channels), 2);
    put(b, static_cast<std::uint32_t>(rate), 4);
    put(b, static_cast<std::uint32_t>(rate * channels * 4), 4);
    put(b, static_cast<std::uint32_t>(channels * 4), 2);
    put(b, 32, 2);
    b += "data";
    put(b, static_cast<std::uint32_t>(data.size()), 4);
    b += data;
    std::ofstream(path, std::ios::binary) << b;
}

// Runs the GUI's event loop until done() or limit_ms of wall clock.
template <typename Done>
void spin(Done done, int limit_ms) {
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < limit_ms) {
        QEventLoop loop;
        QTimer::singleShot(20, &loop, &QEventLoop::quit);
        loop.exec();
    }
}

}  // namespace

// A stereo WAV played as a sound card: the station on the left, noise alone on the right. The left channel decodes to its text at its
// audio tone; the device's audio is all taken, nothing lost.
TEST(SoundCardInput, AStandInDeviceDecodesThroughTheEngine) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string path = dir.filePath(QStringLiteral("stereo.wav")).toStdString();
    const int rate = 44100;
    const std::string text = "CQ TEST DE K1ABC K1ABC K";
    const double duration = test::duration_for(text, 25.0, 4.0);
    const auto n = static_cast<std::size_t>(duration * rate);
    const double sigma = 0.02;
    const double a = std::sqrt(std::pow(10.0, 12.0 / 10.0) * 4.0 * sigma * sigma / rate * 500.0);  // +12 dB S500 (A.1, "Levels")
    const std::vector<Sample> carrier = test::keyed_signal(text, 25.0, rate, duration, 800.0, a);
    std::mt19937 rng(4);
    std::normal_distribution<double> gauss(0.0, sigma);
    std::vector<float> stereo(2 * n);
    for (std::size_t i = 0; i < n; ++i) {
        stereo[2 * i] = static_cast<float>(gauss(rng) + carrier[i].real());
        stereo[2 * i + 1] = static_cast<float>(gauss(rng));
    }
    write_float_wav(path, rate, 2, stereo);

    WavAudioInputBackend* backend = nullptr;
    SoundCardInput input([&] {
        auto made = std::make_unique<WavAudioInputBackend>(path, 4.0);  // four times real time
        backend = made.get();
        return std::unique_ptr<AudioInputBackend>(std::move(made));
    });
    ASSERT_NE(backend, nullptr);
    // Refused: no name, a name not there, a channel the device does not have.
    ASSERT_TRUE(std::holds_alternative<std::string>(input.start("", 0)));
    const auto wrong = input.start("Line In", 0);
    ASSERT_TRUE(std::holds_alternative<std::string>(wrong));
    EXPECT_NE(std::get<std::string>(wrong).find(WavAudioInputBackend::kDeviceName), std::string::npos);
    EXPECT_TRUE(std::holds_alternative<std::string>(input.start(WavAudioInputBackend::kDeviceName, 2)));
    EXPECT_FALSE(input.running());

    auto opened = input.start(WavAudioInputBackend::kDeviceName, 0);
    ASSERT_TRUE(std::holds_alternative<SoundCardInput::Opened>(opened)) << std::get<std::string>(opened);
    const SoundCardInput::Opened& o = std::get<SoundCardInput::Opened>(opened);
    EXPECT_EQ(o.format, (CaptureFormat{rate, 2, PcmFormat::Float}));
    EXPECT_TRUE(input.running());
    const ReceiverTuning tuning{.dial_hz = 14050000.0, .pitch_hz = 600.0};
    auto source = std::make_unique<ReceiverAudioSource>(o.capture, tuning, o.device);
    EngineConfig config = engine_config_for_decoder("segmental");
    std::tie(config.passband_lo_hz, config.passband_hi_hz) = engine_passband_hz(tuning);
    std::mutex mutex;
    std::map<std::uint32_t, std::vector<std::string>> symbols;
    std::map<std::uint32_t, double> freq;
    StreamRunner runner(std::move(source), config, [&](const Event& e) {
        std::lock_guard lock(mutex);
        if (const auto* t = std::get_if<TrackEvent>(&e); t && t->kind == TrackEvent::Kind::Born) freq[t->track.id] = t->track.freq_hz;
        if (const auto* d = std::get_if<DecodedTextEvent>(&e)) {
            std::vector<std::string>& list = symbols[d->track_id];
            for (const auto& c : d->chars) list.push_back(c.text);
            for (const auto& k : d->corrections) {
                list.resize(std::min(k.from_index, list.size()));
                for (const auto& c : k.chars) list.push_back(c.text);
            }
        }
    });
    spin([&] { return runner.status().stream_s >= duration - 0.1; }, 60000);
    runner.stop();
    input.stop();
    EXPECT_FALSE(input.running());
    // The stream reached the file's end less 0.1 s (the condition above), and the analytic filter holds up to one block (59.5 ms)
    // and its delay (12.9 ms) of what was delivered.
    EXPECT_GE(backend->played(), n - static_cast<std::size_t>(0.1 * rate));
    EXPECT_EQ(o.capture->dropped(), 0u);
    EXPECT_EQ(o.capture->overruns(), 0u);
    ASSERT_EQ(symbols.size(), 1u);
    EXPECT_NEAR(freq.begin()->second, 800.0, 6.0);  // Hz of the audio
    std::string decoded;
    for (const std::string& s : symbols.begin()->second) decoded += s;
    EXPECT_NE(decoded.find("TEST DE K1ABC K1ABC"), std::string::npos) << decoded;
}

namespace {

// A device that opens, delivers a little silence and then fails, as an unplugged one does.
class FailingBackend final : public AudioInputBackend {
public:
    std::vector<AudioInputDevice> devices() override {
        return {AudioInputDevice{.id = "x", .name = "USB Audio CODEC", .preferred_rate = 48000, .preferred_channels = 1, .max_channels = 1}};
    }
    bool supports(const AudioInputDevice&, const CaptureFormat& f) override { return f.rate == 48000 && f.channels == 1; }
    std::optional<std::string> open(const AudioInputDevice&, const CaptureFormat&, Bytes on_bytes, Failure on_failure) override {
        timer_ = new QTimer;
        QObject::connect(timer_, &QTimer::timeout, timer_, [this, on_bytes, on_failure] {
            if (++ticks_ < 5) {
                const std::vector<unsigned char> silence(960, 0);  // 10 ms of 16-bit mono
                on_bytes(silence);
            } else if (ticks_ == 5) {
                on_failure("the sound device stopped delivering audio");
            }
        });
        timer_->start(10);
        return std::nullopt;
    }
    void close() override {
        delete timer_;
        timer_ = nullptr;
    }

private:
    QTimer* timer_ = nullptr;
    int ticks_ = 0;
};

}  // namespace

TEST(SoundCardInput, ADeviceThatFailsEndsTheStreamAndSaysWhy) {
    SoundCardInput input([] { return std::unique_ptr<AudioInputBackend>(std::make_unique<FailingBackend>()); });
    QString heard;
    QObject::connect(&input, &SoundCardInput::failed, [&](const QString& why) { heard = why; });
    auto opened = input.start("USB Audio CODEC", kAllChannels);
    ASSERT_TRUE(std::holds_alternative<SoundCardInput::Opened>(opened));
    auto& o = std::get<SoundCardInput::Opened>(opened);
    StreamRunner runner(std::make_unique<ReceiverAudioSource>(o.capture, ReceiverTuning{}, o.device), engine_config_for_decoder("segmental"),
                        [](const Event&) {});
    spin([&] { return runner.status().state == StreamStatus::State::Failed && !heard.isEmpty(); }, 10000);
    EXPECT_EQ(runner.status().state, StreamStatus::State::Failed);
    EXPECT_EQ(runner.status().error, "the sound device stopped delivering audio");
    EXPECT_EQ(heard.toStdString(), "the sound device stopped delivering audio");
    input.stop();
}

// Each input has a backend of its own (the review's finding, 2026-11-29: two windows shared one, and the second's start closed the
// first's device): a second input started and stopped beside a running one leaves it running and delivering.
TEST(SoundCardInput, TwoInputsShareNoBackend) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::string path = dir.filePath(QStringLiteral("noise.wav")).toStdString();
    std::vector<float> noise(48000 * 4);
    std::mt19937 rng(9);
    std::normal_distribution<float> gauss(0.0f, 0.05f);
    for (float& v : noise) v = gauss(rng);
    write_float_wav(path, 48000, 1, noise);
    std::vector<WavAudioInputBackend*> made;
    const AudioInputBackendFactory factory = [&] {
        auto backend = std::make_unique<WavAudioInputBackend>(path, 1.0);
        made.push_back(backend.get());
        return std::unique_ptr<AudioInputBackend>(std::move(backend));
    };
    SoundCardInput first(factory), second(factory);
    ASSERT_EQ(made.size(), 2u);
    EXPECT_NE(&first.backend(), &second.backend());
    auto a = first.start(WavAudioInputBackend::kDeviceName, 0);
    ASSERT_TRUE(std::holds_alternative<SoundCardInput::Opened>(a));
    auto b = second.start(WavAudioInputBackend::kDeviceName, 0);
    ASSERT_TRUE(std::holds_alternative<SoundCardInput::Opened>(b));
    second.stop();
    EXPECT_TRUE(first.running());
    const std::uint64_t before = std::get<SoundCardInput::Opened>(a).capture->received();
    spin([&] { return std::get<SoundCardInput::Opened>(a).capture->received() > before + 4800; }, 5000);
    EXPECT_GT(std::get<SoundCardInput::Opened>(a).capture->received(), before + 4800);  // still delivering: at least 0.1 s more
    EXPECT_EQ(made[0]->opens(), 1);
    EXPECT_EQ(made[1]->opens(), 1);
    first.stop();
}
