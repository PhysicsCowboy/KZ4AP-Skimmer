#include "sound_card_input.hpp"

#include "kz4ap/wav_reader.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QIODevice>
#include <QPointer>
#include <QTimer>

#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
#include <QAudioDevice>
#include <QAudioFormat>
#include <QAudioSource>
#include <QMediaDevices>
#endif

#include <algorithm>
#include <cstring>
#include <exception>
#include <utility>

namespace kz4ap::app {

namespace {

#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
std::optional<PcmFormat> pcm_of(QAudioFormat::SampleFormat f) {
    switch (f) {
        case QAudioFormat::UInt8: return PcmFormat::UInt8;
        case QAudioFormat::Int16: return PcmFormat::Int16;
        case QAudioFormat::Int32: return PcmFormat::Int32;
        case QAudioFormat::Float: return PcmFormat::Float;
        default: return std::nullopt;
    }
}

QAudioFormat::SampleFormat qt_of(PcmFormat f) {
    switch (f) {
        case PcmFormat::UInt8: return QAudioFormat::UInt8;
        case PcmFormat::Int16: return QAudioFormat::Int16;
        case PcmFormat::Int32: return QAudioFormat::Int32;
        case PcmFormat::Float: return QAudioFormat::Float;
    }
    return QAudioFormat::Int16;
}

QAudioFormat qt_format(const CaptureFormat& f) {
    QAudioFormat q;
    q.setSampleRate(f.rate);
    q.setChannelCount(f.channels);
    q.setSampleFormat(qt_of(f.format));
    return q;
}

std::string source_error_text(QAudio::Error e) {
    switch (e) {
        case QAudio::OpenError: return "the sound device could not be opened";
        case QAudio::IOError: return "the sound device stopped delivering audio";
        case QAudio::UnderrunError: return {};  // an input's buffer running empty is no failure
        case QAudio::FatalError: return "the sound device failed";
        default: return {};
    }
}

// The system's input devices. Nothing is opened before open(); devices() only reads the system's list.
class QtAudioInputBackend final : public AudioInputBackend {
public:
    std::vector<AudioInputDevice> devices() override {
        std::vector<AudioInputDevice> out;
        for (const QAudioDevice& d : QMediaDevices::audioInputs()) {
            const QAudioFormat p = d.preferredFormat();
            out.push_back(AudioInputDevice{.id = d.id().toStdString(),
                                           .name = d.description().toStdString(),
                                           .is_default = d.isDefault(),
                                           .preferred_rate = p.sampleRate(),
                                           .preferred_channels = std::max(1, p.channelCount()),
                                           .preferred_format = pcm_of(p.sampleFormat()),
                                           .max_channels = std::max(1, d.maximumChannelCount())});
        }
        return out;
    }

    bool supports(const AudioInputDevice& device, const CaptureFormat& format) override {
        const QAudioDevice d = find(device.id);
        return !d.isNull() && d.isFormatSupported(qt_format(format));
    }

    std::optional<std::string> open(const AudioInputDevice& device, const CaptureFormat& format, Bytes on_bytes, Failure on_failure) override {
        close();
        const QAudioDevice d = find(device.id);
        if (d.isNull()) return "the sound device " + device.name + " is no longer there";
        const QAudioFormat q = qt_format(format);
        source_ = new QAudioSource(d, q);
        source_->setBufferSize(q.bytesForDuration(static_cast<qint64>(SoundCardInput::kDeviceBufferS * 1e6)));
        on_bytes_ = std::move(on_bytes);
        on_failure_ = std::move(on_failure);
        QObject::connect(source_, &QAudioSource::stateChanged, source_, [this](QAudio::State state) {
            if (state != QAudio::StoppedState || !source_) return;
            const std::string why = source_error_text(source_->error());
            if (!why.empty() && on_failure_) on_failure_(why);
        });
        io_ = source_->start();
        if (io_ == nullptr || !source_error_text(source_->error()).empty()) {
            const std::string why = source_error_text(source_->error());
            close();
            return why.empty() ? std::string("the sound device could not be opened") : why;
        }
        QObject::connect(io_, &QIODevice::readyRead, source_, [this] {
            if (!io_) return;
            const QByteArray bytes = io_->readAll();
            if (!bytes.isEmpty() && on_bytes_)
                on_bytes_(std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(bytes.constData()), static_cast<std::size_t>(bytes.size())));
        });
        return std::nullopt;
    }

    void close() override {
        if (source_) {
            QAudioSource* source = source_;
            source_ = nullptr;
            io_ = nullptr;
            source->stop();
            delete source;
        }
        on_bytes_ = nullptr;
        on_failure_ = nullptr;
    }

    ~QtAudioInputBackend() override = default;  // closed by its input, on its thread

private:
    static QAudioDevice find(const std::string& id) {
        for (const QAudioDevice& d : QMediaDevices::audioInputs())
            if (d.id().toStdString() == id) return d;
        return {};
    }

    QAudioSource* source_ = nullptr;
    QIODevice* io_ = nullptr;
    Bytes on_bytes_;
    Failure on_failure_;
};
#else
class NoAudioInputBackend final : public AudioInputBackend {
public:
    std::vector<AudioInputDevice> devices() override { return {}; }
    bool supports(const AudioInputDevice&, const CaptureFormat&) override { return false; }
    std::optional<std::string> open(const AudioInputDevice&, const CaptureFormat&, Bytes, Failure) override {
        return "this build cannot record from a sound card: Qt Multimedia was not found when it was built";
    }
    void close() override {}
};
#endif

// The input's thread: the device's bytes to mono audio to the capture.
class InputWorker final : public QObject {
public:
    explicit InputWorker(std::shared_ptr<AudioInputBackend> backend) : backend_(std::move(backend)) {}
    ~InputWorker() override { close(); }

    std::optional<std::string> open(const AudioInputDevice& device, const CaptureFormat& format, int channel,
                                    std::shared_ptr<AudioCapture> capture, std::function<void(const std::string&)> failed) {
        close();
        decoder_.emplace(format.format, format.channels, channel);
        capture_ = std::move(capture);
        failed_ = std::move(failed);
        std::optional<std::string> why = backend_->open(
            device, format,
            [this](std::span<const unsigned char> bytes) {
                if (!capture_ || !decoder_) return;
                mono_.clear();
                decoder_->push(bytes, mono_);
                capture_->push(mono_);
            },
            [this](const std::string& message) {
                if (capture_) capture_->fail(message);
                if (failed_) failed_(message);
            });
        if (why) {
            capture_.reset();
            decoder_.reset();
        }
        return why;
    }

    void close() {
        backend_->close();
        capture_.reset();
        decoder_.reset();
        failed_ = nullptr;
    }

private:
    std::shared_ptr<AudioInputBackend> backend_;
    std::optional<PcmToMono> decoder_;
    std::shared_ptr<AudioCapture> capture_;
    std::function<void(const std::string&)> failed_;
    std::vector<float> mono_;
};

}  // namespace

std::shared_ptr<AudioInputBackend> make_system_audio_input_backend() {
#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
    return std::make_shared<QtAudioInputBackend>();
#else
    return std::make_shared<NoAudioInputBackend>();
#endif
}

// The WAV stand-in: a timer on the input's thread delivers what the clock says is due, as 32-bit floats.
struct WavAudioInputBackend::Player {
    std::vector<WavAudioReader> channels;
    QTimer* timer = nullptr;
    QElapsedTimer clock;
    std::uint64_t delivered = 0;  // frames, silence included
    bool ended = false;
    std::vector<float> one;
    std::vector<unsigned char> bytes;
};

WavAudioInputBackend::WavAudioInputBackend(std::filesystem::path path, double speed) : path_(std::move(path)), speed_(speed) {
    const WavAudioReader first(path_);  // throws for a file it cannot read
    rate_ = first.sample_rate();
    channels_ = first.channels();
}

WavAudioInputBackend::~WavAudioInputBackend() {
    if (player_ && player_->timer) delete player_->timer;
}

std::vector<AudioInputDevice> WavAudioInputBackend::devices() {
    return {AudioInputDevice{.id = "wav:" + path_.string(),
                             .name = kDeviceName,
                             .preferred_rate = rate_,
                             .preferred_channels = channels_,
                             .preferred_format = PcmFormat::Float,
                             .max_channels = channels_}};
}

bool WavAudioInputBackend::supports(const AudioInputDevice&, const CaptureFormat& format) {
    return format.rate == rate_ && format.channels == channels_ && format.format == PcmFormat::Float;
}

std::optional<std::string> WavAudioInputBackend::open(const AudioInputDevice&, const CaptureFormat& format, Bytes on_bytes, Failure) {
    close();
    if (!supports({}, format)) return std::string("the WAV file plays only in its own format");
    player_ = std::make_unique<Player>();
    try {
        player_->channels.reserve(static_cast<std::size_t>(channels_));
        for (int c = 0; c < channels_; ++c) player_->channels.emplace_back(path_, c);
    } catch (const std::exception& e) {
        player_.reset();
        return std::string(e.what());
    }
    Player* p = player_.get();
    p->timer = new QTimer;
    p->timer->setTimerType(Qt::PreciseTimer);
    QObject::connect(p->timer, &QTimer::timeout, p->timer, [this, p, on_bytes = std::move(on_bytes)] {
        const auto due = static_cast<std::uint64_t>(static_cast<double>(p->clock.nsecsElapsed()) * 1e-9 * rate_ * speed_);
        if (due <= p->delivered) return;
        const auto frames = static_cast<std::size_t>(due - p->delivered);
        p->bytes.assign(frames * static_cast<std::size_t>(channels_) * 4, 0);
        p->one.resize(frames);
        std::size_t got = 0;
        for (int c = 0; c < channels_; ++c) {
            std::fill(p->one.begin(), p->one.end(), 0.0f);
            const std::size_t n = p->ended ? 0 : p->channels[static_cast<std::size_t>(c)].read(p->one);
            if (c == 0) got = n;
            for (std::size_t i = 0; i < frames; ++i)
                std::memcpy(p->bytes.data() + (i * static_cast<std::size_t>(channels_) + static_cast<std::size_t>(c)) * 4, &p->one[i], 4);
        }
        if (got < frames) p->ended = true;
        played_.fetch_add(got, std::memory_order_relaxed);
        p->delivered = due;
        on_bytes(p->bytes);
    });
    p->clock.start();
    p->timer->start(static_cast<int>(kPieceS * 1000.0));
    return std::nullopt;
}

void WavAudioInputBackend::close() {
    if (!player_) return;
    if (player_->timer) {
        player_->timer->stop();
        delete player_->timer;
    }
    player_.reset();
}

std::uint64_t WavAudioInputBackend::played() const { return played_.load(std::memory_order_relaxed); }

SoundCardInput::SoundCardInput(std::shared_ptr<AudioInputBackend> backend, QObject* parent) : QObject(parent), backend_(std::move(backend)) {
    auto* worker = new InputWorker(backend_);
    worker_ = worker;
    worker->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker, &QObject::deleteLater);
    thread_.setObjectName(QStringLiteral("sound-card-input"));
    thread_.start(QThread::HighPriority);
}

SoundCardInput::~SoundCardInput() {
    stop();
    thread_.quit();
    thread_.wait();
}

std::variant<SoundCardInput::Opened, std::string> SoundCardInput::start(const std::string& name, int channel) {
    stop();
    const std::vector<AudioInputDevice> devices = backend_->devices();
    const DevicePick pick = pick_audio_device(devices, name);
    if (!pick.index) return pick.problem;
    const AudioInputDevice& device = devices[*pick.index];
    const std::optional<CaptureFormat> format =
        choose_capture_format(device, channel, [&](const CaptureFormat& f) { return backend_->supports(device, f); });
    if (!format)
        return "the sound device " + name + " takes none of the formats tried (its own, 48 kHz and 44.1 kHz in 16-bit integers or "
               "32-bit floats" + (channel == kAllChannels ? std::string() : ", with its " + channel_name(channel) + " channel") + ")";
    Opened opened{std::make_shared<AudioCapture>(format->rate), *format, device.name};
    auto* worker = static_cast<InputWorker*>(worker_);
    std::optional<std::string> why;
    QPointer<SoundCardInput> self(this);
    const auto failed = [self](const std::string& message) {
        // From the input's thread: the GUI hears it in its own.
        QMetaObject::invokeMethod(
            qApp, [self, message] { if (self) emit self->failed(QString::fromStdString(message)); }, Qt::QueuedConnection);
    };
    QMetaObject::invokeMethod(
        worker, [&] { why = worker->open(device, *format, channel, opened.capture, failed); }, Qt::BlockingQueuedConnection);
    if (why) return *why;
    running_ = true;
    return opened;
}

void SoundCardInput::stop() {
    if (!running_ || !thread_.isRunning()) {
        running_ = false;
        return;
    }
    auto* worker = static_cast<InputWorker*>(worker_);
    QMetaObject::invokeMethod(worker, [worker] { worker->close(); }, Qt::BlockingQueuedConnection);
    running_ = false;
}

}  // namespace kz4ap::app
