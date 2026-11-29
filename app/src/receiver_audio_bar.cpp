#include "receiver_audio_bar.hpp"

#include <QAction>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolBar>

#include <algorithm>
#include <cmath>
#include <utility>

namespace kz4ap::app {

ReceiverAudioBar::ReceiverAudioBar(QMainWindow* window, std::function<std::vector<AudioInputDevice>()> list_devices, bool with_plain_button)
    : QObject(window), list_(std::move(list_devices)) {
    window->addToolBarBreak();
    QToolBar* bar = window->addToolBar(tr("Receiver audio"));
    bar->setMovable(false);
    bar->addWidget(new QLabel(tr(" Receiver audio (sound card): ")));
    device_ = new QComboBox;
    device_->setEditable(true);
    device_->setInsertPolicy(QComboBox::NoInsert);
    device_->setMinimumWidth(240);
    device_->lineEdit()->setPlaceholderText(tr("sound device: required"));
    device_->setToolTip(tr("The sound input your receiver's audio goes into, by its name exactly as the system lists it. Only that "
                           "device is opened, and only while receiver audio runs; with none named, none is. List devices fills this "
                           "box from the system's list."));
    bar->addWidget(device_);
    list_action_ = bar->addAction(tr("List devices"));
    list_action_->setToolTip(tr("Read the system's list of sound inputs into the box (no device is opened)"));
    connect(list_action_, &QAction::triggered, this, [this] { this->list_devices(); });
    bar->addWidget(new QLabel(tr("  Channel: ")));
    channel_ = new QComboBox;
    for (const int c : {0, 1, kAllChannels}) channel_->addItem(QString::fromStdString(channel_name(c)), c);
    channel_->setToolTip(tr("Which channel of the sound input carries the receiver's audio (a K3's line out: the main receiver left, "
                            "the sub receiver right); Both takes their mean"));
    bar->addWidget(channel_);
    bar->addSeparator();
    start_ = bar->addAction(tr("Start receiver audio"));
    start_->setToolTip(tr("Decode the receiver's audio from the sound device. Not while the SDR runs: they share the one antenna."));
    connect(start_, &QAction::triggered, this, &ReceiverAudioBar::startStopPressed);
    if (with_plain_button) {
        QAction* plain = bar->addAction(tr("Plain decoder..."));
        plain->setToolTip(tr("Open the plain decoder: a small window with the text of one to three signals of the receiver's audio, "
                             "no call list"));
        connect(plain, &QAction::triggered, this, &ReceiverAudioBar::plainPressed);
    }
    bar->addSeparator();
    status_ = new QLabel;
    status_->setTextFormat(Qt::RichText);
    bar->addWidget(status_);

    window->addToolBarBreak();
    QToolBar* radio = window->addToolBar(tr("Receiver"));
    radio->setMovable(false);
    radio->addWidget(new QLabel(tr(" Receiver's passband: ")));
    lo_ = new QSpinBox;
    hi_ = new QSpinBox;
    for (QSpinBox* box : {lo_, hi_}) {
        box->setRange(0, 24000);
        box->setSingleStep(50);
        box->setSuffix(tr(" Hz"));
        box->setKeyboardTracking(false);
    }
    lo_->setToolTip(tr("The audio passband's low edge, as the receiver's filter sets it: the noise floor is measured inside the passband"));
    hi_->setToolTip(tr("The audio passband's high edge. A narrow CW filter: set the passband to it."));
    radio->addWidget(lo_);
    radio->addWidget(new QLabel(QStringLiteral(" - ")));
    radio->addWidget(hi_);
    radio->addWidget(new QLabel(tr("  CW pitch: ")));
    pitch_ = new QSpinBox;
    pitch_->setRange(static_cast<int>(kMinRadioPitchHz), static_cast<int>(kMaxRadioPitchHz));
    pitch_->setSingleStep(10);
    pitch_->setSuffix(tr(" Hz"));
    pitch_->setKeyboardTracking(false);
    pitch_->setToolTip(tr("The receiver's CW pitch: the audio tone of a station on the dial frequency"));
    radio->addWidget(pitch_);
    radio->addWidget(new QLabel(tr("  Sideband: ")));
    sideband_ = new QComboBox;
    sideband_->addItem(tr("USB"));
    sideband_->addItem(tr("LSB"));
    sideband_->setToolTip(tr("USB (CW's usual): RF = dial + (audio - pitch). LSB (CW-R): RF = dial - (audio - pitch)."));
    radio->addWidget(sideband_);
    radio->addWidget(new QLabel(tr("  Dial: ")));
    dial_ = new QDoubleSpinBox;
    dial_->setDecimals(3);
    dial_->setRange(0.0, kMaxDialKhz);
    dial_->setSpecialValueText(tr("unknown"));
    dial_->setSuffix(tr(" kHz"));
    dial_->setKeyboardTracking(false);
    dial_->setFixedWidth(130);
    dial_->setToolTip(tr("The receiver's dial frequency, typed in (radio control comes later). Unknown: frequencies are the audio's."));
    radio->addWidget(dial_);

    connect(lo_, &QSpinBox::valueChanged, this, &ReceiverAudioBar::passbandChanged);
    connect(hi_, &QSpinBox::valueChanged, this, &ReceiverAudioBar::passbandChanged);
    connect(sideband_, &QComboBox::currentIndexChanged, this, &ReceiverAudioBar::passbandChanged);
    connect(pitch_, &QSpinBox::valueChanged, this, &ReceiverAudioBar::labelsChanged);
    connect(dial_, &QDoubleSpinBox::valueChanged, this, &ReceiverAudioBar::labelsChanged);
    set_running(false);
}

void ReceiverAudioBar::set_choices(const UserChoices& c) {
    const QSignalBlocker b1(lo_), b2(hi_), b3(pitch_), b4(sideband_), b5(dial_);
    device_->setEditText(QString::fromStdString(c.rx_device));
    channel_->setCurrentIndex(std::max(0, channel_->findData(c.rx_channel)));
    lo_->setValue(static_cast<int>(std::lround(c.rx_passband_lo_hz)));
    hi_->setValue(static_cast<int>(std::lround(c.rx_passband_hi_hz)));
    pitch_->setValue(static_cast<int>(std::lround(c.rx_pitch_hz)));
    sideband_->setCurrentIndex(c.rx_lower_sideband ? 1 : 0);
    dial_->setValue(c.rx_dial_khz);
}

void ReceiverAudioBar::write_choices(UserChoices& c) const {
    c.rx_device = device_name();
    c.rx_channel = channel();
    c.rx_passband_lo_hz = lo_->value();
    c.rx_passband_hi_hz = hi_->value();
    c.rx_pitch_hz = pitch_->value();
    c.rx_lower_sideband = sideband_->currentIndex() == 1;
    c.rx_dial_khz = std::round(dial_->value() * 1000.0) / 1000.0;
}

std::string ReceiverAudioBar::device_name() const { return device_->currentText().trimmed().toStdString(); }

int ReceiverAudioBar::channel() const { return channel_->currentData().toInt(); }

ReceiverTuning ReceiverAudioBar::tuning() const {
    ReceiverTuning t;
    t.passband_lo_hz = lo_->value();
    t.passband_hi_hz = hi_->value();
    t.pitch_hz = pitch_->value();
    t.lower_sideband = sideband_->currentIndex() == 1;
    if (dial_->value() > 0.0) t.dial_hz = dial_->value() * 1000.0;
    return t;
}

void ReceiverAudioBar::set_running(bool running) {
    start_->setText(running ? tr("Stop receiver audio") : tr("Start receiver audio"));
    device_->setEnabled(!running);
    channel_->setEnabled(!running);
    list_action_->setEnabled(!running);
}

void ReceiverAudioBar::set_status(const QString& text, bool problem) {
    status_->setText(problem ? QStringLiteral("<b>%1</b>").arg(text.toHtmlEscaped()) : text.toHtmlEscaped());
    status_->setToolTip(text);
}

QString ReceiverAudioBar::status_text() const { return status_->toolTip(); }

void ReceiverAudioBar::list_devices() {
    const QString was = device_->currentText();
    const std::vector<AudioInputDevice> devices = list_();
    {
        const QSignalBlocker blocker(device_);
        device_->clear();
        // By the names they are picked by: two devices of one name each with its " #k" (device_pick_names).
        for (const std::string& name : device_pick_names(devices)) device_->addItem(QString::fromStdString(name));
        device_->setEditText(was);
    }
    QString default_name;
    const std::vector<std::string> names = device_pick_names(devices);
    for (std::size_t i = 0; i < devices.size(); ++i)
        if (devices[i].is_default) default_name = QString::fromStdString(names[i]);
    set_status(devices.empty() ? tr("No sound input device listed")
                               : tr("%1 sound input devices listed: pick one%2")
                                     .arg(devices.size())
                                     .arg(default_name.isEmpty() ? QString() : tr(" (the system's default: %1)").arg(default_name)));
}

}  // namespace kz4ap::app
