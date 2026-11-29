// The windows' live inputs, offscreen, with stand-ins: a WAV file for the sound card (WavAudioInputBackend) and a radio that delivers
// zeros (no SDRplay API is loaded). The owner (2026-11-28): "We can't do receiver audio while you use the SDR, I only have the one
// antenna." So the skimmer's window refuses the SDR while receiver audio runs, in it or in a plain decoder's window, and the reverse;
// and the program runs one receiver-audio input (coordinator's ruling, 2026-11-29). A refused start opens nothing.
#include "main_window.hpp"
#include "plain_window.hpp"

#include "kz4ap/listen.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QEventLoop>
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

namespace {

// Runs the GUI's events for up to limit_ms, until done(). By processEvents, not a nested loop: a refusal above posts the app's exit,
// after which a nested QEventLoop returns at once.
template <typename Done>
bool spin(Done done, int limit_ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

std::filesystem::path noise_wav(const QTemporaryDir& dir, double seconds) {
    const std::filesystem::path wav = dir.filePath(QStringLiteral("long-noise.wav")).toStdWString();
    std::vector<float> noise(static_cast<std::size_t>(12000 * seconds));
    std::mt19937 rng(2);
    std::normal_distribution<float> gauss(0.0f, 0.05f);
    for (float& v : noise) v = gauss(rng);
    write_mono_wav16(wav, 12000, noise, 1.0);
    return wav;
}

}  // namespace

// The skimmer's window says when the sound card delivers nothing for 5 s, as it says of the radio, and stops saying it when audio comes
// again; the receiver-audio line names the device's buffer as granted (the stand-in's: 0.01 s).
TEST(WindowInputs, ASoundCardThatGoesQuietIsReportedAndClearsWhenItResumes) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::filesystem::path wav = noise_wav(dir, 40.0);
    WavAudioInputBackend* backend = nullptr;
    const AudioInputBackendFactory factory = [&] {
        auto b = std::make_unique<WavAudioInputBackend>(wav);
        backend = b.get();
        return std::unique_ptr<AudioInputBackend>(std::move(b));
    };
    Automation automation;
    automation.transport.push_back({1e9, QStringLiteral("quit")});
    Startup startup;
    startup.start.rx_device = WavAudioInputBackend::kDeviceName;
    MainWindow skimmer("segmental", 1, automation, std::move(startup), factory);
    ASSERT_TRUE(skimmer.start_receiver_audio());
    ASSERT_NE(backend, nullptr);
    const auto says = [&](const char* what) { return skimmer.receiver_audio_status().contains(QString::fromUtf8(what)); };
    ASSERT_TRUE(spin([&] { return says("From WAV file"); }, 5000)) << skimmer.receiver_audio_status().toStdString();
    EXPECT_TRUE(says("buffer 0.01 s")) << skimmer.receiver_audio_status().toStdString();
    EXPECT_FALSE(says("DELIVERED NOTHING"));
    spin([] { return false; }, 3000);  // audio flowing first: the clock check starts at the first delivery
    EXPECT_FALSE(says("a gap")) << skimmer.receiver_audio_status().toStdString();
    backend->set_quiet(true);
    EXPECT_TRUE(spin([&] { return says("THE SOUND CARD HAS DELIVERED NOTHING FOR"); }, 9000)) << skimmer.receiver_audio_status().toStdString();
    backend->set_quiet(false);
    EXPECT_TRUE(spin([&] { return !says("DELIVERED NOTHING"); }, 5000)) << skimmer.receiver_audio_status().toStdString();
    // The time it delivered nothing was a gap: said until 10 s pass with no further gap.
    EXPECT_TRUE(says("a gap in the sound card's deliveries")) << skimmer.receiver_audio_status().toStdString();
    EXPECT_TRUE(spin([&] { return !says("a gap"); }, 14000)) << skimmer.receiver_audio_status().toStdString();
    // A shorter drop (1.2 s: no silence message) is a gap too, and clears the same way; the total stays in the report.
    backend->set_quiet(true);
    spin([] { return false; }, 1200);
    backend->set_quiet(false);
    EXPECT_TRUE(spin([&] { return says("a gap in the sound card's deliveries"); }, 4000)) << skimmer.receiver_audio_status().toStdString();
    EXPECT_FALSE(says("DELIVERED NOTHING"));
    EXPECT_TRUE(spin([&] { return !says("a gap"); }, 14000)) << skimmer.receiver_audio_status().toStdString();
    skimmer.stop_receiver_audio();
}

// The plain decoder's window warns when the sound card sends only exact zeros for 5 s (a muted or privacy-blocked input), and stops
// when real audio comes again.
TEST(WindowInputs, ASoundCardSendingOnlyZerosIsWarnedOf) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::filesystem::path wav = noise_wav(dir, 40.0);
    WavAudioInputBackend* backend = nullptr;
    const AudioInputBackendFactory factory = [&] {
        auto b = std::make_unique<WavAudioInputBackend>(wav);
        backend = b.get();
        return std::unique_ptr<AudioInputBackend>(std::move(b));
    };
    PlainAutomation pa;
    pa.quit_at_s = 1e9;
    Startup ps;
    ps.start.rx_device = WavAudioInputBackend::kDeviceName;
    PlainWindow plain("segmental", 1, pa, std::move(ps), factory);
    ASSERT_TRUE(plain.start_sound_card());
    const auto says = [&](const char* what) { return plain.status_text().contains(QString::fromUtf8(what)); };
    ASSERT_TRUE(spin([&] { return says("from WAV file"); }, 5000)) << plain.status_text().toStdString();
    EXPECT_FALSE(says("only zeros"));
    backend->set_zeros(true);
    EXPECT_TRUE(spin([&] { return says("the sound card sends only zeros"); }, 9000)) << plain.status_text().toStdString();
    EXPECT_FALSE(says("DELIVERED NOTHING"));
    backend->set_zeros(false);
    EXPECT_TRUE(spin([&] { return !says("only zeros"); }, 5000)) << plain.status_text().toStdString();
    plain.close();
}
int main(int argc, char** argv) {
    // No window on the desktop: the offscreen platform, as the app's scripted runs use.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
