// kz4ap-skimmer: the desktop app. Opens an I/Q recording or an SDRplay radio, shows the band as a waterfall and each signal's
// decoded text, and saves a radio's raw I/Q.
#include "main_window.hpp"
#include "known_call_downloader.hpp"
#include "plain_window.hpp"
#include "receiver_audio.hpp"
#include "sound_card_input.hpp"

#include "kz4ap/decoder_name.hpp"
#include "kz4ap/file_iq_source.hpp"
#include "kz4ap/live_listen.hpp"
#include "kz4ap/sdrplay_source.hpp"
#include "kz4ap/spots.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMessageBox>
#include <QPalette>
#include <QStyleFactory>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

QPalette dark_palette() {
    QPalette p;
    p.setColor(QPalette::Window, QColor(38, 38, 42));
    p.setColor(QPalette::WindowText, QColor(225, 225, 225));
    p.setColor(QPalette::Base, QColor(24, 24, 28));
    p.setColor(QPalette::AlternateBase, QColor(38, 38, 42));
    p.setColor(QPalette::Text, QColor(235, 235, 235));
    p.setColor(QPalette::Button, QColor(52, 52, 58));
    p.setColor(QPalette::ButtonText, QColor(225, 225, 225));
    p.setColor(QPalette::Highlight, QColor(60, 100, 170));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, QColor(52, 52, 58));
    p.setColor(QPalette::ToolTipText, QColor(235, 235, 235));
    p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(130, 130, 130));
    p.setColor(QPalette::Disabled, QPalette::Text, QColor(130, 130, 130));
    p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(130, 130, 130));
    return p;
}

// The transport's value for a --speed option: a positive number, or "max"; none for anything else.
std::optional<double> parse_speed(const QString& text) {
    if (text == QStringLiteral("max")) return kz4ap::kAsFastAsPossible;
    bool ok = false;
    const double speed = text.toDouble(&ok);
    if (ok && speed > 0) return speed;
    return std::nullopt;
}

int usage_error(const QString& message, bool quiet) {
    std::fprintf(stderr, "kz4ap-skimmer: %s\n", message.toLocal8Bit().constData());
    if (!quiet) QMessageBox::critical(nullptr, QStringLiteral("KZ4AP Skimmer"), message);
    return 2;
}

// Whether what is written to the stream goes anywhere: a Windows program started with no console and no redirection (from
// Explorer, or from cmd.exe, which does not wait for it) has none.
bool stream_connected(std::FILE* stream) {
#if defined(_WIN32)
    return _fileno(stream) >= 0;
#else
    (void)stream;
    return true;
#endif
}

// --list-sdrplay: each radio's serial number and model, a line each, from the API's list alone: no radio is taken or
// started. To standard output (an error to standard error), and in a window too when that goes nowhere.
int list_radios() {
    QString text;
    int code = 0;
    try {
        const std::vector<kz4ap::SdrplayDevice> devices = kz4ap::list_sdrplay_devices();
        if (devices.empty()) text = QStringLiteral("No SDRplay radio found.\n");
        for (const kz4ap::SdrplayDevice& device : devices)
            text += QStringLiteral("%1\t%2\n").arg(QString::fromStdString(device.serial), QString::fromStdString(device.model));
    } catch (const std::exception& e) {
        text = QString::fromUtf8(e.what()) + QLatin1Char('\n');
        code = 1;
    }
    std::FILE* out = code == 0 ? stdout : stderr;
    std::fputs(text.toLocal8Bit().constData(), out);
    std::fflush(out);
    if (!stream_connected(out)) {
        const QString title = QStringLiteral("KZ4AP Skimmer");
        if (code == 0) QMessageBox::information(nullptr, title, QStringLiteral("SDRplay radios (serial number, model):\n\n") + text);
        else QMessageBox::critical(nullptr, title, text);
    }
    return code;
}

}  // namespace

int main(int argc, char* argv[]) {
#if defined(_WIN32)
    // Qt Multimedia's Windows backend (WASAPI) for listening's sound output: the build ships it and not the FFmpeg backend, whose
    // libraries a program that only plays a sound stream does not need (app/CMakeLists.txt).
    if (qEnvironmentVariableIsEmpty("QT_MEDIA_BACKEND")) qputenv("QT_MEDIA_BACKEND", "windows");
#endif
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("kz4ap-skimmer"));
    QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QApplication::setPalette(dark_palette());

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("KZ4AP Skimmer: a waterfall and decoded text from I/Q recordings or an SDRplay radio.\n\n"
                       "Settings kept between runs: the mode, the list's filter, the known-call list (your file, or the downloaded "
                       "MASTER.SCP, read from disk only), the speed, the radio's serial, center, rate and gains, the waterfall's scale, "
                       "listening (on or off, pitch, filter width, volume), "
                       "the window's size and layout, and the last recording folder, in %1. An option given here sets its choice for "
                       "this run only and is not saved: the saved value stays unless you change that control during the run. "
                       "--no-settings reads and writes none; so do runs without an operator (--screenshot, --report, --decoded, --calls, "
                       "--quit-at-end, --quit-at, --transport) and offscreen runs (-platform offscreen), unless --settings names a file.")
            .arg(QDir::toNativeSeparators(kz4ap::app::user_settings_path())));
    parser.addHelpOption();
    parser.addPositionalArgument(QStringLiteral("recording"),
                                 QStringLiteral("An I/Q recording to open (stereo WAV: 16-, 24- or 32-bit integer, or 32-bit float)."),
                                 QStringLiteral("[recording]"));
    const QCommandLineOption decoder_option(
        QStringLiteral("decoder"), QStringLiteral("The decoder: envelope, matched, bank, viterbi or segmental."), QStringLiteral("name"),
        QString::fromUtf8(kz4ap::kDefaultDecoderName.data(), static_cast<qsizetype>(kz4ap::kDefaultDecoderName.size())));
    const QCommandLineOption speed_option(QStringLiteral("speed"),
                                          QStringLiteral("Stream seconds per second of wall clock, or max (default: the saved speed, else 1)."),
                                          QStringLiteral("x"));
    const QCommandLineOption no_settings_option(QStringLiteral("no-settings"),
                                                QStringLiteral("Read no saved settings and save none: every choice starts at the program's default."));
    const QCommandLineOption settings_option(
        QStringLiteral("settings"),
        QStringLiteral("Keep the settings in this INI file instead of your own, in any run (also without an operator or offscreen)."),
        QStringLiteral("path"));
    const QCommandLineOption screenshot_option(QStringLiteral("screenshot"),
                                               QStringLiteral("Save a picture of the window to this file."),
                                               QStringLiteral("path"));
    const QCommandLineOption screenshot_at_option(QStringLiteral("screenshot-at"),
                                                  QStringLiteral("Stream time of the picture, s (default: the end)."),
                                                  QStringLiteral("s"));
    const QCommandLineOption report_option(QStringLiteral("report"),
                                           QStringLiteral("Write the run's numbers and every track's text to this file."),
                                           QStringLiteral("path"));
    const QCommandLineOption quit_at_end_option(QStringLiteral("quit-at-end"), QStringLiteral("Quit when the stream ends."));
    const QCommandLineOption quit_at_option(QStringLiteral("quit-at"), QStringLiteral("Quit at this stream time, s."),
                                            QStringLiteral("s"));
    const QCommandLineOption transport_option(
        QStringLiteral("transport"),
        QStringLiteral("Press the transport's controls at given times: seconds of wall clock and an action, for example "
                       "8:pause;14:play;20:speed=5;30:restart."),
        QStringLiteral("steps"));
    const int half_the_machine = std::max(1, static_cast<int>(std::thread::hardware_concurrency()) / 2);
    const QCommandLineOption threads_option(QStringLiteral("threads"),
                                            QStringLiteral("Threads for the channels (default: half the machine's)."),
                                            QStringLiteral("n"), QString::number(half_the_machine));
    const QCommandLineOption decoded_option(QStringLiteral("decoded"),
                                            QStringLiteral("Write the tracks' text to this file, for kz4ap-bench --score-decoded."),
                                            QStringLiteral("path"));
    const QCommandLineOption calls_option(QStringLiteral("calls"),
                                          QStringLiteral("Write the call list to this file (CSV), for training/kz4ap_proto/calls_score.py."),
                                          QStringLiteral("path"));
    const QCommandLineOption known_calls_option(QStringLiteral("known-calls"),
                                                QStringLiteral("A known-call list in MASTER.SCP's format: one call a line. The call list works without one."),
                                                QStringLiteral("path"));
    const QCommandLineOption decoder_only_option(
        QStringLiteral("decoder-only"),
        QStringLiteral("Start as a plain CW decoder: the waterfall and the decoded text, with no call search, call list or known-call "
                       "list (the Mode box's Decoder only). Not with --known-calls or --signed-only; --calls then writes the list as "
                       "it stands at the end (the header alone if still in decoder-only mode)."));
    const QCommandLineOption signed_only_option(
        QStringLiteral("signed-only"),
        QStringLiteral("The call list shows only the calls sent at least once after DE, CQ or TEST, or before K, KN or AR (the List "
                       "box's Signed calls only); by default it shows every call."));
    const QCommandLineOption strictness_option(
        QStringLiteral("strictness"),
        QStringLiteral("How many repeats a call not on the known-call list needs before it is reported, in points (the Strictness box): "
                       "1.5 to 5 in steps of 0.5; default: the saved one, else %1. A call heard whole counts 1.")
            .arg(QString::number(kz4ap::callsign::kStrictnessDefault, 'g', 3)),
        QStringLiteral("points"));
    const QCommandLineOption radio_option(QStringLiteral("radio"), QStringLiteral("Start the SDRplay radio at once."));
    const QCommandLineOption serial_option(
        QStringLiteral("sdrplay-serial"),
        QStringLiteral("The serial number of the SDRplay radio to open: only the radio with exactly this one is opened, and with "
                       "none given, none is (--list-sdrplay lists them)."),
        QStringLiteral("SERIAL"));
    const QCommandLineOption list_option(QStringLiteral("list-sdrplay"),
                                         QStringLiteral("List the SDRplay radios' serial numbers and models, opening none, and quit."));
    const QCommandLineOption center_option(
        QStringLiteral("center-khz"),
        QStringLiteral("The radio's center frequency, kHz (default: the saved one, else 7031.5). With a recording, it overrides what the "
                       "recording's header or file name says."),
        QStringLiteral("kHz"));
    const QCommandLineOption rate_option(
        QStringLiteral("rate"), QStringLiteral("The radio's sample rate: 96000, 192000, 384000 or 768000 Hz (default: the saved one, else 192000)."),
        QStringLiteral("Hz"));
    const QCommandLineOption gain_option(QStringLiteral("gain-reduction"),
                                         QStringLiteral("The radio's IF gain reduction, 20 to 59 dB (default: the saved one, else 40)."),
                                         QStringLiteral("dB"));
    const QCommandLineOption lna_option(QStringLiteral("lna-state"),
                                        QStringLiteral("The radio's LNA state, 0 (the most gain) to 9 (default: the saved one, else 0)."),
                                        QStringLiteral("n"));
    const QCommandLineOption mirror_option(
        QStringLiteral("mirror"),
        QStringLiteral("The recording's spectrum is mirrored (an SDR on a transceiver's IF output): conjugate its samples, so a "
                       "signal's true frequency is the center minus the file's offset."));
    parser.addOption(mirror_option);
    const QCommandLineOption listen_option(
        QStringLiteral("listen"),
        QStringLiteral("Start with listening on: the followed signal plays through the default sound device (the Listen box); with "
                       "--plain, the WAV file being decoded (its Listen box)."));
    const QCommandLineOption listen_wav_option(
        QStringLiteral("listen-wav"),
        QStringLiteral("Listening on, written to this WAV file (mono, 16-bit, 48 kHz) as it would play, instead of the sound device, "
                       "which is then not opened."),
        QStringLiteral("path"));
    const QCommandLineOption pitch_option(QStringLiteral("pitch"),
                                          QStringLiteral("The pitch the followed signal is heard at, 200 to 1500 Hz (default: the saved one, else 600)."),
                                          QStringLiteral("Hz"));
    const QCommandLineOption listen_width_option(
        QStringLiteral("listen-width"),
        QStringLiteral("The listening filter's width, 100 to 1000 Hz and at most 2.5 times the pitch (default: the saved one, else 200)."),
        QStringLiteral("Hz"));
    const QCommandLineOption volume_option(
        QStringLiteral("volume"), QStringLiteral("The listening volume, -60 to 0 dB re the AGC's level (default: the saved one, else -10)."),
        QStringLiteral("dB"));
    parser.addOptions({listen_option, listen_wav_option, pitch_option, listen_width_option, volume_option});
    const QCommandLineOption radio_fill_option(
        QStringLiteral("radio-fill-gaps"),
        QStringLiteral("Fill the skips the SDRplay radio's sample numbers show, up to 2 s each, with silence, to keep the times with the clock. "
                       "Off by default: on the first radio run the numbers showed skips the received samples did not bear out, so they "
                       "are reported as unverified."));
    const QCommandLineOption radio_trace_option(
        QStringLiteral("radio-trace"),
        QStringLiteral("Write a CSV line for every SDRplay stream callback and event to this file: the performance counter's time, the "
                       "sample number, the sample count, the reset flag and the API's other flags (about 0.55 GB an hour at 192 kHz)."),
        QStringLiteral("path"));
    parser.addOptions({radio_fill_option, radio_trace_option});
    const QCommandLineOption spot_server_option(
        QStringLiteral("spot-server"),
        QStringLiteral("Start with the spot server on: logging programs connect to it by telnet for the call list's spots (needs a "
                       "call: --spot-call, or the saved one)."));
    const QCommandLineOption spot_port_option(QStringLiteral("spot-port"),
                                              QStringLiteral("The spot server's TCP port, 1 to 65535 (default: the saved one, else 7300)."),
                                              QStringLiteral("port"));
    const QCommandLineOption spot_call_option(QStringLiteral("spot-call"),
                                              QStringLiteral("The call the spots carry as the skimmer's, DX de CALL-# (default: the saved one)."),
                                              QStringLiteral("call"));
    parser.addOptions({spot_server_option, spot_port_option, spot_call_option});
    // Receiver audio (docs/user-guide.md, "Receiver audio"): the sound device and the receiver's tuning, the plain decoder's window.
    const QCommandLineOption plain_option(
        QStringLiteral("plain"),
        QStringLiteral("Open the plain decoder instead of the skimmer: a small window with the text of one to three signals of a receiver's "
                       "audio (a WAV file given as the recording, or the sound card with --sound-card), no call list."));
    const QCommandLineOption sound_card_option(
        QStringLiteral("sound-card"),
        QStringLiteral("Start receiver audio from the sound device at once (--audio-device, or the saved one). Not with --radio: "
                       "the skimmer's window runs one input at a time."));
    const QCommandLineOption audio_device_option(
        QStringLiteral("audio-device"),
        QStringLiteral("The sound input carrying the receiver's audio, by its name exactly as the system lists it (default: the saved one; "
                       "with none, none is opened)."),
        QStringLiteral("name"));
    const QCommandLineOption audio_channel_option(QStringLiteral("audio-channel"),
                                                  QStringLiteral("Its channel: left, right or both (their mean) (default: the saved one, else left)."),
                                                  QStringLiteral("channel"));
    const QCommandLineOption passband_option(QStringLiteral("passband-hz"),
                                             QStringLiteral("Refused: the receiver's filter is learned from its audio (an older version's option)."),
                                             QStringLiteral("LO,HI"));
    const QCommandLineOption radio_pitch_option(
        QStringLiteral("pitch-hz"),
        QStringLiteral("The receiver's CW pitch: the audio tone of a station on the dial frequency, 100 to 3000 Hz (default: the saved one, "
                       "else 600). Not the listening pitch (--pitch)."),
        QStringLiteral("Hz"));
    const QCommandLineOption sideband_option(QStringLiteral("sideband"),
                                             QStringLiteral("The receiver's sideband, usb or lsb (default: the saved one, else usb)."),
                                             QStringLiteral("usb|lsb"));
    const QCommandLineOption dial_option(
        QStringLiteral("dial-khz"),
        QStringLiteral("The receiver's dial frequency, kHz: calls are listed at RF = dial + (audio - pitch) on USB, dial - (audio - pitch) on "
                       "LSB (default: the saved one; 0: unknown)."),
        QStringLiteral("kHz"));
    const QCommandLineOption fake_audio_option(
        QStringLiteral("fake-audio-input"),
        QStringLiteral("For tests: a WAV file stands in for the sound card, played in real time (or at --speed), its one device named "
                       "\"WAV file (no sound device)\". No sound device is listed or opened."),
        QStringLiteral("path"));
    const QCommandLineOption no_turnover_option(
        QStringLiteral("no-turnover"),
        QStringLiteral("For measurements: the plain decoder's automatic pane without its QSO turnovers (a new signal starts it afresh, as "
                       "before 2026-11-29)."));
    const QCommandLineOption no_word_spaces_option(
        QStringLiteral("no-word-spaces"),
        QStringLiteral("For measurements: the plain decoder sends the segmental search's own word spaces, not those read again from the "
                       "sender's gaps and the text (as before 2026-11-30)."));
    parser.addOptions({plain_option, sound_card_option, audio_device_option, audio_channel_option, passband_option, radio_pitch_option,
                       sideband_option, dial_option, fake_audio_option, no_turnover_option, no_word_spaces_option});
    parser.addOptions({decoder_option, speed_option, screenshot_option, screenshot_at_option, report_option,
                       quit_at_end_option, quit_at_option, transport_option, threads_option, decoded_option, calls_option, known_calls_option,
                       decoder_only_option, signed_only_option, strictness_option, radio_option,
                       serial_option, list_option, center_option, rate_option, gain_option, lna_option, no_settings_option, settings_option});
    parser.process(app);

    if (parser.isSet(list_option)) return list_radios();

    kz4ap::app::Automation automation;
    automation.decoded_path = parser.value(decoded_option);
    automation.calls_path = parser.value(calls_option);
    automation.screenshot_path = parser.value(screenshot_option);
    automation.screenshot_at_s =
        parser.isSet(screenshot_at_option) ? parser.value(screenshot_at_option).toDouble() : 1e300;
    automation.report_path = parser.value(report_option);
    automation.quit_at_end = parser.isSet(quit_at_end_option);
    automation.mirror = parser.isSet(mirror_option);
    if (parser.isSet(quit_at_option)) automation.quit_at_s = parser.value(quit_at_option).toDouble();
    for (const QString& step : parser.value(transport_option).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const qsizetype colon = step.indexOf(QLatin1Char(':'));
        automation.transport.push_back({step.left(colon).toDouble(), step.mid(colon + 1)});
    }
    const bool quiet = automation.active();

    const std::string decoder = parser.value(decoder_option).toStdString();
    if (!kz4ap::front_end_from_name(decoder))
        return usage_error(QStringLiteral("unknown decoder: %1").arg(parser.value(decoder_option)), quiet);
    kz4ap::app::GivenChoices given;
    if (parser.isSet(speed_option)) {
        given.speed = parse_speed(parser.value(speed_option));
        if (!given.speed) return usage_error(QStringLiteral("bad speed: %1").arg(parser.value(speed_option)), quiet);
    }

    bool threads_ok = false;
    const int threads = parser.value(threads_option).toInt(&threads_ok);
    if (!threads_ok || threads < 1) return usage_error(QStringLiteral("bad thread count: %1").arg(parser.value(threads_option)), quiet);

    if (parser.isSet(serial_option)) given.radio_serial = parser.value(serial_option).trimmed().toStdString();
    if (parser.isSet(center_option)) {
        // The Center box's range, kHz; its 3 decimals (1 Hz) are what it keeps.
        const double center_khz = std::round(parser.value(center_option).toDouble() * 1000.0) / 1000.0;
        if (!(center_khz >= 1.0 && center_khz <= 2000000.0))
            return usage_error(QStringLiteral("the center frequency must be 1 to 2 000 000 kHz, not %1 kHz").arg(parser.value(center_option)), quiet);
        given.center_khz = center_khz;
        automation.recording_center_hz = parser.value(center_option).toDouble() * 1000.0;  // a recording's, as given
    }
    if (parser.isSet(rate_option)) {
        const int rate = parser.value(rate_option).toInt();
        if (rate != 96000 && rate != 192000 && rate != 384000 && rate != 768000)
            return usage_error(QStringLiteral("the radio's sample rate must be 96000, 192000, 384000 or 768000 Hz, not %1").arg(parser.value(rate_option)), quiet);
        given.sample_rate_hz = rate;
    }
    // Refused outside what the boxes take, rather than clamped by them: a clamped value would differ from the option's, and so be saved.
    if (parser.isSet(gain_option)) {
        bool ok = false;
        const int db = parser.value(gain_option).toInt(&ok);
        if (!ok || db < 20 || db > 59)
            return usage_error(QStringLiteral("the IF gain reduction must be a whole number from 20 to 59 dB, not %1").arg(parser.value(gain_option)), quiet);
        given.if_gain_reduction_db = db;
    }
    if (parser.isSet(lna_option)) {
        bool ok = false;
        const int state = parser.value(lna_option).toInt(&ok);
        if (!ok || state < 0 || state > 9)
            return usage_error(QStringLiteral("the LNA state must be a whole number from 0 to 9, not %1").arg(parser.value(lna_option)), quiet);
        given.lna_state = state;
    }

    // Listening: refused outside what the controls take, as the radio's boxes are.
    if (parser.isSet(listen_option) || parser.isSet(listen_wav_option)) given.listen_on = true;
    // In the plain decoder they turn on its own Listen (a WAV file's audio), not the skimmer's.
    if (given.listen_on && parser.isSet(plain_option)) given.plain_listen_on = true;
    automation.listen_wav_path = parser.isSet(listen_wav_option) ? QFileInfo(parser.value(listen_wav_option)).absoluteFilePath() : QString();
    automation.radio_fill_gaps = parser.isSet(radio_fill_option);
    automation.radio_trace_path = parser.isSet(radio_trace_option) ? QFileInfo(parser.value(radio_trace_option)).absoluteFilePath() : QString();
    // Whole numbers, as the controls take them.
    const auto listen_number = [&](const QCommandLineOption& option, double low, double high) -> std::optional<double> {
        bool ok = false;
        const double v = std::round(parser.value(option).toDouble(&ok));
        if (!ok || !(v >= low && v <= high)) return std::nullopt;
        return v;
    };
    if (parser.isSet(pitch_option)) {
        given.listen_pitch_hz = listen_number(pitch_option, kz4ap::LiveListener::kMinPitchHz, kz4ap::LiveListener::kMaxPitchHz);
        if (!given.listen_pitch_hz) return usage_error(QStringLiteral("the pitch must be 200 to 1500 Hz, not %1").arg(parser.value(pitch_option)), quiet);
    }
    if (parser.isSet(listen_width_option)) {
        given.listen_width_hz = listen_number(listen_width_option, kz4ap::LiveListener::kMinBandwidthHz, kz4ap::LiveListener::kMaxBandwidthHz);
        if (!given.listen_width_hz)
            return usage_error(QStringLiteral("the listening filter's width must be 100 to 1000 Hz, not %1").arg(parser.value(listen_width_option)), quiet);
    }
    if (parser.isSet(volume_option)) {
        given.listen_volume_db = listen_number(volume_option, kz4ap::LiveListener::kMinVolumeDb, 0.0);
        if (!given.listen_volume_db) return usage_error(QStringLiteral("the volume must be -60 to 0 dB re the AGC's level, not %1").arg(parser.value(volume_option)), quiet);
    }

    // The spot server: refused outside what its settings take.
    if (parser.isSet(spot_server_option)) given.spots_on = true;
    if (parser.isSet(spot_port_option)) {
        bool ok = false;
        const int port = parser.value(spot_port_option).toInt(&ok);
        if (!ok || port < 1 || port > 65535)
            return usage_error(QStringLiteral("the spot server's port must be 1 to 65535, not %1").arg(parser.value(spot_port_option)), quiet);
        given.spot_port = port;
    }
    if (parser.isSet(spot_call_option)) {
        given.spot_call = kz4ap::spots::normalized_call(parser.value(spot_call_option).toStdString());
        if (const std::optional<std::string> problem = kz4ap::spots::call_problem(*given.spot_call))
            return usage_error(QStringLiteral("the spot server's call %1: %2").arg(parser.value(spot_call_option), QString::fromStdString(*problem)), quiet);
    }

    // Receiver audio: refused outside what the controls take.
    if (parser.isSet(audio_device_option)) given.rx_device = parser.value(audio_device_option).trimmed().toStdString();
    if (parser.isSet(audio_channel_option)) {
        const QString v = parser.value(audio_channel_option).toLower();
        if (v == QStringLiteral("left")) given.rx_channel = 0;
        else if (v == QStringLiteral("right")) given.rx_channel = 1;
        else if (v == QStringLiteral("both")) given.rx_channel = kz4ap::app::kAllChannels;
        else return usage_error(QStringLiteral("--audio-channel takes left, right or both, not %1").arg(v), quiet);
    }
    if (parser.isSet(passband_option))
        return usage_error(QStringLiteral("--passband-hz is no longer taken: the receiver's filter is learned from its audio (the bench "
                                          "and kz4ap-calls keep it to narrow the audio range searched)"), quiet);
    if (parser.isSet(radio_pitch_option)) {
        given.rx_pitch_hz = listen_number(radio_pitch_option, kz4ap::app::kMinRadioPitchHz, kz4ap::app::kMaxRadioPitchHz);
        if (!given.rx_pitch_hz) return usage_error(QStringLiteral("the receiver's pitch must be 100 to 3000 Hz, not %1").arg(parser.value(radio_pitch_option)), quiet);
    }
    if (parser.isSet(sideband_option)) {
        const QString v = parser.value(sideband_option).toLower();
        if (v != QStringLiteral("usb") && v != QStringLiteral("lsb")) return usage_error(QStringLiteral("--sideband takes usb or lsb, not %1").arg(v), quiet);
        given.rx_lower_sideband = v == QStringLiteral("lsb");
    }
    if (parser.isSet(dial_option)) {
        bool ok = false;
        const double khz = std::round(parser.value(dial_option).toDouble(&ok) * 1000.0) / 1000.0;
        if (!ok || !(khz == 0.0 || (khz >= kz4ap::app::kMinDialKhz && khz <= kz4ap::app::kMaxDialKhz)))
            return usage_error(QStringLiteral("the dial frequency must be 1 to 2 000 000 kHz, or 0 for unknown, not %1").arg(parser.value(dial_option)), quiet);
        given.rx_dial_khz = khz;
    }
    // Each receiver-audio input makes its own backend (sound_card_input.hpp): the system's, or with --fake-audio-input a WAV stand-in.
    kz4ap::app::AudioInputBackendFactory audio_backends = kz4ap::app::system_audio_input_backends();
    if (parser.isSet(fake_audio_option)) {
        const std::filesystem::path fake(parser.value(fake_audio_option).toStdWString());
        const double fake_speed = given.speed && std::isfinite(*given.speed) ? *given.speed : 1.0;
        try {
            kz4ap::app::WavAudioInputBackend check(fake, fake_speed);  // a file it cannot play is refused now
        } catch (const std::exception& e) {
            return usage_error(QStringLiteral("--fake-audio-input: %1").arg(QString::fromUtf8(e.what())), quiet);
        }
        audio_backends = [fake, fake_speed] {
            return std::unique_ptr<kz4ap::app::AudioInputBackend>(std::make_unique<kz4ap::app::WavAudioInputBackend>(fake, fake_speed));
        };
    }

    // The options set the start. --known-calls and --signed-only configure a call list that decoder-only mode does not have, so they
    // are refused with it, and without it they start in skimmer mode whatever was saved; a transport step (mode=skimmer, then
    // known=PATH, list=signed) sets them later. --calls is an output, written at the end as the list then stands: the header alone if the
    // run ends in decoder-only mode.
    const bool decoder_only = parser.isSet(decoder_only_option);
    if (decoder_only && (parser.isSet(known_calls_option) || parser.isSet(signed_only_option) || parser.isSet(strictness_option)))
        return usage_error(QStringLiteral("--decoder-only runs no call search: it takes no --known-calls, --signed-only or --strictness"), quiet);
    if (decoder_only) given.decoder_only = true;
    if (parser.isSet(known_calls_option) || parser.isSet(signed_only_option) || parser.isSet(strictness_option)) given.decoder_only = false;
    if (parser.isSet(signed_only_option)) given.signed_only = true;
    if (parser.isSet(strictness_option)) {
        // Refused off the box's steps, as the radio's boxes refuse what they do not take.
        bool ok = false;
        const double points = parser.value(strictness_option).toDouble(&ok);
        if (!ok || kz4ap::callsign::sanitized_strictness(points) != points)
            return usage_error(QStringLiteral("the strictness must be 1.5 to 5 points in steps of 0.5, not %1").arg(parser.value(strictness_option)), quiet);
        given.strictness = points;
    }

    kz4ap::app::Startup startup;
    if (parser.isSet(known_calls_option)) {
        try {
            const QString path = parser.value(known_calls_option);
            startup.given_known = kz4ap::app::read_known_calls(path);
            // As given: it is saved only if the user changes the list during the run, and then as the new one.
            given.known = kz4ap::app::KnownChoice{kz4ap::app::KnownKind::File, path.toStdString()};
            std::fprintf(stderr, "kz4ap-skimmer: known-call list: %zu calls from %s\n", startup.given_known->size(),
                         QDir::toNativeSeparators(path).toLocal8Bit().constData());
        } catch (const std::exception& e) {
            return usage_error(QString::fromUtf8(e.what()), quiet);
        }
    }

    // Where the settings are kept: none with --no-settings, and none by default in a run without an operator or offscreen, so that
    // scripted runs start from the program's defaults whatever the user has saved; --settings names a file for any run.
    const bool unattended = quiet || QGuiApplication::platformName() == QStringLiteral("offscreen");
    if (parser.isSet(no_settings_option) && parser.isSet(settings_option))
        return usage_error(QStringLiteral("--no-settings and --settings exclude each other"), quiet);
    QString settings_path;
    if (parser.isSet(settings_option)) {
        settings_path = QFileInfo(parser.value(settings_option)).absoluteFilePath();
    } else if (!parser.isSet(no_settings_option) && !unattended) {
        settings_path = kz4ap::app::user_settings_path();
    }
    startup.store = kz4ap::app::SettingsStore(settings_path);
    startup.saved = startup.store.read_choices();
    startup.given = given;
    startup.start = kz4ap::app::start_choices(startup.saved, given);
    if (startup.start.listen_width_hz > kz4ap::LiveListener::max_bandwidth_hz(startup.start.listen_pitch_hz))
        return usage_error(QStringLiteral("the listening filter's width, %1 Hz, is more than 2.5 times the pitch, %2 Hz")
                               .arg(startup.start.listen_width_hz)
                               .arg(startup.start.listen_pitch_hz),
                           quiet);

    if (parser.isSet(plain_option)) {
        if (parser.isSet(radio_option)) return usage_error(QStringLiteral("--plain runs on receiver audio, not the SDR: it takes no --radio"), quiet);
        kz4ap::app::PlainAutomation plain_automation;
        plain_automation.screenshot_path = automation.screenshot_path;
        plain_automation.screenshot_at_s = automation.screenshot_at_s;
        plain_automation.report_path = automation.report_path;
        plain_automation.quit_at_end = automation.quit_at_end;
        plain_automation.quit_at_s = automation.quit_at_s;
        // At 1x unless --speed is given, as the skimmer's Plain decoder... button opens it: not the skimmer's saved Speed.
        plain_automation.speed = given.speed.value_or(1.0);
        plain_automation.turnovers = !parser.isSet(no_turnover_option);
        plain_automation.word_spaces = !parser.isSet(no_word_spaces_option);
        plain_automation.listen_wav_path = automation.listen_wav_path;
        kz4ap::app::PlainWindow plain(decoder, threads, plain_automation, std::move(startup), audio_backends);
        plain.show();
        if (!parser.positionalArguments().isEmpty()) {
            plain.open_file(parser.positionalArguments().front());
        } else if (parser.isSet(sound_card_option)) {
            plain.start_sound_card();
        }
        return QApplication::exec();
    }

    // The skimmer's window runs one stream at a time, so it cannot start both. (Receiver audio can run beside the SDR in a plain
    // decoder's window: its Plain decoder... button, or a second copy of the program with --plain --sound-card.)
    if (parser.isSet(radio_option) && parser.isSet(sound_card_option))
        return usage_error(QStringLiteral("--radio and --sound-card exclude each other: the skimmer's window runs one input at a time "
                                          "(receiver audio beside the SDR: a plain decoder's window, --plain --sound-card)"),
                           quiet);
    kz4ap::app::MainWindow window(decoder, threads, automation, std::move(startup), audio_backends);
    window.show();
    if (parser.isSet(sound_card_option)) {
        window.start_receiver_audio();
    } else if (parser.isSet(radio_option)) {
        window.start_radio();
    } else if (!parser.positionalArguments().isEmpty()) {
        window.open_recording(parser.positionalArguments().front());
    }
    return QApplication::exec();
}
