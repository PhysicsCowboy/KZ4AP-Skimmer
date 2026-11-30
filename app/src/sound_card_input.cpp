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
        on_bytes_ = std::move(on_bytes);
        on_failure_ = std::move(on_failure);
        // Qt 6.8.3 hands WASAPI the buffer's length in microseconds where IAudioClient::Initialize reads REFERENCE_TIME, 100 ns
        // (qwindowsaudiosource.cpp, line 268): a request comes out ten times short. So ten times the bytes are asked for, and what was
        // granted is read back (Qt reads it in the right units, line 284). A Qt that has fixed this grants about ten times the aim:
        // then the device is opened again with the plain request.
        const QAudioFormat q = qt_format(format);
        // A device that refuses the large request (a driver's limit on the buffer) is opened with the plain one: a tenth of the aim.
        if (start_source(d, q, 10.0)) {
            if (const std::optional<std::string> why = start_source(d, q, 1.0)) return why;
        } else if (buffer_s_ > 3.0 * SoundCardInput::kDeviceBufferS) {
            close_source();
            if (const std::optional<std::string> why = start_source(d, q, 1.0)) return why;
        }
        // An error after the start (a device unplugged: GetBuffer fails) leaves the source Idle with error() set and its polling
        // stopped, and Qt's public signals say nothing (lines 126-131, 92-116): its error is looked at on a timer.
        watch_ = new QTimer;
        QObject::connect(watch_, &QTimer::timeout, watch_, [this] { check_error(); });
        watch_->start(kErrorCheckMs);
        return std::nullopt;
    }

    void close() override {
        close_source();
        on_bytes_ = nullptr;
        on_failure_ = nullptr;
    }

    double buffer_s() const override { return buffer_s_; }
    ~QtAudioInputBackend() override { close(); }

private:
    // How often a running source's error is looked at, ms. Heuristic: an unplugged device said within a quarter second.
    static constexpr int kErrorCheckMs = 250;

    std::optional<std::string> start_source(const QAudioDevice& d, const QAudioFormat& q, double factor) {
        source_ = new QAudioSource(d, q);
        source_->setBufferSize(q.bytesForDuration(static_cast<qint64>(factor * SoundCardInput::kDeviceBufferS * 1e6)));
        QObject::connect(source_, &QAudioSource::stateChanged, source_, [this](QAudio::State) { check_error(); });
        io_ = source_->start();
        if (io_ == nullptr || !source_error_text(source_->error()).empty()) {
            const std::string why = source_ ? source_error_text(source_->error()) : std::string();
            close_source();
            return why.empty() ? std::string("the sound device could not be opened") : why;
        }
        buffer_s_ = static_cast<double>(source_->bufferSize()) / static_cast<double>(q.bytesForDuration(1000000));
        QObject::connect(io_, &QIODevice::readyRead, source_, [this] {
            if (!io_) return;
            const QByteArray bytes = io_->readAll();
            if (!bytes.isEmpty() && on_bytes_)
                on_bytes_(std::span<const unsigned char>(reinterpret_cast<const unsigned char*>(bytes.constData()), static_cast<std::size_t>(bytes.size())));
            check_error();
        });
        return std::nullopt;
    }

    // Any error in any state fails the capture once, with its reason.
    void check_error() {
        if (!source_ || failed_) return;
        const std::string why = source_error_text(source_->error());
        if (why.empty() || !on_failure_) return;
        failed_ = true;
        const Failure failure = on_failure_;  // the handler may close this backend
        failure(why);
    }

    void close_source() {
        if (watch_) {
            watch_->stop();
            watch_->deleteLater();
            watch_ = nullptr;
        }
        if (source_) {
            QAudioSource* source = source_;
            source_ = nullptr;
            io_ = nullptr;
            source->stop();
            source->deleteLater();  // close() may run inside the source's own signal
        }
        buffer_s_ = 0.0;
        failed_ = false;
    }

    static QAudioDevice find(const std::string& id) {
        for (const QAudioDevice& d : QMediaDevices::audioInputs())
            if (d.id().toStdString() == id) return d;
        return {};
    }

    QAudioSource* source_ = nullptr;
    QIODevice* io_ = nullptr;
    QTimer* watch_ = nullptr;
    double buffer_s_ = 0.0;
    bool failed_ = false;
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

}  // namespace

AudioInputBackendFactory system_audio_input_backends() {
#if defined(KZ4AP_HAVE_QT_MULTIMEDIA)
    return [] { return std::unique_ptr<AudioInputBackend>(std::make_unique<QtAudioInputBackend>()); };
#else
    return [] { return std::unique_ptr<AudioInputBackend>(std::make_unique<NoAudioInputBackend>()); };
#endif
}

// The WAV stand-in: a timer delivers what the clock says is due, as 32-bit floats.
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

WavAudioInputBackend::~WavAudioInputBackend() { close(); }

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
    ++opens_;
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
        if (quiet_) {  // gone quiet: nothing delivered, the clock goes on
            p->delivered = due;
            return;
        }
        const auto frames = static_cast<std::size_t>(due - p->delivered);
        p->bytes.assign(frames * static_cast<std::size_t>(channels_) * 4, 0);
        p->one.resize(frames);
        std::size_t got = 0;
        for (int c = 0; c < channels_; ++c) {
            std::fill(p->one.begin(), p->one.end(), 0.0f);
            const std::size_t n = p->ended || zeros_ ? 0 : p->channels[static_cast<std::size_t>(c)].read(p->one);
            if (c == 0) got = n;
            for (std::size_t i = 0; i < frames; ++i)
                std::memcpy(p->bytes.data() + (i * static_cast<std::size_t>(channels_) + static_cast<std::size_t>(c)) * 4, &p->one[i], 4);
        }
        if (got < frames && !zeros_) p->ended = true;
        played_ += got;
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
        player_->timer->deleteLater();  // close() may run inside the timer's own signal
    }
    player_.reset();
}

SoundCardInput::SoundCardInput(const AudioInputBackendFactory& backends, QObject* parent) : QObject(parent), backend_(backends()) {}

SoundCardInput::~SoundCardInput() { stop(); }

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
    decoder_.emplace(format->format, format->channels, channel);
    capture_ = std::make_shared<AudioCapture>(format->rate);
    Opened opened{capture_, *format, device_pick_names(devices)[*pick.index], 0.0};
    std::optional<std::string> why = backend_->open(
        device, *format,
        [this](std::span<const unsigned char> bytes) {
            if (!capture_ || !decoder_) return;
            mono_.clear();
            decoder_->push(bytes, mono_);
            capture_->push(mono_);
            if (tap_) tap_(mono_);
        },
        [this](const std::string& message) {
            if (capture_) capture_->fail(message);
            // Not inside the backend's own signal: the window's answer may close the device.
            QMetaObject::invokeMethod(this, [this, message] { emit failed(QString::fromStdString(message)); }, Qt::QueuedConnection);
        });
    if (why) {
        capture_.reset();
        decoder_.reset();
        return *why;
    }
    running_ = true;
    opened.buffer_s = backend_->buffer_s();
    return opened;
}

void SoundCardInput::stop() {
    backend_->close();
    capture_.reset();
    decoder_.reset();
    running_ = false;
}

}  // namespace kz4ap::app