// Listening's output (design §3, C1): moves the audio ListenFeed buffers to the default sound device (QAudioSink in pull mode), or,
// for runs that must not touch a device (tests, --listen-wav), to a WAV file at kFileRate, pulled by a timer as a device would pull
// it. Either runs on a thread of its own, so a busy GUI thread never starves the device. No signal processing here: the engine
// makes the audio (kz4ap/live_listen.hpp), the feed buffers it (core/listen_feed.hpp).
#pragma once

#include "listen_feed.hpp"

#include <QObject>
#include <QString>
#include <QThread>

#include <memory>

namespace kz4ap::app {

class AudioOutput : public QObject {
    Q_OBJECT

public:
    // The device's buffer asked for, s; the device may take another, reported in started(). Heuristic: two of WASAPI's usual
    // 10 ms periods and margin, against the 200 ms the whole chain is to stay under.
    static constexpr double kDeviceBufferS = 0.04;
    // The file's rate, samples/s, and its timer's period, ms (the "device buffer" a file stands for).
    static constexpr int kFileRate = 48000;
    static constexpr int kFileTickMs = 10;

    // wav_path empty: the default sound device, opened by start() and by nothing before. Otherwise that file, written as the audio
    // comes; no device is touched.
    AudioOutput(std::shared_ptr<ListenFeed> feed, QString wav_path, QObject* parent = nullptr);
    ~AudioOutput() override;  // stops and joins its thread

    // Whether this build can play to a sound device (Qt Multimedia was found when it was built).
    static bool device_supported();

    // Opens the output on its thread; started() or failed() tells how it went.
    void start();
    // Closes it (the file's header written) and waits for that.
    void stop();
    bool to_file() const { return !wav_path_.isEmpty(); }

signals:
    // what: the device's description or the file's path; rate: samples/s; buffer_s: the device's own buffer, s.
    void started(QString what, int rate, double buffer_s);
    void failed(QString message);

private:
    QString wav_path_;
    QThread thread_;
    QObject* worker_ = nullptr;
};

}  // namespace kz4ap::app
