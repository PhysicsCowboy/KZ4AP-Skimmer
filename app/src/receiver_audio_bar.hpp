// The receiver-audio controls, shared by the skimmer's window and the plain decoder's: two toolbar rows on a window. The first picks
// the sound device (by its name exactly; the list is read from the system only when List devices is pressed, and no device is ever
// opened by default) and its channel, and starts or stops receiver audio; the second sets the receiver as it is set: its CW pitch,
// its sideband and its dial frequency (typed in: radio control comes later). The receiver's filter is not asked for: the engine
// learns it from the audio (EngineConfig::receiver_audio). docs/user-guide.md, "Receiver audio".
#pragma once

#include "app_settings.hpp"
#include "receiver_audio.hpp"

#include "kz4ap/audio_input.hpp"

#include <QObject>
#include <QString>

#include <functional>
#include <string>
#include <vector>

class QAction;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QMainWindow;
class QSpinBox;

namespace kz4ap::app {

class ReceiverAudioBar : public QObject {
    Q_OBJECT

public:
    // list_devices: the system's list, read only when the user presses List devices.
    ReceiverAudioBar(QMainWindow* window, std::function<std::vector<AudioInputDevice>()> list_devices, bool with_plain_button);

    // The controls from saved or given choices, and back.
    void set_choices(const UserChoices& c);
    void write_choices(UserChoices& c) const;

    std::string device_name() const;
    int channel() const;
    // The receiver as the controls set it (dial none at 0 kHz).
    ReceiverTuning tuning() const;
    // Running: the button says Stop and the device and channel stay as they are.
    void set_running(bool running);
    // The status beside the button: what runs, or why it does not (problem: shown bold).
    void set_status(const QString& text, bool problem = false);
    QString status_text() const;
    // Fills the device box from the system's list now (List devices does this).
    void list_devices();

signals:
    // Start receiver audio pressed (or Stop, while running).
    void startStopPressed();
    // The sideband changed: a running stream starts afresh with it. The pitch and the dial only relabel.
    void sidebandChanged();
    void labelsChanged();
    // Plain decoder pressed (the skimmer's window only).
    void plainPressed();

private:
    std::function<std::vector<AudioInputDevice>()> list_;
    QComboBox* device_ = nullptr;
    QComboBox* channel_ = nullptr;

    QSpinBox* pitch_ = nullptr;
    QComboBox* sideband_ = nullptr;
    QDoubleSpinBox* dial_ = nullptr;
    QAction* start_ = nullptr;
    QAction* list_action_ = nullptr;
    QLabel* status_ = nullptr;
};

}  // namespace kz4ap::app
