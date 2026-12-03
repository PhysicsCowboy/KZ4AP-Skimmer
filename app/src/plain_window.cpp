#include "plain_window.hpp"

#include "kz4ap/decoder_name.hpp"
#include "kz4ap/engine.hpp"
#include "kz4ap/file_iq_source.hpp"
#include "kz4ap/receiver_audio_source.hpp"
#include "kz4ap/spectrum.hpp"
#include "kz4ap/wav_reader.hpp"

#include <QAction>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <tuple>
#include <utility>
#include <variant>

namespace kz4ap::app {

namespace {

// As the skimmer's window (main_window.cpp): the GUI's clock, ms, the text every third tick, the status every twelfth.
constexpr int kTickMs = 80;
constexpr int kTextEveryTicks = 3;
constexpr int kStatusEveryTicks = 12;
// The waterfall's height to begin with, pixels: about 5 s of rows at 23.4 rows/s. Heuristic: a glance at what is in the passband.
constexpr int kWaterfallPx = 150;

}  // namespace

PlainWindow::PlainWindow(std::string decoder_name, int threads, PlainAutomation automation, Startup startup,
                         AudioInputBackendFactory backends)
    : decoder_name_(std::move(decoder_name)),
      threads_(threads),
      automation_(std::move(automation)),
      startup_(std::move(startup)),
      backends_(std::move(backends)) {
    setWindowTitle(tr("KZ4AP plain decoder"));
    resize(1000, 600);

    QToolBar* files = addToolBar(tr("File"));
    files->setMovable(false);
    QAction* open = files->addAction(tr("Open WAV..."));
    open->setToolTip(tr("Decode a WAV file of receiver audio, as it plays in real time"));
    connect(open, &QAction::triggered, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Open receiver audio"), QString::fromStdString(startup_.start.recording_folder),
                                                          tr("Receiver audio (*.wav);;All files (*)"));
        if (!path.isEmpty()) open_file(path);
    });
    record_ = files->addAction(tr("Record receiver audio"));
    record_->setToolTip(tr("Write the receiver's audio, as the sound card delivers it, to a WAV file (16-bit mono, at the card's rate) "
                           "until pressed again or receiver audio stops: a recording to send and decode again. Only while receiver "
                           "audio runs from the sound card."));
    connect(record_, &QAction::triggered, this, [this] {
        if (recording()) {
            stop_recording();
            return;
        }
        if (!live_) {
            start_recording(QString());  // refused, and says why
            return;
        }
        const QString folder = startup_.start.recording_folder.empty() ? QDir::homePath()
                                                                       : QString::fromStdString(startup_.start.recording_folder);
        const QString name = QStringLiteral("receiver-audio_%1.wav").arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd_HHmmss'Z'")));
        const QString path = QFileDialog::getSaveFileName(this, tr("Record receiver audio"), QDir(folder).filePath(name),
                                                          tr("WAV audio (*.wav)"));
        if (!path.isEmpty()) start_recording(path);
    });
    files->addSeparator();
    files->addWidget(new QLabel(tr(" Signals: ")));
    count_box_ = new QComboBox;
    for (int n = 1; n <= kMaxPlainPanes; ++n) count_box_->addItem(QString::number(n), n);
    count_box_->setToolTip(tr("How many signals' text to show. A click on the waterfall puts a signal in the pane whose button is set."));
    files->addWidget(count_box_);
    connect(count_box_, &QComboBox::currentIndexChanged, this, [this] { set_pane_count(count_box_->currentData().toInt()); });

    bar_ = new ReceiverAudioBar(this, [this] { return backends_()->devices(); }, false);
    bar_->set_choices(startup_.start);
    connect(bar_, &ReceiverAudioBar::startStopPressed, this, [this] {
        if (live_) {
            stop_all();
        } else {
            start_sound_card();
        }
    });
    // The sideband is the engine's: a new stream. The pitch and the dial only move the automatic pane's aim and the
    // labels' RF.
    connect(bar_, &ReceiverAudioBar::sidebandChanged, this, [this] { restart(); });
    connect(bar_, &ReceiverAudioBar::labelsChanged, this, [this] { update_panes(); });
    build_listen_controls();

    waterfall_ = new WaterfallWidget;
    waterfall_->setMinimumHeight(90);
    connect(waterfall_, &WaterfallWidget::trackClicked, this, [this](std::uint32_t id) { track_clicked(id); });
    auto* panes = new QWidget;
    auto* layout = new QVBoxLayout(panes);
    layout->setContentsMargins(2, 2, 2, 2);
    auto* group = new QButtonGroup(this);
    for (int i = 0; i < kMaxPlainPanes; ++i) {
        Pane& p = panes_[static_cast<std::size_t>(i)];
        p.frame = new QFrame;
        p.frame->setFrameShape(QFrame::StyledPanel);
        auto* v = new QVBoxLayout(p.frame);
        v->setContentsMargins(4, 2, 4, 2);
        auto* top = new QHBoxLayout;
        p.pick = new QRadioButton;
        p.pick->setToolTip(tr("A click on the waterfall puts that signal in this pane"));
        group->addButton(p.pick, i);
        top->addWidget(p.pick);
        p.header = new QLabel;
        top->addWidget(p.header, 1);
        if (i == 0) {
            p.automatic = new QCheckBox(tr("Nearest the pitch"));
            p.automatic->setChecked(true);
            p.automatic->setToolTip(tr("Follow the signal nearest the receiver's CW pitch, within %1 Hz, as the radio's own decoder does: "
                                       "tune a station to the pitch and its text comes here")
                                        .arg(kNearPitchHz, 0, 'f', 0));
            connect(p.automatic, &QCheckBox::toggled, this, [this] { update_panes(); });
            top->addWidget(p.automatic);
        }
        auto* clear = new QPushButton(tr("Clear"));
        connect(clear, &QPushButton::clicked, this, [this, i] {
            Pane& pane = panes_[static_cast<std::size_t>(i)];
            pane.follow.clear();
            if (pane.automatic) pane.automatic->setChecked(false);
            update_pane(pane, i);
            update_markers();
        });
        top->addWidget(clear);
        v->addLayout(top);
        p.text = new QPlainTextEdit;
        p.text->setReadOnly(true);
        p.text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        QFont f = p.text->font();
        f.setPointSizeF(f.pointSizeF() * 1.4);  // read across the room
        p.text->setFont(f);
        v->addWidget(p.text, 1);
        layout->addWidget(p.frame, 1);
    }
    panes_[0].pick->setChecked(true);
    auto* split = new QSplitter(Qt::Vertical);
    split->addWidget(waterfall_);
    split->addWidget(panes);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({kWaterfallPx, 400});
    setCentralWidget(split);

    stream_label_ = new QLabel;
    cpu_label_ = new QLabel;
    statusBar()->addWidget(stream_label_);
    record_label_ = new QLabel;
    statusBar()->addWidget(record_label_);
    statusBar()->addPermanentWidget(cpu_label_);
    set_pane_count(1);
    update_panes();
    bar_->set_status(tr("Open a WAV file of receiver audio, or start the sound card"));

    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { close(); });
    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, [this] { on_tick(); });
    timer_->start(kTickMs);
}

PlainWindow::~PlainWindow() {
    runner_.reset();
    audio_.reset();
    if (input_) input_->stop();
}

void PlainWindow::closeEvent(QCloseEvent* event) {
    if (!saved_ && startup_.store.enabled()) {
        saved_ = true;
        UserChoices now = startup_.start;
        bar_->write_choices(now);
        now.plain_listen_on = listen_box_->isChecked();
        now.plain_listen_followed = listen_source() == ListenSource::FollowedSignal;
        now.plain_listen_volume_db = receiver_volume_db_;
        now.listen_volume_db = followed_volume_db_;
        now.listen_pitch_hz = pitch_box_->value();
        now.listen_width_hz = width_box_->value();
        startup_.store.write_choices(choices_to_save(startup_.saved, startup_.start, now, startup_.given));
    }
    stop_all();
    event->accept();
}

double PlainWindow::pitch_engine_hz() const {
    const ReceiverTuning t = bar_->tuning();
    return t.lower_sideband ? -t.pitch_hz : t.pitch_hz;
}

void PlainWindow::report_problem(const QString& message) {
    problem_ = message;
    std::fprintf(stderr, "kz4ap-skimmer: %s\n", message.toLocal8Bit().constData());
    bar_->set_status(message, true);
    if (automation_.active()) {
        QFile report(automation_.report_path);
        if (!automation_.report_path.isEmpty() && report.open(QIODevice::WriteOnly | QIODevice::Text))
            QTextStream(&report) << "error: " << message << "\n";
        QTimer::singleShot(0, qApp, [] { QApplication::exit(1); });
    } else {
        QMessageBox::warning(this, tr("KZ4AP plain decoder"), message);
    }
}

bool PlainWindow::open_file(const QString& path) {
    const ReceiverTuning tuning = bar_->tuning();
    try {
        check_receiver_tuning(tuning);
        // The channel the box names; Both reads the left; a file without that channel (Right on a mono file) its first, said below.
        const std::filesystem::path file(path.toStdWString());
        const int channels = wav_channels(file);
        int channel = std::max(0, bar_->channel());
        channel_note_.clear();
        if (bar_->channel() == kAllChannels && channels > 1) channel_note_ = tr("the left channel (Both reads the left of a file)");
        if (channel >= channels) {
            channel_note_ = tr("its only channel (the file has %1, the Channel box says %2)").arg(channels).arg(QString::fromStdString(channel_name(bar_->channel())));
            channel = 0;
        }
        auto source = std::make_unique<FileIqSource>(
            file, 0.0, receiver_center_hz(tuning), RecordingOptions{.mirror = tuning.lower_sideband, .input = RecordingInput::Audio, .audio_channel = channel});
        source->set_speed(automation_.speed);
        stop_all();
        capture_.reset();
        device_.clear();
        file_ = path;
        startup_.start.recording_folder = QFileInfo(path).absolutePath().toStdString();
        start_stream(std::move(source), tuning, false);
        bar_->set_status(channel_note_.isEmpty() ? tr("Playing %1").arg(QFileInfo(path).fileName())
                                                 : tr("Playing %1, %2").arg(QFileInfo(path).fileName(), channel_note_));
        return true;
    } catch (const std::exception& e) {
        report_problem(tr("Cannot open %1: %2").arg(path, QString::fromStdString(e.what())));
        return false;
    }
}

bool PlainWindow::start_sound_card() {
    const ReceiverTuning tuning = bar_->tuning();
    try {
        check_receiver_tuning(tuning);
    } catch (const std::exception& e) {
        report_problem(tr("Receiver audio did not start: %1").arg(QString::fromStdString(e.what())));
        return false;
    }
    stop_all();
    if (!input_) {
        input_ = std::make_unique<SoundCardInput>(backends_);
        connect(input_.get(), &SoundCardInput::failed, this, [this](const QString& why) { problem_ = why; });
    }
    auto opened = input_->start(bar_->device_name(), bar_->channel());
    if (const std::string* why = std::get_if<std::string>(&opened)) {
        report_problem(tr("Receiver audio did not start: %1").arg(QString::fromStdString(*why)));
        return false;
    }
    const SoundCardInput::Opened& o = std::get<SoundCardInput::Opened>(opened);
    capture_ = o.capture;
    buffer_s_ = o.buffer_s;
    clock_.start();
    delivery_clock_ = DeliveryClock{};
    file_.clear();
    channel_note_.clear();
    device_ = tr("%1, %2 channel, %3 kHz").arg(QString::fromStdString(o.device), QString::fromStdString(channel_name(bar_->channel())).toLower())
                  .arg(o.format.rate / 1000.0);
    live_ = true;
    bar_->set_running(true);
    start_stream(std::make_unique<ReceiverAudioSource>(o.capture, tuning, o.device), tuning, true);
    bar_->set_status(tr("From %1").arg(device_));
    return true;
}

void PlainWindow::restart() {
    if (live_) {
        start_sound_card();
    } else if (!file_.isEmpty()) {
        open_file(file_);
    }
}

bool PlainWindow::start_recording(const QString& path) {
    if (recording()) stop_recording();
    if (!live_ || !input_ || !capture_) {
        record_label_->setText(tr("Not recording: receiver audio is not running from the sound card (press Start receiver audio first)"));
        return false;
    }
    std::string error;
    record_error_.clear();
    if (!recorder_.open(std::filesystem::path(path.toStdWString()), capture_->audio_rate(), &error)) {
        record_label_->setText(tr("Not recording: %1").arg(QString::fromStdString(error)));
        return false;
    }
    record_path_ = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    input_->set_tap([this](std::span<const float> mono) {
        if (!recorder_.write(mono)) {
            // A full disk or a failed write: the recording stops, its header counting only what was written.
            record_error_ = QString::fromStdString(recorder_.error());
            QMetaObject::invokeMethod(this, [this] { stop_recording(); }, Qt::QueuedConnection);
        }
    });
    record_->setText(tr("Stop recording"));
    update_recording_label();
    return true;
}

void PlainWindow::stop_recording() {
    // Also after the recorder closed itself (a failed write): the tap goes, the button and the line say so.
    if (record_path_.isEmpty()) return;
    if (input_) input_->set_tap({});
    recorder_.close();
    record_->setText(tr("Record receiver audio"));
    update_recording_label();
}

QString PlainWindow::recording_text() const { return record_label_->text(); }

void PlainWindow::update_recording_label() {
    if (record_path_.isEmpty()) return;
    QString line = (recording() ? tr("Recording %1: %2 s") : tr("Recorded %1: %2 s")).arg(record_path_).arg(recorder_.seconds(), 0, 'f', 1);
    if (recorder_.clipped() > 0) line += tr(", %1 samples clipped at full scale").arg(recorder_.clipped());
    if (recorder_.full()) line += tr(", stopped growing at the WAV format's 4 GiB");
    if (!record_error_.isEmpty()) line += tr(" (stopped: %1)").arg(record_error_);
    record_label_->setText(line);
}

void PlainWindow::stop_all(const QString& why) {
    stop_recording();
    close_output();
    runner_.reset();
    feed_.reset();
    if (input_) input_->stop();
    live_ = false;
    bar_->set_running(false);
    if (!why.isEmpty()) bar_->set_status(why, true);
}

void PlainWindow::start_stream(std::unique_ptr<IqSource> source, const ReceiverTuning& tuning, bool live) {
    runner_.reset();
    const int rate = source->sample_rate();
    const int fft_size = choose_fft_size(rate);
    tuning_ = tuning;
    view_ = passband_view(rate, fft_size, tuning.passband_lo_hz, tuning.passband_hi_hz, tuning.lower_sideband);
    table_ = TrackTable{};
    table_.set_keep_retired(!automation_.report_path.isEmpty());
    table_.set_plausible_only(front_end_from_name(decoder_name_) == FrontEnd::Segmental);
    for (int i = 0; i < kMaxPlainPanes; ++i) {
        panes_[static_cast<std::size_t>(i)].follow.clear();
        panes_[static_cast<std::size_t>(i)].shown.clear();
        panes_[static_cast<std::size_t>(i)].text->clear();
    }
    waterfall_->set_receiver_audio_floor(true);
    waterfall_->start(view_.columns * view_.bin_hz, view_.columns, std::nullopt, 0.0);
    waterfall_->set_absolute_axis(view_.center_audio_hz, tuning.lower_sideband ? tr("Audio frequency (kHz; lower sideband: RF falls to the right)")
                                                                              : tr("Audio frequency (kHz)"));
    ended_ = false;
    problem_.clear();
    delivery_ = DeliveryWatch{};
    setWindowTitle(tr("KZ4AP plain decoder - %1").arg(QString::fromStdString(source->description())));
    const double hop_s = (fft_size / 2.0) / rate;
    feed_ = std::make_unique<DisplayFeed>(frames_per_row_for(kRowPeriodS, hop_s));
    DisplayFeed* feed = feed_.get();
    EngineConfig config = engine_config_for_decoder(decoder_name_);
    config.worker_threads = threads_;
    std::tie(config.passband_lo_hz, config.passband_hi_hz) = engine_passband_hz(tuning);
    config.receiver_audio = true;  // the receiver's filter and AGC learned from the audio (EngineConfig::receiver_audio)
    if (!automation_.word_spaces) config.segmental.word_space.mode = 0;
    // A file is heard through the tap (core/listen_feed.hpp), each block as it is read, before the engine; while listening is off the
    // tap only notes where the stream is. The sound card has none: the operator hears his radio.
    listen_feed_->stream_started();
    listen_new_signal_ = true;
    listen_row_.reset();
    text_lag_ = TextLagMeter{};
    listen_tail_.invalidate();
    runner_ = std::make_unique<StreamRunner>(std::move(source), std::move(config), [feed](const Event& event) { feed->on_event(event); },
                                             live ? nullptr : listen_feed_);
    pause_->setText(tr("Pause"));
    update_panes();
    update_listen();
}

void PlainWindow::set_pane_count(int count) {
    pane_count_ = std::clamp(count, 1, kMaxPlainPanes);
    for (int i = 0; i < kMaxPlainPanes; ++i) panes_[static_cast<std::size_t>(i)].frame->setVisible(i < pane_count_);
    // The button for clicks stays on a pane in view.
    bool any = false;
    for (int i = 0; i < pane_count_; ++i) any = any || panes_[static_cast<std::size_t>(i)].pick->isChecked();
    if (!any) panes_[0].pick->setChecked(true);
    for (int i = 0; i < kMaxPlainPanes; ++i) panes_[static_cast<std::size_t>(i)].pick->setVisible(pane_count_ > 1);
}

void PlainWindow::track_clicked(std::uint32_t id) {
    int index = 0;
    for (int i = 0; i < pane_count_; ++i)
        if (panes_[static_cast<std::size_t>(i)].pick->isChecked()) index = i;
    Pane& pane = panes_[static_cast<std::size_t>(index)];
    if (!pane.follow.follow(table_, id)) return;
    if (pane.automatic) pane.automatic->setChecked(false);  // a signal picked by hand stays
    pane.shown.clear();
    // The next click fills the next pane in view.
    if (pane_count_ > 1) panes_[static_cast<std::size_t>((index + 1) % pane_count_)].pick->setChecked(true);
    update_pane(pane, index);
    update_markers();
}

void PlainWindow::on_tick() {
    ++ticks_;
    if (recording()) update_recording_label();
    update_listen();
    if (ticks_ % kStatusEveryTicks == 0) update_listen_status();
    if (!runner_ || !feed_) return;
    const StreamStatus status = runner_->status();
    DisplayBatch batch = feed_->drain();
    std::vector<WaterfallRow> rows;
    rows.reserve(batch.rows.size());
    for (const WaterfallRow& row : batch.rows) rows.push_back(view_.cut(row));
    waterfall_->add_rows(std::move(rows));
    table_.advance(status.stream_s);
    if (live_ && capture_) {
        delivery_.update(capture_->received(), status.wall_s);
        delivery_clock_.update(capture_->received(), capture_->audio_rate(), clock_.elapsed() / 1000.0, buffer_s_);
    }
    for (const TrackUpdate& update : batch.updates) std::visit([&](const auto& event) { table_.apply(event); }, update);
    const bool ended = status.state == StreamStatus::State::Finished || status.state == StreamStatus::State::Failed;
    if (ended && !ended_) {
        ended_ = true;
        if (audio_) {
            // Its tail, then the device's own buffer and a tick's margin (kTickMs), before the output closes.
            const double tail_s = listen_feed_->finish() + listen_feed_->stats().device_buffer_s;
            listen_tail_ms_ = static_cast<qint64>(std::ceil(1000.0 * tail_s)) + kTickMs;
            listen_tail_.start();
        }
        table_.end_of_stream();
        if (status.state == StreamStatus::State::Failed) {
            const QString why = QString::fromStdString(status.error);
            if (recording()) {
                // The device is gone: the recording ends here, its header finished, and says why.
                stop_recording();
                record_label_->setText(record_label_->text() + tr(" (stopped: the sound card failed: %1)").arg(why));
            }
            if (input_) input_->stop();
            live_ = false;
            bar_->set_running(false);
            problem_ = why;
            bar_->set_status(tr("Stopped: %1").arg(why), true);
        } else {
            bar_->set_status(tr("%1 played to its end").arg(QFileInfo(file_).fileName()));
        }
    }
    if (ticks_ % kTextEveryTicks == 0 || ended) {
        update_panes();
        update_markers();
    }
    if (ticks_ % kStatusEveryTicks == 0 || ended) update_status(status);
    run_automation(status);
}

void PlainWindow::update_panes() {
    if (panes_[0].automatic && panes_[0].automatic->isChecked()) {
        // On automatic the pane is the frequency's running text: a change of signal keeps what it showed (a QSO's turnover).
        // A signal within kTurnoverHz of the followed one is the same QSO and goes on with its text (follow_on); one farther off is
        // another conversation and starts the pane afresh (follow).
        Pane& p0 = panes_[0];
        std::optional<std::uint32_t> id = auto_pick(table_, p0.follow, pitch_engine_hz());
        bool same_qso = false;
        if (id && automation_.turnovers && p0.follow.active()) {
            const auto row = table_.row_of(*id);
            same_qso = row && std::abs(table_.rows()[*row].freq_hz - p0.follow.freq_hz()) <= kTurnoverHz;
        }
        if (!id && automation_.turnovers) {
            id = turnover_pick(table_, p0.follow, pitch_engine_hz());
            same_qso = id.has_value();
        }
        if (id) {
            if (same_qso) p0.follow.follow_on(table_, *id); else p0.follow.follow(table_, *id);
            p0.shown.clear();
        }
    }
    for (int i = 0; i < kMaxPlainPanes; ++i) {
        Pane& p = panes_[static_cast<std::size_t>(i)];
        p.follow.update(table_);
        update_pane(p, i);
    }
    // The first pane's text against the audio heard: the stream time heard now is where the tap has read to less the audio's way from
    // the tap to the speaker (the chain's delay, the buffer's mean fill and the device's buffer: ListenStats); without listening, where
    // the tap has read to. Not while replaying (Back), when the audio is behind on purpose.
    const ListenStats ls = listen_feed_->stats();
    const std::optional<std::size_t> row = panes_[0].follow.row_id() ? table_.row_of(*panes_[0].follow.row_id()) : std::nullopt;
    if (!runner_ || live_ || !row || replay_behind_s() > 0.0) {
        text_lag_.observe(nullptr, 0.0);
    } else {
        const bool heard = audio_ && ls.output_running && ls.stream_s > 0.0;
        const double heard_s = ls.position_s - (heard ? ls.dsp_delay_s + ls.fill_mean_s + ls.device_buffer_s : 0.0);
        text_lag_.observe(&table_.rows()[*row], heard_s);
    }
}

void PlainWindow::update_pane(Pane& p, int index) {
    if (!p.follow.active()) {
        p.header->setText(index == 0 && p.automatic->isChecked()
                              ? tr("Waiting for a signal within %1 Hz of the %2 Hz pitch").arg(kNearPitchHz, 0, 'f', 0).arg(bar_->tuning().pitch_hz, 0, 'f', 0)
                              : tr("Click a signal on the waterfall"));
        if (!p.text->toPlainText().isEmpty()) p.text->clear();
        p.shown.clear();
        return;
    }
    const double audio = view_.audio_hz(p.follow.freq_hz());
    const std::optional<double> center = receiver_center_hz(bar_->tuning());
    QString where = tr("%1 Hz").arg(audio, 0, 'f', 0);
    if (center) where += tr(" (RF %1 kHz)").arg((*center + p.follow.freq_hz()) / 1000.0, 0, 'f', 3);
    const QString speed = p.follow.wpm() > 0 ? tr("%1 WPM").arg(p.follow.wpm(), 0, 'f', 1) : tr("- WPM");
    p.header->setText(tr("%1, %2, %3").arg(where, speed, p.follow.live() ? tr("live") : tr("ended")));
    const QString text = QString::fromStdString(p.follow.text());
    if (text == p.shown) return;
    QScrollBar* scroll = p.text->verticalScrollBar();
    const bool at_end = scroll->value() >= scroll->maximum();
    const int was = scroll->value();
    p.text->setPlainText(text);
    scroll->setValue(at_end ? scroll->maximum() : was);
    p.shown = text;
}

void PlainWindow::update_markers() {
    std::vector<WaterfallWidget::Marker> markers;
    for (const TrackRow& row : table_.rows()) {
        bool selected = false;
        for (int i = 0; i < pane_count_; ++i) selected = selected || panes_[static_cast<std::size_t>(i)].follow.row_id() == row.id;
        markers.push_back({row.id, view_.widget_hz(row.freq_hz), row.live(), selected});
    }
    waterfall_->set_markers(std::move(markers));
}

void PlainWindow::update_status(const StreamStatus& status) {
    QString line = tr("Stream %1 s").arg(status.stream_s, 0, 'f', 1);
    if (live_ && capture_) {
        const int rate = capture_->audio_rate();
        for (const std::string& w : sound_card_warnings(delivery_.stalled(), delivery_.silent_s(), capture_->received(), capture_->trailing_zeros(),
                                                        rate, delivery_clock_))
            line += QStringLiteral("; ") + QString::fromStdString(w);
        line += tr("; from %1, buffer %2 s").arg(device_).arg(buffer_s_, 0, 'f', 2);
        if (capture_->overruns() > 0)
            line += tr("; lost %1 s in %2 gaps (the pipeline fell behind)")
                        .arg(static_cast<double>(capture_->dropped()) / capture_->audio_rate(), 0, 'f', 2)
                        .arg(capture_->overruns());
    } else if (!file_.isEmpty()) {
        line += tr("; %1").arg(QFileInfo(file_).fileName());
        if (!channel_note_.isEmpty()) line += tr(", %1").arg(channel_note_);
    }
    line += tr("; SNRs and levels are receiver-audio values");
    stream_label_->setText(line);
    // s of stream: the first seconds' replays read high (as the skimmer's window). Heuristic.
    constexpr double kCpuShownFromS = 10.0;
    if (status.stream_s >= kCpuShownFromS)
        cpu_label_->setText(tr("CPU %1 ms per s of stream").arg(1000.0 * status.thread_cpu_s / status.stream_s, 0, 'f', 1));
}

QString PlainWindow::status_text() const { return stream_label_->text(); }

void PlainWindow::build_listen_controls() {
    addToolBarBreak();
    QToolBar* bar = addToolBar(tr("Listening"));
    bar->setMovable(false);
    listen_box_ = new QCheckBox(tr("Listen"));
    listen_box_->setToolTip(tr("Hear the WAV file as it is decoded, through the default sound output, to compare your copy with the "
                               "text. Not for the sound card: there you hear the radio itself."));
    bar->addWidget(listen_box_);
    // Pause and Back first, so that a narrow window keeps them in view.
    pause_ = bar->addAction(tr("Pause"));
    pause_->setShortcut(Qt::Key_Space);
    pause_->setToolTip(tr("Stop the file: its audio and its decoding stop together; Resume goes on from there (Space)"));
    connect(pause_, &QAction::triggered, this, [this] { set_paused(!paused()); });
    back_ = bar->addAction(tr("Back 10 s"));
    back_->setToolTip(tr("Hear the last 10 s of audio again. The decoding waits meanwhile and goes on where it was once the audio has "
                         "caught up: the text already shown is not decoded again, and stays as it is."));
    connect(back_, &QAction::triggered, this, [this] { back(); });
    bar->addSeparator();
    listen_source_box_ = new QComboBox;
    listen_source_box_->addItem(tr("Receiver audio"), static_cast<int>(ListenSource::ReceiverAudio));
    listen_source_box_->addItem(tr("Followed signal"), static_cast<int>(ListenSource::FollowedSignal));
    listen_source_box_->setToolTip(tr("Receiver audio: the file's audio as recorded (its channel as the Channel box says), at its own "
                                      "level and the volume. Followed signal: the first pane's signal alone, through a CW filter at the "
                                      "pitch and an automatic gain control, as the skimmer's Listen plays it."));
    bar->addWidget(listen_source_box_);
    bar->addWidget(new QLabel(tr(" Volume ")));
    volume_slider_ = new QSlider(Qt::Horizontal);
    volume_slider_->setFixedWidth(110);
    bar->addWidget(volume_slider_);
    volume_label_ = new QLabel;
    volume_label_->setMinimumWidth(volume_label_->fontMetrics().horizontalAdvance(tr("-60 dB re the AGC's level")));
    bar->addWidget(volume_label_);
    auto* pitch = new QWidget;
    auto* pitch_row = new QHBoxLayout(pitch);
    pitch_row->setContentsMargins(0, 0, 0, 0);
    pitch_row->addWidget(new QLabel(tr(" Pitch ")));
    pitch_box_ = new QSpinBox;
    pitch_box_->setRange(static_cast<int>(LiveListener::kMinPitchHz), static_cast<int>(LiveListener::kMaxPitchHz));
    pitch_box_->setSuffix(tr(" Hz"));
    pitch_box_->setToolTip(tr("The audio tone the followed signal is heard at (the skimmer's Listen pitch)"));
    pitch_row->addWidget(pitch_box_);
    pitch_action_ = bar->addWidget(pitch);
    auto* width = new QWidget;
    auto* width_row = new QHBoxLayout(width);
    width_row->setContentsMargins(0, 0, 0, 0);
    width_row->addWidget(new QLabel(tr(" Filter ")));
    width_box_ = new QSpinBox;
    width_box_->setRange(static_cast<int>(LiveListener::kMinBandwidthHz), static_cast<int>(LiveListener::kMaxBandwidthHz));
    width_box_->setSingleStep(50);
    width_box_->setSuffix(tr(" Hz"));
    width_box_->setToolTip(tr("The CW filter's width, between its points 6 dB below the passband (the skimmer's Listen filter)"));
    width_row->addWidget(width_box_);
    width_action_ = bar->addWidget(width);
    // What listening does now, first on the status line (its messages are too long for the row).
    listen_label_ = new QLabel;
    // At least about 45 characters' room, the rest of the line if there is more; hidden while it has nothing to say.
    listen_label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    listen_label_->setMinimumWidth(listen_label_->fontMetrics().horizontalAdvance(QString(45, QLatin1Char('n'))));
    statusBar()->addWidget(listen_label_, 1);

    // The saved choices: the plain decoder's own (on, source, receiver audio's volume) and, for the followed signal, the skimmer's
    // Listen pitch, filter and volume (one chain, one set of settings).
    receiver_volume_db_ = startup_.start.plain_listen_volume_db;
    followed_volume_db_ = startup_.start.listen_volume_db;
    pitch_box_->setValue(static_cast<int>(std::lround(startup_.start.listen_pitch_hz)));
    width_box_->setMaximum(static_cast<int>(LiveListener::max_bandwidth_hz(pitch_box_->value())));
    width_box_->setValue(static_cast<int>(std::lround(startup_.start.listen_width_hz)));
    listen_source_box_->setCurrentIndex(startup_.start.plain_listen_followed ? 1 : 0);
    listen_box_->setChecked(startup_.start.plain_listen_on);
    show_listen_source();

    connect(listen_box_, &QCheckBox::toggled, this, [this](bool on) {
        if (on) listen_problem_.clear();
        listen_settings_changed();
        update_listen();
        update_listen_status();
    });
    connect(listen_source_box_, &QComboBox::currentIndexChanged, this, [this] {
        show_listen_source();
        listen_settings_changed();
        update_listen_status();
    });
    connect(volume_slider_, &QSlider::valueChanged, this, [this](int v) {
        (listen_source() == ListenSource::ReceiverAudio ? receiver_volume_db_ : followed_volume_db_) = v;
        show_listen_source();
        listen_settings_changed();
    });
    connect(pitch_box_, &QSpinBox::valueChanged, this, [this](int pitch) {
        width_box_->setMaximum(static_cast<int>(LiveListener::max_bandwidth_hz(pitch)));
        listen_settings_changed();
    });
    connect(width_box_, &QSpinBox::valueChanged, this, [this] { listen_settings_changed(); });
    listen_settings_changed();
    update_listen_status();
}

ListenSource PlainWindow::listen_source() const {
    return static_cast<ListenSource>(listen_source_box_->currentData().toInt());
}

void PlainWindow::show_listen_source() {
    const bool receiver = listen_source() == ListenSource::ReceiverAudio;
    {
        const QSignalBlocker blocker(volume_slider_);
        if (receiver) {
            volume_slider_->setRange(static_cast<int>(AudioPassThrough::kMinGainDb), static_cast<int>(AudioPassThrough::kMaxGainDb));
            volume_slider_->setValue(static_cast<int>(std::lround(receiver_volume_db_)));
            volume_slider_->setToolTip(tr("The file's audio, dB re its own level: 0 dB plays it as recorded"));
        } else {
            volume_slider_->setRange(static_cast<int>(LiveListener::kMinVolumeDb), 0);
            volume_slider_->setValue(static_cast<int>(std::lround(followed_volume_db_)));
            volume_slider_->setToolTip(tr("The followed signal, dB re the level the automatic gain control holds it at"));
        }
    }
    const int v = volume_slider_->value();
    volume_label_->setText(receiver ? tr("%1%2 dB re the file").arg(v > 0 ? QStringLiteral("+") : QString()).arg(v)
                                    : tr("%1 dB re the AGC's level").arg(v));
    pitch_action_->setVisible(!receiver);
    width_action_->setVisible(!receiver);
}

void PlainWindow::set_listening(bool on) { listen_box_->setChecked(on); }
bool PlainWindow::listening() const { return listen_box_->isChecked(); }

void PlainWindow::set_listen_source(ListenSource source) {
    listen_source_box_->setCurrentIndex(source == ListenSource::ReceiverAudio ? 0 : 1);
}

void PlainWindow::set_listen_volume_db(double volume_db) { volume_slider_->setValue(static_cast<int>(std::lround(volume_db))); }

void PlainWindow::listen_settings_changed() {
    ListenSettings s;
    s.on = listen_box_->isChecked() && audio_ != nullptr;
    s.source = listen_source();
    s.pitch_hz = pitch_box_->value();
    s.width_hz = width_box_->value();
    s.volume_db = followed_volume_db_;
    s.receiver_volume_db = receiver_volume_db_;
    listen_feed_->set_settings(s);
}

PlaybackControl* PlainWindow::playback() const {
    return runner_ && !live_ && !file_.isEmpty() ? runner_->source().playback() : nullptr;
}

bool PlainWindow::set_paused(bool paused) {
    PlaybackControl* p = playback();
    if (p == nullptr || ended_) return false;
    p->set_paused(paused);
    pause_->setText(paused ? tr("Resume") : tr("Pause"));
    update_listen();
    update_listen_status();
    return true;
}

bool PlainWindow::paused() const {
    const PlaybackControl* p = playback();
    return p != nullptr && p->paused();
}

double PlainWindow::back() {
    PlaybackControl* p = playback();
    if (p == nullptr || ended_ || !audio_) return 0.0;
    const double moved = p->rewind(kBackS);
    update_listen_status();
    return moved;
}

double PlainWindow::replay_behind_s() const {
    const PlaybackControl* p = playback();
    return p ? p->replay_behind_s() : 0.0;
}

std::optional<StreamStatus> PlainWindow::stream_status() const {
    return runner_ ? std::optional<StreamStatus>(runner_->status()) : std::nullopt;
}

void PlainWindow::close_output() {
    if (!audio_) return;
    audio_.reset();
    listen_output_.clear();
    listen_settings_changed();
}

void PlainWindow::update_listen() {
    if (listen_box_ == nullptr) return;
    // The output is opened only for a file that can be heard: playing, at 1x (another speed is refused, and opens no device).
    const bool file_playing = playback() != nullptr && !ended_ && playback()->speed() == 1.0;
    if (listen_box_->isChecked() && file_playing && !audio_) {
        listen_output_.clear();
        audio_ = std::make_unique<AudioOutput>(listen_feed_, automation_.listen_wav_path);
        connect(audio_.get(), &AudioOutput::started, this, [this](const QString& what, int rate, double buffer_s) {
            listen_output_ = tr("%1, %2 kHz, its buffer %3 ms").arg(what).arg(rate / 1000.0).arg(1000.0 * buffer_s, 0, 'f', 0);
            update_listen_status();
        });
        connect(audio_.get(), &AudioOutput::failed, this, [this](const QString& why) {
            listen_problem_ = why;
            // The box is unticked after this signal returns: the output goes then.
            QTimer::singleShot(0, this, [this] { listen_box_->setChecked(false); });
            update_listen_status();
        });
        audio_->start();
        listen_new_signal_ = true;
        listen_settings_changed();
    } else if (audio_ && (!listen_box_->isChecked() || !file_playing)) {
        // At the file's end the buffered tail plays out, faded (ListenFeed::finish), before the output closes.
        if (listen_box_->isChecked() && ended_ && listen_tail_.isValid() && listen_tail_.elapsed() < listen_tail_ms_) return;
        close_output();
    }
    // A file is heard at 1x only, and not while paused.
    const PlaybackControl* p = playback();
    listen_feed_->set_realtime(p != nullptr && p->speed() == 1.0 && !p->paused() && !ended_);
    // The first pane's signal, for the followed signal's chain: another row is another station.
    const Pane& p0 = panes_[0];
    if (p0.follow.active()) {
        if (p0.follow.row_id() != listen_row_) listen_new_signal_ = true;
        listen_row_ = p0.follow.row_id();
        listen_feed_->set_target(p0.follow.freq_hz(), listen_new_signal_);
        listen_new_signal_ = false;
    } else {
        listen_feed_->set_target(std::nullopt, false);
    }
}

void PlainWindow::update_listen_status() {
    if (listen_label_ == nullptr) return;
    const ListenStats s = listen_feed_->stats();
    const PlaybackControl* p = playback();
    // Short, on the status line beside the stream's; the whole story in the tooltip. Shown only while it has something to say.
    QString line, more;
    if (!listen_box_->isChecked()) {
        if (!listen_problem_.isEmpty()) line = tr("<b>Listening stopped: %1</b>").arg(listen_problem_.toHtmlEscaped());
    } else if (live_) {
        line = tr("Listening is for a WAV file");
        more = tr("On the sound card you hear the radio itself.");
    } else if (p == nullptr) {
        line = tr("Open a WAV file to hear it");
    } else if (ended_) {
        line = tr("The file has ended");
    } else if (p->speed() != 1.0) {
        line = tr("<b>Silent: heard at 1x only (now %1)</b>").arg(std::isinf(p->speed()) ? tr("max") : tr("%1x").arg(p->speed()));
        more = tr("A file is heard at 1x only. This run plays it at another speed (--speed): start without it, or with --speed 1.");
    } else if (p->paused()) {
        line = tr("Paused");
    } else if (!s.error.empty()) {
        line = tr("<b>Silent: %1</b>").arg(QString::fromStdString(s.error).toHtmlEscaped());
    } else if (!s.output_running) {
        line = tr("Opening the sound output");
    } else {
        const double behind = replay_behind_s();
        if (behind > 0.0) line = tr("Replaying, %1 s behind the decoding; ").arg(behind, 0, 'f', 1);
        if (listen_source() == ListenSource::ReceiverAudio) {
            line += tr("hearing the file");
            if (s.clipped > 0) line += tr(", %1 samples clipped: lower the volume").arg(s.clipped);
        } else {
            line += panes_[0].follow.active() ? tr("hearing the first pane at %1 Hz").arg(pitch_box_->value())
                                              : tr("silent: the first pane follows no signal");
            if (s.out_of_band) line += tr(" (outside the band)");
        }
        const double way_s = s.dsp_delay_s + s.fill_mean_s + s.device_buffer_s;
        line += tr("; sound %1 ms after decoding").arg(1000.0 * way_s, 0, 'f', 0);
        more = tr("The sound reaches the speaker about %1 ms after the decoder reads it; a character's text comes later than its sound "
                  "by the decoder's own delay (the user guide, \"The plain decoder\"). While replaying, the decoding waits.")
                   .arg(1000.0 * way_s, 0, 'f', 0);
    }
    listen_label_->setText(line.isEmpty() ? QString() : QStringLiteral(" ") + line);
    listen_label_->setVisible(!line.isEmpty());
    QString tip = more;
    if (!listen_output_.isEmpty()) tip += (tip.isEmpty() ? QString() : QStringLiteral("\n")) + tr("Playing to %1").arg(listen_output_);
    listen_label_->setToolTip(tip);
    const bool file_playing = p != nullptr && !ended_;
    pause_->setEnabled(file_playing);
    back_->setEnabled(file_playing && audio_ != nullptr);
}

QString PlainWindow::listen_text() const { return listen_label_->text(); }

void PlainWindow::run_automation(const StreamStatus& status) {
    if (!automation_.active()) return;
    const bool ended = ended_ || status.state == StreamStatus::State::Stopped;
    if (!automation_.screenshot_path.isEmpty() && !screenshot_done_ && (status.stream_s >= automation_.screenshot_at_s || ended)) {
        update_panes();
        update_markers();
        update_status(status);
        QApplication::processEvents();
        grab().save(automation_.screenshot_path);
        screenshot_done_ = true;
    }
    const bool quit_now = (automation_.quit_at_end && ended) || (automation_.quit_at_s && status.stream_s >= *automation_.quit_at_s);
    if ((quit_now || ended) && !report_done_ && !automation_.report_path.isEmpty()) write_report(status);
    if (quit_now) QApplication::exit(status.state == StreamStatus::State::Failed ? 1 : 0);
}

void PlainWindow::write_report(const StreamStatus& status) {
    report_done_ = true;
    QFile file(automation_.report_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    QTextStream out(&file);
    out << "window: plain decoder\n";
    out << "decoder: " << QString::fromStdString(decoder_name_) << "\n";
    out << "input: " << (capture_ ? QStringLiteral("receiver audio (sound card): %1").arg(device_) : QStringLiteral("receiver audio (file): %1").arg(QDir::toNativeSeparators(file_))) << "\n";
    out << "receiver_search_hz: " << tuning_.passband_lo_hz << "," << tuning_.passband_hi_hz << "\n";
    out << "receiver_pitch_hz: " << tuning_.pitch_hz << "\n";
    out << "receiver_sideband: " << (tuning_.lower_sideband ? "lsb" : "usb") << "\n";
    out << "receiver_dial_khz: " << (tuning_.dial_hz ? QString::number(*tuning_.dial_hz / 1000.0, 'f', 3) : QStringLiteral("none")) << "\n";
    out << "receiver_snr: receiver-audio values, after the receiver's gain, filter and AGC: not comparable with SDR I/Q's\n";
    out << "state: " << static_cast<int>(status.state) << (status.error.empty() ? QString() : QStringLiteral(" (%1)").arg(QString::fromStdString(status.error))) << "\n";
    out << "stream_s: " << status.stream_s << "\n";
    out << "wall_s: " << status.wall_s << "\n";
    out << "threads: " << threads_ << "\n";
    out << "speed: " << automation_.speed << "\n";
    out << "channel_seconds: " << status.channel_seconds << "\n";
    out << "pipeline_thread_cpu_s: " << status.thread_cpu_s << "\n";
    out << "pipeline_cpu_ms_per_stream_s: "
        << (status.stream_s > 0 ? QString::number(1000.0 * status.thread_cpu_s / status.stream_s, 'f', 3) : QStringLiteral("none")) << "\n";
    out << "pipeline_cpu_ms_per_channel_s: "
        << (status.channel_seconds > 0 ? QString::number(1000.0 * status.thread_cpu_s / status.channel_seconds, 'f', 3) : QStringLiteral("none")) << "\n";
    if (capture_) {
        out << "receiver_audio_rate_hz: " << capture_->audio_rate() << "\n";
        out << "receiver_audio_received_samples: " << capture_->received() << "\n";
        out << "receiver_audio_lost_samples: " << capture_->dropped() << "\n";
        out << "receiver_audio_overruns: " << capture_->overruns() << "\n";
        out << "receiver_audio_silent_s: " << delivery_.silent_s() << "\n";
        out << "receiver_audio_buffer_s: " << QString::number(buffer_s_, 'f', 3) << "\n";
        out << "receiver_audio_zeros_s: " << QString::number(static_cast<double>(capture_->trailing_zeros()) / capture_->audio_rate(), 'f', 2) << "\n";
        out << "receiver_audio_gaps_lost_s: " << QString::number(delivery_clock_.lost_s(), 'f', 3) << "\n";
        const std::optional<double> ppm = delivery_clock_.rate_ppm();
        out << "receiver_audio_clock_ppm: " << (ppm ? QString::number(*ppm, 'f', 1) : QStringLiteral("none")) << " over " << QString::number(delivery_clock_.span_s(), 'f', 1) << " s\n";
    }
    out << "problem: " << problem_ << "\n";
    out << "recording: " << (record_path_.isEmpty() ? QStringLiteral("none") : recording_text()) << "\n";
    // Listening to the file (core/listen_feed.hpp): its controls, where it played, the audio's way from the tap to the speaker, and
    // the first pane's text lag behind the audio heard (TextLagMeter; s, over the characters counted).
    {
        const ListenStats ls = listen_feed_->stats();
        const auto ms = [](double s) { return QString::number(1000.0 * s, 'f', 1); };
        out << "listen: " << (listen_box_->isChecked() ? "on" : "off") << "\n";
        out << "listen_source: " << (listen_source() == ListenSource::ReceiverAudio ? "receiver audio" : "followed signal") << "\n";
        out << "listen_receiver_volume_db_re_file: " << receiver_volume_db_ << "\n";
        out << "listen_followed_volume_db_re_agc: " << followed_volume_db_ << "\n";
        out << "listen_output: " << (listen_output_.isEmpty() ? QStringLiteral("none") : listen_output_) << "\n";
        out << "listen_problem: " << listen_problem_ << QString::fromStdString(ls.error) << "\n";
        out << "listen_stream_s: " << QString::number(ls.stream_s, 'f', 3) << "\n";
        out << "listen_position_s: " << QString::number(ls.position_s, 'f', 3) << "\n";
        out << "listen_jumps: " << ls.jumps << "\n";
        out << "listen_dsp_delay_ms: " << ms(ls.dsp_delay_s) << "\n";
        out << "listen_fill_mean_ms: " << ms(ls.fill_mean_s) << "\n";
        out << "listen_device_buffer_ms: " << ms(ls.device_buffer_s) << "\n";
        out << "listen_underruns: " << ls.underruns << "\n";
        out << "listen_clipped_samples: " << ls.clipped << "\n";
        const auto lag = [&](double q) {
            const std::optional<double> v = text_lag_.quantile(q);
            return v ? QString::number(*v, 'f', 3) : QStringLiteral("none");
        };
        out << "text_lag_chars: " << text_lag_.count() << "\n";
        out << "text_lag_p10_s: " << lag(0.1) << "\n";
        out << "text_lag_median_s: " << lag(0.5) << "\n";
        out << "text_lag_p90_s: " << lag(0.9) << "\n";
    }
    for (int i = 0; i < pane_count_; ++i) {
        const Pane& p = panes_[static_cast<std::size_t>(i)];
        if (!p.follow.active()) continue;
        out << "pane " << i + 1 << ": " << QString::number(view_.audio_hz(p.follow.freq_hz()), 'f', 1) << " Hz audio, "
            << QString::number(p.follow.wpm(), 'f', 1) << " WPM: " << QString::fromStdString(p.follow.text()) << "\n";
    }
    for (const TrackRow& row : table_.retired())
        out << "row " << row.id << " (ended) " << QString::number(view_.audio_hz(row.freq_hz), 'f', 1) << " Hz audio, "
            << QString::number(row.wpm, 'f', 1) << " WPM: " << QString::fromStdString(row.text()) << "\n";
    for (const TrackRow& row : table_.rows())
        out << "row " << row.id << " " << QString::number(view_.audio_hz(row.freq_hz), 'f', 1) << " Hz audio, "
            << QString::number(row.wpm, 'f', 1) << " WPM: " << QString::fromStdString(row.text()) << "\n";
}

}  // namespace kz4ap::app
