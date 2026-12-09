// The windows' live inputs, offscreen, with stand-ins: a WAV file for the sound card (WavAudioInputBackend) and a radio that delivers
// zeros (no SDRplay API is loaded, no sound device is opened or listed). The owner (2026-11-29), of the rule these tests once checked:
// "You have a one-antenna rule in the software???? That is particular to my system and is irrelevant to the software itself, right?"
// So the SDR in the skimmer's window and receiver audio in a plain decoder's window run at once, and so do receiver-audio inputs in
// several windows; one window runs one input at a time, the newest replacing the one before. And the window's spot server, in a test,
// listens on this computer's loopback only (Startup::spot_loopback_only_for_tests): on every interface, Windows' firewall would ask
// the user about the test program.
#include "main_window.hpp"
#include "plain_window.hpp"
#include "track_table.hpp"
#include "waterfall_widget.hpp"

#include "kz4ap/engine.hpp"
#include "kz4ap/listen.hpp"
#include "kz4ap/utc_time.hpp"
#include "kz4ap/wav_reader.hpp"

#include "test_signals.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QMouseEvent>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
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

namespace {

// A live radio, as StubRadio, whose sample numbers have skipped: two skips (one short enough to fill, one too long) and a reset.
class GappyRadio final : public IqSource, public RadioControl {
public:
    // usable: whether its sample numbers were ever trusted; it has received 6 s of samples either way. settings: as the window made
    // them; with fill_gaps the short skip is filled, and with a trace path it says it traces there.
    explicit GappyRadio(bool usable = true, SdrplaySettings settings = {}) : usable_(usable), settings_(std::move(settings)) {}
    int sample_rate() const override { return 192000; }
    std::string description() const override { return "gappy radio"; }
    std::optional<double> center_frequency_hz() const override { return 7030000.0; }
    IqRead read(std::span<Sample> out, std::chrono::milliseconds timeout) override {
        if (interrupted_) return {};
        std::this_thread::sleep_for(std::min(timeout, std::chrono::milliseconds(10)));
        const std::size_t n = std::min<std::size_t>(out.size(), 1920);
        std::fill_n(out.begin(), n, Sample(1e-3f, 0.0f));
        return IqRead{n, false};
    }
    void interrupt() override { interrupted_ = true; }
    RadioControl* radio() override { return this; }
    void set_gain(int, int) override {}
    RadioStatus radio_status() const override {
        RadioStatus s;
        s.resets = 1;
        s.losses = 1;
        s.lost_samples = 9600;  // 50 ms
        s.losses_confirmed = 0;
        s.clock_armed = true;
        s.rate_offset_ppm = -4.3;
        s.numbering_skips = 2;
        s.numbering_skipped_samples = 960 + 500000;
        s.fills_gaps = settings_.fill_gaps;
        s.filled_samples = settings_.fill_gaps ? 960 : 0;
        s.numbers_trusted = s.numbers_ever_trusted = usable_;
        s.received = 6 * 192000;
        s.numbered_steps = 5000;
        s.unmatched_steps = 3;
        return s;
    }
    std::vector<RadioGap> radio_gaps() const override {
        const std::int64_t start = unix_ms_from_civil(2026, 12, 8, 6, 0, 0, 0);
        return {{{StreamGap::Kind::Numbering, 192000, 960, settings_.fill_gaps}, 1.0, start + 1000},
                {{StreamGap::Kind::Reset, 384960, 0, false}, 384960 / 192000.0, std::nullopt},
                {{StreamGap::Kind::Lost, 576000, 9600, false, false}, 3.0, start + 3000},
                {{StreamGap::Kind::Numbering, 960000, 500000, false}, 5.0, start + 5050}};
    }
    std::optional<RadioTraceStatus> radio_trace_status() const override {
        if (settings_.trace_path.empty()) return std::nullopt;
        // A trace named full.csv stands for one whose disk filled.
        if (settings_.trace_path.filename() == "full.csv")
            return RadioTraceStatus{settings_.trace_path, 1200, 34, "writing the radio trace failed (is the disk full?)"};
        return RadioTraceStatus{settings_.trace_path, 1234, 0, ""};
    }

private:
    bool usable_;
    SdrplaySettings settings_;
    std::atomic<bool> interrupted_{false};
};

}  // namespace

// The radio's losses (the clock check's) and its numbers' skips in its status line and in the report, a line for each place.
TEST(WindowInputs, TheRadiosLossesAndNumberingSkipsShowInItsStatusAndTheReport) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    Automation automation;
    automation.report_path = dir.filePath(QStringLiteral("report.txt"));
    automation.transport.push_back({1.5, QStringLiteral("quit")});
    StandIns ins{noise_wav(dir, 5.0), {}};
    MainWindow skimmer("segmental", 1, automation, skimmer_startup(), ins.factory());
    SdrplaySettings given;
    skimmer.set_radio_factory([&given](const SdrplaySettings& s) {
        given = s;
        return std::unique_ptr<IqSource>(std::make_unique<GappyRadio>(true, s));
    });
    ASSERT_TRUE(skimmer.start_radio());
    EXPECT_FALSE(given.fill_gaps) << "no filling unless asked";
    EXPECT_TRUE(given.trace_path.empty());
    const QString expected_status = QStringLiteral("radio numbering skips, unverified: 2609.2 ms in 2 skips, not filled");  // 500 960 samples
    EXPECT_TRUE(spin([&] { return skimmer.radio_status_text().contains(expected_status); }, 5000)) << skimmer.radio_status_text().toStdString();
    EXPECT_TRUE(skimmer.radio_status_text().contains(QStringLiteral("RADIO LOST 50.0 ms in 1 places (clock check; 0 confirmed by its numbers)")))
        << skimmer.radio_status_text().toStdString();
    ASSERT_TRUE(spin([&] { return QFileInfo::exists(automation.report_path); }, 10000));
    QFile file(automation.report_path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const char* line :
         {"radio_clock_check: armed", "radio_rate_offset_ppm: -4.30", "radio_losses: 1", "radio_lost_samples: 9600", "radio_lost_ms: 50.000",
          "radio_losses_confirmed: 0", "radio_numbering: unverified, not filled", "radio_resets: 1", "radio_numbering_skips: 2",
          "radio_numbering_skipped_samples: 500960", "radio_filled_samples: 0", "radio_numbering_steps_back: 0", "radio_trace: none",
          "radio_numbers_trusted: yes", "radio_numbering_check: on", "radio_numbered_steps: 5000", "radio_unmatched_steps: 3",
          "radio_gap: numbering stream_s 1.000000 sample 192000 samples 960 ms 5.000 filled 0 utc 2026-12-08T06:00:01.000Z confirmed none",
          "radio_gap: reset stream_s 2.005000 sample 384960 samples unknown ms unknown filled 0 utc none confirmed none",
          "radio_gap: lost stream_s 3.000000 sample 576000 samples 9600 ms 50.000 filled 0 utc 2026-12-08T06:00:03.000Z confirmed 0",
          "radio_gap: numbering stream_s 5.000000 sample 960000 samples 500000 ms 2604.167 filled 0 utc 2026-12-08T06:00:05.050Z confirmed none",
          "recording_gaps: 0", "recording_filled_samples: 0"})
        EXPECT_TRUE(lines.contains(QString::fromUtf8(line))) << line;
    for (const QString& line : lines) EXPECT_FALSE(line.startsWith(QStringLiteral("radio_gaps_not_listed"))) << line.toStdString();
    EXPECT_FALSE(skimmer.radio_status_text().contains(QStringLiteral("not usable")));
}

// --radio-fill-gaps and --radio-trace reach the radio's settings; the status line and the report say the skips were filled and where
// the trace goes.
TEST(WindowInputs, FillingAndTracingTheRadioAreAskedFor) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    Automation automation;
    automation.report_path = dir.filePath(QStringLiteral("report.txt"));
    automation.transport.push_back({1.5, QStringLiteral("quit")});
    automation.radio_fill_gaps = true;
    automation.radio_trace_path = dir.filePath(QStringLiteral("trace.csv"));
    StandIns ins{noise_wav(dir, 5.0), {}};
    MainWindow skimmer("segmental", 1, automation, skimmer_startup(), ins.factory());
    SdrplaySettings given;
    skimmer.set_radio_factory([&given](const SdrplaySettings& s) {
        given = s;
        return std::unique_ptr<IqSource>(std::make_unique<GappyRadio>(true, s));
    });
    ASSERT_TRUE(skimmer.start_radio());
    EXPECT_TRUE(given.fill_gaps);
    EXPECT_EQ(QString::fromStdWString(given.trace_path.wstring()), automation.radio_trace_path);
    const QString expected_status = QStringLiteral("radio numbering skips, unverified: 2609.2 ms in 2 skips, 5.0 ms filled");
    EXPECT_TRUE(spin([&] { return skimmer.radio_status_text().contains(expected_status); }, 5000)) << skimmer.radio_status_text().toStdString();
    ASSERT_TRUE(spin([&] { return QFileInfo::exists(automation.report_path); }, 10000));
    QFile file(automation.report_path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString& line : {QStringLiteral("radio_numbering: unverified, filled"), QStringLiteral("radio_filled_samples: 960"),
                                QStringLiteral("radio_trace: ") + automation.radio_trace_path,
                                QStringLiteral("radio_trace_rows: 1234"), QStringLiteral("radio_trace_lost_rows: 0"), QStringLiteral("radio_trace_error: none"),
                                QStringLiteral("radio_gap: numbering stream_s 1.000000 sample 192000 samples 960 ms 5.000 filled 1 utc "
                                               "2026-12-08T06:00:01.000Z confirmed none")})
        EXPECT_TRUE(lines.contains(line)) << line.toStdString();
}

// A trace that cannot be written says so in the status line and the report.
TEST(WindowInputs, ATraceThatCannotBeWrittenIsSaid) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    Automation automation;
    automation.report_path = dir.filePath(QStringLiteral("report.txt"));
    automation.transport.push_back({1.5, QStringLiteral("quit")});
    automation.radio_trace_path = dir.filePath(QStringLiteral("full.csv"));
    StandIns ins{noise_wav(dir, 5.0), {}};
    MainWindow skimmer("segmental", 1, automation, skimmer_startup(), ins.factory());
    skimmer.set_radio_factory([](const SdrplaySettings& s) { return std::unique_ptr<IqSource>(std::make_unique<GappyRadio>(true, s)); });
    ASSERT_TRUE(skimmer.start_radio());
    const QString expected_status = QStringLiteral("radio trace: writing the radio trace failed (is the disk full?); 34 rows lost");
    EXPECT_TRUE(spin([&] { return skimmer.radio_status_text().contains(expected_status); }, 5000)) << skimmer.radio_status_text().toStdString();
    ASSERT_TRUE(spin([&] { return QFileInfo::exists(automation.report_path); }, 10000));
    QFile file(automation.report_path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    EXPECT_TRUE(lines.contains(QStringLiteral("radio_trace_lost_rows: 34")));
    EXPECT_TRUE(lines.contains(QStringLiteral("radio_trace_error: writing the radio trace failed (is the disk full?)")));
}

// Sample numbers that never earned trust in 5 s of samples are not silent: the status line and the report say they confirm nothing.
TEST(WindowInputs, UnusableSampleNumbersAreSaid) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    Automation automation;
    automation.report_path = dir.filePath(QStringLiteral("report.txt"));
    automation.transport.push_back({1.5, QStringLiteral("quit")});
    StandIns ins{noise_wav(dir, 5.0), {}};
    MainWindow skimmer("segmental", 1, automation, skimmer_startup(), ins.factory());
    skimmer.set_radio_factory([](const SdrplaySettings&) { return std::unique_ptr<IqSource>(std::make_unique<GappyRadio>(false)); });
    ASSERT_TRUE(skimmer.start_radio());
    EXPECT_TRUE(spin([&] { return skimmer.radio_status_text().contains(QStringLiteral("radio sample numbers not usable: losses by the clock check alone")); }, 5000))
        << skimmer.radio_status_text().toStdString();
    ASSERT_TRUE(spin([&] { return QFileInfo::exists(automation.report_path); }, 10000));
    QFile file(automation.report_path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    EXPECT_TRUE(lines.contains(QStringLiteral("radio_numbers_trusted: never")));
    EXPECT_TRUE(lines.contains(QStringLiteral("radio_numbering_check: off")));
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

namespace {

// Runs the GUI's events until the decoder's stream time stops moving (held for 300 ms), up to limit_ms: after a pause, the reader's
// queue drained into the engine. Event-based, so that a loaded machine only makes it slower.
bool settle(const PlainWindow& w, int limit_ms = 20000) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
    double last = stream_s(w);
    for (;;) {
        run_for(300);
        const double now = stream_s(w);
        if (now == last) return true;
        if (std::chrono::steady_clock::now() > until) return false;
        last = now;
    }
}

}  // namespace

// Listening to a WAV file in the plain decoder: the audio comes from where the decoder reads (once the reader's queue has drained,
// the tap's position is the decoder's stream time, sample for sample), and Pause stops both, Resume goes on with both.
TEST(PlainListen, ThePositionFollowsTheDecoderAndPauseStopsBoth) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 60.0), {}};
    auto plain = listening_window(dir, ins.factory());
    plain->set_listening(true);
    ASSERT_TRUE(plain->open_file(QString::fromStdWString(ins.wav.wstring())));
    ASSERT_TRUE(spin([&] { return stream_s(*plain) >= 2.0 && plain->listen_stats().stream_s > 1.0; }, 30000));
    EXPECT_TRUE(plain->listen_stats().output_running);
    EXPECT_TRUE(plain->set_paused(true));
    EXPECT_TRUE(plain->paused());
    ASSERT_TRUE(settle(*plain));
    const double decoded = stream_s(*plain), heard = plain->listen_stats().position_s, made = plain->listen_stats().stream_s;
    EXPECT_NEAR(heard, decoded, 1e-9);
    run_for(800);
    EXPECT_DOUBLE_EQ(stream_s(*plain), decoded);
    EXPECT_DOUBLE_EQ(plain->listen_stats().position_s, heard);
    EXPECT_DOUBLE_EQ(plain->listen_stats().stream_s, made);
    ASSERT_TRUE(spin([&] { return plain->listen_text().contains(QStringLiteral("Paused")); }, 5000)) << plain->listen_text().toStdString();
    EXPECT_TRUE(plain->set_paused(false));
    ASSERT_TRUE(spin([&] { return stream_s(*plain) > decoded + 0.5 && plain->listen_stats().stream_s > made + 0.5; }, 30000));
    EXPECT_TRUE(plain->set_paused(true));
    ASSERT_TRUE(settle(*plain));
    EXPECT_NEAR(plain->listen_stats().position_s, stream_s(*plain), 1e-9);
    plain->close();
}

// Back 10 s rewinds the audio only, and twice in a row reaches further back: the tap reads from earlier (clipped to the file's
// start) while the decoder's stream time holds, and the decoding goes on once the reading has passed where it was.
TEST(PlainListen, BackRewindsOnlyTheAudio) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    StandIns ins{noise_wav(dir, 60.0), {}};
    auto plain = listening_window(dir, ins.factory());
    EXPECT_DOUBLE_EQ(plain->back(), 0.0);  // nothing plays
    plain->set_listening(true);
    ASSERT_TRUE(plain->open_file(QString::fromStdWString(ins.wav.wstring())));
    ASSERT_TRUE(spin([&] { return stream_s(*plain) >= 3.0 && plain->listen_stats().output_running; }, 30000));
    // Paused and drained, so that where the reading stands is known exactly.
    EXPECT_TRUE(plain->set_paused(true));
    ASSERT_TRUE(settle(*plain));
    const double decoded = stream_s(*plain);
    EXPECT_NEAR(plain->back(), decoded, 1e-4);  // under 10 s have played: back to the start
    EXPECT_NEAR(plain->replay_behind_s(), decoded, 1e-4);
    EXPECT_TRUE(plain->set_paused(false));
    ASSERT_TRUE(spin([&] { return plain->listen_stats().jumps == 1 && plain->listen_stats().position_s >= 1.0; }, 30000));
    EXPECT_DOUBLE_EQ(stream_s(*plain), decoded);  // the decoding waits
    ASSERT_TRUE(spin([&] { return plain->listen_text().contains(QStringLiteral("Replaying")); }, 5000)) << plain->listen_text().toStdString();
    // Again, at once: back to the start a second time.
    const double moved = plain->back();
    EXPECT_GT(moved, 0.9);
    EXPECT_LT(moved, decoded);
    ASSERT_TRUE(spin([&] { return plain->listen_stats().jumps == 2; }, 10000));
    EXPECT_LT(plain->listen_stats().position_s, 1.0);
    EXPECT_DOUBLE_EQ(stream_s(*plain), decoded);
    // Once the reading is past where it was, the decoding goes on from there; until then it held.
    ASSERT_TRUE(spin([&] {
        if (plain->listen_stats().position_s < decoded - 0.1) EXPECT_DOUBLE_EQ(stream_s(*plain), decoded);
        return stream_s(*plain) > decoded + 0.5;
    }, 60000));
    EXPECT_DOUBLE_EQ(plain->replay_behind_s(), 0.0);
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
    ASSERT_TRUE(spin([&] { return stream_s(*plain) >= 2.0; }, 30000));
    ASSERT_TRUE(spin([&] { return plain->listen_text().contains(QStringLiteral("1x only")); }, 5000)) << plain->listen_text().toStdString();
    EXPECT_FALSE(plain->listen_stats().output_running);
    EXPECT_DOUBLE_EQ(plain->listen_stats().stream_s, 0.0);
    EXPECT_DOUBLE_EQ(plain->back(), 0.0);
    EXPECT_FALSE(QFileInfo::exists(dir.filePath(QStringLiteral("heard.wav"))));
    plain->close();
}

// The followed signal through the plain window, on receiver audio at 48 kHz: the first pane takes the station at the pitch and the
// skimmer's Listen chain plays it, at the AGC's level less the volume (0.5 FS at -10 dB: 0.158 FS).
TEST(PlainListen, PlaysTheFollowedSignalAt48kHz) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    constexpr int kRate = 48000;
    const std::string text = "CQ CQ DE W1AW W1AW K CQ CQ DE W1AW W1AW K";
    const std::vector<Sample> keyed = test::keyed_signal(text, 20, kRate, test::duration_for(text, 20), 600.0, 0.3, 0.0, 4);
    std::vector<float> audio(keyed.size());
    std::mt19937 rng(4);
    std::normal_distribution<float> gauss(0.0f, 0.01f);
    for (std::size_t i = 0; i < audio.size(); ++i) audio[i] = keyed[i].real() + gauss(rng);
    const std::filesystem::path wav = dir.filePath(QStringLiteral("w1aw-48k.wav")).toStdWString();
    write_mono_wav16(wav, kRate, audio, 1.0);
    StandIns ins{wav, {}};
    auto plain = listening_window(dir, ins.factory());
    plain->set_listen_source(ListenSource::FollowedSignal);
    plain->set_listening(true);
    ASSERT_TRUE(plain->open_file(QString::fromStdWString(wav.wstring())));
    ASSERT_TRUE(spin([&] { return plain->listen_text().contains(QStringLiteral("hearing the first pane")); }, 30000))
        << plain->listen_text().toStdString();
    ASSERT_TRUE(spin([&] { return stream_s(*plain) >= 6.0; }, 30000));
    const ListenStats ls = plain->listen_stats();
    EXPECT_TRUE(ls.error.empty()) << ls.error;
    EXPECT_GT(ls.dsp_delay_s, 0.03);  // the Listen chain's (39.75 ms at 192 kHz in; 200 Hz filter)
    EXPECT_LT(ls.dsp_delay_s, 0.05);
    plain->close();
    WavAudioReader heard(std::filesystem::path(dir.filePath(QStringLiteral("heard.wav")).toStdWString()));
    std::vector<float> y(static_cast<std::size_t>(heard.total_samples()));
    y.resize(heard.read(y));
    float peak = 0.0f;
    for (const float v : y) peak = std::max(peak, std::abs(v));
    EXPECT_NEAR(20.0 * std::log10(peak / 0.5), -10.0, 1.5);  // dB re the AGC's target
}

namespace {

// kz4ap-skimmer itself (beside this test, built before it), offscreen, with these arguments; its report's lines.
QStringList run_skimmer(const QStringList& args, const QString& report) {
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
    p.setProcessEnvironment(env);
    p.start(QCoreApplication::applicationDirPath() + QStringLiteral("/kz4ap-skimmer"), args);
    EXPECT_TRUE(p.waitForFinished(120000));
    EXPECT_EQ(p.exitCode(), 0) << p.readAllStandardError().toStdString();
    QFile f(report);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    return QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
}

}  // namespace

// The command line: --plain runs at 1x whatever Speed the skimmer saved (5 here), and --listen-wav (as --listen, without the sound
// device) turns on the plain window's own Listen, whose sound goes to the file.
TEST(PlainCommandLine, PlainRunsAt1xAndListenTurnsOnItsListening) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::filesystem::path wav = noise_wav(dir, 10.0);
    const QString settings = dir.filePath(QStringLiteral("settings.ini"));
    UserChoices saved;
    saved.speed = 5.0;
    SettingsStore(settings).write_choices(saved);
    ASSERT_DOUBLE_EQ(SettingsStore(settings).read_choices().speed, 5.0);
    const QString report = dir.filePath(QStringLiteral("report.txt")), heard = dir.filePath(QStringLiteral("cli-heard.wav"));
    const QStringList lines = run_skimmer({QStringLiteral("--plain"), QString::fromStdWString(wav.wstring()), QStringLiteral("--settings"), settings,
                                           QStringLiteral("--listen-wav"), heard, QStringLiteral("--report"), report, QStringLiteral("--quit-at"),
                                           QStringLiteral("1.5")},
                                          report);
    EXPECT_TRUE(lines.contains(QStringLiteral("speed: 1"))) << lines.join(QLatin1Char('\n')).toStdString();
    EXPECT_TRUE(lines.contains(QStringLiteral("listen: on"))) << lines.join(QLatin1Char('\n')).toStdString();
    EXPECT_TRUE(QFileInfo::exists(heard));
    // --speed is still taken when given.
    const QStringList fast = run_skimmer({QStringLiteral("--plain"), QString::fromStdWString(wav.wstring()), QStringLiteral("--no-settings"),
                                          QStringLiteral("--speed"), QStringLiteral("2"), QStringLiteral("--report"), report, QStringLiteral("--quit-at"),
                                          QStringLiteral("1.5")},
                                         report);
    EXPECT_TRUE(fast.contains(QStringLiteral("speed: 2"))) << fast.join(QLatin1Char('\n')).toStdString();
    EXPECT_TRUE(fast.contains(QStringLiteral("listen: off")));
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

// The waterfall's click (owner, 2026-12-08: "I am unable to click on a track until a few seconds in. Before then, nothing happens when
// I click on it in the waterfall."). At 192 kHz on a plot 1 778 pixels wide (a widget 1 920 wide less the rulers' 58 and 84), a pixel is
// 108 Hz: in the band of triangles a marker within WaterfallWidget::kPickPx (8 pixels, 864 Hz) is picked; in the picture only one
// within the click's reach (click_reach_hz: a pixel here), and otherwise the frequency clicked comes with that reach.
TEST(WaterfallClick, ThePictureReachesAPixelAndTheBandOfTrianglesEightPixels) {
    constexpr double kRate = 192000.0;  // Hz
    constexpr int kPlotPx = 1778;
    const double pixel_hz = kRate / kPlotPx;
    const FrequencyAxis axis{kRate, 2048};
    WaterfallWidget w;
    w.resize(kPlotPx + 58 + 84, 400);
    w.start(kRate, 2048);
    const double marker_hz = axis.hz_for_x(500.2, kPlotPx);  // drawn at pixel 500
    w.set_markers({{7, marker_hz, true, false}});
    std::vector<std::uint32_t> tracks;
    std::vector<std::pair<double, double>> freqs;
    QObject::connect(&w, &WaterfallWidget::trackClicked, [&](std::uint32_t id) { tracks.push_back(id); });
    QObject::connect(&w, &WaterfallWidget::frequencyClicked, [&](double hz, double reach) { freqs.emplace_back(hz, reach); });
    const auto press = [&](int plot_x, int y) {
        QMouseEvent e(QEvent::MouseButtonPress, QPointF(58 + plot_x, y), QPointF(58 + plot_x, y), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&w, &e);
    };
    // The plot starts 56 pixels down; the band of triangles is the 18 pixels above it.
    press(501, 200);  // the picture, the next pixel: 0.8 pixel (86 Hz) from the marker, within the reach
    EXPECT_EQ(tracks, std::vector<std::uint32_t>{7});
    press(504, 200);  // the picture, 3.8 pixels (410 Hz) away: beyond the reach, so the frequency
    ASSERT_EQ(freqs.size(), 1u);
    EXPECT_NEAR(freqs[0].first, axis.hz_for_x(504, kPlotPx), 1e-6);
    EXPECT_NEAR(freqs[0].second, pixel_hz, 1e-6);
    EXPECT_EQ(tracks.size(), 1u);
    press(504, 50);  // the band of triangles, as far: within kPickPx, the marker
    EXPECT_EQ(tracks, (std::vector<std::uint32_t>{7, 7}));
    EXPECT_EQ(freqs.size(), 1u);
    press(520, 50);  // the band, 20 pixels away: nothing near, so the frequency
    ASSERT_EQ(freqs.size(), 2u);
    // click_at_hz is a click in the picture.
    w.click_at_hz(axis.hz_for_x(504, kPlotPx));
    EXPECT_EQ(freqs.size(), 3u);
    EXPECT_EQ(tracks.size(), 2u);
}

namespace {

// A stereo 16-bit WAV of I/Q, I left: the form FileIqSource reads (as spot_server_test.cpp writes it).
void write_iq_wav16(const std::filesystem::path& path, const std::vector<Sample>& x, int rate) {
    std::ofstream f(path, std::ios::binary);
    const auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const auto bytes = static_cast<std::uint32_t>(x.size() * 4);
    f.write("RIFF", 4);
    u32(36 + bytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(1);  // PCM
    u16(2);
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate) * 4);
    u16(4);
    u16(16);
    f.write("data", 4);
    u32(bytes);
    for (const Sample& s : x) {
        for (const float v : {s.real(), s.imag()}) {
            const auto q = static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 32767.0f / 32768.0f) * 32768.0f));
            f.write(reinterpret_cast<const char*>(&q), 2);
        }
    }
}

}  // namespace

namespace {

// A recording of one station at freq_hz from the span's center (+1 000 Hz by default), rate_hz samples/s (48 kHz by default), from 0.5 s
// ("CQ CQ DE K1ABC K1ABC K" at 25 WPM, 25 dB SNR in 500 Hz, key-down), no center frequency: click=KHZ and follow=KHZ count from the
// span's center.
std::filesystem::path one_station(const QTemporaryDir& dir, int rate_hz = 48000, double freq_hz = 1000.0) {
    constexpr double kSigma = 0.02;   // FS, complex white noise
    constexpr double kS500Db = 25.0;  // dB SNR in 500 Hz, key-down
    const double a = kSigma * std::sqrt(std::pow(10.0, kS500Db / 10.0) * 500.0 / rate_hz);
    const auto keying = test::keying("CQ CQ DE K1ABC K1ABC K", 25, 0.5);
    std::vector<Sample> x = test::keyed_signal_of(keying, rate_hz, keying.back().second + 2.0, freq_hz, a);
    test::add_portable_noise(x, kSigma / std::sqrt(2.0), 3);
    const std::filesystem::path wav = std::filesystem::path(dir.path().toStdWString()) / "click.wav";
    write_iq_wav16(wav, x, rate_hz);
    return wav;
}

// kz4ap-skimmer offscreen on a recording (one_station's default if none) at 2x, these transport steps, then quit (at stream time
// quit_at_s, else at the end).
QStringList run_clicks(const QTemporaryDir& dir, const QString& steps, std::optional<double> quit_at_s = std::nullopt,
                       std::optional<std::filesystem::path> wav = std::nullopt) {
    const QString report = dir.filePath(QStringLiteral("report.txt"));
    QFile::remove(report);
    if (!wav) wav = one_station(dir);
    QStringList args{QString::fromStdWString(wav->wstring()), QStringLiteral("--no-settings"), QStringLiteral("--speed"),
                     QStringLiteral("2"), QStringLiteral("--transport"), steps, QStringLiteral("--report"), report};
    if (quit_at_s) args << QStringLiteral("--quit-at") << QString::number(*quit_at_s);
    else args << QStringLiteral("--quit-at-end");
    return run_skimmer(args, report);
}

const QString* line_starting(const QStringList& lines, const QString& start) {
    const auto it = std::find_if(lines.begin(), lines.end(), [&](const QString& l) { return l.startsWith(start); });
    return it == lines.end() ? nullptr : &*it;
}

}  // namespace

// The whole app: a click on the waterfall at a station before its track is listed (the transport's click=KHZ, at the stream's first
// tick, before the station starts at 0.5 s) waits there, and the pane then follows the station's row when it is listed.
TEST(WaterfallClick, AClickBeforeTheTrackIsListedFollowsItOnceItIs) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    // 20 Hz from the station: within TrackTable::kSamePlaceHz (30 Hz) whatever the offscreen window's zoom.
    const QStringList lines = run_clicks(dir, QStringLiteral("0:click=1.02"));
    const QString all = lines.join(QLatin1Char('\n'));
    // The click came before the station began.
    const auto click = std::find_if(lines.begin(), lines.end(), [](const QString& l) { return l.endsWith(QStringLiteral(": click=1.02")); });
    ASSERT_NE(click, lines.end()) << all.toStdString();
    const qsizetype at = click->indexOf(QStringLiteral("stream "));
    EXPECT_LT(click->mid(at + 7).section(QLatin1Char(' '), 0, 0).toDouble(), 0.5) << click->toStdString();
    // At the pixel clicked, within 100 Hz of 1.020 kHz (a pixel of the offscreen window is tens of Hz across the 48 kHz span).
    const QString* waiting = line_starting(lines, QStringLiteral("follow: waiting at "));
    ASSERT_NE(waiting, nullptr) << all.toStdString();
    EXPECT_TRUE(waiting->contains(QStringLiteral(" kHz from the center for a track within "))) << waiting->toStdString();
    EXPECT_NEAR(waiting->mid(19).section(QLatin1Char(' '), 0, 0).toDouble() * 1000.0, 1020.0, 100.0) << waiting->toStdString();
    // Then the station's row, followed: no longer waiting.
    EXPECT_FALSE(all.contains(QStringLiteral("pane_waiting_hz:"))) << all.toStdString();
    const QString* freq = line_starting(lines, QStringLiteral("pane_freq_hz: "));
    ASSERT_NE(freq, nullptr) << all.toStdString();
    EXPECT_NEAR(freq->mid(14).toDouble(), 1000.0, 30.0);
    const QString* text = line_starting(lines, QStringLiteral("pane_text: "));
    ASSERT_NE(text, nullptr);
    EXPECT_TRUE(text->contains(QStringLiteral("K1ABC"))) << text->toStdString();
}

// A wait where no station comes ends with the stream (the dashed line, the pane's text and the report's pane_waiting_hz with it), and
// on a click on a call with no track near it; quitting part way leaves it as it is.
TEST(WaterfallClick, TheWaitEndsWithTheStreamOrACallClick) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    // 5 kHz from the center: nothing there.
    const QStringList quit = run_clicks(dir, QStringLiteral("0:click=5"), 2.0);
    const QString* waiting = line_starting(quit, QStringLiteral("pane_waiting_hz: "));
    ASSERT_NE(waiting, nullptr) << quit.join(QLatin1Char('\n')).toStdString();
    EXPECT_NEAR(waiting->mid(17).toDouble(), 5000.0, 100.0);  // within a pixel of the offscreen window
    const QStringList ended = run_clicks(dir, QStringLiteral("0:click=5"));
    const QString all = ended.join(QLatin1Char('\n'));
    EXPECT_TRUE(ended.contains(QStringLiteral("follow: the wait ended: the stream ended"))) << all.toStdString();
    EXPECT_EQ(line_starting(ended, QStringLiteral("pane_waiting_hz: ")), nullptr) << all.toStdString();
    EXPECT_EQ(line_starting(ended, QStringLiteral("pane_freq_hz: ")), nullptr) << all.toStdString();
    // The script's follow=KHZ is a click on a call there: none near 10 kHz.
    const QStringList call = run_clicks(dir, QStringLiteral("0:click=5;0.3:follow=10"), 2.0);
    const QString call_all = call.join(QLatin1Char('\n'));
    EXPECT_TRUE(call.contains(QStringLiteral("follow: the wait ended: a call with no track near it"))) << call_all.toStdString();
    EXPECT_EQ(line_starting(call, QStringLiteral("pane_waiting_hz: ")), nullptr) << call_all.toStdString();
}

// The click's reach through the whole app (MainWindow's wait_for_signal takes the reach frequencyClicked sends): at 192 kHz a pixel of
// the offscreen window's waterfall is wider than 30 Hz, and a click 0.6 pixel from a station not yet listed follows it once it is.
// A first run learns the pixel (the report's waterfall_pixel_hz: 192 kHz over the plot's width); the second places the station 0.6
// pixel below the center of the pixel clicked, so the click lands 0.6 pixel from it: beyond 30 Hz, within a pixel.
TEST(WaterfallClick, AtACoarseZoomTheAppsWaitReachesAPixel) {
    constexpr int kRate = 192000;  // Hz
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QStringList probe = run_clicks(dir, QString(), 0.5, one_station(dir, kRate, 1000.0));
    const QString* pixel_line = line_starting(probe, QStringLiteral("waterfall_pixel_hz: "));
    ASSERT_NE(pixel_line, nullptr) << probe.join(QLatin1Char('\n')).toStdString();
    const double pixel_hz = pixel_line->mid(20).toDouble();
    ASSERT_GT(pixel_hz, 60.0);  // a pixel wider than 30 Hz with room: else this test proves nothing
    const int plot_px = static_cast<int>(std::lround(kRate / pixel_hz));
    const FrequencyAxis axis{static_cast<double>(kRate), choose_fft_size(kRate)};
    const int x0 = static_cast<int>(std::lround(axis.x_for_hz(1000.0, plot_px)));
    const double clicked_hz = axis.hz_for_x(x0, plot_px);
    const double station_hz = axis.hz_for_x(x0 - 0.6, plot_px);
    ASSERT_GT(clicked_hz - station_hz, 2.0 * TrackTable::kSamePlaceHz) << pixel_hz;
    const QString click = QStringLiteral("0:click=%1").arg(clicked_hz / 1000.0, 0, 'f', 6);
    const QStringList lines = run_clicks(dir, click, std::nullopt, one_station(dir, kRate, station_hz));
    const QString all = lines.join(QLatin1Char('\n'));
    // The click waited (no marker yet), at the pixel's frequency, with a pixel's reach.
    const QString* waiting = line_starting(lines, QStringLiteral("follow: waiting at "));
    ASSERT_NE(waiting, nullptr) << all.toStdString();
    EXPECT_NEAR(waiting->mid(19).section(QLatin1Char(' '), 0, 0).toDouble() * 1000.0, clicked_hz, 1.0) << waiting->toStdString();
    EXPECT_TRUE(waiting->endsWith(QStringLiteral(" Hz")) && waiting->contains(QStringLiteral("for a track within %1 Hz").arg(pixel_hz, 0, 'f', 0)))
        << waiting->toStdString();
    // Then the station's row, followed.
    EXPECT_EQ(line_starting(lines, QStringLiteral("pane_waiting_hz: ")), nullptr) << all.toStdString();
    const QString* freq = line_starting(lines, QStringLiteral("pane_freq_hz: "));
    ASSERT_NE(freq, nullptr) << all.toStdString();
    EXPECT_NEAR(freq->mid(14).toDouble(), station_hz, TrackTable::kSamePlaceHz);
    const QString* text = line_starting(lines, QStringLiteral("pane_text: "));
    ASSERT_NE(text, nullptr);
    EXPECT_TRUE(text->contains(QStringLiteral("K1ABC"))) << text->toStdString();
}
