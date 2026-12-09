// The main window: the transport, the radio's controls, the waterfall, the one-signal pane, the track and call lists and the status
// bar, around one stream at a time. start_stream takes any IqSource: a recording, or the live radio.
#pragma once

#include "audio_output.hpp"
#include "cpu_meter.hpp"
#include "listen_feed.hpp"
#include "delivery_watch.hpp"
#include "display_feed.hpp"
#include "call_list_model.hpp"
#include "known_call_downloader.hpp"
#include "plain_decoder.hpp"
#include "receiver_audio_bar.hpp"
#include "settings_store.hpp"
#include "signal_follow.hpp"
#include "sound_card_input.hpp"
#include "spot_server.hpp"
#include "track_list_model.hpp"
#include "waterfall_widget.hpp"

#include "kz4ap/iq_source.hpp"
#include "kz4ap/sdrplay_source.hpp"
#include "kz4ap/stream_runner.hpp"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QAction;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QSlider;
class QSpinBox;
class QSplitter;
class QTableView;
class QTimer;

namespace kz4ap::app {

class PlainWindow;

// For runs without an operator (--screenshot, --report, --quit-at-end, --transport): what to do at which point of the
// stream. The transport steps press the same controls an operator does, and the report logs where the stream stood.
struct TransportStep {
    double at_wall_s = 0;  // s of wall clock since the first stream started
    // pause, play, restart, quit, speed=X (X as the speed box offers it: 1, 2, 5, 10 or max), seek=S (s into the recording),
    // radio (starts it at the controls' settings), radiostop, serial=SERIAL (the radio's serial number), center=KHZ, rate=HZ,
    // gain=DB,STATE, record=PATH, stoprecord, shot=PATH (a picture of the window now), mode=decoder or mode=skimmer, list=all or
    // list=signed, known=PATH (a known-call list), noknown, download (presses Download MASTER.SCP), follow=KHZ (the one-signal pane
    // follows the track nearest that frequency, as a click on a call there does: kHz as the track list shows it), click=KHZ (a click
    // in the waterfall's picture at that frequency: a marker within the click's reach, else the pane waits there), listen=on or
    // listen=off (the Listen box), pitch=HZ, width=HZ, volume=DB (the listening controls), audio and audiostop (start and stop receiver
    // audio from the sound device the controls name)
    QString action;
};

struct Automation {
    std::vector<TransportStep> transport;  // in order of at_wall_s
    QString screenshot_path;
    double screenshot_at_s = 0;  // stream time, s
    QString report_path;
    QString decoded_path;  // the tracks' text, as kz4ap-bench --score-decoded reads it
    QString calls_path;    // the call list, as training/kz4ap_proto/calls_score.py reads it
    bool quit_at_end = false;
    std::optional<double> quit_at_s;  // stream time, s
    // A recording's center frequency, Hz, overriding its header's and its file name's (--center-khz with a recording).
    std::optional<double> recording_center_hz;
    // A recording's spectrum is mirrored (--mirror; RecordingOptions::mirror).
    bool mirror = false;
    // Listening goes to this WAV file instead of the sound device (--listen-wav): no device is opened.
    QString listen_wav_path;
    // The radio: fill the skips its sample numbers show with zeros (--radio-fill-gaps; SdrplaySettings::fill_gaps, off by default), and
    // trace its API's callbacks to this CSV (--radio-trace; RadioTrace). Diagnostics, not saved between runs.
    bool radio_fill_gaps = false;
    QString radio_trace_path;
    bool active() const {
        return !screenshot_path.isEmpty() || !report_path.isEmpty() || !decoded_path.isEmpty() || !calls_path.isEmpty() || quit_at_end || quit_at_s ||
               !transport.empty();
    }
};

// The run's start: the choices the controls take first, where they came from, and where they are kept (README, "Settings kept
// between runs"; core/app_settings.hpp). Decoder-only mode (decoder_only) is the plain CW decoder: no call stage, call list or
// known-call list (the owner's ruling, 2026-11-18). The list shows only the calls that signed with signed_only (callsign::is_signed).
// The radio's serial number (SdrplaySettings::serial): none opens none.
struct Startup {
    SettingsStore store;  // disabled: nothing read, nothing written
    UserChoices saved;    // what the store held at the start
    GivenChoices given;   // what the command line gave
    UserChoices start;    // the run's first choices: start_choices(saved, given)
    // The known-call list --known-calls read (main.cpp), or null: then the window reads start.known's from disk itself.
    std::shared_ptr<const callsign::KnownCalls> given_known;
    // Tests only (SpotServer::Options::loopback_only_for_tests): the window's spot server on this computer's loopback, never every
    // interface. Nothing in main.cpp, the settings or the controls sets it.
    bool spot_loopback_only_for_tests = false;
};

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    // decoder_name: front_end_from_name's names; the caller has checked it. threads: EngineConfig::worker_threads. The speed (stream
    // seconds per second of wall clock, kAsFastAsPossible for no pacing), the radio's controls and the call stage's mode, filter and
    // known-call list come from startup.start.
    // audio_backends: makes receiver audio's backends, one for each input and each listing (system_audio_input_backends, or WAV stand-ins).
    MainWindow(std::string decoder_name, int threads, Automation automation, Startup startup, AudioInputBackendFactory audio_backends);

    // How the radio is made from the controls' settings: SdrplaySource unless replaced (tests give a stand-in, so that no test opens the
    // SDRplay API).
    using RadioFactory = std::function<std::unique_ptr<IqSource>(const SdrplaySettings&)>;
    void set_radio_factory(RadioFactory factory) { radio_factory_ = std::move(factory); }
    bool radio_running() const { return radio_on_; }
    bool receiver_audio_running() const { return rx_on_; }
    const SpotServer& spot_server() const { return *spot_server_; }
    // The receiver-audio line as shown now (refreshed about once a second).
    QString receiver_audio_status() const;
    // The radio's line beside its buttons as shown now (gain, overload, gaps, the recording).
    QString radio_status_text() const;
    // Opens a plain decoder's window, closed with this one (the Plain decoder... button).
    PlainWindow* open_plain_window();
    ~MainWindow() override;

    // Opens the recording and starts it, start_s into it. False (having told the operator) if it cannot be opened.
    bool open_recording(const QString& path, double start_s = 0.0);
    // Starts the radio at the controls' settings, in place of whatever this window runs (receiver audio too). False (having told the
    // operator) if it cannot start.
    bool start_radio();
    // Starts receiver audio from the sound device and channel the controls name, with the receiver's tuning they set, in place of
    // whatever this window runs (the radio too). False (having told the operator) if it cannot: no device of that name, none of its
    // formats taken, a tuning refused. What other windows run is no reason.
    bool start_receiver_audio();
    // Stops receiver audio (the operator's Stop; why, if given, stays in its status line).
    void stop_receiver_audio(const QString& why = {});
    // Runs the pipeline over the source, replacing any stream running. tuning: the source is receiver audio from a receiver so set
    // (the engine's passband from it).
    void start_stream(std::unique_ptr<IqSource> source, std::optional<ReceiverTuning> tuning = std::nullopt);

private:
    void build_transport();
    void build_scale_controls();
    void build_radio_controls();
    void build_call_controls();
    // Listening to the followed signal (core/listen_feed.hpp, audio_output.hpp): the toolbar, on or off (the output opened only when
    // on), the controls' values to the feed, the followed signal to the feed, and the line that says how it goes.
    void build_listen_controls();
    void set_listening(bool on);
    void listen_settings_changed();
    void update_listen_target();
    void update_listen_status();
    // The spot server (spot_server.hpp): the toolbar, on or off (it needs the skimmer's call: off asks for it), its settings' dialog,
    // the spots due from the call list to its clients, and the line that says how it goes.
    void build_spot_controls();
    // ask: with no call set, ask for one (the box ticked by the user; never in a run without an operator).
    void set_spot_server(bool on, bool ask = false);
    void edit_spot_settings();
    void publish_spots(double stream_s);
    void update_spot_status();
    void build_status_bar();
    void update_rx_status();
    // Decoder-only mode on or off: the stage goes or comes (a new one, reading the tracks born from then on), with its controls and list.
    void set_decoder_only(bool on);
    void set_signed_only(bool on);
    void set_strictness(double points);
    // A known-call list from a file, or the reason it was refused (also in the controls' status). False if refused, as in decoder-only mode.
    bool load_known_calls(const QString& path, const QString& how);
    // kind: where the list came from, for the settings (KnownKind::None with a null list).
    void set_known_calls(std::shared_ptr<const callsign::KnownCalls> known, const QString& path, const QString& status,
                         KnownKind kind = KnownKind::File);
    // The saved known-call list, read from disk (never the network); one that is gone or refused gives none, said in the status.
    void restore_known_calls_from(const KnownChoice& choice);
    // The window's layout and the choices as they are now; written when the program quits (save_settings), if the store is enabled.
    void restore_layout();
    UserChoices choices_now() const;
    void save_settings();
    // The button: asks supercheckpartial.com for its list of files, then for MASTER.SCP (KnownCallDownloader). Refused in decoder-only mode.
    void download_known_calls();
    void show_known_status(const QString& text, bool problem);
    void report_failure(const QString& message);
    void update_radio_controls();
    void update_radio_status(const StreamStatus& status);
    void update_position(const StreamStatus& status);
    void toggle_recording();
    void begin_recording(const QString& path);
    // The stream's start, once its source knows it (a live radio: after its first block).
    void take_stream_start();
    void write_decoded(double stream_s);
    void write_calls();
    void on_tick();
    void update_markers();
    // The calls written on the waterfall: the list's calls heard at their own frequency lately, the latest first (none in
    // decoder-only mode). now_s: the stream's clock, s.
    void update_call_labels(double now_s);
    void update_status(const StreamStatus& status);
    void update_transport();
    void set_speed_from_combo();
    void stop_stream();
    // The operator asked for the radio to stop.
    void radio_stopped();
    // A message that stays in the radio's status until the next try at the same thing (message: empty when that went well).
    void set_recording_problem(const QString& message);
    // Whether what is about to end a recording may do so; true at once when none is running. Asks the operator.
    bool may_end_recording(const QString& what);
    void closeEvent(QCloseEvent* event) override;
    void write_report(const StreamStatus& status);
    void stop_radio_for_report();
    void run_automation(const StreamStatus& status);
    void run_transport_steps(const StreamStatus& status);
    // The pane's signal looked up again, then the track list told what changed.
    void refresh_track_views();
    void selection_changed();
    void restore_selection();
    // The one-signal pane: follow the row holding this track (a click on the waterfall, the track list or the call list), and show it.
    void follow_track(std::uint32_t id);
    // The listed row nearest to this frequency, Hz from the span's center, within TrackTable::kSamePlaceHz (a call's or a script's);
    // what = what is followed, for the status bar's message when none is that near.
    void follow_frequency(double freq_hz, const QString& what);
    // A click on the waterfall's picture near no marker: the pane waits at this frequency, Hz from the span's center, for the first
    // live row listed within reach_hz of it (SignalFollow::wait_at; the click's reach, at least TrackTable::kSamePlaceHz), and the
    // waterfall marks it.
    void wait_for_signal(double freq_hz, double reach_hz);
    // The stream has ended (a recording's end, the radio or receiver audio stopped): a wait ends.
    void end_wait();
    // After the pane took another signal or began to wait: its text, the sound, the list's selection and the markers.
    void show_new_follow();
    // What the pane and the sound are on: the followed signal's frequency, else the one waited at, Hz from the span's center.
    std::optional<double> pane_target_hz() const;
    // A frequency (Hz from the span's center) as the pane shows it: kHz, or kHz from the center with no center known.
    QString pane_frequency(double freq_hz) const;
    QWidget* build_pane();
    void update_pane();

    std::string decoder_name_;
    double speed_;
    int threads_;
    Automation automation_;
    Startup startup_;
    bool settings_saved_ = false;
    // A saved known-call list not read yet: the run started in decoder-only mode, which has none; it is read on going to skimmer mode.
    std::optional<KnownChoice> pending_known_;
    // A saved known-call list that was gone or refused at the start: saved again as it was until the user picks another (or none).
    std::optional<KnownChoice> missing_known_;
    KnownKind known_kind_ = KnownKind::None;
    QString recording_folder_;  // where the Open and Record dialogs start; empty for their defaults
    bool screenshot_done_ = false;
    bool report_done_ = false;
    QElapsedTimer automation_clock_;
    std::size_t next_transport_step_ = 0;
    QStringList transport_log_;

    // Destroyed in reverse: the runner, whose thread feeds the feed, goes first.
    std::unique_ptr<DisplayFeed> feed_;
    std::unique_ptr<StreamRunner> runner_;
    CpuMeter meter_;
    QString current_path_;
    std::string source_name_;
    std::optional<double> total_s_;  // the recording's whole length, s; none for a live source
    double origin_s_ = 0.0;          // where this stream began in the recording, s
    std::optional<std::int64_t> stream_start_unix_ms_;  // the stream's first sample, ms since 1970 UTC, when known
    std::optional<double> stream_center_hz_;            // the stream's center frequency, Hz, when known
    QString center_origin_;  // where a recording's center frequency came from, for the report
    QString input_note_;     // a recording's file rate, resampling and mirroring, for the report
    bool stream_ended_ = false;
    bool radio_on_ = false;
    RecordingStatus last_recording_;
    DeliveryWatch delivery_;
    QString recording_problem_;  // why the last recording did not start
    QString gain_problem_;       // why the last gain was refused
    std::uint64_t ticks_ = 0;
    std::uint64_t rows_dropped_ = 0;
    std::size_t most_live_ = 0;  // the most live tracks so far
    // The one-signal pane: the signal it follows (core/signal_follow.hpp), its header and its text, and the text it last showed.
    SignalFollow follow_;
    QLabel* pane_label_ = nullptr;
    QPlainTextEdit* pane_text_ = nullptr;
    QString pane_shown_;

    WaterfallWidget* waterfall_ = nullptr;
    QSplitter* main_splitter_ = nullptr;   // the waterfall above, the lists below
    QSplitter* lists_splitter_ = nullptr;  // the track list, the call list
    TrackListModel* model_ = nullptr;
    CallListModel* calls_ = nullptr;
    QTableView* calls_view_ = nullptr;
    bool decoder_only_ = false;
    std::shared_ptr<const callsign::KnownCalls> known_calls_;
    QString known_path_;
    QString known_status_;  // what the controls say of the list: its size and origin, or why the last try failed
    double call_stage_cpu_s_ = 0.0;  // s: the GUI thread's CPU inside the call stage and its list's model, this stream
    KnownCallDownloader* downloader_ = nullptr;  // made on the first download, never before
    QComboBox* mode_box_ = nullptr;
    QComboBox* list_box_ = nullptr;
    QComboBox* strictness_box_ = nullptr;
    QLabel* known_label_ = nullptr;
    QAction* known_download_ = nullptr;
    std::vector<QAction*> skimmer_controls_;  // the toolbar's call controls, hidden in decoder-only mode
    QTableView* table_view_ = nullptr;
    QTimer* timer_ = nullptr;
    QAction* play_pause_ = nullptr;
    QAction* restart_ = nullptr;
    QComboBox* speed_box_ = nullptr;
    QSlider* position_slider_ = nullptr;
    QLineEdit* serial_box_ = nullptr;
    QDoubleSpinBox* center_box_ = nullptr;
    QComboBox* rate_box_ = nullptr;
    QSpinBox* if_gain_box_ = nullptr;
    QSpinBox* lna_box_ = nullptr;
    QAction* radio_action_ = nullptr;
    QAction* record_action_ = nullptr;
    QLabel* radio_label_ = nullptr;
    QCheckBox* auto_floor_ = nullptr;
    QSlider* floor_slider_ = nullptr;
    QSlider* range_slider_ = nullptr;
    QLabel* floor_label_ = nullptr;
    QLabel* range_label_ = nullptr;
    QLabel* stream_label_ = nullptr;
    QLabel* speed_label_ = nullptr;
    QLabel* tracks_label_ = nullptr;
    QLabel* calls_label_ = nullptr;
    QLabel* cpu_label_ = nullptr;
    // Listening. The feed outlives every stream (each runner holds it as its tap); the output exists only while listening is on.
    std::shared_ptr<ListenFeed> listen_feed_ = std::make_shared<ListenFeed>();
    std::unique_ptr<AudioOutput> audio_;
    QString listen_output_;   // the device's description or the file's path, once started
    QString listen_problem_;  // why listening last stopped by itself
    bool listen_new_signal_ = true;  // the next target is another station (a click, a new stream)
    QCheckBox* listen_box_ = nullptr;
    QSpinBox* pitch_box_ = nullptr;
    QSpinBox* width_box_ = nullptr;
    QSlider* volume_slider_ = nullptr;
    QLabel* volume_label_ = nullptr;
    QLabel* listen_label_ = nullptr;
    // The spot server. The server and its clients outlive every stream; each stream has its own spot source, fed what the call stage is.
    // Receiver audio: the controls, the devices' backend, the input (made on the first start), and the stream's tuning.
    ReceiverAudioBar* rx_bar_ = nullptr;
    AudioInputBackendFactory audio_backends_;
    RadioFactory radio_factory_;
    std::vector<QPointer<QWidget>> plain_windows_;  // the plain decoders this window opened
    std::unique_ptr<SoundCardInput> sound_input_;
    std::shared_ptr<AudioCapture> rx_capture_;
    double rx_buffer_s_ = 0.0;  // the sound card's own buffer as granted, s
    QElapsedTimer rx_clock_;     // a steady clock for the clock check
    DeliveryClock rx_delivery_clock_;
    std::optional<ReceiverTuning> stream_tuning_;
    // Receiver audio's waterfall: the passband's part of the span, in the engine's order (RF rising to the right); none for I/Q.
    std::optional<PassbandView> rx_view_;
    double waterfall_hz(double freq_hz) const { return rx_view_ ? rx_view_->widget_hz(freq_hz) : freq_hz; }
    // The engine frequency (Hz from the span's center) a waterfall frequency stands for: waterfall_hz's inverse.
    double engine_hz_of(double waterfall_freq_hz) const { return rx_view_ ? rx_view_->engine_hz(waterfall_freq_hz) : waterfall_freq_hz; }
    bool rx_on_ = false;
    QString rx_device_;    // the device's name and format, while it runs
    QString rx_problem_;   // why receiver audio last stopped by itself or did not start
    SpotServer* spot_server_ = nullptr;
    std::unique_ptr<spots::SpotSource> spot_source_;
    int spot_port_ = 7300;
    std::string spot_call_;
    bool spot_cq_only_ = false;
    QString spot_problem_;  // why the server last failed to start
    QCheckBox* spots_box_ = nullptr;
    QLabel* spots_label_ = nullptr;
};

}  // namespace kz4ap::app
