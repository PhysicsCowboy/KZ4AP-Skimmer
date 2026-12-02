// The plain decoder: a small window of its own that decodes one to three signals of a receiver's audio, live from a sound card or from
// a WAV file, with no call list (the owner, 2026-11-19: "far more spartan and would focus only on decoding one or a very small number
// of signals"). Under the receiver-audio controls, a short waterfall of the receiver's passband, where a click picks a signal; under it
// the text panes. The first pane, on automatic, follows the signal nearest the receiver's CW pitch, as a receiver's own decoder does.
// The rules are core/plain_decoder.hpp; docs/user-guide.md, "The plain decoder". A WAV file being decoded can be heard (Listen: the
// receiver's audio as recorded, or the followed signal through the skimmer's Listen chain), paused, and replayed 10 s back.
#pragma once

#include "app_settings.hpp"
#include "audio_output.hpp"
#include "delivery_watch.hpp"
#include "display_feed.hpp"
#include "listen_feed.hpp"
#include "main_window.hpp"
#include "plain_decoder.hpp"
#include "receiver_audio_bar.hpp"
#include "settings_store.hpp"
#include "signal_follow.hpp"
#include "sound_card_input.hpp"
#include "track_table.hpp"
#include "wav_recorder.hpp"
#include "waterfall_widget.hpp"

#include "kz4ap/stream_runner.hpp"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QString>

#include <array>
#include <memory>
#include <optional>
#include <string>

class QCheckBox;
class QComboBox;
class QFrame;
class QLabel;
class QPlainTextEdit;
class QRadioButton;
class QSlider;
class QSpinBox;
class QTimer;

namespace kz4ap::app {

// For runs without an operator: a picture at a stream time, a report (every row's text, the panes', the CPU), quitting at the end.
struct PlainAutomation {
    QString screenshot_path;
    double screenshot_at_s = 1e300;  // stream time, s (default: the end)
    QString report_path;
    bool quit_at_end = false;
    std::optional<double> quit_at_s;  // stream time, s
    double speed = 1.0;               // a file's: stream s per s of wall clock (kAsFastAsPossible for no pacing)
    // The automatic pane's turnovers (turnover_pick, follow_on); false (--no-turnover, for measurements) leaves the pane as before
    // rx-audio-2: a new signal starts it afresh.
    bool turnovers = true;
    // The segmental decoder's word spaces read again (SegmentalConfig::word_space); false (--no-word-spaces, for measurements) sends
    // the search's spaces, as before word-gap-2.
    bool word_spaces = true;
    // Listening goes to this WAV file instead of the sound device (--listen-wav; tests): no device is opened.
    QString listen_wav_path;
    bool active() const { return !screenshot_path.isEmpty() || !report_path.isEmpty() || quit_at_end || quit_at_s; }
};

class PlainWindow : public QMainWindow {
    Q_OBJECT

public:
    // decoder_name: front_end_from_name's (checked by the caller); threads: EngineConfig::worker_threads. startup.start's receiver-audio
    // choices set the controls; with startup.store enabled they are saved when the window closes (the run started as --plain).
    // backends: makes this window's sound-card backends, its own (sound_card_input.hpp).
    PlainWindow(std::string decoder_name, int threads, PlainAutomation automation, Startup startup, AudioInputBackendFactory backends);
    ~PlainWindow() override;

    // A WAV file of receiver audio (its channel as the Channel box says; Both reads the left one, and a file of one channel that one,
    // the status line saying so). False, having said why, if it cannot.
    bool open_file(const QString& path);
    // The sound device the controls name. False, having said why, if it cannot (no device of that name, none of its formats taken, a
    // tuning refused).
    bool start_sound_card();
    bool sound_card_running() const { return live_; }
    // The status line as shown now (refreshed about once a second).
    QString status_text() const;

    // Record receiver audio: the sound card's audio as it delivers it (mono, its own rate), to a 16-bit WAV file at `path`, until
    // stop_recording or the receiver audio stops (core/wav_recorder.hpp). Refused, saying so on the recording's line, while no receiver
    // audio runs from the sound card (a WAV file playing is not recorded: it is a recording already). False if refused or the file
    // cannot be made.
    bool start_recording(const QString& path);
    void stop_recording();
    bool recording() const { return recorder_.is_open(); }
    // The recording's line as shown now: the file's path and the audio's length, s.
    QString recording_text() const;

    // Listening to a WAV file as it is decoded (docs/user-guide.md, "The plain decoder"). Not for the sound card: the operator hears
    // his radio. The output (the default sound device, or automation's listen_wav_path) is open only while Listen is ticked and a
    // file plays. The file is heard at 1x only: at another speed (--speed; 1x unless it is given) listening is refused, silent
    // and saying so.
    void set_listening(bool on);
    bool listening() const;
    // What is heard: the file's audio as recorded (the default) or the first pane's signal through the Listen chain.
    void set_listen_source(ListenSource source);
    ListenSource listen_source() const;
    // The shown choice's volume: dB re the recording's level (receiver audio), or dB re the AGC's level (the followed signal).
    void set_listen_volume_db(double volume_db);
    // Pause and Resume: the file's reading stops and goes on, and with it the decoding and the audio. False with no file playing.
    bool set_paused(bool paused);
    bool paused() const;
    // Back 10 s (kBackS): the audio from that much earlier is heard again; the decoding waits until the reading is past where it was,
    // so the text shown is not decoded again. Only while listening to a file that has not ended. The stream moved back, s; 0 if
    // refused.
    static constexpr double kBackS = 10.0;
    double back();
    // How far the audio is behind the decoding after a Back, s of stream (0 when not replaying).
    double replay_behind_s() const;
    // The listening line as shown now, and the feed's figures.
    QString listen_text() const;
    ListenStats listen_stats() const { return listen_feed_->stats(); }
    // The stream's status now (none before a stream).
    std::optional<StreamStatus> stream_status() const;

private:
    struct Pane {
        QFrame* frame = nullptr;
        QRadioButton* pick = nullptr;  // clicks on the waterfall fill this pane
        QCheckBox* automatic = nullptr;  // the first pane's: follows the signal nearest the pitch
        QLabel* header = nullptr;
        QPlainTextEdit* text = nullptr;
        SignalFollow follow;
        QString shown;
    };

    void start_stream(std::unique_ptr<IqSource> source, const ReceiverTuning& tuning, bool live);
    void stop_all(const QString& why = {});
    void restart();
    void on_tick();
    void update_panes();
    void update_pane(Pane& pane, int index);
    void update_markers();
    void update_status(const StreamStatus& status);
    void set_pane_count(int count);
    void track_clicked(std::uint32_t id);
    void report_problem(const QString& message);
    void write_report(const StreamStatus& status);
    void run_automation(const StreamStatus& status);
    void closeEvent(QCloseEvent* event) override;
    void update_recording_label();
    double pitch_engine_hz() const;
    void build_listen_controls();
    // The controls to the feed (on, source, pitch, width, volumes); the volume slider's range and label for the source shown.
    void listen_settings_changed();
    void show_listen_source();
    // Each tick: the output opened or closed as listening and the file require, the feed's realtime and target.
    void update_listen();
    void update_listen_status();
    void close_output();
    PlaybackControl* playback() const;

    std::string decoder_name_;
    int threads_;
    PlainAutomation automation_;
    Startup startup_;
    AudioInputBackendFactory backends_;
    DeliveryWatch delivery_;  // the sound card's deliveries, as the radio's (core/delivery_watch.hpp)
    QElapsedTimer clock_;     // a steady clock for the clock check
    DeliveryClock delivery_clock_;  // gaps in the deliveries and the card's rate (core/receiver_audio.hpp)
    double buffer_s_ = 0.0;   // the sound card's own buffer as granted, s
    QString channel_note_;    // a file's channel, when it is not the one the Channel box names
    std::unique_ptr<SoundCardInput> input_;
    std::shared_ptr<AudioCapture> capture_;
    QString device_;      // the device's name and format while it runs
    QString file_;        // the WAV file playing, if one is
    QString problem_;
    bool live_ = false;   // the sound card runs
    bool ended_ = false;
    bool saved_ = false;
    bool screenshot_done_ = false, report_done_ = false;
    ReceiverTuning tuning_;  // the stream's
    PassbandView view_;
    std::unique_ptr<DisplayFeed> feed_;
    std::unique_ptr<StreamRunner> runner_;  // destroyed before the feed (declared after it)
    TrackTable table_;
    std::array<Pane, kMaxPlainPanes> panes_;
    int pane_count_ = 1;
    std::uint64_t ticks_ = 0;

    ReceiverAudioBar* bar_ = nullptr;
    WaterfallWidget* waterfall_ = nullptr;
    QComboBox* count_box_ = nullptr;
    QLabel* stream_label_ = nullptr;
    QLabel* cpu_label_ = nullptr;
    QAction* record_ = nullptr;
    QLabel* record_label_ = nullptr;
    MonoWavRecorder recorder_;
    QString record_error_;  // why the recording stopped by itself (a failed write), if it did
    QString record_path_;
    QTimer* timer_ = nullptr;

    // Listening. The feed outlives every stream (a file's runner holds it as its tap); the output exists only while it plays.
    std::shared_ptr<ListenFeed> listen_feed_ = std::make_shared<ListenFeed>();
    std::unique_ptr<AudioOutput> audio_;
    QString listen_output_;   // the device's description or the file's path, once started
    QString listen_problem_;  // why listening last stopped by itself
    bool listen_new_signal_ = true;
    std::optional<std::uint32_t> listen_row_;  // the first pane's row last given to the feed
    QElapsedTimer listen_tail_;  // since the file ended, while its faded tail plays (ListenFeed::finish)
    qint64 listen_tail_ms_ = 0;  // how long the output stays open for it, ms
    double receiver_volume_db_ = 0.0;  // dB re the recording's level
    double followed_volume_db_ = -10.0;  // dB re the AGC's level
    QCheckBox* listen_box_ = nullptr;
    QComboBox* listen_source_box_ = nullptr;
    QSlider* volume_slider_ = nullptr;
    QLabel* volume_label_ = nullptr;
    QSpinBox* pitch_box_ = nullptr;
    QSpinBox* width_box_ = nullptr;
    QAction* pitch_action_ = nullptr;  // the pitch and filter's toolbar items: shown for the followed signal only
    QAction* width_action_ = nullptr;
    QAction* pause_ = nullptr;
    QAction* back_ = nullptr;
    QLabel* listen_label_ = nullptr;
    // The text's lag behind the audio heard, the first pane (--report: text_lag_*).
    TextLagMeter text_lag_;
};

}  // namespace kz4ap::app
