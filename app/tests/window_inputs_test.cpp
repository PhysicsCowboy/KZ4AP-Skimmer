// The windows' live inputs, offscreen, with stand-ins: a WAV file for the sound card (WavAudioInputBackend) and a radio that delivers
// zeros (no SDRplay API is loaded). The owner (2026-11-28): "We can't do receiver audio while you use the SDR, I only have the one
// antenna." So the skimmer's window refuses the SDR while receiver audio runs, in it or in a plain decoder's window, and the reverse;
// and the program runs one receiver-audio input (coordinator's ruling, 2026-11-29). A refused start opens nothing.
#include "main_window.hpp"
#include "plain_window.hpp"

#include "kz4ap/listen.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QTemporaryDir>

#include <chrono>
#include <memory>
#include <random>
#include <thread>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

// A live radio that delivers zeros at 192 kHz, paced loosely.
class StubRadio final : public IqSource {
public:
    int sample_rate() const override { return 192000; }
    std::string description() const override { return "stub radio"; }
    std::optional<double> center_frequency_hz() const override { return 7030000.0; }
    IqRead read(std::span<Sample> out, std::chrono::milliseconds timeout) override {
        if (interrupted_) return {};
        std::this_thread::sleep_for(std::min(timeout, std::chrono::milliseconds(10)));
        const std::size_t n = std::min<std::size_t>(out.size(), 1920);
        std::fill_n(out.begin(), n, Sample(0.0f, 0.0f));
        return IqRead{n, false};
    }
    void interrupt() override { interrupted_ = true; }

private:
    std::atomic<bool> interrupted_{false};
};

}  // namespace

TEST(WindowInputs, TheSdrAndReceiverAudioNeverRunAtOnceAndOneReceiverAudio) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::filesystem::path wav = dir.filePath(QStringLiteral("noise.wav")).toStdWString();
    std::vector<float> noise(48000 * 2);
    std::mt19937 rng(1);
    std::normal_distribution<float> gauss(0.0f, 0.05f);
    for (float& v : noise) v = gauss(rng);
    write_mono_wav16(wav, 48000, noise, 1.0);

    std::vector<WavAudioInputBackend*> backends;
    const AudioInputBackendFactory factory = [&] {
        auto b = std::make_unique<WavAudioInputBackend>(wav);
        backends.push_back(b.get());
        return std::unique_ptr<AudioInputBackend>(std::move(b));
    };
    const auto opens = [&] {
        int n = 0;
        for (const WavAudioInputBackend* b : backends) n += b->opens();
        return n;
    };
    int radios = 0;

    // Runs without an operator, so that a refusal shows no dialog (a step far in the future keeps them so).
    Automation automation;
    automation.transport.push_back({1e9, QStringLiteral("quit")});
    Startup startup;
    startup.start.rx_device = WavAudioInputBackend::kDeviceName;
    MainWindow skimmer("segmental", 1, automation, std::move(startup), factory);
    skimmer.set_radio_factory([&](const SdrplaySettings&) {
        ++radios;
        return std::unique_ptr<IqSource>(std::make_unique<StubRadio>());
    });
    const auto plain_window = [&] {
        PlainAutomation pa;
        pa.quit_at_s = 1e9;
        Startup ps;
        ps.start.rx_device = WavAudioInputBackend::kDeviceName;
        return std::make_unique<PlainWindow>("segmental", 1, pa, std::move(ps), factory);
    };

    // Receiver audio in the skimmer's window: the SDR refused, nothing opened for it.
    ASSERT_TRUE(skimmer.start_receiver_audio());
    EXPECT_EQ(opens(), 1);
    EXPECT_FALSE(skimmer.start_radio());
    EXPECT_EQ(radios, 0);
    EXPECT_TRUE(skimmer.receiver_audio_running());
    // A plain decoder's receiver audio refused too: one a program; its own backend opened nothing.
    auto plain = plain_window();
    EXPECT_FALSE(plain->start_sound_card());
    EXPECT_EQ(opens(), 1);

    // Receiver audio in the plain decoder's window instead: the skimmer's SDR and its receiver audio refused.
    skimmer.stop_receiver_audio();
    EXPECT_FALSE(skimmer.receiver_audio_running());
    ASSERT_TRUE(plain->start_sound_card());
    EXPECT_EQ(opens(), 2);
    EXPECT_FALSE(skimmer.start_radio());
    EXPECT_EQ(radios, 0);
    EXPECT_FALSE(skimmer.start_receiver_audio());
    EXPECT_EQ(opens(), 2);
    // Every backend its own: the skimmer's and the plain window's are different objects.
    EXPECT_GE(backends.size(), 2u);

    // The SDR in the skimmer's window: receiver audio refused in both windows.
    plain->close();
    EXPECT_FALSE(plain->sound_card_running());
    ASSERT_TRUE(skimmer.start_radio());
    EXPECT_EQ(radios, 1);
    EXPECT_TRUE(skimmer.radio_running());
    EXPECT_FALSE(skimmer.start_receiver_audio());
    auto another = plain_window();
    EXPECT_FALSE(another->start_sound_card());
    EXPECT_EQ(opens(), 2);
}

int main(int argc, char** argv) {
    // No window on the desktop: the offscreen platform, as the app's scripted runs use.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
