#include "audio_output.hpp"

#include "kz4ap/listen.hpp"

#include <QDir>
#include <QElapsedTimer>
#include <QIODevice>
#include <QTimer>

#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSink>
#include <QMediaDevices>
#endif

#include <cstdint>
#include <exception>
#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

namespace kz4ap::app {

namespace {

#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
// The device's side of the pull: every read is answered in full, the feed padding with silence what it does not hold, so the
// device never runs dry and stops.
class FeedDevice final : public QIODevice {
public:
    FeedDevice(std::shared_ptr<ListenFeed> feed, PcmFormat format, int channels, QObject* parent)
        : QIODevice(parent), feed_(std::move(feed)), format_(format), channels_(channels) {}
    bool isSequential() const override { return true; }
    // Always more than any device asks for at once: the sink reads what it has room for.
    qint64 bytesAvailable() const override { return QIODevice::bytesAvailable() + (qint64(1) << 20); }

protected:
    qint64 readData(char* data, qint64 maxlen) override {
        const auto frame = static_cast<qint64>(pcm_bytes(format_)) * channels_;
        const qint64 frames = maxlen / frame;
        if (frames <= 0) return 0;
        mono_.resize(static_cast<std::size_t>(frames));
        feed_->pull(mono_);
        write_pcm(mono_, format_, channels_, reinterpret_cast<unsigned char*>(data));
        return frames * frame;
    }
    qint64 writeData(const char*, qint64) override { return -1; }

private:
    std::shared_ptr<ListenFeed> feed_;
    PcmFormat format_;
    int channels_;
    std::vector<float> mono_;
};

std::optional<PcmFormat> pcm_format(QAudioFormat::SampleFormat f) {
    switch (f) {
        case QAudioFormat::UInt8: return PcmFormat::UInt8;
        case QAudioFormat::Int16: return PcmFormat::Int16;
        case QAudioFormat::Int32: return PcmFormat::Int32;
        case QAudioFormat::Float: return PcmFormat::Float;
        default: return std::nullopt;
    }
}

QString sink_error_text(QAudio::Error e) {
    switch (e) {
        case QAudio::OpenError: return QObject::tr("the sound device could not be opened");
        case QAudio::IOError: return QObject::tr("the sound device stopped taking audio");
        case QAudio::FatalError: return QObject::tr("the sound device failed");
        default: return {};
    }
}
#endif

class OutputWorker final : public QObject {
    Q_OBJECT

public:
    OutputWorker(std::shared_ptr<ListenFeed> feed, QString wav_path) : feed_(std::move(feed)), wav_path_(std::move(wav_path)) {}
    ~OutputWorker() override { close(); }

    void open() {
        close();
        if (wav_path_.isEmpty()) open_device();
        else open_file();
    }

    void close() {
        if (timer_) {
            timer_->stop();
            delete timer_;
            timer_ = nullptr;
        }
        if (wav_) {
            try {
                wav_->close();
            } catch (const std::exception&) {
            }
            wav_.reset();
        }
#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
        if (sink_) {
            sink_->stop();
            sink_->deleteLater();  // close() may run inside its own signal
            sink_ = nullptr;
        }
        if (reader_) {
            reader_->close();
            reader_->deleteLater();
            reader_ = nullptr;
        }
#endif
        feed_->stop_output();
    }

signals:
    void started(QString what, int rate, double buffer_s);
    void failed(QString message);

private:
    void open_file() {
        try {
            wav_ = std::make_unique<MonoWavWriter>(std::filesystem::path(wav_path_.toStdWString()), AudioOutput::kFileRate);
        } catch (const std::exception& e) {
            emit failed(QString::fromUtf8(e.what()));
            return;
        }
        feed_->start_output(AudioOutput::kFileRate, AudioOutput::kFileTickMs / 1000.0);
        timer_ = new QTimer(this);
        timer_->setTimerType(Qt::PreciseTimer);
        connect(timer_, &QTimer::timeout, this, [this] { tick_file(); });
        written_ = 0;
        clock_.start();
        timer_->start(AudioOutput::kFileTickMs);
        emit started(QDir::toNativeSeparators(wav_path_), AudioOutput::kFileRate, AudioOutput::kFileTickMs / 1000.0);
    }

    // As a device pulls: what the clock says is due since the start.
    void tick_file() {
        if (!wav_) return;
        const auto due = static_cast<std::uint64_t>(static_cast<double>(clock_.nsecsElapsed()) * 1e-9 * AudioOutput::kFileRate);
        if (due <= written_) return;
        mono_.resize(static_cast<std::size_t>(due - written_));
        feed_->pull(mono_);
        try {
            wav_->write(mono_);
        } catch (const std::exception& e) {
            close();
            emit failed(QString::fromUtf8(e.what()));
            return;
        }
        written_ = due;
    }

    void open_device() {
#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
        const QAudioDevice device = QMediaDevices::defaultAudioOutput();
        if (device.isNull()) {
            emit failed(tr("there is no sound output device"));
            return;
        }
        QAudioFormat format = device.preferredFormat();
        if (format.sampleRate() < 8000 || format.channelCount() < 1 || !pcm_format(format.sampleFormat())) {
            format.setSampleRate(48000);
            format.setChannelCount(1);
            format.setSampleFormat(QAudioFormat::Int16);
            if (!device.isFormatSupported(format)) {
                emit failed(tr("the sound device takes neither its own format nor 48 kHz mono 16-bit"));
                return;
            }
        }
        sink_ = new QAudioSink(device, format, this);
        sink_->setBufferSize(format.bytesForDuration(static_cast<qint64>(AudioOutput::kDeviceBufferS * 1e6)));
        reader_ = new FeedDevice(feed_, *pcm_format(format.sampleFormat()), format.channelCount(), this);
        reader_->open(QIODevice::ReadOnly);
        connect(sink_, &QAudioSink::stateChanged, this, [this](QAudio::State state) {
            if (state != QAudio::StoppedState || !sink_) return;
            const QString why = sink_error_text(sink_->error());
            if (why.isEmpty()) return;
            close();
            emit failed(why);
        });
        feed_->start_output(format.sampleRate(), AudioOutput::kDeviceBufferS);
        sink_->start(reader_);
        if (const QString why = sink_error_text(sink_->error()); !why.isEmpty()) {
            close();
            emit failed(why);
            return;
        }
        const double buffer_s = static_cast<double>(sink_->bufferSize()) / format.bytesForDuration(1000000);
        feed_->set_device_buffer_s(buffer_s);
        emit started(device.description(), format.sampleRate(), buffer_s);
#else
        emit failed(tr("this build cannot play sound: Qt Multimedia was not found when it was built"));
#endif
    }

    std::shared_ptr<ListenFeed> feed_;
    QString wav_path_;
    std::unique_ptr<MonoWavWriter> wav_;
    QTimer* timer_ = nullptr;
    QElapsedTimer clock_;
    std::uint64_t written_ = 0;
    std::vector<float> mono_;
#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
    QAudioSink* sink_ = nullptr;
    FeedDevice* reader_ = nullptr;
#endif
};

}  // namespace

AudioOutput::AudioOutput(std::shared_ptr<ListenFeed> feed, QString wav_path, QObject* parent)
    : QObject(parent), wav_path_(std::move(wav_path)) {
    auto* worker = new OutputWorker(std::move(feed), wav_path_);
    worker_ = worker;
    worker->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &OutputWorker::started, this, &AudioOutput::started);
    connect(worker, &OutputWorker::failed, this, &AudioOutput::failed);
    thread_.setObjectName(QStringLiteral("listen-output"));
    thread_.start(QThread::HighPriority);
}

AudioOutput::~AudioOutput() {
    stop();
    thread_.quit();
    thread_.wait();
}

bool AudioOutput::device_supported() {
#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
    return true;
#else
    return false;
#endif
}

void AudioOutput::start() {
    auto* worker = static_cast<OutputWorker*>(worker_);
    QMetaObject::invokeMethod(worker, [worker] { worker->open(); }, Qt::QueuedConnection);
}

void AudioOutput::stop() {
    if (!thread_.isRunning()) return;
    auto* worker = static_cast<OutputWorker*>(worker_);
    QMetaObject::invokeMethod(worker, [worker] { worker->close(); }, Qt::BlockingQueuedConnection);
}

}  // namespace kz4ap::app

#include "audio_output.moc"
