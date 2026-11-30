// The windows' live inputs, offscreen, with stand-ins: a WAV file for the sound card (WavAudioInputBackend) and a radio that delivers
// zeros (no SDRplay API is loaded, no sound device is opened or listed). The owner (2026-11-29), of the rule these tests once checked:
// "You have a one-antenna rule in the software???? That is particular to my system and is irrelevant to the software itself, right?"
// So the SDR in the skimmer's window and receiver audio in a plain decoder's window run at once, and so do receiver-audio inputs in
// several windows; one window runs one input at a time, the newest replacing the one before. And the window's spot server, in a test,
// listens on this computer's loopback only (Startup::spot_loopback_only_for_tests): on every interface, Windows' firewall would ask
// the user about the test program.
#include "main_window.hpp"
#include "plain_window.hpp"

#include "kz4ap/listen.hpp"
#include "kz4ap/wav_reader.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QEventLoop>
#include <QHostAddress>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <random>
#include <thread>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

// A live radio that delivers zeros at 192 kHz, paced loosely, counting the samples it has delivered.
class StubRadio final : public IqSource {
public:
    explicit StubRadio(std::shared_ptr<std::atomic<std::uint64_t>> delivered) : delivered_(std::move(delivered)) {}
    int sample_rate() const override { return 192000; }
    std::string description() const override { return "stub radio"; }
    std::optional<double> center_frequency_hz() const override { return 7030000.0; }
    IqRead read(std::span<Sample> out, std::chrono::milliseconds timeout) override {
        if (interrupted_) return {};
        std::this_thread::sleep_for(std::min(timeout, std::chrono::milliseconds(10)));
        const std::size_t n = std::min<std::size_t>(out.size(), 1920);
        std::fill_n(out.begin(), n, Sample(0.0f, 0.0f));
        *delivered_ += n;
        return IqRead{n, false};
    }
    void interrupt() override { interrupted_ = true; }

private:
    std::shared_ptr<std::atomic<std::uint64_t>> delivered_;
    std::atomic<bool> interrupted_{false};
};

// Runs the GUI's events for up to limit_ms, until done(). By processEvents, not a nested loop: a failure may post the app's exit,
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

void run_for(int ms) {
    spin([] { return false; }, ms);
}

constexpr int kWavRate = 12000;  // Hz: the stand-ins' files

std::filesystem::path noise_wav(const QTemporaryDir& dir, double seconds) {
    const std::filesystem::path wav = dir.filePath(QStringLiteral("long-noise.wav")).toStdWString();
    std::vector<float> noise(static_cast<std::size_t>(kWavRate * seconds));
    std::mt19937 rng(2);
    std::normal_distribution<float> gauss(0.0f, 0.05f);
    for (float& v : noise) v = gauss(rng);
    write_mono_wav16(wav, kWavRate, noise, 1.0);
    return wav;
}

// A factory of WAV stand-ins, each kept so that the test can see what it played.
struct StandIns {
    std::filesystem::path wav;
    std::vector<WavAudioInputBackend*> made;
    AudioInputBackendFactory factory() {
        return [this] {
            auto b = std::make_unique<WavAudioInputBackend>(wav);
            made.push_back(b.get());
            return std::unique_ptr<AudioInputBackend>(std::move(b));
        };
    }
    // The file's frames each stand-in has played so far.
    std::vector<std::uint64_t> played() const {
        std::vector<std::uint64_t> out;
        for (const WavAudioInputBackend* b : made) out.push_back(b->played());
        return out;
    }
};

// A transport step far in the future: a run without an operator (a failure shows no dialog) that never quits by itself.
Automation no_operator() {
    Automation automation;
    automation.transport.push_back({1e9, QStringLiteral("quit")});
    return automation;
}

std::unique_ptr<PlainWindow> plain_window(const AudioInputBackendFactory& factory) {
    PlainAutomation pa;
    pa.quit_at_s = 1e9;
    Startup ps;
    ps.start.rx_device = WavAudioInputBackend::kDeviceName;
    return std::make_unique<PlainWindow>("segmental", 1, pa, std::move(ps), factory);
}

Startup skimmer_startup() {
    Startup startup;
    startup.start.rx_device = WavAudioInputBackend::kDeviceName;
    return startup;
}

}  // namespace

// The SDR in the skimmer's window and receiver audio in a plain decoder's window, at once, in either order: both start, and both keep
// delivering.
TEST(WindowInputs, TheSdrAndReceiverAudioRunAtOnceInTwoWindows) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 40.0), {}};
    auto delivered = std::make_shared<std::atomic<std::uint64_t>>(0);
    int radios = 0;
    MainWindow skimmer("segmental", 1, no_operator(), skimmer_startup(), ins.factory());
    skimmer.set_radio_factory([&](const SdrplaySettings&) {
        ++radios;
        return std::unique_ptr<IqSource>(std::make_unique<StubRadio>(delivered));
    });

    // The SDR first, then receiver audio beside it.
    ASSERT_TRUE(skimmer.start_radio());
    EXPECT_EQ(radios, 1);
    auto plain = plain_window(ins.factory());
    ASSERT_TRUE(plain->start_sound_card());
    ASSERT_EQ(ins.made.size(), 1u);  // the plain window's input: the skimmer's window has made none
    EXPECT_EQ(ins.made[0]->opens(), 1);
    ASSERT_TRUE(spin([&] { return plain->status_text().contains(QStringLiteral("from WAV file")); }, 5000)) << plain->status_text().toStdString();
    std::uint64_t radio_then = *delivered;
    std::uint64_t audio_then = ins.made[0]->played();
    run_for(2000);
    EXPECT_GT(*delivered, radio_then);
    EXPECT_GT(ins.made[0]->played(), audio_then + kWavRate);  // more than 1 s of the file in 2 s
    EXPECT_TRUE(skimmer.radio_running());
    EXPECT_TRUE(plain->sound_card_running());
    plain->close();

    // Receiver audio first, then the SDR beside it. The radio stopped first (receiver audio in the skimmer's window replaces it, and
    // then stops).
    ASSERT_TRUE(skimmer.start_receiver_audio());
    skimmer.stop_receiver_audio();
    EXPECT_FALSE(skimmer.radio_running());
    auto second = plain_window(ins.factory());
    ASSERT_TRUE(second->start_sound_card());
    ASSERT_TRUE(skimmer.start_radio());
    EXPECT_EQ(radios, 2);
    radio_then = *delivered;
    audio_then = ins.made.back()->played();
    run_for(2000);
    EXPECT_GT(*delivered, radio_then);
    EXPECT_GT(ins.made.back()->played(), audio_then + kWavRate);
    EXPECT_TRUE(skimmer.radio_running());
    EXPECT_TRUE(second->sound_card_running());
    second->close();
}

// Receiver audio in the skimmer's window and in two plain decoders' windows at once (a station with several receivers on several
// sound cards): each input its own backend, each delivering; one closing leaves the others running.
TEST(WindowInputs, ReceiverAudioRunsInSeveralWindowsAtOnce) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 40.0), {}};
    MainWindow skimmer("segmental", 1, no_operator(), skimmer_startup(), ins.factory());
    ASSERT_TRUE(skimmer.start_receiver_audio());
    auto a = plain_window(ins.factory());
    auto b = plain_window(ins.factory());
    ASSERT_TRUE(a->start_sound_card());
    ASSERT_TRUE(b->start_sound_card());
    ASSERT_EQ(ins.made.size(), 3u);  // one backend for each input, none shared
    for (const WavAudioInputBackend* m : ins.made) EXPECT_EQ(m->opens(), 1);
    std::vector<std::uint64_t> then = ins.played();
    run_for(2000);
    std::vector<std::uint64_t> now = ins.played();
    for (std::size_t i = 0; i < now.size(); ++i) EXPECT_GT(now[i], then[i] + kWavRate) << "input " << i;
    EXPECT_TRUE(skimmer.receiver_audio_running());
    EXPECT_TRUE(a->sound_card_running());
    EXPECT_TRUE(b->sound_card_running());
    EXPECT_TRUE(spin([&] { return skimmer.receiver_audio_status().contains(QStringLiteral("From WAV file")); }, 5000))
        << skimmer.receiver_audio_status().toStdString();
    // The first plain window closes: the skimmer's input and the second plain window's go on.
    a->close();
    EXPECT_FALSE(a->sound_card_running());
    then = ins.played();
    run_for(2000);
    now = ins.played();
    EXPECT_GT(now[0], then[0] + kWavRate);
    EXPECT_EQ(now[1], then[1]);
    EXPECT_GT(now[2], then[2] + kWavRate);
    EXPECT_TRUE(skimmer.receiver_audio_running());
    EXPECT_TRUE(b->sound_card_running());
    b->close();
    skimmer.stop_receiver_audio();
}

// One window runs one input: the radio replaces its receiver audio (the device closed), and receiver audio replaces its radio.
TEST(WindowInputs, InOneWindowTheNewInputReplacesTheOld) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 40.0), {}};
    auto delivered = std::make_shared<std::atomic<std::uint64_t>>(0);
    MainWindow skimmer("segmental", 1, no_operator(), skimmer_startup(), ins.factory());
    skimmer.set_radio_factory([&](const SdrplaySettings&) { return std::unique_ptr<IqSource>(std::make_unique<StubRadio>(delivered)); });
    ASSERT_TRUE(skimmer.start_receiver_audio());
    ASSERT_EQ(ins.made.size(), 1u);
    ASSERT_TRUE(skimmer.start_radio());
    EXPECT_TRUE(skimmer.radio_running());
    EXPECT_FALSE(skimmer.receiver_audio_running());
    const std::uint64_t played = ins.made[0]->played();
    run_for(500);
    EXPECT_EQ(ins.made[0]->played(), played);  // closed: it plays no more
    ASSERT_TRUE(skimmer.start_receiver_audio());
    EXPECT_TRUE(skimmer.receiver_audio_running());
    EXPECT_FALSE(skimmer.radio_running());
    EXPECT_EQ(ins.made[0]->opens(), 2);
    skimmer.stop_receiver_audio();
}

// The window's spot server, on from the start as a saved choice would turn it on, in a test: on this computer's loopback only, and a
// client there connects.
TEST(WindowInputs, TheWindowsSpotServerInATestListensOnTheLoopbackOnly) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 1.0), {}};
    Startup startup;
    startup.spot_loopback_only_for_tests = true;
    startup.start.spots_on = true;
    startup.start.spot_call = "N0CALL";
    startup.start.spot_port = 0;  // any free port (the settings never give 0: the test sets the start itself)
    MainWindow skimmer("segmental", 1, no_operator(), std::move(startup), ins.factory());
    const SpotServer& server = skimmer.spot_server();
    ASSERT_TRUE(server.listening()) << server.error().toStdString();
    EXPECT_TRUE(server.options().loopback_only_for_tests);
    ASSERT_FALSE(server.listen_addresses().empty());
    for (const QHostAddress& a : server.listen_addresses()) EXPECT_TRUE(a.isLoopback()) << a.toString().toStdString();
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, server.port());
    EXPECT_TRUE(spin([&] { return server.clients() == 1; }, 5000));
}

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
    MainWindow skimmer("segmental", 1, no_operator(), skimmer_startup(), factory);
    ASSERT_TRUE(skimmer.start_receiver_audio());
    ASSERT_NE(backend, nullptr);
    const auto says = [&](const char* what) { return skimmer.receiver_audio_status().contains(QString::fromUtf8(what)); };
    ASSERT_TRUE(spin([&] { return says("From WAV file"); }, 5000)) << skimmer.receiver_audio_status().toStdString();
    EXPECT_TRUE(says("buffer 0.01 s")) << skimmer.receiver_audio_status().toStdString();
    EXPECT_FALSE(says("DELIVERED NOTHING"));
    run_for(3000);  // audio flowing first: the clock check starts at the first delivery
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
    run_for(1200);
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
    auto plain = plain_window(factory);
    ASSERT_TRUE(plain->start_sound_card());
    const auto says = [&](const char* what) { return plain->status_text().contains(QString::fromUtf8(what)); };
    ASSERT_TRUE(spin([&] { return says("from WAV file"); }, 5000)) << plain->status_text().toStdString();
    EXPECT_FALSE(says("only zeros"));
    backend->set_zeros(true);
    EXPECT_TRUE(spin([&] { return says("the sound card sends only zeros"); }, 9000)) << plain->status_text().toStdString();
    EXPECT_FALSE(says("DELIVERED NOTHING"));
    backend->set_zeros(false);
    EXPECT_TRUE(spin([&] { return !says("only zeros"); }, 5000)) << plain->status_text().toStdString();
    plain->close();
}

int main(int argc, char** argv) {
    // No window on the desktop: the offscreen platform, as the app's scripted runs use.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}

// Record receiver audio (PlainWindow::start_recording): refused while no receiver audio runs from the sound card, it writes what the
// card delivers, at its rate, to a 16-bit mono WAV file whose path and length the window shows, and stops with the input.
TEST(WindowInputs, ThePlainDecoderRecordsReceiverAudioOnlyWhileTheSoundCardRuns) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 40.0), {}};
    auto plain = plain_window(ins.factory());
    const QString path = dir.filePath(QStringLiteral("recorded.wav"));
    EXPECT_FALSE(plain->start_recording(path));  // nothing runs
    EXPECT_FALSE(plain->recording());
    EXPECT_TRUE(plain->recording_text().contains(QStringLiteral("Not recording")));
    EXPECT_FALSE(QFileInfo::exists(path));
    ASSERT_TRUE(plain->start_sound_card());
    ASSERT_TRUE(plain->start_recording(path));
    EXPECT_TRUE(plain->recording());
    run_for(2000);
    EXPECT_TRUE(plain->recording_text().contains(QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath())))
        << plain->recording_text().toStdString();
    plain->close();  // the input stops, and the recording with it
    EXPECT_FALSE(plain->recording());
    EXPECT_TRUE(plain->recording_text().startsWith(QStringLiteral("Recorded "))) << plain->recording_text().toStdString();
    WavAudioReader reader(std::filesystem::path(path.toStdWString()));
    EXPECT_EQ(reader.sample_rate(), kWavRate);
    EXPECT_EQ(reader.channels(), 1);
    EXPECT_GT(reader.total_samples(), static_cast<std::uint64_t>(kWavRate));  // over a second of the card's audio
    EXPECT_LE(reader.total_samples(), ins.made.front()->played());
}

namespace {

// A plain decoder's window whose listening goes to a WAV file in dir (AudioOutput's stand-in for the sound device: no device is
// opened or listed), at `speed`, with settings kept in `settings` if given.
std::unique_ptr<PlainWindow> listening_window(const QTemporaryDir& dir, const AudioInputBackendFactory& factory, double speed = 1.0,
                                              const QString& settings = {}) {
    PlainAutomation pa;
    pa.quit_at_s = 1e9;
    pa.speed = speed;
    pa.listen_wav_path = dir.filePath(QStringLiteral("heard.wav"));
    Startup ps;
    ps.store = SettingsStore(settings);
    ps.saved = ps.store.read_choices();
    ps.start = ps.saved;
    ps.start.rx_device = WavAudioInputBackend::kDeviceName;
    return std::make_unique<PlainWindow>("segmental", 1, pa, std::move(ps), factory);
}

double stream_s(const PlainWindow& w) { return w.stream_status() ? w.stream_status()->stream_s : -1.0; }

}  // namespace

// Listening to a WAV file in the plain decoder: the audio comes from where the decoder reads (the tap's position follows the decoder's
// stream time), and Pause stops both, Resume goes on with both.
TEST(PlainListen, ThePositionFollowsTheDecoderAndPauseStopsBoth) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 40.0), {}};
    auto plain = listening_window(dir, ins.factory());
    plain->set_listening(true);
    ASSERT_TRUE(plain->open_file(QString::fromStdWString(ins.wav.wstring())));
    ASSERT_TRUE(spin([&] { return stream_s(*plain) >= 2.0; }, 10000));
    ListenStats ls = plain->listen_stats();
    EXPECT_TRUE(ls.output_running);
    EXPECT_GT(ls.stream_s, 1.0);  // audio was made
    // The engine takes each block just after the tap: at 1x it is at most a few blocks (20 ms each) behind.
    EXPECT_NEAR(ls.position_s, stream_s(*plain), 0.15);
    EXPECT_TRUE(plain->set_paused(true));
    EXPECT_TRUE(plain->paused());
    run_for(200);  // a read under way ends
    const double decoded = stream_s(*plain), heard = plain->listen_stats().position_s, made = plain->listen_stats().stream_s;
    run_for(800);
    EXPECT_DOUBLE_EQ(stream_s(*plain), decoded);
    EXPECT_DOUBLE_EQ(plain->listen_stats().position_s, heard);
    EXPECT_DOUBLE_EQ(plain->listen_stats().stream_s, made);
    EXPECT_TRUE(plain->listen_text().contains(QStringLiteral("Paused"))) << plain->listen_text().toStdString();
    EXPECT_TRUE(plain->set_paused(false));
    ASSERT_TRUE(spin([&] { return stream_s(*plain) > decoded + 0.5; }, 5000));
    EXPECT_GT(plain->listen_stats().stream_s, made + 0.3);
    EXPECT_NEAR(plain->listen_stats().position_s, stream_s(*plain), 0.15);
    plain->close();
}

// Back 10 s rewinds the audio only: the tap reads from earlier (clipped to the file's start) while the decoder's stream time holds,
// and the decoding goes on once the reading has passed where it was.
TEST(PlainListen, BackRewindsOnlyTheAudio) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 40.0), {}};
    auto plain = listening_window(dir, ins.factory());
    EXPECT_DOUBLE_EQ(plain->back(), 0.0);  // nothing plays
    plain->set_listening(true);
    ASSERT_TRUE(plain->open_file(QString::fromStdWString(ins.wav.wstring())));
    ASSERT_TRUE(spin([&] { return stream_s(*plain) >= 2.5 && plain->listen_stats().output_running; }, 10000));
    const double moved = plain->back();
    EXPECT_GT(moved, 2.0);  // to the file's start: under 10 s have played
    EXPECT_LT(moved, PlainWindow::kBackS);
    run_for(400);
    const double decoded = stream_s(*plain);
    EXPECT_LT(plain->listen_stats().position_s, 1.0);
    EXPECT_GT(plain->replay_behind_s(), 1.5);
    EXPECT_EQ(plain->listen_stats().jumps, 1u);
    EXPECT_TRUE(plain->listen_text().contains(QStringLiteral("Replaying"))) << plain->listen_text().toStdString();
    run_for(1000);
    EXPECT_NEAR(stream_s(*plain), decoded, 0.05);  // the decoding waits
    EXPECT_GT(plain->listen_stats().position_s, 0.9);  // the audio goes on
    // Once the reading is past where it was, the decoding goes on from there.
    ASSERT_TRUE(spin([&] { return stream_s(*plain) > decoded + 0.5; }, 6000));
    EXPECT_DOUBLE_EQ(plain->replay_behind_s(), 0.0);
    EXPECT_NEAR(plain->listen_stats().position_s, stream_s(*plain), 0.15);
    plain->close();
}

// A file played at another speed than 1x is not heard: listening says so, opens no output, makes no audio, and Back is refused.
TEST(PlainListen, IsRefusedAtOtherSpeedsThan1x) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 40.0), {}};
    auto plain = listening_window(dir, ins.factory(), 2.0);
    plain->set_listening(true);
    ASSERT_TRUE(plain->open_file(QString::fromStdWString(ins.wav.wstring())));
    ASSERT_TRUE(spin([&] { return stream_s(*plain) >= 2.0; }, 10000));
    run_for(1200);  // a status refresh
    EXPECT_TRUE(plain->listen_text().contains(QStringLiteral("1x only"))) << plain->listen_text().toStdString();
    EXPECT_FALSE(plain->listen_stats().output_running);
    EXPECT_DOUBLE_EQ(plain->listen_stats().stream_s, 0.0);
    EXPECT_DOUBLE_EQ(plain->back(), 0.0);
    EXPECT_FALSE(QFileInfo::exists(dir.filePath(QStringLiteral("heard.wav"))));
    plain->close();
}

// The choice, the volume of each choice, and Listen itself are saved when the window closes, and come back in the next window.
TEST(PlainListen, TheChoiceAndTheVolumeAreSaved) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 5.0), {}};
    const QString settings = dir.filePath(QStringLiteral("settings.ini"));
    {
        auto plain = listening_window(dir, ins.factory(), 1.0, settings);
        EXPECT_FALSE(plain->listening());
        EXPECT_EQ(plain->listen_source(), ListenSource::ReceiverAudio);  // the default
        plain->set_listen_source(ListenSource::FollowedSignal);
        plain->set_listen_volume_db(-25.0);  // dB re the AGC's level
        plain->set_listen_source(ListenSource::ReceiverAudio);
        plain->set_listen_volume_db(7.0);  // dB re the file
        plain->set_listen_source(ListenSource::FollowedSignal);
        plain->set_listening(true);
        plain->close();
    }
    const UserChoices saved = SettingsStore(settings).read_choices();
    EXPECT_TRUE(saved.plain_listen_on);
    EXPECT_TRUE(saved.plain_listen_followed);
    EXPECT_DOUBLE_EQ(saved.plain_listen_volume_db, 7.0);
    EXPECT_DOUBLE_EQ(saved.listen_volume_db, -25.0);
    auto again = listening_window(dir, ins.factory(), 1.0, settings);
    EXPECT_TRUE(again->listening());
    EXPECT_EQ(again->listen_source(), ListenSource::FollowedSignal);
    EXPECT_FALSE(QFileInfo::exists(dir.filePath(QStringLiteral("heard.wav"))));  // no file playing: no output opened
    again->close();
}
