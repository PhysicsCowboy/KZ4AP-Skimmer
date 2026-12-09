#include "main_window.hpp"

#include "decoded_file.hpp"
#include "kz4ap/cpu_time.hpp"
#include "kz4ap/decoder_name.hpp"
#include "kz4ap/engine.hpp"
#include "kz4ap/file_iq_source.hpp"
#include "kz4ap/receiver_audio_source.hpp"
#include "kz4ap/sdrplay_source.hpp"
#include "kz4ap/utc_time.hpp"
#include "kz4ap/wav_reader.hpp"
#include "plain_window.hpp"
#include "recording_name.hpp"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSortFilterProxyModel>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTableView>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace kz4ap::app {

namespace {

// The GUI's clock, ms: 12.5 pictures/s, each about 2 new rows at 23.4 rows/s (heuristic: a waterfall scrolls 1 pixel per 43 ms, no faster to the eye). The list changes
// at a third of that, 4.2 times/s: the decoder publishes every 0.25 s. The status bar about once a second. Each is what the GUI thread's CPU goes with.
constexpr int kTickMs = 80;
constexpr int kTextEveryTicks = 3;
constexpr int kStatusEveryTicks = 12;
// The position slider's steps across a recording.
constexpr int kPositionSteps = 1000;
// The calls written on the waterfall: those heard within kCallLabelAgeS of stream, s, and brighter within kCallLabelRecentS, about the
// picture's height at its first size (380 rows at 23.4 rows/s). Heuristics: a station that calls every half minute keeps its label.
constexpr double kCallLabelAgeS = 60.0;
constexpr double kCallLabelRecentS = 16.0;
// The report's radio_gap lines, at most; the counts go on past them. Heuristic: a page of lines.
constexpr std::size_t kMaxReportedGaps = 100;
// How long the radio's sample numbers have to earn trust (SampleNumbering::kTrustSteps) before the app says they cannot corroborate
// the clock check, s of samples received. Heuristic: a few seconds, hundreds of blocks at any rate.
constexpr double kNumbersVerdictS = 5.0;

// Whether the radio's sample numbers can corroborate the clock check: "on" once they have been trusted, "off" if they have not been
// within kNumbersVerdictS of stream (they count something else or nothing), "pending" before then.
const char* numbering_check(const RadioStatus& r, int sample_rate) {
    if (r.numbers_ever_trusted) return "on";
    return static_cast<double>(r.received) >= kNumbersVerdictS * sample_rate ? "off" : "pending";
}

}  // namespace

MainWindow::MainWindow(std::string decoder_name, int threads, Automation automation, Startup startup,
                       AudioInputBackendFactory audio_backends)
    : decoder_name_(std::move(decoder_name)),
      speed_(startup.start.speed),
      threads_(threads),
      automation_(std::move(automation)),
      startup_(std::move(startup)),
      recording_folder_(QString::fromStdString(startup_.start.recording_folder)),
      decoder_only_(startup_.start.decoder_only),
      audio_backends_(std::move(audio_backends)),
      radio_factory_([](const SdrplaySettings& s) { return std::unique_ptr<IqSource>(std::make_unique<SdrplaySource>(s)); }) {
    const UserChoices& start = startup_.start;
    setWindowTitle(tr("KZ4AP Skimmer"));
    resize(1360, 900);

    waterfall_ = new WaterfallWidget;
    model_ = new TrackListModel(this);
    table_view_ = new QTableView;
    table_view_->setModel(model_);
    table_view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_view_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_view_->setTextElideMode(Qt::ElideLeft);  // the newest text is on the right: keep it
    table_view_->setWordWrap(false);
    table_view_->verticalHeader()->hide();
    table_view_->verticalHeader()->setDefaultSectionSize(22);
    QHeaderView* header = table_view_->horizontalHeader();
    header->setSectionResizeMode(QHeaderView::Fixed);
    header->setSectionResizeMode(TrackListModel::kText, QHeaderView::Stretch);
    table_view_->setColumnWidth(TrackListModel::kTrack, 50);
    table_view_->setColumnWidth(TrackListModel::kFrequency, 115);
    table_view_->setColumnWidth(TrackListModel::kSpeed, 60);
    table_view_->setColumnWidth(TrackListModel::kLevel, 170);
    connect(table_view_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &MainWindow::selection_changed);
    connect(model_, &TrackListModel::layoutRedone, this, &MainWindow::restore_selection);

    // The call list, beside the track list: a click on a heading sorts it; the latest heard first to begin with.
    calls_ = new CallListModel(this);
    auto* sorted_calls = new QSortFilterProxyModel(this);
    sorted_calls->setSourceModel(calls_);
    sorted_calls->setSortRole(Qt::UserRole);
    sorted_calls->setDynamicSortFilter(true);
    calls_view_ = new QTableView;
    calls_view_->setModel(sorted_calls);
    calls_view_->setSortingEnabled(true);
    calls_view_->sortByColumn(CallListModel::kLastHeard, Qt::AscendingOrder);
    calls_view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    calls_view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    calls_view_->setWordWrap(false);
    calls_view_->verticalHeader()->hide();
    calls_view_->verticalHeader()->setDefaultSectionSize(22);
    calls_view_->setColumnWidth(CallListModel::kCall, 100);
    calls_view_->setColumnWidth(CallListModel::kFrequency, 115);
    calls_view_->setColumnWidth(CallListModel::kLastHeard, 75);
    calls_view_->setColumnWidth(CallListModel::kCount, 65);
    calls_view_->setColumnWidth(CallListModel::kHow, 60);
    lists_splitter_ = new QSplitter(Qt::Horizontal);
    lists_splitter_->addWidget(table_view_);
    lists_splitter_->addWidget(calls_view_);
    lists_splitter_->setStretchFactor(0, 3);
    lists_splitter_->setStretchFactor(1, 1);
    lists_splitter_->setSizes({920, 440});  // pixels

    // A click on a call follows the track nearest its frequency in the one-signal pane.
    connect(calls_view_, &QAbstractItemView::clicked, this, [this, sorted_calls](const QModelIndex& index) {
        // By the call shown on that row, looked up now: the stage's rows may have moved since the list was laid out.
        const std::optional<std::string> base = calls_->base_at(sorted_calls->mapToSource(index).row());
        if (!base) return;
        if (const std::optional<double> freq_hz = calls_->freq_of(*base)) {
            follow_frequency(*freq_hz, QString::fromStdString(*base));
        } else {
            statusBar()->showMessage(tr("%1 has just left the call list").arg(QString::fromStdString(*base)), 4000);  // ms
        }
    });
    connect(waterfall_, &WaterfallWidget::trackClicked, this, [this](std::uint32_t id) { follow_track(id); });
    // Near no marker: a station's track is listed only once its text reads as plausible, seconds after it starts; the pane waits there.
    connect(waterfall_, &WaterfallWidget::frequencyClicked, this,
            [this](double freq_hz, double reach_hz) { wait_for_signal(engine_hz_of(freq_hz), reach_hz); });

    // The waterfall, the one-signal pane under it, and the lists.
    main_splitter_ = new QSplitter(Qt::Vertical);
    main_splitter_->addWidget(waterfall_);
    main_splitter_->addWidget(build_pane());
    main_splitter_->addWidget(lists_splitter_);
    main_splitter_->setStretchFactor(0, 3);
    main_splitter_->setStretchFactor(1, 0);
    main_splitter_->setStretchFactor(2, 1);
    main_splitter_->setSizes({520, 110, 260});  // pixels; the pane has four lines of text, the list room for about nine tracks
    setCentralWidget(main_splitter_);

    build_transport();
    build_scale_controls();
    build_radio_controls();
    serial_box_->setText(QString::fromStdString(start.radio_serial));
    center_box_->setValue(start.center_khz);
    rate_box_->setCurrentIndex(std::max(0, rate_box_->findData(start.sample_rate_hz)));
    if_gain_box_->setValue(start.if_gain_reduction_db);
    lna_box_->setValue(start.lna_state);
    // Receiver audio's rows under the radio's: the sound devices listed only when the user asks, one opened only when started.
    rx_bar_ = new ReceiverAudioBar(this, [this] { return audio_backends_()->devices(); }, true);
    rx_bar_->set_choices(start);
    connect(rx_bar_, &ReceiverAudioBar::startStopPressed, this, [this] {
        if (rx_on_) {
            stop_receiver_audio();
        } else {
            start_receiver_audio();
        }
    });
    // A new sideband, pitch or dial is a new stream from the same device: the engine's search range and the stream's center (its RF)
    // are fixed for a stream.
    const auto restart_rx = [this] {
        if (rx_on_) start_receiver_audio();
    };
    connect(rx_bar_, &ReceiverAudioBar::sidebandChanged, this, restart_rx);
    connect(rx_bar_, &ReceiverAudioBar::labelsChanged, this, restart_rx);
    connect(rx_bar_, &ReceiverAudioBar::plainPressed, this, [this] { open_plain_window(); });
    // The color scale: the range, then the floor by hand if the automatic one was off.
    range_slider_->setValue(static_cast<int>(std::lround(start.range_db)));
    floor_slider_->setValue(static_cast<int>(std::lround(start.floor_dbfs)));
    auto_floor_->setChecked(start.auto_floor);
    if (!start.auto_floor) {
        waterfall_->set_floor_dbfs(start.floor_dbfs);
        floor_label_->setText(tr("Floor %1 dBFS").arg(start.floor_dbfs, 0, 'f', 0));
    }
    build_call_controls();
    build_listen_controls();
    pitch_box_->setValue(static_cast<int>(std::lround(start.listen_pitch_hz)));
    width_box_->setValue(static_cast<int>(std::lround(start.listen_width_hz)));
    volume_slider_->setValue(static_cast<int>(std::lround(start.listen_volume_db)));
    build_spot_controls();
    spot_port_ = start.spot_port;
    spot_call_ = start.spot_call;
    spot_cq_only_ = start.spot_cq_only;
    build_status_bar();
    update_transport();
    update_radio_controls();
    // The call controls' first values. A list given on the command line has been read already (main.cpp); a saved one is read here,
    // from disk only, unless the run starts in decoder-only mode, which has none: then on going to skimmer mode.
    if (startup_.given_known) {
        const QString path = QString::fromStdString(start.known.path);
        set_known_calls(startup_.given_known, path, tr("%1 calls from %2").arg(startup_.given_known->size()).arg(QFileInfo(path).fileName()));
    } else if (start.known.kind != KnownKind::None && !decoder_only_) {
        restore_known_calls_from(start.known);
    } else {
        set_known_calls(nullptr, {}, {}, KnownKind::None);
        if (start.known.kind != KnownKind::None) pending_known_ = start.known;
    }
    list_box_->setCurrentIndex(start.signed_only ? 1 : 0);
    set_signed_only(start.signed_only);
    set_strictness(start.strictness);
    mode_box_->setCurrentIndex(decoder_only_ ? 1 : 0);
    set_decoder_only(decoder_only_);
    restore_layout();
    // Listening last: the sound device (or --listen-wav's file) is opened here only if the run starts with listening on.
    set_listening(start.listen_on);
    set_spot_server(start.spots_on);
    // On quit, however it comes: the window closed, or a script's quit.
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { save_settings(); });

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &MainWindow::on_tick);
    timer_->start(kTickMs);
    automation_clock_.start();
}

MainWindow::~MainWindow() {
    // The server is a child, deleted after the window's members: closed now, its signal no longer heard, while they still exist.
    if (spot_server_) {
        QObject::disconnect(spot_server_, nullptr, this, nullptr);
        spot_server_->stop();
    }
    stop_stream();
}

void MainWindow::build_transport() {
    auto* bar = addToolBar(tr("Transport"));
    bar->setMovable(false);
    QAction* open = bar->addAction(style()->standardIcon(QStyle::SP_DialogOpenButton), tr("Open..."));
    open->setShortcut(QKeySequence::Open);
    connect(open, &QAction::triggered, this, [this] {
        const QString path =
            QFileDialog::getOpenFileName(this, tr("Open an I/Q recording or receiver audio"), recording_folder_,
                                         tr("Recordings: I/Q (stereo) or receiver audio (mono) (*.wav);;All files (*)"));
        if (path.isEmpty()) return;
        recording_folder_ = QFileInfo(path).absolutePath();
        if (may_end_recording(tr("Opening a recording"))) open_recording(path);
    });
    play_pause_ = bar->addAction(tr("Pause"));
    play_pause_->setShortcut(Qt::Key_Space);
    connect(play_pause_, &QAction::triggered, this, [this] {
        if (!runner_) return;
        if (PlaybackControl* playback = runner_->source().playback()) playback->set_paused(!playback->paused());
        update_transport();
    });
    restart_ = bar->addAction(tr("Restart"));
    connect(restart_, &QAction::triggered, this, [this] {
        if (!current_path_.isEmpty()) open_recording(current_path_);
    });
    bar->addSeparator();
    bar->addWidget(new QLabel(tr(" Speed: ")));
    speed_box_ = new QComboBox;
    speed_box_->addItem(tr("1x (real time)"), 1.0);
    speed_box_->addItem(tr("2x"), 2.0);
    speed_box_->addItem(tr("5x"), 5.0);
    speed_box_->addItem(tr("10x"), 10.0);
    speed_box_->addItem(tr("Max"), kAsFastAsPossible);
    int index = speed_box_->findData(speed_);
    if (index < 0) {
        speed_box_->addItem(tr("%1x").arg(speed_), speed_);
        index = speed_box_->count() - 1;
    }
    speed_box_->setCurrentIndex(index);
    connect(speed_box_, &QComboBox::currentIndexChanged, this, [this] { set_speed_from_combo(); });
    bar->addWidget(speed_box_);
    bar->addSeparator();
    bar->addWidget(new QLabel(tr(" Position: ")));
    position_slider_ = new QSlider(Qt::Horizontal);
    position_slider_->setRange(0, kPositionSteps);
    position_slider_->setFixedWidth(180);
    position_slider_->setEnabled(false);
    position_slider_->setToolTip(tr("Drag to a place in the recording: the decoders start afresh from there"));
    // A seek is a new stream from there, with new decoders: tracks start again (engine: FileIqSource's start_s).
    connect(position_slider_, &QSlider::sliderReleased, this, [this] {
        if (!current_path_.isEmpty() && total_s_)
            open_recording(current_path_, *total_s_ * position_slider_->value() / kPositionSteps);
    });
    bar->addWidget(position_slider_);
    bar->addSeparator();
}

void MainWindow::build_radio_controls() {
    addToolBarBreak();
    auto* bar = addToolBar(tr("Radio"));
    bar->setMovable(false);
    bar->addWidget(new QLabel(tr(" Radio serial: ")));
    serial_box_ = new QLineEdit;
    serial_box_->setPlaceholderText(tr("required"));
    serial_box_->setFixedWidth(110);
    serial_box_->setToolTip(tr("The SDRplay radio's serial number: only the radio with exactly this one is opened. "
                               "Start radio with none lists the radios found and opens none; so does kz4ap-skimmer --list-sdrplay."));
    bar->addWidget(serial_box_);
    bar->addWidget(new QLabel(tr("  Center: ")));
    center_box_ = new QDoubleSpinBox;
    center_box_->setDecimals(3);
    center_box_->setRange(1.0, 2000000.0);
    center_box_->setSuffix(tr(" kHz"));
    center_box_->setKeyboardTracking(false);
    center_box_->setFixedWidth(130);
    bar->addWidget(center_box_);
    bar->addWidget(new QLabel(tr("  Rate: ")));
    rate_box_ = new QComboBox;
    for (const int rate : sdrplay_sample_rates()) rate_box_->addItem(tr("%1 kHz").arg(rate / 1000), rate);
    bar->addWidget(rate_box_);
    bar->addWidget(new QLabel(tr("  IF gain reduction: ")));
    if_gain_box_ = new QSpinBox;
    if_gain_box_->setRange(20, 59);
    if_gain_box_->setSuffix(tr(" dB"));
    if_gain_box_->setKeyboardTracking(false);
    if_gain_box_->setToolTip(tr("More reduction, less gain. AGC is off, so a level stays a level."));
    bar->addWidget(if_gain_box_);
    bar->addWidget(new QLabel(tr("  LNA state: ")));
    lna_box_ = new QSpinBox;
    lna_box_->setRange(0, 9);
    lna_box_->setKeyboardTracking(false);
    lna_box_->setToolTip(tr("0 is the most gain; each model has a table of reductions by band"));
    bar->addWidget(lna_box_);
    bar->addSeparator();
    radio_action_ = bar->addAction(tr("Start radio"));
    connect(radio_action_, &QAction::triggered, this, [this] {
        if (radio_on_) {
            radio_stopped();
        } else {
            start_radio();
        }
    });
    record_action_ = bar->addAction(tr("Record"));
    record_action_->setToolTip(tr("Save the radio's raw I/Q to a WAV recording, which this program can then play"));
    connect(record_action_, &QAction::triggered, this, [this] { toggle_recording(); });
    bar->addSeparator();
    radio_label_ = new QLabel;
    bar->addWidget(radio_label_);

    // A new center or rate is a new stream (the decoders' stations are gone anyway); the gain changes as it runs.
    const auto restart_radio = [this] {
        if (radio_on_) start_radio();
    };
    connect(center_box_, &QDoubleSpinBox::valueChanged, this, restart_radio);
    connect(rate_box_, &QComboBox::currentIndexChanged, this, restart_radio);
    const auto change_gain = [this] {
        if (!radio_on_ || !runner_ || runner_->source().radio() == nullptr) return;
        try {
            runner_->source().radio()->set_gain(if_gain_box_->value(), lna_box_->value());
            gain_problem_.clear();
        } catch (const std::exception& e) {
            // The boxes go back to what the radio has, and the reason stays on the screen until a gain is taken.
            const RadioStatus radio = runner_->source().radio()->radio_status();
            const QSignalBlocker gain_blocker(if_gain_box_);
            const QSignalBlocker lna_blocker(lna_box_);
            if_gain_box_->setValue(radio.if_gain_reduction_db);
            lna_box_->setValue(radio.lna_state);
            gain_problem_ = tr("Gain not changed: %1").arg(QString::fromStdString(e.what()));
        }
        if (runner_) update_radio_status(runner_->status());
    };
    connect(if_gain_box_, &QSpinBox::valueChanged, this, change_gain);
    connect(lna_box_, &QSpinBox::valueChanged, this, change_gain);
}

void MainWindow::build_call_controls() {
    addToolBarBreak();
    auto* bar = addToolBar(tr("Calls"));
    bar->setMovable(false);
    bar->addWidget(new QLabel(tr(" Mode: ")));
    mode_box_ = new QComboBox;
    mode_box_->addItem(tr("Skimmer (calls)"));
    mode_box_->addItem(tr("Decoder only"));
    mode_box_->setToolTip(tr("Decoder only: the waterfall and the decoded text, with no call search, call list or known-call list, "
                             "so the search costs nothing. Back to Skimmer, calls are searched in the tracks that start from then on."));
    connect(mode_box_, &QComboBox::currentIndexChanged, this, [this](int index) { set_decoder_only(index == 1); });
    bar->addWidget(mode_box_);
    // The rest only in skimmer mode.
    skimmer_controls_.push_back(bar->addSeparator());
    skimmer_controls_.push_back(bar->addWidget(new QLabel(tr(" List: "))));
    list_box_ = new QComboBox;
    list_box_->addItem(tr("All calls"));
    list_box_->addItem(tr("Signed calls only"));
    list_box_->setToolTip(tr("All calls: every call found, signed, bare or named, as CW Skimmer lists them. Signed calls only: the calls "
                             "sent at least once after DE, CQ or TEST, or before K, KN or AR."));
    connect(list_box_, &QComboBox::currentIndexChanged, this, [this](int index) { set_signed_only(index == 1); });
    skimmer_controls_.push_back(bar->addWidget(list_box_));
    skimmer_controls_.push_back(bar->addSeparator());
    skimmer_controls_.push_back(bar->addWidget(new QLabel(tr(" Strictness: "))));
    strictness_box_ = new QComboBox;
    for (double p = callsign::kStrictnessMin; p <= callsign::kStrictnessMax + 1e-9; p += callsign::kStrictnessStep) {
        const QString points = QString::number(p, 'g', 3);
        strictness_box_->addItem(p == callsign::kStrictnessDefault ? tr("%1 (default)").arg(points) : points, p);
    }
    strictness_box_->setToolTip(tr("How many times a call not on the known-call list must be heard before it is reported, in points: "
                                   "the call read as a whole word counts 1, read with a stray letter taken off or joined from letters "
                                   "sent apart less. Higher: fewer false calls, but fewer real ones, and later. Calls already reported "
                                   "stay. A call on the known-call list needs what it did (never more than one not on it)."));
    connect(strictness_box_, &QComboBox::currentIndexChanged, this,
            [this](int index) { set_strictness(strictness_box_->itemData(index).toDouble()); });
    skimmer_controls_.push_back(bar->addWidget(strictness_box_));
    skimmer_controls_.push_back(bar->addSeparator());
    skimmer_controls_.push_back(bar->addWidget(new QLabel(tr(" Known calls: "))));
    QAction* open = bar->addAction(tr("Open list..."));
    open->setToolTip(tr("Your own known-call list in MASTER.SCP's format: one call a line. The call list works without one."));
    connect(open, &QAction::triggered, this, [this] {
        const QString start = known_path_.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) : QFileInfo(known_path_).path();
        const QString path = QFileDialog::getOpenFileName(this, tr("Open a known-call list"), start,
                                                          tr("Known-call lists (*.scp *.txt);;All files (*)"));
        if (!path.isEmpty()) load_known_calls(path, tr("from"));
    });
    skimmer_controls_.push_back(open);
    known_download_ = bar->addAction(tr("Download MASTER.SCP"));
    known_download_->setToolTip(tr("Download Super Check Partial's MASTER.SCP from supercheckpartial.com and use it as the known-call list. "
                                   "The program reaches the network only when this is pressed. It sends the program's name and version, "
                                   "and no language, cookie or name of yours."));
    connect(known_download_, &QAction::triggered, this, [this] { download_known_calls(); });
    skimmer_controls_.push_back(known_download_);
    QAction* none = bar->addAction(tr("No list"));
    none->setToolTip(tr("Search calls without a known-call list"));
    connect(none, &QAction::triggered, this, [this] { set_known_calls(nullptr, {}, {}, KnownKind::None); });
    skimmer_controls_.push_back(none);
    // Last on the row, so that a long status or error never pushes the buttons out of sight; the whole of it is in the tooltip.
    known_label_ = new QLabel;
    known_label_->setTextFormat(Qt::RichText);
    skimmer_controls_.push_back(bar->addWidget(known_label_));
}

void MainWindow::build_listen_controls() {
    addToolBarBreak();
    auto* bar = addToolBar(tr("Listening"));
    bar->setMovable(false);
    listen_box_ = new QCheckBox(tr("Listen"));
    listen_box_->setToolTip(tr("Play the followed signal (click it on the waterfall, in the track list or in the call list) through the "
                               "sound card, as a CW receiver's audio: the signal at the pitch, through a CW filter, with AGC. The sound "
                               "device is opened only while this is on. A recording plays at 1x only."));
    bar->addWidget(listen_box_);
    bar->addWidget(new QLabel(tr("  Pitch: ")));
    pitch_box_ = new QSpinBox;
    pitch_box_->setRange(static_cast<int>(LiveListener::kMinPitchHz), static_cast<int>(LiveListener::kMaxPitchHz));
    pitch_box_->setSingleStep(10);
    pitch_box_->setSuffix(tr(" Hz"));
    pitch_box_->setKeyboardTracking(false);
    pitch_box_->setValue(600);
    pitch_box_->setToolTip(tr("The audio frequency the signal's carrier is heard at"));
    bar->addWidget(pitch_box_);
    bar->addWidget(new QLabel(tr("  Filter: ")));
    width_box_ = new QSpinBox;
    width_box_->setRange(static_cast<int>(LiveListener::kMinBandwidthHz), static_cast<int>(LiveListener::kMaxBandwidthHz));
    width_box_->setSingleStep(50);
    width_box_->setSuffix(tr(" Hz"));
    width_box_->setKeyboardTracking(false);
    width_box_->setValue(200);
    width_box_->setToolTip(tr("The CW filter's width, 6 dB below its passband: narrower keeps neighbors out. At most 2.5 times the pitch, "
                              "so that the band stays above 0 Hz of audio with the signal in its flat part."));
    bar->addWidget(width_box_);
    bar->addWidget(new QLabel(tr("  Volume: ")));
    volume_slider_ = new QSlider(Qt::Horizontal);
    volume_slider_->setRange(static_cast<int>(LiveListener::kMinVolumeDb), 0);
    volume_slider_->setFixedWidth(120);
    volume_slider_->setValue(-10);
    volume_slider_->setToolTip(tr("dB below the level the AGC holds signals at (half of full scale)"));
    bar->addWidget(volume_slider_);
    volume_label_ = new QLabel(tr("-10 dB re AGC"));
    volume_label_->setMinimumWidth(100);
    bar->addWidget(volume_label_);
    bar->addSeparator();
    listen_label_ = new QLabel;
    listen_label_->setTextFormat(Qt::RichText);
    bar->addWidget(listen_label_);

    connect(listen_box_, &QCheckBox::toggled, this, [this](bool on) { set_listening(on); });
    connect(pitch_box_, &QSpinBox::valueChanged, this, [this](int pitch) {
        // The widest filter for this pitch: a wider one is narrowed to it (the box's own clamp).
        width_box_->setMaximum(static_cast<int>(LiveListener::max_bandwidth_hz(pitch)));
        listen_settings_changed();
    });
    connect(width_box_, &QSpinBox::valueChanged, this, [this] { listen_settings_changed(); });
    connect(volume_slider_, &QSlider::valueChanged, this, [this](int db) {
        volume_label_->setText(tr("%1 dB re AGC").arg(db));
        listen_settings_changed();
    });
}

void MainWindow::set_listening(bool on) {
    if (on && !audio_) {
        listen_problem_.clear();
        listen_output_.clear();
        audio_ = std::make_unique<AudioOutput>(listen_feed_, automation_.listen_wav_path);
        connect(audio_.get(), &AudioOutput::started, this, [this](const QString& what, int rate, double buffer_s) {
            listen_output_ = tr("%1, %2 kHz, its buffer %3 ms").arg(what).arg(rate / 1000.0).arg(1000.0 * buffer_s, 0, 'f', 0);
            transport_log_ << QStringLiteral("listen: started: %1").arg(listen_output_);
            update_listen_status();
        });
        connect(audio_.get(), &AudioOutput::failed, this, [this](const QString& why) {
            listen_problem_ = why;
            transport_log_ << QStringLiteral("listen: failed: %1").arg(why);
            // Not inside the output's own signal: the box's toggle deletes it.
            QTimer::singleShot(0, this, [this] { listen_box_->setChecked(false); });
            update_listen_status();
        });
    } else if (!on && audio_) {
        audio_.reset();  // stops the output, the file's header written
        transport_log_ << QStringLiteral("listen: stopped");
    }
    if (listen_box_->isChecked() != on) {
        const QSignalBlocker blocker(listen_box_);
        listen_box_->setChecked(on);
    }
    listen_settings_changed();
    if (on && audio_) audio_->start();
    update_listen_status();
}

void MainWindow::listen_settings_changed() {
    ListenSettings s;
    s.on = listen_box_->isChecked() && audio_ != nullptr;
    s.pitch_hz = pitch_box_->value();
    s.width_hz = width_box_->value();
    s.volume_db = volume_slider_->value();
    listen_feed_->set_settings(s);
}

void MainWindow::update_listen_target() {
    // A recording is heard at 1x only, and not while paused; a live radio always.
    bool realtime = true;
    if (runner_) {
        if (const PlaybackControl* playback = runner_->source().playback()) realtime = playback->speed() == 1.0 && !playback->paused();
    }
    listen_feed_->set_realtime(realtime && !stream_ended_);
    // While the pane waits at a frequency the sound plays there; the row found near it is the same station (no new signal).
    if (const std::optional<double> target = pane_target_hz()) {
        listen_feed_->set_target(*target, listen_new_signal_);
        listen_new_signal_ = false;
    } else {
        listen_feed_->set_target(std::nullopt, false);
    }
}

void MainWindow::update_listen_status() {
    if (listen_label_ == nullptr) return;
    if (!listen_box_->isChecked()) {
        listen_label_->setText(listen_problem_.isEmpty() ? tr("Listening off")
                                                         : tr("<b>Listening stopped: %1</b>").arg(listen_problem_.toHtmlEscaped()));
        return;
    }
    const ListenStats s = listen_feed_->stats();
    QString state;
    bool realtime = true;
    if (runner_) {
        if (const PlaybackControl* playback = runner_->source().playback()) realtime = playback->speed() == 1.0 && !playback->paused();
    }
    if (!s.error.empty()) {
        state = tr("<b>Not playing: %1</b>").arg(QString::fromStdString(s.error).toHtmlEscaped());
    } else if (!s.output_running) {
        state = audio_ && audio_->to_file() ? tr("Opening the file...") : tr("Opening the sound device...");
    } else if (!realtime) {
        state = tr("Silent: a recording is heard at 1x only, not paused");
    } else if (!pane_target_hz()) {
        state = tr("Click a signal to hear it");
    } else if (s.out_of_band) {
        state = tr("<b>Silent: the signal's band leaves the stream's</b>");
    } else {
        state = tr("Hearing %1").arg(pane_frequency(*pane_target_hz()));
    }
    QString line = state;
    if (s.output_running && s.stream_s > 0.0) {
        line += tr("; latency about %1 ms (block %2, filters %3, buffer %4, device %5)")
                    .arg(1000.0 * s.latency_s(), 0, 'f', 0)
                    .arg(1000.0 * s.block_mean_s, 0, 'f', 0)
                    .arg(1000.0 * s.dsp_delay_s, 0, 'f', 0)
                    .arg(1000.0 * s.fill_mean_s, 0, 'f', 0)
                    .arg(1000.0 * s.device_buffer_s, 0, 'f', 0);
        if (s.underruns > 0) line += tr(", %1 gaps").arg(s.underruns);
        if (const std::optional<double> ms = s.cpu_ms_per_stream_s()) line += tr("; CPU %1 ms per s of stream").arg(*ms, 0, 'f', 2);
    }
    listen_label_->setText(line);
    listen_label_->setToolTip(listen_output_.isEmpty() ? QString() : tr("Playing to %1").arg(listen_output_));
}

void MainWindow::build_spot_controls() {
    addToolBarBreak();
    auto* bar = addToolBar(tr("Spot server"));
    bar->setMovable(false);
    spots_box_ = new QCheckBox(tr("Spot server"));
    spots_box_->setToolTip(tr("Send the call list's spots by telnet, as a DX cluster does, to logging and contest programs on this "
                              "computer or any other that can reach it: one DX line a spot, with the frequency, the call, the SNR, the "
                              "speed and CQ."));
    bar->addWidget(spots_box_);
    QAction* settings = bar->addAction(tr("Settings..."));
    settings->setToolTip(tr("Your call for the spots, the port, and which calls are spotted"));
    connect(settings, &QAction::triggered, this, [this] { edit_spot_settings(); });
    bar->addSeparator();
    // Last on the row, as the other status lines.
    spots_label_ = new QLabel;
    spots_label_->setTextFormat(Qt::RichText);
    bar->addWidget(spots_label_);
    spot_server_ = new SpotServer(this);
    connect(spot_server_, &SpotServer::clients_changed, this, [this] { update_spot_status(); });
    connect(spots_box_, &QCheckBox::toggled, this, [this](bool on) { set_spot_server(on, true); });
}

void MainWindow::set_spot_server(bool on, bool ask) {
    if (on) {
        if (spot_call_.empty() && ask && !automation_.active()) edit_spot_settings();
        // The server refuses a missing or bad call itself, and then listens on nothing: whatever listened before stops.
        SpotServer::Options options;
        options.port = static_cast<quint16>(spot_port_);
        options.loopback_only_for_tests = startup_.spot_loopback_only_for_tests;
        options.node_call = spot_call_;
        if (spot_server_->start(options)) {
            spot_problem_.clear();
            transport_log_ << QStringLiteral("spots: listening on port %1, %2").arg(spot_server_->port()).arg(spot_server_->listening_on());
        } else {
            spot_problem_ = spot_server_->error();
            on = false;
        }
        if (!spot_problem_.isEmpty()) transport_log_ << QStringLiteral("spots: not started: %1").arg(spot_problem_);
    } else if (spot_server_->listening()) {
        spot_server_->stop();
        transport_log_ << QStringLiteral("spots: stopped");
    }
    if (spots_box_->isChecked() != on) {
        const QSignalBlocker blocker(spots_box_);
        spots_box_->setChecked(on);
    }
    update_spot_status();
}

void MainWindow::edit_spot_settings() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Spot server"));
    auto* form = new QFormLayout;
    auto* call = new QLineEdit(QString::fromStdString(spot_call_));
    call->setPlaceholderText(tr("your call"));
    call->setToolTip(tr("The spots carry it as the skimmer's: DX de CALL-#"));
    auto* port = new QSpinBox;
    port->setRange(1, 65535);
    port->setValue(spot_port_);
    port->setToolTip(tr("The TCP port logging programs connect to; 7300 by default"));
    auto* cq_only = new QCheckBox(tr("Spot only calls read calling CQ"));
    cq_only->setChecked(spot_cq_only_);
    cq_only->setToolTip(tr("Off: every call the list reports, as the list shows them. On: only those read after CQ or TEST (the list's CQ)"));
    form->addRow(tr("Your call:"), call);
    form->addRow(tr("Port:"), port);
    form->addRow(cq_only);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    // A call the spots cannot carry is refused with its reason, never cut or changed; an empty one is no call (the server stops).
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, call] {
        const std::string typed = spots::normalized_call(call->text().toStdString());
        if (const std::optional<std::string> problem = spots::call_problem(typed); problem && !typed.empty()) {
            QMessageBox::warning(&dialog, tr("Spot server"), tr("%1 cannot sign the spots: %2.").arg(QString::fromStdString(typed), QString::fromStdString(*problem)));
            return;
        }
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    const std::string new_call = spots::normalized_call(call->text().toStdString());
    const bool restart = new_call != spot_call_ || port->value() != spot_port_;
    spot_call_ = new_call;
    spot_port_ = port->value();
    spot_cq_only_ = cq_only->isChecked();
    if (spot_source_) spot_source_->set_cq_only(spot_cq_only_);
    // Listening on another port or call: the clients connect again (a logging program does so by itself). No call: the server stops.
    if (spot_server_->listening() && restart) set_spot_server(true);
    update_spot_status();
}

void MainWindow::publish_spots(double stream_s) {
    callsign::CallSearch* calls = calls_->search();
    if (!calls || !spot_source_ || !spot_server_->listening() || !stream_center_hz_) return;
    take_stream_start();
    // The spots' time: the stream's own, when its start is known (a recording's header, a live radio), else the system clock.
    const std::int64_t at_ms =
        stream_start_unix_ms_ ? *stream_start_unix_ms_ + static_cast<std::int64_t>(std::llround(1000.0 * stream_s)) : system_unix_ms();
    const std::vector<spots::Spot> due = spot_source_->update(calls->calls(), stream_s, *stream_center_hz_, at_ms);
    if (!due.empty()) {
        spot_server_->publish(due);
        update_spot_status();
    }
}

void MainWindow::update_spot_status() {
    if (spots_label_ == nullptr) return;
    if (!spot_server_->listening()) {
        spots_label_->setText(spot_problem_.isEmpty() ? tr("Off") : tr("<b>Not started: %1</b>").arg(spot_problem_.toHtmlEscaped()));
        return;
    }
    const int in = spot_server_->logged_in();
    QString line = tr("Port %1, %2: %3 connected (%4 logged in), %5 spots sent")
                       .arg(spot_server_->port())
                       .arg(spot_server_->listening_on())
                       .arg(spot_server_->clients())
                       .arg(in)
                       .arg(spot_server_->spots_published());
    if (spot_server_->dropped_slow() > 0) line += tr(", %1 dropped for falling behind").arg(spot_server_->dropped_slow());
    if (!calls_->search()) {
        line += tr("; <b>no spots in decoder-only mode</b>");
    } else if (runner_ && !stream_center_hz_) {
        line += tr("; <b>no spots: the stream's center frequency is not known</b>");
    }
    spots_label_->setText(line);
}

void MainWindow::set_decoder_only(bool on) {
    decoder_only_ = on;
    for (QAction* action : skimmer_controls_) action->setVisible(!on);
    calls_view_->setVisible(!on);
    if (calls_label_) calls_label_->setVisible(!on);
    if (!on && pending_known_) {
        // The saved list of a run that started in decoder-only mode.
        const KnownChoice saved = *pending_known_;
        pending_known_.reset();
        restore_known_calls_from(saved);
    }
    if (on) {
        calls_->stop();
        waterfall_->set_call_labels({});
    } else if (calls_->search() == nullptr) {
        calls_->start(known_calls_, stream_center_hz_);
    }
    if (mode_box_->currentIndex() != (on ? 1 : 0)) {
        const QSignalBlocker blocker(mode_box_);
        mode_box_->setCurrentIndex(on ? 1 : 0);
    }
}

void MainWindow::set_signed_only(bool on) {
    calls_->set_signed_only(on);
    if (list_box_->currentIndex() != (on ? 1 : 0)) {
        const QSignalBlocker blocker(list_box_);
        list_box_->setCurrentIndex(on ? 1 : 0);
    }
}

void MainWindow::set_strictness(double points) {
    calls_->set_strictness(points);
    const int index = strictness_box_->findData(calls_->strictness());
    if (index >= 0 && strictness_box_->currentIndex() != index) {
        const QSignalBlocker blocker(strictness_box_);
        strictness_box_->setCurrentIndex(index);
    }
}

void MainWindow::show_known_status(const QString& text, bool problem) {
    known_label_->setText(problem ? QStringLiteral("<b>%1</b>").arg(text.toHtmlEscaped()) : text.toHtmlEscaped());
    known_label_->setToolTip(known_path_.isEmpty() ? text : tr("%1\nIn use: %2").arg(text, QDir::toNativeSeparators(known_path_)));
    if (problem || !text.isEmpty()) transport_log_ << QStringLiteral("known calls: %1").arg(text);
}

void MainWindow::set_known_calls(std::shared_ptr<const callsign::KnownCalls> known, const QString& path, const QString& status, KnownKind kind) {
    known_calls_ = std::move(known);
    known_path_ = known_calls_ ? path : QString();
    known_kind_ = known_calls_ ? kind : KnownKind::None;
    pending_known_.reset();  // a choice made now replaces the saved one
    missing_known_.reset();
    calls_->set_known(known_calls_);
    known_status_ = known_calls_ ? status : tr("none");
    show_known_status(known_status_, false);
}

void MainWindow::restore_known_calls_from(const KnownChoice& choice) {
    const RestoredKnown r = restore_known_calls(choice, QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    if (r.list) {
        set_known_calls(r.list, r.path, r.status, choice.kind);
    } else {
        // No list, and the reason in the controls' status: never a dialog.
        known_calls_.reset();
        known_path_.clear();
        known_kind_ = KnownKind::None;
        pending_known_.reset();
        missing_known_ = choice;  // kept as saved until the user picks another list: the drive may be back next time
        calls_->set_known(nullptr);
        known_status_ = tr("none");
        show_known_status(r.status, r.problem);
    }
    std::fprintf(stderr, "kz4ap-skimmer: saved known-call list: %s\n", r.status.toLocal8Bit().constData());
}

void MainWindow::restore_layout() {
    const SettingsStore& store = startup_.store;
    if (!store.enabled()) return;
    if (const QByteArray g = store.read_layout(QStringLiteral("geometry")); !g.isEmpty()) restoreGeometry(g);
    if (const QByteArray s = store.read_layout(QStringLiteral("main_splitter")); !s.isEmpty()) {
        const QList<int> before = main_splitter_->sizes();
        // A state saved with another number of parts, or one hiding the waterfall, is not taken.
        if (!main_splitter_->restoreState(s) || main_splitter_->sizes().value(0) == 0) main_splitter_->setSizes(before);
    }
    if (const QByteArray s = store.read_layout(QStringLiteral("lists_splitter")); !s.isEmpty()) lists_splitter_->restoreState(s);
    if (const QByteArray s = store.read_layout(QStringLiteral("track_columns")); !s.isEmpty()) table_view_->horizontalHeader()->restoreState(s);
    if (const QByteArray s = store.read_layout(QStringLiteral("call_columns")); !s.isEmpty()) {
        QHeaderView* header = calls_view_->horizontalHeader();
        header->restoreState(s);
        calls_view_->sortByColumn(header->sortIndicatorSection(), header->sortIndicatorOrder());
    }
}

UserChoices MainWindow::choices_now() const {
    UserChoices c;
    c.decoder_only = decoder_only_;
    c.signed_only = calls_->signed_only();
    c.strictness = calls_->strictness();
    if (pending_known_) {
        c.known = *pending_known_;
    } else if (missing_known_) {
        c.known = *missing_known_;
    } else if (known_kind_ == KnownKind::File) {
        // Absolute, so that a run started elsewhere finds it; the command line's own form when unchanged (choices_to_save).
        c.known = {KnownKind::File, startup_.given.known && known_path_ == QString::fromStdString(startup_.given.known->path)
                                        ? startup_.given.known->path
                                        : QFileInfo(known_path_).absoluteFilePath().toStdString()};
    } else {
        c.known = {known_kind_, {}};
    }
    c.speed = speed_box_->currentData().toDouble();
    c.radio_serial = serial_box_->text().trimmed().toStdString();
    c.center_khz = std::round(center_box_->value() * 1000.0) / 1000.0;  // to the box's 1 Hz, as main.cpp rounds --center-khz
    c.sample_rate_hz = rate_box_->currentData().toInt();
    c.if_gain_reduction_db = if_gain_box_->value();
    c.lna_state = lna_box_->value();
    c.auto_floor = auto_floor_->isChecked();
    c.floor_dbfs = floor_slider_->value();
    c.range_db = range_slider_->value();
    c.recording_folder = recording_folder_.toStdString();
    c.listen_on = listen_box_->isChecked();
    c.listen_pitch_hz = pitch_box_->value();
    c.listen_width_hz = width_box_->value();
    c.listen_volume_db = volume_slider_->value();
    c.spots_on = spots_box_->isChecked();
    c.spot_port = spot_port_;
    c.spot_call = spot_call_;
    c.spot_cq_only = spot_cq_only_;
    rx_bar_->write_choices(c);
    return c;
}

void MainWindow::save_settings() {
    const SettingsStore& store = startup_.store;
    if (settings_saved_ || !store.enabled()) return;
    settings_saved_ = true;
    store.write_choices(choices_to_save(startup_.saved, startup_.start, choices_now(), startup_.given));
    store.write_layout(QStringLiteral("geometry"), saveGeometry());
    store.write_layout(QStringLiteral("main_splitter"), main_splitter_->saveState());
    store.write_layout(QStringLiteral("lists_splitter"), lists_splitter_->saveState());
    store.write_layout(QStringLiteral("track_columns"), table_view_->horizontalHeader()->saveState());
    store.write_layout(QStringLiteral("call_columns"), calls_view_->horizontalHeader()->saveState());
}

bool MainWindow::load_known_calls(const QString& path, const QString& how) {
    if (decoder_only_) {
        show_known_status(tr("no known-call list in decoder-only mode"), true);
        return false;
    }
    try {
        std::shared_ptr<const callsign::KnownCalls> list = read_known_calls(path);
        set_known_calls(list, path, tr("%1 calls %2 %3").arg(list->size()).arg(how, QFileInfo(path).fileName()));
        return true;
    } catch (const std::exception& e) {
        show_known_status(QString::fromStdString(e.what()), true);
        return false;
    }
}

void MainWindow::download_known_calls() {
    if (decoder_only_) {
        show_known_status(tr("no download in decoder-only mode"), true);
        return;
    }
    if (downloader_ == nullptr) {
        // Made on the first press: nothing reaches the network before.
        downloader_ = new KnownCallDownloader(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation), this);
        connect(downloader_, &KnownCallDownloader::progress, this, [this](const QString& text) { show_known_status(text, false); });
        connect(downloader_, &KnownCallDownloader::failed, this, [this](const QString& message) {
            known_download_->setEnabled(true);
            // The list in use, if any, stays.
            show_known_status(tr("Download failed: %1%2").arg(message, known_calls_ ? tr("; still using %1").arg(known_status_) : QString()), true);
        });
        connect(downloader_, &KnownCallDownloader::done, this,
                [this](std::shared_ptr<const callsign::KnownCalls> list, bool fresh, qint64 bytes) {
                    known_download_->setEnabled(true);
                    const QString path = downloader_->list_path();
                    const QString when = QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyy-MM-dd HH:mm 'UTC'"));
                    transport_log_ << QStringLiteral("download: %1, %2 bytes: %3")
                                          .arg(fresh ? QStringLiteral("HTTP 200, saved") : QStringLiteral("HTTP 304, the copy kept is current"))
                                          .arg(bytes)
                                          .arg(QDir::toNativeSeparators(path));
                    if (decoder_only_) return;  // the mode changed while it downloaded: kept, not used
                    set_known_calls(list, path,
                                    fresh ? tr("%1 calls, downloaded %2").arg(list->size()).arg(when)
                                          : tr("%1 calls from %2 (unchanged on the server, %3)").arg(list->size()).arg(QFileInfo(path).fileName(), when),
                                    KnownKind::Downloaded);
                });
    }
    if (downloader_->busy()) return;
    known_download_->setEnabled(false);
    downloader_->start();
}

bool MainWindow::start_radio() {
    // The window runs one stream: the radio replaces whatever runs in it, receiver audio too (as a recording does). Other windows'
    // inputs go on.
    stop_stream();
    if (sound_input_) sound_input_->stop();
    if (rx_on_) {
        rx_on_ = false;
        transport_log_ << QStringLiteral("receiver audio: stopped for the radio");
        update_rx_status();
    }
    radio_on_ = false;
    try {
        SdrplaySettings settings;
        settings.serial = serial_box_->text().trimmed().toStdString();
        settings.center_hz = center_box_->value() * 1000.0;
        settings.sample_rate = rate_box_->currentData().toInt();
        settings.if_gain_reduction_db = if_gain_box_->value();
        settings.lna_state = lna_box_->value();
        settings.fill_gaps = automation_.radio_fill_gaps;
        settings.trace_path = automation_.radio_trace_path.toStdWString();
        std::unique_ptr<IqSource> source = radio_factory_(settings);
        current_path_.clear();
        origin_s_ = 0.0;
        radio_on_ = true;
        start_stream(std::move(source));
        return true;
    } catch (const std::exception& e) {
        update_radio_controls();
        update_transport();
        report_failure(QString::fromStdString(e.what()));
        return false;
    }
}

void MainWindow::update_radio_controls() {
    const bool recording = last_recording_.active;
    radio_action_->setText(radio_on_ ? tr("Stop radio") : tr("Start radio"));
    radio_action_->setEnabled(!recording);
    // Another radio is chosen with this one stopped.
    serial_box_->setEnabled(!radio_on_);
    // A new center or rate would break a recording in two.
    center_box_->setEnabled(!recording);
    rate_box_->setEnabled(!recording);
    record_action_->setEnabled(radio_on_ && runner_ && runner_->source().recorder() != nullptr);
    record_action_->setText(recording ? tr("Stop recording") : tr("Record"));
    rx_bar_->set_running(rx_on_);
}

bool MainWindow::start_receiver_audio() {
    // The window runs one stream: receiver audio replaces whatever runs in it, the radio too (below, once the tuning is checked).
    const ReceiverTuning tuning = rx_bar_->tuning();
    try {
        check_receiver_tuning(tuning);
    } catch (const std::exception& e) {
        rx_problem_ = QString::fromStdString(e.what());
        update_rx_status();
        report_failure(tr("Receiver audio did not start: %1").arg(rx_problem_));
        return false;
    }
    stop_stream();
    radio_on_ = false;
    if (!sound_input_) {
        sound_input_ = std::make_unique<SoundCardInput>(audio_backends_);
        connect(sound_input_.get(), &SoundCardInput::failed, this, [this](const QString& why) {
            rx_problem_ = why;
            transport_log_ << QStringLiteral("receiver audio: failed: %1").arg(why);
            update_rx_status();
        });
    }
    const std::string name = rx_bar_->device_name();
    auto opened = sound_input_->start(name, rx_bar_->channel());
    if (const std::string* why = std::get_if<std::string>(&opened)) {
        rx_on_ = false;
        rx_problem_ = QString::fromStdString(*why);
        update_radio_controls();
        update_transport();
        update_rx_status();
        report_failure(tr("Receiver audio did not start: %1").arg(rx_problem_));
        return false;
    }
    const SoundCardInput::Opened& o = std::get<SoundCardInput::Opened>(opened);
    rx_capture_ = o.capture;
    rx_buffer_s_ = o.buffer_s;
    rx_clock_.start();
    rx_delivery_clock_ = DeliveryClock{};
    rx_problem_.clear();
    rx_device_ = tr("%1, %2 channel, %3 kHz").arg(QString::fromStdString(o.device), QString::fromStdString(channel_name(rx_bar_->channel())).toLower())
                     .arg(o.format.rate / 1000.0);
    transport_log_ << QStringLiteral("receiver audio: started: %1, %2 channels").arg(rx_device_).arg(o.format.channels);
    current_path_.clear();
    origin_s_ = 0.0;
    rx_on_ = true;
    center_origin_ = QStringLiteral("dial");
    input_note_.clear();  // the report's receiver_audio_ lines say what the input is
    start_stream(std::make_unique<ReceiverAudioSource>(o.capture, tuning, o.device), tuning);
    update_rx_status();
    return true;
}

void MainWindow::stop_receiver_audio(const QString& why) {
    if (!rx_on_ && !(sound_input_ && sound_input_->running())) return;
    stop_stream();
    if (sound_input_) sound_input_->stop();
    rx_on_ = false;
    if (!why.isEmpty()) rx_problem_ = why;
    end_wait();
    model_->table().end_of_stream();
    refresh_track_views();
    update_markers();
    stream_label_->setText(tr("Stopped"));
    update_radio_controls();
    update_transport();
    update_rx_status();
}

void MainWindow::update_rx_status() {
    if (rx_bar_ == nullptr) return;
    if (!rx_on_) {
        rx_bar_->set_status(rx_problem_.isEmpty() ? tr("Receiver audio off") : tr("Receiver audio stopped: %1").arg(rx_problem_), !rx_problem_.isEmpty());
        return;
    }
    QString line = tr("From %1, buffer %2 s").arg(rx_device_).arg(rx_buffer_s_, 0, 'f', 2);
    // As the radio's: a device can stop without a word (unplugged in a way the system does not report, a driver's stall); and the
    // sound card's own warnings: only zeros, a gap in its deliveries (core/receiver_audio.hpp).
    bool warned = false;
    if (rx_capture_) {
        const int rate = rx_capture_->audio_rate();
        for (const std::string& w : sound_card_warnings(delivery_.stalled(), delivery_.silent_s(), rx_capture_->received(),
                                                        rx_capture_->trailing_zeros(), rate, rx_delivery_clock_)) {
            line = QString::fromStdString(w) + QStringLiteral("; ") + line;
            warned = true;
        }
        if (rx_capture_->overruns() > 0)
            line += tr("; lost %1 s in %2 gaps (the pipeline fell behind)").arg(static_cast<double>(rx_capture_->dropped()) / rate, 0, 'f', 2).arg(rx_capture_->overruns());
    }
    if (!rx_problem_.isEmpty()) line += tr("; %1").arg(rx_problem_);
    rx_bar_->set_status(line, warned || !rx_problem_.isEmpty() || (rx_capture_ && rx_capture_->overruns() > 0));
}

QString MainWindow::receiver_audio_status() const { return rx_bar_->status_text(); }

QString MainWindow::radio_status_text() const { return radio_label_->text(); }

PlainWindow* MainWindow::open_plain_window() {
    UserChoices c = startup_.start;
    rx_bar_->write_choices(c);
    // Its own choices start from this window's and are not saved: this window saves the receiver audio's.
    Startup startup;
    startup.saved = c;
    startup.start = c;
    auto* plain = new PlainWindow(decoder_name_, threads_, PlainAutomation{}, std::move(startup), audio_backends_);
    plain->setAttribute(Qt::WA_DeleteOnClose);
    plain->show();
    plain_windows_.emplace_back(plain);
    return plain;
}

void MainWindow::toggle_recording() {
    if (!radio_on_ || !runner_ || runner_->source().recorder() == nullptr) return;
    RecordControl* recorder = runner_->source().recorder();
    if (recorder->recording_status().active) {
        recorder->stop_recording();
        last_recording_ = recorder->recording_status();
        update_radio_controls();
        return;
    }
    const std::string name = recording_file_name(center_box_->value() * 1000.0, rate_box_->currentData().toInt(),
                                                  QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")).toStdString());
    const QString folder = !recording_folder_.isEmpty() && QFileInfo(recording_folder_).isDir()
                               ? recording_folder_
                               : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString suggested = folder + QLatin1Char('/') + QString::fromStdString(name);
    const QString path = QFileDialog::getSaveFileName(this, tr("Save the radio's I/Q"), suggested, tr("I/Q recordings (*.wav)"));
    if (path.isEmpty()) return;
    recording_folder_ = QFileInfo(path).absolutePath();
    begin_recording(path);
}

void MainWindow::begin_recording(const QString& path) {
    RecordControl* recorder = runner_ ? runner_->source().recorder() : nullptr;
    if (recorder == nullptr) return;
    try {
        recorder->start_recording(std::filesystem::path(path.toStdWString()));
        last_recording_ = recorder->recording_status();
        set_recording_problem({});
    } catch (const std::exception& e) {
        set_recording_problem(tr("The recording did not start: %1").arg(QString::fromStdString(e.what())));
    }
    update_radio_controls();
}

void MainWindow::set_recording_problem(const QString& message) {
    recording_problem_ = message;
    if (runner_) update_radio_status(runner_->status());
    if (message.isEmpty()) return;
    transport_log_ << message;
    if (!automation_.active()) QMessageBox::warning(this, tr("KZ4AP Skimmer"), message);
}

bool MainWindow::may_end_recording(const QString& what) {
    if (!last_recording_.active) return true;
    // A script answers yes: it stops the recording by asking to. The file is valid either way.
    if (automation_.active()) return true;
    const QString file = QString::fromStdWString(last_recording_.path.wstring());
    return QMessageBox::question(this, tr("KZ4AP Skimmer"),
                                 tr("%1 ends the recording to %2, which stays valid. Go on?").arg(what, file)) == QMessageBox::Yes;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (may_end_recording(tr("Closing the window"))) {
        event->accept();
        // The plain decoders this window opened close with it; with no window left the program quits, and everything stops.
        for (const QPointer<QWidget>& plain : plain_windows_)
            if (plain) plain->close();
        plain_windows_.clear();
    } else {
        event->ignore();
    }
}

void MainWindow::radio_stopped() {
    stop_stream();
    radio_on_ = false;
    // Nothing is live now: the markers and the status say so, and the text stays to be read.
    delivery_ = DeliveryWatch{};
    recording_problem_.clear();
    gain_problem_.clear();
    last_recording_ = RecordingStatus{};
    end_wait();
    model_->table().end_of_stream();
    refresh_track_views();
    update_markers();
    radio_label_->setText(tr("Radio stopped"));
    stream_label_->setText(tr("Stopped"));
    speed_label_->clear();
    tracks_label_->clear();
    cpu_label_->clear();
    update_radio_controls();
    update_transport();
}

void MainWindow::update_radio_status(const StreamStatus& status) {
    if (!runner_) return;
    IqSource& source = runner_->source();
    QStringList parts;
    bool silent = false;
    if (const RadioControl* radio = source.radio()) {
        const RadioStatus r = radio->radio_status();
        delivery_.update(r.received, status.wall_s);
        silent = delivery_.stalled();
        if (silent) parts << tr("<b>THE RADIO HAS DELIVERED NOTHING FOR %1 s</b>").arg(delivery_.silent_s(), 0, 'f', 0);
        if (r.gain_db) parts << tr("Gain %1 dB").arg(*r.gain_db, 0, 'f', 1);
        if (r.overload) parts << tr("<b>ADC OVERLOAD: more gain reduction</b>");
        if (r.resets > 0) parts << tr("stream restarted %1 times").arg(r.resets);
        // Samples the radio lost, by the clock check (DeliveryClock): the samples delivered against the performance counter. Those its
        // own numbers skipped by as much are confirmed; the rest are the clock's alone.
        if (r.losses > 0) {
            parts << tr("<b>RADIO LOST %1 ms in %2 places (clock check; %3 confirmed by its numbers)</b>")
                         .arg(static_cast<double>(r.lost_samples) * 1000.0 / source.sample_rate(), 0, 'f', 1)
                         .arg(r.losses)
                         .arg(r.losses_confirmed);
        }
        // Jumps in the radio's sample numbers (SampleNumbering), unverified: on the first radio runs most were no loss
        // (docs/decision-log.md, 2026-12-09). Filled with silence only with --radio-fill-gaps.
        if (r.numbering_skips > 0 || r.numbering_steps_back > 0) {
            QString line = tr("radio numbering skips, unverified: %1 ms in %2 skips").arg(static_cast<double>(r.numbering_skipped_samples) * 1000.0 / source.sample_rate(), 0, 'f', 1).arg(r.numbering_skips);
            if (r.numbering_steps_back > 0) line += tr(", %1 steps back").arg(r.numbering_steps_back);
            if (r.fills_gaps) {
                line += tr(", %1 ms filled").arg(static_cast<double>(r.filled_samples) * 1000.0 / source.sample_rate(), 0, 'f', 1);
            } else {
                line += tr(", not filled");
            }
            parts << line;
        }
        if (std::string_view(numbering_check(r, source.sample_rate())) == "off")
            parts << tr("radio sample numbers not usable: losses by the clock check alone");
        // The callback trace (--radio-trace), only when something is wrong with it.
        if (const std::optional<RadioTraceStatus> trace = radio->radio_trace_status()) {
            if (!trace->error.empty())
                parts << tr("<b>radio trace: %1; %2 rows lost</b>").arg(QString::fromStdString(trace->error)).arg(trace->lost);
            else if (trace->lost > 0)
                parts << tr("radio trace: %1 rows lost").arg(trace->lost);
        }
    }
    // Receiver audio: the same watch on the sound card's deliveries (its message on the receiver-audio row, update_rx_status).
    if (rx_on_ && rx_capture_) {
        delivery_.update(rx_capture_->received(), status.wall_s);
        rx_delivery_clock_.update(rx_capture_->received(), rx_capture_->audio_rate(), rx_clock_.elapsed() / 1000.0, rx_buffer_s_);
    }
    if (const std::uint64_t lost = source.dropped_samples(); lost > 0)
        parts << tr("pipeline lost %1 s").arg(static_cast<double>(lost) / source.sample_rate(), 0, 'f', 2);
    if (const RecordControl* recorder = source.recorder()) {
        const RecordingStatus was = last_recording_;
        last_recording_ = recorder->recording_status();
        if (was.active != last_recording_.active) update_radio_controls();
        if (!last_recording_.path.empty()) {
            const double seconds = static_cast<double>(last_recording_.samples) / source.sample_rate();
            QString line = (last_recording_.active ? (silent ? tr("<b>RECORDING NOTHING</b>, so far %1 s, %2 MB") : tr("REC %1 s, %2 MB")) : tr("Saved %1 s, %2 MB"))
                               .arg(seconds, 0, 'f', 1)
                               .arg(static_cast<double>(last_recording_.samples) * 4.0 / 1e6, 0, 'f', 1);
            if (last_recording_.dropped > 0) line += tr(", <b>disk lost %1 samples</b>").arg(last_recording_.dropped);
            if (last_recording_.gaps > 0)
                line += tr(", %1 gaps listed in %2").arg(last_recording_.gaps).arg(QString::fromStdWString(last_recording_.gaps_path.filename().wstring()));
            if (last_recording_.full) line += tr(", stopped at the 4 GiB limit");
            if (!last_recording_.error.empty()) line += QStringLiteral(", ") + QString::fromStdString(last_recording_.error);
            parts << line;
        }
    }
    if (!recording_problem_.isEmpty()) parts << QStringLiteral("<b>%1</b>").arg(recording_problem_.toHtmlEscaped());
    if (!gain_problem_.isEmpty()) parts << QStringLiteral("<b>%1</b>").arg(gain_problem_.toHtmlEscaped());
    radio_label_->setText(parts.join(QStringLiteral("; ")));
}

void MainWindow::update_position(const StreamStatus& status) {
    if (!total_s_ || *total_s_ <= 0.0 || position_slider_->isSliderDown()) return;
    const QSignalBlocker blocker(position_slider_);
    position_slider_->setValue(static_cast<int>(kPositionSteps * std::min(1.0, (origin_s_ + status.stream_s) / *total_s_)));
}

void MainWindow::build_scale_controls() {
    auto* bar = findChild<QToolBar*>();
    auto_floor_ = new QCheckBox(tr("Auto floor"));
    auto_floor_->setChecked(true);
    auto_floor_->setToolTip(tr("Hold the color scale's floor 5 dB below the median of the band's bins"));
    bar->addWidget(auto_floor_);
    floor_slider_ = new QSlider(Qt::Horizontal);
    floor_slider_->setRange(-160, 0);
    floor_slider_->setFixedWidth(160);
    floor_slider_->setEnabled(false);
    bar->addWidget(floor_slider_);
    floor_label_ = new QLabel;
    floor_label_->setMinimumWidth(90);
    bar->addWidget(floor_label_);
    bar->addWidget(new QLabel(tr("  Range: ")));
    range_slider_ = new QSlider(Qt::Horizontal);
    range_slider_->setRange(10, 120);
    range_slider_->setFixedWidth(160);
    bar->addWidget(range_slider_);
    range_label_ = new QLabel;
    range_label_->setMinimumWidth(120);
    bar->addWidget(range_label_);

    const auto show_floor = [this](double floor_dbfs) {
        floor_label_->setText(tr("Floor %1 dBFS").arg(floor_dbfs, 0, 'f', 0));
    };
    connect(auto_floor_, &QCheckBox::toggled, this, [this](bool on) {
        floor_slider_->setEnabled(!on);
        waterfall_->set_auto_floor(on);
    });
    connect(floor_slider_, &QSlider::valueChanged, this, [this, show_floor](int value) {
        if (auto_floor_->isChecked()) return;
        waterfall_->set_floor_dbfs(value);
        show_floor(value);
    });
    connect(range_slider_, &QSlider::valueChanged, this, [this](int value) {
        waterfall_->set_range_db(value);
        range_label_->setText(tr("%1 dB above floor").arg(value));
    });
    connect(waterfall_, &WaterfallWidget::floorChanged, this, [this, show_floor](double floor_dbfs) {
        const QSignalBlocker blocker(floor_slider_);
        floor_slider_->setValue(static_cast<int>(std::lround(floor_dbfs)));
        show_floor(floor_dbfs);
    });
    const DbScale& scale = waterfall_->scale();
    floor_slider_->setValue(static_cast<int>(std::lround(scale.floor_dbfs)));
    show_floor(scale.floor_dbfs);
    range_slider_->setValue(static_cast<int>(std::lround(scale.range_db)));
    range_label_->setText(tr("%1 dB above floor").arg(static_cast<int>(std::lround(scale.range_db))));
}

void MainWindow::build_status_bar() {
    stream_label_ = new QLabel;
    speed_label_ = new QLabel;
    tracks_label_ = new QLabel;
    calls_label_ = new QLabel;
    cpu_label_ = new QLabel;
    statusBar()->addWidget(stream_label_);
    statusBar()->addWidget(speed_label_);
    statusBar()->addWidget(tracks_label_);
    statusBar()->addWidget(calls_label_);
    statusBar()->addPermanentWidget(cpu_label_);
    cpu_label_->setToolTip(tr("Over the last 10 s of wall clock. Pipeline: CPU of the pipeline's thread (spectrum, "
                              "detector, channelizer, decoders, waterfall rows) per second of channel output, summed "
                              "over channels. Decoder: time inside the decoders, the same way. The GUI's thread, painting, is not in this figure."));
}

bool MainWindow::open_recording(const QString& path, double start_s) {
    try {
        // The file first: one that cannot be opened leaves whatever is running as it is. A one-channel file is receiver audio, read
        // with the receiver's tuning the receiver-audio controls set (its passband, sideband, pitch and dial: the center is the dial's).
        const std::filesystem::path file(path.toStdWString());
        const bool audio = wav_channels(file) == 1;
        std::optional<ReceiverTuning> tuning;
        if (audio) {
            if (automation_.recording_center_hz || automation_.mirror)
                throw std::runtime_error("--center-khz and --mirror are for I/Q; receiver audio takes its center from the dial, its "
                                         "mirroring from the sideband");
            tuning = rx_bar_->tuning();
            check_receiver_tuning(*tuning);
        }
        std::unique_ptr<FileIqSource> source =
            audio ? std::make_unique<FileIqSource>(file, start_s, receiver_center_hz(*tuning),
                                                   RecordingOptions{.mirror = tuning->lower_sideband, .input = RecordingInput::Audio})
                  : std::make_unique<FileIqSource>(file, start_s, automation_.recording_center_hz,
                                                   RecordingOptions{.mirror = automation_.mirror, .input = RecordingInput::Iq});
        input_note_ = QStringLiteral("file_rate_hz: %1\nresampled_to_hz: %2\nmirrored: %3\n")
                          .arg(source->recording().file_rate())
                          .arg(source->recording().resampled() ? QString::number(source->recording().sample_rate()) : QStringLiteral("none"))
                          .arg(source->recording().mirrored() ? 1 : 0);
        if (audio) input_note_ += QStringLiteral("receiver_audio_file: 1\n");
        stop_stream();
        if (sound_input_) sound_input_->stop();
        rx_on_ = false;
        radio_on_ = false;
        switch (source->center_origin()) {
            case FileIqSource::CenterOrigin::Given: center_origin_ = QStringLiteral("given"); break;
            case FileIqSource::CenterOrigin::Header: center_origin_ = QStringLiteral("header"); break;
            case FileIqSource::CenterOrigin::FileName: center_origin_ = QStringLiteral("file name"); break;
            case FileIqSource::CenterOrigin::Unknown: center_origin_ = QStringLiteral("unknown"); break;
        }
        source->set_speed(speed_);
        current_path_ = path;
        origin_s_ = start_s;
        const double length_s = source->recording_length_s();
        if (audio) center_origin_ = tuning->dial_hz ? QStringLiteral("dial") : QStringLiteral("unknown (no dial frequency)");
        start_stream(std::move(source), tuning);
        total_s_ = length_s;
        return true;
    } catch (const std::exception& e) {
        report_failure(tr("Cannot open %1: %2").arg(path, QString::fromStdString(e.what())));
        return false;
    }
}

void MainWindow::report_failure(const QString& message) {
    std::fprintf(stderr, "%s\n", message.toLocal8Bit().constData());
    if (automation_.active()) {
        QFile report(automation_.report_path);
        if (!automation_.report_path.isEmpty() && report.open(QIODevice::WriteOnly | QIODevice::Text))
            QTextStream(&report) << "error: " << message << "\n";
        if (!automation_.screenshot_path.isEmpty()) {
            radio_label_->setText(message);
            QApplication::processEvents();
            grab().save(automation_.screenshot_path);
        }
        QTimer::singleShot(0, qApp, [] { QApplication::exit(1); });
    } else {
        QMessageBox::critical(this, tr("KZ4AP Skimmer"), message);
    }
}

void MainWindow::start_stream(std::unique_ptr<IqSource> source, std::optional<ReceiverTuning> tuning) {
    stop_stream();
    stream_tuning_ = tuning;
    const int rate = source->sample_rate();
    const int fft_size = choose_fft_size(rate);
    source_name_ = source->description();
    total_s_ = std::nullopt;
    setWindowTitle(tr("KZ4AP Skimmer - %1 (%2 kHz, decoder: %3)")
                       .arg(QString::fromStdString(source_name_))
                       .arg(rate / 1000.0)
                       .arg(QString::fromStdString(decoder_name_)));

    model_->clear();
    model_->table().set_keep_retired(!automation_.report_path.isEmpty() || !automation_.decoded_path.isEmpty());
    // The --decoded file holds each row whole: what leaves a long row's head goes to its store.
    model_->table().set_keep_whole(!automation_.decoded_path.isEmpty());
    // Only the segmental decoder's tracks are judged: the list then keeps to text that reads as plausible.
    model_->table().set_plausible_only(front_end_from_name(decoder_name_) == FrontEnd::Segmental);
    model_->set_bin_width_hz(static_cast<double>(rate) / fft_size);
    model_->set_center_hz(source->center_frequency_hz());
    // Decoder-only mode runs no call stage at all.
    if (decoder_only_) {
        calls_->stop();
    } else {
        calls_->start(known_calls_, source->center_frequency_hz());
    }
    call_stage_cpu_s_ = 0.0;
    // A new stream's calls are spotted afresh (the server and its clients stay).
    spot_source_ = std::make_unique<spots::SpotSource>(spots::SpotConfig{.cq_only = spot_cq_only_});
    stream_center_hz_ = source->center_frequency_hz();
    stream_start_unix_ms_ = source->start_unix_ms();
    // A new stream has new tracks: the pane starts empty.
    follow_.clear();
    update_pane();
    if (tuning) {
        // Receiver audio: the audio range searched (ReceiverTuning), with the automatic floor on the receiver's filter's noise. RF on the
        // axis when the dial is known, else the engine's frequency (the audio's, negated on the lower sideband).
        const auto [lo, hi] = engine_passband_hz(*tuning);
        rx_view_ = passband_view(rate, fft_size, lo, hi, false, -rate / 2.0);
        waterfall_->set_receiver_audio_floor(true);
        waterfall_->start(rx_view_->columns * rx_view_->bin_hz, rx_view_->columns, std::nullopt, origin_s_);
        const std::optional<double> center = source->center_frequency_hz();
        waterfall_->set_absolute_axis(center.value_or(0.0) + rx_view_->center_audio_hz,
                                      center ? tr("Frequency (kHz; receiver audio)")
                                             : tuning->lower_sideband ? tr("Audio frequency, negated (kHz; lower sideband, no dial frequency)")
                                                                      : tr("Audio frequency (kHz; no dial frequency)"));
    } else {
        rx_view_.reset();
        waterfall_->set_receiver_audio_floor(false);
        waterfall_->start(rate, fft_size, source->center_frequency_hz(), origin_s_);
        waterfall_->set_absolute_axis(std::nullopt, {});
    }
    meter_ = CpuMeter{};
    stream_ended_ = false;
    rows_dropped_ = 0;
    last_recording_ = RecordingStatus{};
    delivery_ = DeliveryWatch{};
    recording_problem_.clear();
    gain_problem_.clear();

    // The engine's hop is half its FFT (EngineConfig; Engine::Engine).
    const double hop_s = (fft_size / 2.0) / rate;
    feed_ = std::make_unique<DisplayFeed>(frames_per_row_for(kRowPeriodS, hop_s));
    DisplayFeed* feed = feed_.get();
    EngineConfig config = engine_config_for_decoder(decoder_name_);
    config.worker_threads = threads_;
    // Receiver audio: stations sought within the audio range searched; the noise floor learned from the audio.
    if (tuning) {
        std::tie(config.passband_lo_hz, config.passband_hi_hz) = engine_passband_hz(*tuning);
        config.receiver_audio = true;  // the receiver's filter and AGC learned from the audio (EngineConfig::receiver_audio)
    }
    // Listening taps each block as it is read, before the engine (core/listen_feed.hpp); while it is off the tap returns at once.
    listen_feed_->stream_started();
    listen_new_signal_ = true;
    runner_ = std::make_unique<StreamRunner>(std::move(source), std::move(config),
                                             [feed](const Event& event) { feed->on_event(event); }, listen_feed_);
    update_listen_target();
    update_transport();
    update_radio_controls();
}

void MainWindow::stop_stream() {
    runner_.reset();  // joins the pipeline's thread
    feed_.reset();
}

void MainWindow::set_speed_from_combo() {
    speed_ = speed_box_->currentData().toDouble();
    if (runner_) {
        if (PlaybackControl* playback = runner_->source().playback()) playback->set_speed(speed_);
    }
}

void MainWindow::update_transport() {
    PlaybackControl* playback = runner_ ? runner_->source().playback() : nullptr;
    play_pause_->setEnabled(playback != nullptr && !stream_ended_);
    speed_box_->setEnabled(playback != nullptr || !runner_);
    restart_->setEnabled(!current_path_.isEmpty());
    position_slider_->setEnabled(playback != nullptr);
    play_pause_->setText(playback && playback->paused() ? tr("Play") : tr("Pause"));
}

void MainWindow::on_tick() {
    ++ticks_;
    if (!runner_) {
        if (automation_.active()) run_transport_steps(StreamStatus{});
        return;
    }
    if (stream_ended_) {  // nothing more will come
        run_automation(runner_->status());
        return;
    }
    // The status first: if it says Finished, everything the stream published is in the batch that follows.
    const StreamStatus status = runner_->status();
    DisplayBatch batch = feed_->drain();
    rows_dropped_ = batch.rows_dropped;
    if (rx_view_)
        for (WaterfallRow& row : batch.rows) row = rx_view_->cut(row);
    waterfall_->add_rows(std::move(batch.rows));
    TrackTable& table = model_->table();
    table.advance(status.stream_s);
    for (const TrackUpdate& update : batch.updates) std::visit([&](const auto& event) { table.apply(event); }, update);
    // The call stage, when it runs, takes the same events in the same order; its CPU is counted apart (the report's call_stage_cpu_s).
    callsign::CallSearch* calls = calls_->search();
    const double stage_from_s = calls ? thread_cpu_precise_seconds() : 0.0;
    if (calls) {
        for (const TrackUpdate& update : batch.updates) std::visit([&](const auto& event) { calls->apply(event); }, update);
        // The text shown reads each reported call as that call, one whole word (the owner, 2026-12-02): the tracks whose spans changed.
        for (auto& c : calls->take_span_changes()) table.set_call_spans_of(c.track_id, c.from_s, std::move(c.spans));
        // The spots take their levels and speeds from the same events (counted in the stage's CPU).
        if (spot_source_)
            for (const TrackUpdate& update : batch.updates) std::visit([&](const auto& event) { spot_source_->apply(event); }, update);
    }
    meter_.push(status);
    most_live_ = std::max(most_live_, table.live_count());

    const bool ended = status.state == StreamStatus::State::Finished || status.state == StreamStatus::State::Failed;
    if (calls && ended && !stream_ended_) {
        calls->finish();
        for (auto& c : calls->take_span_changes()) table.set_call_spans_of(c.track_id, c.from_s, std::move(c.spans));
    }
    if (calls) call_stage_cpu_s_ += thread_cpu_precise_seconds() - stage_from_s;
    if (ended && !stream_ended_) {
        stream_ended_ = true;
        end_wait();
        table.end_of_stream();
        update_transport();
        if (status.state == StreamStatus::State::Failed) {
            if (RecordControl* recorder = runner_->source().recorder()) recorder->stop_recording();
            radio_on_ = false;
            if (rx_on_) {
                if (sound_input_) sound_input_->stop();
                rx_on_ = false;
                rx_problem_ = QString::fromStdString(status.error);
                update_rx_status();
            }
            update_radio_controls();
            if (!automation_.active()) QMessageBox::critical(this, tr("KZ4AP Skimmer"), QString::fromStdString(status.error));
        }
    }

    if (ticks_ % kTextEveryTicks == 0 || ended) {
        refresh_track_views();
        if (calls_->search()) {
            const double from_s = thread_cpu_precise_seconds();
            calls_->refresh(status.stream_s);
            publish_spots(status.stream_s);
            call_stage_cpu_s_ += thread_cpu_precise_seconds() - from_s;
        }
        update_radio_status(status);  // first: the markers and the status show a radio that has stopped delivering
        update_markers();
        update_call_labels(status.stream_s);
    }
    if (ticks_ % kStatusEveryTicks == 0 || ended) {
        update_status(status);
        update_position(status);
        update_listen_status();
        update_spot_status();
        update_rx_status();
    }
    // Every tick: the followed signal's frequency as the track drifts (the pane's own follow, refreshed with the list above).
    update_listen_target();
    run_automation(status);
}

void MainWindow::update_call_labels(double now_s) {
    std::vector<WaterfallWidget::CallLabel> labels;
    if (calls_->search()) {
        std::vector<callsign::CallRow> rows = calls_->shown_rows();
        // By when the station itself was last heard where the row places it (CallRow::heard_s: its own readings, not those that name it,
        // within the stage's same place of freq_hz); the latest first: they take the first lanes, and the others what room is left. A call
        // only named by another station has none (its frequency is that station's): no label.
        std::sort(rows.begin(), rows.end(), [](const callsign::CallRow& a, const callsign::CallRow& b) { return a.heard_s > b.heard_s; });
        for (const callsign::CallRow& row : rows) {
            if (row.heard_s < 0 || now_s - row.heard_s > kCallLabelAgeS) continue;
            labels.push_back({waterfall_hz(row.freq_hz), QString::fromStdString(row.call), now_s - row.heard_s <= kCallLabelRecentS});
        }
    }
    waterfall_->set_call_labels(std::move(labels));
}

void MainWindow::update_markers() {
    std::vector<WaterfallWidget::Marker> markers;
    for (const TrackRow& row : model_->table().rows())
        markers.push_back({row.id, waterfall_hz(row.freq_hz), row.live() && !delivery_.stalled(), follow_.row_id() == row.id});
    waterfall_->set_markers(std::move(markers));
    const std::optional<double> waiting = follow_.waiting_hz();
    waterfall_->set_waiting_hz(waiting ? std::optional<double>(waterfall_hz(*waiting)) : std::nullopt);
}

void MainWindow::update_status(const StreamStatus& status) {
    // s of stream. The first seconds' replays spend their CPU over few live channel-seconds, and read 1 000 ms per channel-second or
    // more, which says nothing about the load. Heuristic: past the first stations' replays.
    constexpr double kCpuShownFromS = 10.0;
    const QString stream = total_s_ ? tr("Stream %1 of %2 s").arg(origin_s_ + status.stream_s, 0, 'f', 1).arg(*total_s_, 0, 'f', 1)
                                    : tr("Stream %1 s").arg(status.stream_s, 0, 'f', 1);
    QString state;
    switch (status.state) {
        case StreamStatus::State::Starting: state = tr(" (starting)"); break;
        case StreamStatus::State::Finished: state = tr(" (finished)"); break;
        case StreamStatus::State::Failed: state = tr(" (failed)"); break;
        default: break;
    }
    PlaybackControl* playback = runner_->source().playback();
    if (playback && playback->paused() && status.state == StreamStatus::State::Running) state = tr(" (paused)");
    if (delivery_.stalled()) state = rx_on_ ? tr(" (the sound card is silent)") : tr(" (the radio is silent)");
    stream_label_->setText(stream + state);

    const CpuRates recent = meter_.recent();
    QString speed = recent.speed ? tr("Speed %1x").arg(*recent.speed, 0, 'f', 2) : tr("Speed -");
    if (rows_dropped_ > 0) speed += tr(", waterfall skipped %1 rows").arg(rows_dropped_);
    speed_label_->setText(speed);

    if (calls_->search()) {
        calls_label_->setText(calls_->signed_only() ? tr("Calls %1 signed of %2").arg(calls_->shown_count()).arg(calls_->reported_count())
                                                    : tr("Calls %1").arg(calls_->reported_count()));
    }
    // Hidden rows are live tracks too: without the count, 59 live over nine rows in view reads as a fault.
    const auto live_hidden = static_cast<std::size_t>(std::count_if(model_->table().hidden().begin(), model_->table().hidden().end(),
                                                                    [](const TrackRow& row) { return row.live(); }));
    QString tracks = tr("Live tracks %1, %2 of them hidden").arg(model_->table().live_count()).arg(live_hidden);
    if (status.track_budget > 0) {
        // A budget in force while the stream keeps up is the budget coming back up, one track per s.
        const bool keeping_up = recent.speed && *recent.speed >= 0.99;
        tracks += (keeping_up ? tr(" (recovering: at most %1)") : tr(" (falling behind: at most %1)")).arg(status.track_budget);
    }
    tracks_label_->setText(tracks);

    if (status.stream_s < kCpuShownFromS) {
        cpu_label_->setText(tr("CPU: shown from %1 s of stream").arg(kCpuShownFromS, 0, 'f', 0));
    } else if (recent.pipeline_ms_per_channel_s && recent.per_track_ms_per_channel_s && recent.fixed_ms_per_stream_s) {
        cpu_label_->setText(tr("CPU: %1 ms per channel-second in the pipeline; fixed %2 ms per s of stream, each track %3 ms per channel-second")
                                .arg(*recent.pipeline_ms_per_channel_s, 0, 'f', 2)
                                .arg(*recent.fixed_ms_per_stream_s, 0, 'f', 1)
                                .arg(*recent.per_track_ms_per_channel_s, 0, 'f', 2));
    } else {
        cpu_label_->setText(tr("CPU: no channel output"));
    }
}

void MainWindow::refresh_track_views() {
    // The pane first: the list's new layout selects the followed row again (restore_selection), which may now be another track's.
    const std::optional<std::uint32_t> was = follow_.row_id();
    const bool pane_changed = follow_.update(model_->table());
    model_->refresh();
    if (!pane_changed) return;
    update_pane();
    // The pane moved on to another row (a successor): the list's highlight and the waterfall's marker go with it now, not at the next
    // change of the list's layout.
    if (follow_.row_id() != was) {
        restore_selection();
        update_markers();
    }
}

void MainWindow::selection_changed() {
    // An empty selection leaves the pane as it is: it goes on following.
    const QModelIndexList rows = table_view_->selectionModel()->selectedRows();
    if (rows.isEmpty()) return;
    const std::optional<std::uint32_t> id = model_->track_at(rows.front().row());
    if (!id) return;
    const TrackTable& table = model_->table();
    // The followed row itself, selected again after the list's layout changed: nothing to do.
    if (const auto row = table.row_of(*id); row && follow_.is_row(table.rows()[*row])) return;
    follow_track(*id);
}

void MainWindow::restore_selection() {
    const std::optional<std::uint32_t> id = follow_.row_id();
    if (!id) return;
    if (const auto row = model_->table().row_of(*id)) table_view_->selectRow(static_cast<int>(*row));
}

void MainWindow::follow_track(std::uint32_t id) {
    if (!follow_.follow(model_->table(), id)) return;
    show_new_follow();
}

void MainWindow::show_new_follow() {
    pane_shown_.clear();
    update_pane();
    // Another station for the ears too: the audio switches now.
    listen_new_signal_ = true;
    update_listen_target();
    const std::optional<std::uint32_t> id = follow_.row_id();
    if (const auto row = id ? model_->table().row_of(*id) : std::nullopt; row && static_cast<int>(*row) < model_->rowCount()) {
        table_view_->selectRow(static_cast<int>(*row));  // selection_changed finds the followed row and stops there
        table_view_->scrollTo(model_->index(static_cast<int>(*row), 0));
    } else if (!id) {
        table_view_->clearSelection();  // an empty selection leaves the pane as it is (selection_changed)
    }
    update_markers();
}

void MainWindow::follow_frequency(double freq_hz, const QString& what) {
    if (const std::optional<std::uint32_t> id = row_near(model_->table(), freq_hz, TrackTable::kSamePlaceHz)) {
        follow_track(*id);
        return;
    }
    const QString message = tr("No track within %1 Hz of %2").arg(TrackTable::kSamePlaceHz, 0, 'f', 0).arg(what);
    statusBar()->showMessage(message, 4000);  // ms
    transport_log_ << QStringLiteral("follow: %1").arg(message);
    // A click on a call ends a wait at the waterfall even when no track is near the call.
    if (follow_.waiting_hz()) {
        follow_.clear();
        transport_log_ << QStringLiteral("follow: the wait ended: a call with no track near it");
        show_new_follow();
    }
}

void MainWindow::wait_for_signal(double freq_hz, double reach_hz) {
    follow_.wait_at(freq_hz, reach_hz);
    // A live row already listed within reach is taken at once (the waterfall's marker of it was out of its own reach a moment ago).
    follow_.update(model_->table());
    transport_log_ << QStringLiteral("follow: waiting at %1 for a track within %2 Hz")
                          .arg(pane_frequency(freq_hz))
                          .arg(follow_.waiting_reach_hz(), 0, 'f', 0);
    show_new_follow();
}

void MainWindow::end_wait() {
    if (!follow_.waiting_hz()) return;
    // The stream ends: a live row its last events listed within reach is still taken; else the wait ends with nothing followed.
    follow_.update(model_->table());
    if (follow_.waiting_hz()) {
        follow_.clear();
        transport_log_ << QStringLiteral("follow: the wait ended: the stream ended");
    }
    show_new_follow();
}

std::optional<double> MainWindow::pane_target_hz() const {
    if (follow_.active()) return follow_.freq_hz();
    return follow_.waiting_hz();
}

QString MainWindow::pane_frequency(double freq_hz) const {
    return stream_center_hz_ ? tr("%1 kHz").arg((*stream_center_hz_ + freq_hz) / 1000.0, 0, 'f', 3)
                             : tr("%1 kHz from the center").arg(QString::asprintf("%+.3f", freq_hz / 1000.0));
}

QWidget* MainWindow::build_pane() {
    auto* pane = new QWidget;
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(4, 2, 4, 2);
    layout->setSpacing(2);
    pane_label_ = new QLabel;
    pane_label_->setTextFormat(Qt::PlainText);
    layout->addWidget(pane_label_);
    pane_text_ = new QPlainTextEdit;
    pane_text_->setReadOnly(true);
    pane_text_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    pane_text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    pane_text_->setPlaceholderText(tr("Click a signal on the waterfall, in the track list or in the call list: its text comes here as it is decoded."));
    pane_text_->setToolTip(tr("One signal's text as it is decoded, the newest at the bottom. It follows the station on through a new track at "
                              "its place (within %1 Hz), after the old one ends.")
                               .arg(TrackTable::kSamePlaceHz, 0, 'f', 0));
    layout->addWidget(pane_text_, 1);
    pane->setMinimumHeight(60);  // pixels
    return pane;
}

void MainWindow::update_pane() {
    if (pane_label_ == nullptr) return;
    if (const std::optional<double> waiting = follow_.waiting_hz()) {
        // Clicked on the waterfall where no track is listed yet: the first listed within kSamePlaceHz comes here.
        pane_label_->setText(tr("One signal: waiting at %1 for a track within %2 Hz")
                                 .arg(pane_frequency(*waiting))
                                 .arg(follow_.waiting_reach_hz(), 0, 'f', 0));
        const QString text = tr("Waiting for a signal at %1").arg(pane_frequency(*waiting));
        if (text != pane_shown_) pane_text_->setPlainText(text);
        pane_shown_ = text;
        return;
    }
    if (!follow_.active()) {
        pane_label_->setText(tr("One signal: none followed"));
        if (!pane_shown_.isEmpty() || !pane_text_->toPlainText().isEmpty()) pane_text_->clear();
        pane_shown_.clear();
        return;
    }
    const QString frequency = pane_frequency(follow_.freq_hz());
    const QString speed = follow_.wpm() > 0 ? tr("%1 WPM").arg(follow_.wpm(), 0, 'f', 1) : tr("- WPM");
    QString state = follow_.live() ? tr("live") : (follow_.row_id() ? tr("ended") : tr("ended, no longer listed"));
    if (follow_.rows_followed() > 1) state += tr("; %1 rows followed at this place").arg(follow_.rows_followed());
    const std::optional<std::uint32_t> id = follow_.row_id();
    pane_label_->setText(id ? tr("One signal: track %1, %2, %3, %4").arg(*id).arg(frequency, speed, state)
                            : tr("One signal: %1, %2, %3").arg(frequency, speed, state));
    const QString text = QString::fromStdString(follow_.text());
    if (text == pane_shown_) return;
    // The newest text in view, unless the user has scrolled back to read: then the place read stays.
    QScrollBar* bar = pane_text_->verticalScrollBar();
    const bool at_end = bar->value() >= bar->maximum();
    const int was = bar->value();
    pane_text_->setPlainText(text);
    bar->setValue(at_end ? bar->maximum() : was);
    pane_shown_ = text;
}

void MainWindow::run_transport_steps(const StreamStatus& status) {
    const double wall_s = automation_clock_.elapsed() / 1000.0;
    while (next_transport_step_ < automation_.transport.size() &&
           wall_s >= automation_.transport[next_transport_step_].at_wall_s) {
        const QString action = automation_.transport[next_transport_step_++].action;
        transport_log_ << QStringLiteral("transport: wall %1 s, stream %2 s: %3")
                              .arg(wall_s, 0, 'f', 2)
                              .arg(status.stream_s, 0, 'f', 2)
                              .arg(action);
        PlaybackControl* playback = runner_ ? runner_->source().playback() : nullptr;
        if (action == QStringLiteral("restart")) {
            restart_->trigger();
        } else if (action == QStringLiteral("pause") || action == QStringLiteral("play")) {
            if (playback && playback->paused() == (action == QStringLiteral("play"))) play_pause_->trigger();
        } else if (action.startsWith(QStringLiteral("speed="))) {
            const QString value = action.mid(6);
            const double speed = value == QStringLiteral("max") ? kAsFastAsPossible : value.toDouble();
            speed_box_->setCurrentIndex(speed_box_->findData(speed));
        } else if (action.startsWith(QStringLiteral("seek="))) {
            if (!current_path_.isEmpty()) open_recording(current_path_, action.mid(5).toDouble());
        } else if (action == QStringLiteral("radio")) {
            start_radio();
        } else if (action == QStringLiteral("audio")) {
            start_receiver_audio();
        } else if (action == QStringLiteral("audiostop")) {
            stop_receiver_audio();
        } else if (action == QStringLiteral("radiostop")) {
            if (radio_on_) radio_action_->trigger();
        } else if (action.startsWith(QStringLiteral("open="))) {
            open_recording(action.mid(5));
        } else if (action.startsWith(QStringLiteral("serial="))) {
            if (!radio_on_) serial_box_->setText(action.mid(7));
        } else if (action.startsWith(QStringLiteral("center="))) {
            center_box_->setValue(action.mid(7).toDouble());
        } else if (action.startsWith(QStringLiteral("rate="))) {
            rate_box_->setCurrentIndex(rate_box_->findData(action.mid(5).toInt()));
        } else if (action.startsWith(QStringLiteral("gain="))) {
            const QStringList values = action.mid(5).split(QLatin1Char(','));
            if (values.size() == 2) {
                if_gain_box_->setValue(values[0].toInt());
                lna_box_->setValue(values[1].toInt());
            }
        } else if (action.startsWith(QStringLiteral("record="))) {
            begin_recording(action.mid(7));
        } else if (action == QStringLiteral("stoprecord")) {
            if (RecordControl* recorder = runner_ ? runner_->source().recorder() : nullptr) {
                recorder->stop_recording();
                last_recording_ = recorder->recording_status();
                transport_log_ << QStringLiteral("recording: %1 samples, %2 lost to the disk, %3")
                                      .arg(last_recording_.samples)
                                      .arg(last_recording_.dropped)
                                      .arg(QString::fromStdWString(last_recording_.path.wstring()));
                update_radio_controls();
            }
        } else if (action.startsWith(QStringLiteral("shot="))) {
            refresh_track_views();
            update_markers();
            if (runner_) {
                update_status(status);
                update_radio_status(status);
            }
            QApplication::processEvents();
            grab().save(action.mid(5));
        } else if (action == QStringLiteral("mode=decoder") || action == QStringLiteral("mode=skimmer")) {
            mode_box_->setCurrentIndex(action.endsWith(QStringLiteral("decoder")) ? 1 : 0);
        } else if (action == QStringLiteral("list=all") || action == QStringLiteral("list=signed")) {
            list_box_->setCurrentIndex(action.endsWith(QStringLiteral("signed")) ? 1 : 0);
        } else if (action.startsWith(QStringLiteral("strictness="))) {
            bool ok = false;
            const double points = action.mid(11).toDouble(&ok);
            if (ok && callsign::sanitized_strictness(points) == points) {
                set_strictness(points);
            } else {
                transport_log_ << QStringLiteral("transport: refused %1: the strictness must be 1.5 to 5 points in steps of 0.5").arg(action);
            }
        } else if (action.startsWith(QStringLiteral("known="))) {
            load_known_calls(action.mid(6), tr("from"));
        } else if (action == QStringLiteral("noknown")) {
            set_known_calls(nullptr, {}, {}, KnownKind::None);
        } else if (action == QStringLiteral("download")) {
            known_download_->trigger();
        } else if (action.startsWith(QStringLiteral("follow="))) {
            const double hz = action.mid(7).toDouble() * 1000.0 - stream_center_hz_.value_or(0.0);
            follow_frequency(hz, tr("%1 kHz").arg(action.mid(7)));
        } else if (action.startsWith(QStringLiteral("click="))) {
            const double hz = action.mid(6).toDouble() * 1000.0 - stream_center_hz_.value_or(0.0);
            waterfall_->click_at_hz(waterfall_hz(hz));
        } else if (action == QStringLiteral("listen=on") || action == QStringLiteral("listen=off")) {
            listen_box_->setChecked(action.endsWith(QStringLiteral("on")));
        } else if (action.startsWith(QStringLiteral("pitch="))) {
            pitch_box_->setValue(action.mid(6).toInt());
        } else if (action.startsWith(QStringLiteral("width="))) {
            width_box_->setValue(action.mid(6).toInt());
        } else if (action.startsWith(QStringLiteral("volume="))) {
            volume_slider_->setValue(action.mid(7).toInt());
        } else if (action == QStringLiteral("quit")) {
            stop_radio_for_report();
            if (!automation_.report_path.isEmpty()) write_report(status);
            if (!automation_.decoded_path.isEmpty()) write_decoded(status.stream_s);
            if (!automation_.calls_path.isEmpty()) write_calls();
            QApplication::quit();
        }
    }
}

// Before the last report: the radio's stream ends, so that the clock check judges its last minute (RadioControl::stop_stream).
void MainWindow::stop_radio_for_report() {
    if (runner_ && runner_->source().radio() != nullptr) runner_->source().radio()->stop_stream();
}

void MainWindow::run_automation(const StreamStatus& status) {
    if (!automation_.active()) return;
    run_transport_steps(status);
    if (!runner_) return;
    const bool ended = stream_ended_ || status.state == StreamStatus::State::Stopped;
    if (!automation_.screenshot_path.isEmpty() && !screenshot_done_ && (status.stream_s >= automation_.screenshot_at_s || ended)) {
        refresh_track_views();
        update_markers();
        update_status(status);
        QApplication::processEvents();
        grab().save(automation_.screenshot_path);
        screenshot_done_ = true;
    }
    const bool quitting = automation_.quit_at_end || automation_.quit_at_s;
    const bool failed = status.state == StreamStatus::State::Failed;
    const bool quit_now = (quitting && ended) || (automation_.quit_at_s && status.stream_s >= *automation_.quit_at_s);
    if ((quit_now || ended) && !report_done_) {
        if (quit_now) stop_radio_for_report();
        if (!automation_.report_path.isEmpty()) write_report(status);
        if (!automation_.decoded_path.isEmpty()) write_decoded(status.stream_s);
        if (!automation_.calls_path.isEmpty()) write_calls();
        report_done_ = true;
    }
    if (quit_now) QApplication::exit(failed ? 1 : 0);
}

void MainWindow::write_calls() {
    take_stream_start();
    // The list as shown: all calls, or the signed ones only; in decoder-only mode, the header alone.
    QFile file(automation_.calls_path);
    if (!file.open(QIODevice::WriteOnly)) return;
    file.write(callsign::calls_csv(calls_->shown_rows(), calls_->center_hz(), stream_start_unix_ms_).c_str());
}

void MainWindow::take_stream_start() {
    // A live radio's start is known only once its first block has come (SdrplaySource::start_unix_ms), after the stream began.
    if (!stream_start_unix_ms_ && runner_) stream_start_unix_ms_ = runner_->source().start_unix_ms();
}

void MainWindow::write_decoded(double stream_s) {
    take_stream_start();
    DecodedFileInfo info;
    info.front_end = decoder_name_;
    info.recording = source_name_;
    info.stream_start_unix_ms = stream_start_unix_ms_;
    info.stream_s = stream_s;
    info.written_unix_ms = system_unix_ms();
    if (runner_) {
        info.lost_samples = runner_->source().dropped_samples();  // the report's pipeline_lost_samples
        if (runner_->source().radio() != nullptr) info.radio_resets = runner_->source().radio()->radio_status().resets;
    }
    const std::string text = decoded_json(info, model_->table().rows(), model_->table().retired());
    QFile file(automation_.decoded_path);
    if (file.open(QIODevice::WriteOnly)) file.write(text.data(), static_cast<qint64>(text.size()));
}

void MainWindow::write_report(const StreamStatus& status) {
    report_done_ = true;
    take_stream_start();
    QFile file(automation_.report_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    QTextStream out(&file);
    const CpuRates whole = meter_.whole_run();
    const CpuRates recent = meter_.recent();
    const auto number = [](const std::optional<double>& v) {
        return v ? QString::number(*v, 'f', 3) : QStringLiteral("none");
    };
    out << "recording: " << QString::fromStdString(source_name_) << "\n";
    out << "decoder: " << QString::fromStdString(decoder_name_) << "\n";
    out << "center_hz: " << (stream_center_hz_ ? QString::number(*stream_center_hz_, 'f', 1) : QStringLiteral("none")) << "\n";
    if (!radio_on_) out << "center_from: " << center_origin_ << "\n" << input_note_;
    out << "stream_start_utc: "
        << (stream_start_unix_ms_ ? QString::fromStdString(utc_text(*stream_start_unix_ms_)) : QStringLiteral("none")) << "\n";
    out << "stream_s: " << status.stream_s << "\n";
    out << "wall_s: " << status.wall_s << "\n";
    out << "channel_seconds: " << status.channel_seconds << "\n";
    out << "replayed_channel_seconds: " << status.replayed_channel_seconds << "\n";
    out << "longest_replay_wait_s: " << status.longest_replay_wait_s << "\n";
    out << "live_tracks_at_end: " << model_->table().live_count() << "\n";
    out << "tracks_opened: " << model_->table().opened() << "\n";
    out << "track_budget_at_end: " << status.track_budget << "\n";
    out << "live_tracks_most: " << most_live_ << "\n";
    out << "pipeline_cpu_ms_per_channel_s: " << number(whole.pipeline_ms_per_channel_s) << "\n";
    out << "decoder_ms_per_channel_s: " << number(whole.decoder_ms_per_channel_s) << "\n";
    out << "pipeline_cpu_ms_per_channel_s_last_10s: " << number(recent.pipeline_ms_per_channel_s) << "\n";
    out << "fixed_ms_per_stream_s: " << number(whole.fixed_ms_per_stream_s) << "\n";
    out << "per_track_ms_per_channel_s: " << number(whole.per_track_ms_per_channel_s) << "\n";
    out << "realtime_factor: " << number(whole.speed) << "\n";
    out << "threads: " << threads_ << "\n";
    out << "settings: " << (startup_.store.enabled() ? QDir::toNativeSeparators(startup_.store.path()) : QStringLiteral("none")) << "\n";
    const double process_s = process_cpu_seconds();
    out << "process_cpu_s: " << process_s << "\n";
    out << "process_cpu_ms_per_channel_s: "
        << (status.channel_seconds > 0 ? QString::number(1000.0 * process_s / status.channel_seconds, 'f', 3) : QStringLiteral("none")) << "\n";
    out << "pipeline_thread_cpu_s: " << status.thread_cpu_s << "\n";
    out << "pipeline_cpu_ms_per_stream_s: "
        << (status.stream_s > 0 ? QString::number(1000.0 * status.thread_cpu_s / status.stream_s, 'f', 3) : QStringLiteral("none")) << "\n";
    // The input, and for receiver audio the receiver's tuning and the sound card's counts (core/receiver_audio.hpp).
    out << "input: " << (rx_on_ ? "receiver audio (sound card)" : stream_tuning_ ? "receiver audio (file)" : radio_on_ ? "sdr" : "recording") << "\n";
    if (stream_tuning_) {
        out << "receiver_search_hz: " << stream_tuning_->passband_lo_hz << "," << stream_tuning_->passband_hi_hz << "\n";
        out << "receiver_pitch_hz: " << stream_tuning_->pitch_hz << "\n";
        out << "receiver_sideband: " << (stream_tuning_->lower_sideband ? "lsb" : "usb") << "\n";
        out << "receiver_dial_khz: " << (stream_tuning_->dial_hz ? QString::number(*stream_tuning_->dial_hz / 1000.0, 'f', 3) : QStringLiteral("none")) << "\n";
        out << "receiver_snr: receiver-audio values, after the receiver's gain, filter and AGC: not comparable with SDR I/Q's\n";
    }
    if (rx_capture_ && stream_tuning_ && current_path_.isEmpty()) {
        out << "receiver_audio_device: " << rx_device_ << "\n";
        out << "receiver_audio_rate_hz: " << rx_capture_->audio_rate() << "\n";
        out << "receiver_audio_received_samples: " << rx_capture_->received() << "\n";
        out << "receiver_audio_lost_samples: " << rx_capture_->dropped() << "\n";
        out << "receiver_audio_overruns: " << rx_capture_->overruns() << "\n";
        out << "receiver_audio_silent_s: " << delivery_.silent_s() << "\n";
        out << "receiver_audio_buffer_s: " << QString::number(rx_buffer_s_, 'f', 3) << "\n";
        out << "receiver_audio_zeros_s: " << QString::number(static_cast<double>(rx_capture_->trailing_zeros()) / rx_capture_->audio_rate(), 'f', 2) << "\n";
        // The clock check (core/receiver_audio.hpp): audio lost in gaps, s, and the card's rate against the computer's clock, ppm.
        out << "receiver_audio_gaps_lost_s: " << QString::number(rx_delivery_clock_.lost_s(), 'f', 3) << "\n";
        const std::optional<double> ppm = rx_delivery_clock_.rate_ppm();
        out << "receiver_audio_clock_ppm: " << (ppm ? QString::number(*ppm, 'f', 1) : QStringLiteral("none")) << " over "
            << QString::number(rx_delivery_clock_.span_s(), 'f', 1) << " s\n";
        out << "receiver_audio_problem: " << rx_problem_ << "\n";
    }
    // The call stage: its mode, the list's filter and its known-call list, what it found, and the GUI thread's CPU inside it and its
    // list's model this stream (painting the list is not in it).
    out << "mode: " << (calls_->search() ? "skimmer" : "decoder-only") << "\n";
    out << "call_list: " << (calls_->signed_only() ? "signed" : "all") << "\n";
    out << "call_strictness_points: " << QString::number(calls_->strictness(), 'f', 1) << "\n";
    out << "known_calls: " << (known_calls_ ? QStringLiteral("%1 from %2").arg(known_calls_->size()).arg(QDir::toNativeSeparators(known_path_)) : QStringLiteral("none")) << "\n";
    if (const callsign::CallSearch* calls = calls_->search()) {
        const std::vector<callsign::CallRow>& rows = calls->calls();
        const auto signed_rows = std::count_if(rows.begin(), rows.end(), callsign::is_signed);
        const auto named_rows = std::count_if(rows.begin(), rows.end(), [](const callsign::CallRow& r) { return !callsign::is_signed(r) && !r.heard; });
        out << "calls_reported: " << rows.size() << "\n";
        out << "calls_signed: " << signed_rows << "\n";
        out << "calls_bare: " << static_cast<qint64>(rows.size()) - signed_rows - named_rows << "\n";
        out << "calls_named: " << named_rows << "\n";
        out << "calls_shown: " << calls_->shown_count() << "\n";
    }
    out << "call_stage_cpu_s: " << QString::number(call_stage_cpu_s_, 'f', 4) << "\n";
    out << "call_stage_ms_per_channel_s: "
        << (status.channel_seconds > 0 ? QString::number(1000.0 * call_stage_cpu_s_ / status.channel_seconds, 'f', 4) : QStringLiteral("none")) << "\n";
    // Listening: its controls, where it played, and from its feed the chain's CPU on the pipeline's thread, the latency's parts and
    // the buffer's gaps and drops this stream (core/listen_feed.hpp).
    {
        const ListenStats ls = listen_feed_->stats();
        const auto ms = [](double s) { return QString::number(1000.0 * s, 'f', 2); };
        out << "listen: " << (listen_box_->isChecked() ? "on" : "off") << "\n";
        out << "listen_pitch_hz: " << pitch_box_->value() << "\n";
        out << "listen_width_hz: " << width_box_->value() << "\n";
        out << "listen_volume_db: " << volume_slider_->value() << "\n";
        out << "listen_output: " << (listen_output_.isEmpty() ? QStringLiteral("none") : listen_output_) << "\n";
        out << "listen_problem: " << listen_problem_ << (ls.error.empty() ? QString() : QString::fromStdString(ls.error)) << "\n";
        out << "listen_stream_s: " << QString::number(ls.stream_s, 'f', 3) << "\n";
        out << "listen_cpu_s: " << QString::number(ls.cpu_s, 'f', 4) << "\n";
        out << "listen_cpu_ms_per_stream_s: " << (ls.cpu_ms_per_stream_s() ? QString::number(*ls.cpu_ms_per_stream_s(), 'f', 3) : QStringLiteral("none")) << "\n";
        out << "listen_latency_ms: " << ms(ls.latency_s()) << "\n";
        out << "listen_block_mean_ms: " << ms(ls.block_mean_s) << "\n";
        out << "listen_dsp_delay_ms: " << ms(ls.dsp_delay_s) << "\n";
        out << "listen_fill_mean_ms: " << ms(ls.fill_mean_s) << "\n";
        out << "listen_fill_max_ms: " << ms(ls.fill_max_s) << "\n";
        out << "listen_device_buffer_ms: " << ms(ls.device_buffer_s) << "\n";
        out << "listen_underruns: " << ls.underruns << "\n";
        out << "listen_trims: " << ls.trims << "\n";
    }
    // The spot server: listening or not, its clients now and the spots it has sent.
    out << "spot_server: " << (spot_server_->listening() ? QStringLiteral("port %1").arg(spot_server_->port()) : QStringLiteral("off")) << "\n";
    out << "spot_problem: " << spot_problem_ << "\n";
    out << "spot_clients: " << spot_server_->clients() << "\n";
    out << "spot_clients_logged_in: " << spot_server_->logged_in() << "\n";
    out << "spots_published: " << spot_server_->spots_published() << "\n";
    out << "spot_clients_dropped_slow: " << spot_server_->dropped_slow() << "\n";
    // The waterfall's pixel now, Hz: a click in its picture reaches a pixel or 30 Hz, the wider (click_reach_hz).
    out << "waterfall_pixel_hz: " << QString::number(waterfall_->pixel_hz(), 'f', 3) << "\n";
    // The one-signal pane, when it follows one: where, how many rows it has followed there, and its text; or where it waits.
    if (const std::optional<double> waiting = follow_.waiting_hz()) {
        out << "pane_waiting_hz: " << QString::number(*waiting, 'f', 1) << "\n";
        out << "pane_waiting_reach_hz: " << QString::number(follow_.waiting_reach_hz(), 'f', 3) << "\n";
    }
    if (follow_.active()) {
        out << "pane_freq_hz: " << QString::number(follow_.freq_hz(), 'f', 1) << "\n";
        out << "pane_wpm: " << QString::number(follow_.wpm(), 'f', 1) << "\n";
        out << "pane_rows_followed: " << follow_.rows_followed() << "\n";
        out << "pane_text: " << QString::fromStdString(follow_.text()) << "\n";
    }
    out << "rows_skipped: " << rows_dropped_ << "\n";
    if (runner_) out << "pipeline_lost_samples: " << runner_->source().dropped_samples() << "\n";
    if (runner_ && runner_->source().radio() != nullptr) {
        const RadioStatus radio = runner_->source().radio()->radio_status();
        out << "radio_received_samples: " << radio.received << "\n";
        out << "radio_silent_s: " << delivery_.silent_s() << "\n";
        out << "radio_overload_now: " << radio.overload << "\n";
        out << "radio_resets: " << radio.resets << "\n";
        // The clock check (DeliveryClock): whether it has compared yet (it needs 30 s of stream), the radio's rate against the
        // performance counter's (ppm), the losses it found, their samples and ms, and those the numbers confirmed.
        out << "radio_clock_check: " << (radio.clock_armed ? "armed" : "pending") << "\n";
        out << "radio_rate_offset_ppm: " << (radio.rate_offset_ppm ? QString::number(*radio.rate_offset_ppm, 'f', 2) : QStringLiteral("unknown")) << "\n";
        out << "radio_losses: " << radio.losses << "\n";
        out << "radio_lost_samples: " << radio.lost_samples << "\n";
        out << "radio_lost_ms: " << QString::number(static_cast<double>(radio.lost_samples) * 1000.0 / runner_->source().sample_rate(), 'f', 3) << "\n";
        out << "radio_losses_confirmed: " << radio.losses_confirmed << "\n";
        // Clock-only shortfalls the stream's end came too soon after to judge (DeliveryClock::finish): not losses.
        out << "radio_unjudged_at_end: " << radio.unjudged_at_end << " shortfalls, " << QString::number(radio.unjudged_at_end_ms, 'f', 3)
            << " ms\n";
        // The API's sample numbers (SampleNumbering), corroboration only, unverified (docs/decision-log.md, 2026-12-09): whether skips
        // are filled (--radio-fill-gaps), the places they skipped and the samples skipped, the zeros put in for those up to 2 s if
        // filling, the times they stepped back; whether they were ever trusted, and the blocks that did not follow on.
        out << "radio_numbering: unverified, " << (radio.fills_gaps ? "filled" : "not filled") << "\n";
        out << "radio_numbering_skips: " << radio.numbering_skips << "\n";
        out << "radio_numbering_skipped_samples: " << radio.numbering_skipped_samples << "\n";
        out << "radio_filled_samples: " << radio.filled_samples << "\n";
        out << "radio_numbering_steps_back: " << radio.numbering_steps_back << "\n";
        out << "radio_numbers_trusted: " << (radio.numbers_ever_trusted ? (radio.numbers_trusted ? "yes" : "not now") : "never") << "\n";
        // on, off (the numbers never earned trust within kNumbersVerdictS: they confirm nothing) or pending.
        out << "radio_numbering_check: " << numbering_check(radio, runner_->source().sample_rate()) << "\n";
        out << "radio_numbered_steps: " << radio.numbered_steps << "\n";
        out << "radio_unmatched_steps: " << radio.unmatched_steps << "\n";
        // A line for each place found, the first kMaxReportedGaps, in stream order: kind (lost, numbering, numbering_back, reset), the
        // stream's time (s) and sample (a loss's to within a second), the samples missing or skipped and their length (ms; "unknown"
        // for a reset), filled or not, its UTC, and for a loss whether the numbers confirm it (1 or 0; "none" for the other kinds).
        const std::vector<RadioGap> gaps = runner_->source().radio()->radio_gaps();
        const int rate = runner_->source().sample_rate();
        for (std::size_t i = 0; i < gaps.size() && i < kMaxReportedGaps; ++i) {
            const RadioGap& g = gaps[i];
            const bool known = g.gap.kind != StreamGap::Kind::Reset;
            const bool lost = g.gap.kind == StreamGap::Kind::Lost;
            out << "radio_gap: " << gap_kind_name(g.gap.kind) << " stream_s " << QString::number(g.stream_s, 'f', 6) << " sample "
                << g.gap.at_sample << " samples " << (known ? QString::number(g.gap.samples) : QStringLiteral("unknown")) << " ms "
                << (known ? QString::number(static_cast<double>(g.gap.samples) * 1000.0 / rate, 'f', 3) : QStringLiteral("unknown"))
                << " filled " << (g.gap.filled ? 1 : 0) << " utc "
                << (g.utc_unix_ms ? QString::fromStdString(utc_text(*g.utc_unix_ms)) : QStringLiteral("none")) << " confirmed "
                << (lost ? (g.gap.confirmed ? QStringLiteral("1") : QStringLiteral("0")) : QStringLiteral("none")) << "\n";
        }
        const std::uint64_t listed = std::min<std::uint64_t>(gaps.size(), kMaxReportedGaps);
        const std::uint64_t found = radio.losses + radio.numbering_skips + radio.numbering_steps_back + radio.resets;
        if (found > listed) out << "radio_gaps_not_listed: " << found - listed << "\n";
        // The API callback trace (--radio-trace): its file, the rows written and those it could not keep.
        if (const std::optional<RadioTraceStatus> trace = runner_->source().radio()->radio_trace_status()) {
            out << "radio_trace: " << QString::fromStdWString(trace->path.wstring()) << "\n";
            out << "radio_trace_rows: " << trace->rows << "\n";
            out << "radio_trace_lost_rows: " << trace->lost << "\n";
            out << "radio_trace_error: " << (trace->error.empty() ? QStringLiteral("none") : QString::fromStdString(trace->error)) << "\n";
        } else {
            out << "radio_trace: none\n";
        }
    }
    out << "recording_samples: " << last_recording_.samples << "\n";
    out << "recording_dropped: " << last_recording_.dropped << "\n";
    // The recording's gaps (its sidecar's rows, IqRecorder) and the zeros it holds for samples the radio skipped.
    out << "recording_gaps: " << last_recording_.gaps << "\n";
    out << "recording_filled_samples: " << last_recording_.filled << "\n";
    out << "live_tracks: " << model_->table().live_count() << "\n";
    out << "error: " << QString::fromStdString(status.error) << "\n";
    for (const QString& line : transport_log_) out << line << "\n";
    // Each row's text as the list holds it: past TrackTable::kMaxRowSymbols its latest 4 000 to 4 256 symbols only (the --decoded
    // file holds it whole).
    const auto write_rows = [&](const std::vector<TrackRow>& rows, const char* word) {
        for (const TrackRow& row : rows) {
            out << word << " " << row.id << " freq_hz " << QString::number(row.freq_hz, 'f', 1) << " wpm "
                << QString::number(row.wpm, 'f', 1) << " start_s " << QString::number(row.start_s, 'f', 2) << " tracks "
                << row.tracks << " text " << QString::fromStdString(row.text()) << "\n";
        }
    };
    write_rows(model_->table().rows(), "track");
    write_rows(model_->table().retired(), "track");
    // What the list never showed: it read nothing plausible.
    write_rows(model_->table().hidden(), "hidden");
    write_rows(model_->table().retired_hidden(), "hidden");
}

}  // namespace kz4ap::app
