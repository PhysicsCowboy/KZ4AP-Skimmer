// Receiver audio from a sound card (design section 3.3), the device's side only, kept thin: list the input devices when asked, open
// the one the user named, and move its bytes, as mono audio (core/receiver_audio.hpp, PcmToMono), into an AudioCapture that the
// pipeline reads through a ReceiverAudioSource (kz4ap/receiver_audio_source.hpp). It runs on a thread of its own, so a busy GUI thread
// never starves the device. The system's devices come through an AudioInputBackend, which tests replace by one that plays WAV files
// (WavAudioInputBackend): nothing here is ever opened by a test.
#pragma once

#include "receiver_audio.hpp"

#include "kz4ap/receiver_audio_source.hpp"

#include <QObject>
#include <QString>
#include <QThread>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace kz4ap::app {

// Where the input devices come from. devices() and supports() may be called from any thread; open() and close() only from the input's
// own thread (one with an event loop), which also delivers the bytes and the failures.
class AudioInputBackend {
public:
    using Bytes = std::function<void(std::span<const unsigned char>)>;
    using Failure = std::function<void(const std::string&)>;
    virtual ~AudioInputBackend() = default;
    // The devices the system lists now. Listing opens none.
    virtual std::vector<AudioInputDevice> devices() = 0;
    virtual bool supports(const AudioInputDevice& device, const CaptureFormat& format) = 0;
    // Opens the device in that format and starts delivering its bytes to on_bytes (interleaved frames, the machine's byte order) and,
    // if it stops by itself, its reason to on_failure. Returns why it could not open, or none.
    virtual std::optional<std::string> open(const AudioInputDevice& device, const CaptureFormat& format, Bytes on_bytes, Failure on_failure) = 0;
    virtual void close() = 0;
};

// The system's sound devices through Qt Multimedia (QMediaDevices, QAudioSource), or, in a build without it, a backend that lists
// none and says why.
std::shared_ptr<AudioInputBackend> make_system_audio_input_backend();

// A stand-in for a sound card: plays a WAV file (any channels, any format WavAudioReader reads) as a device would, in real time, in
// pieces of kPieceS by a timer, then silence (a device never ends). For tests and for runs that must not touch a device
// (--fake-audio-input). Its one device is named kDeviceName; its format is the file's rate, its channels and 32-bit floats.
class WavAudioInputBackend final : public AudioInputBackend {
public:
    static constexpr const char* kDeviceName = "WAV file (no sound device)";
    static constexpr double kPieceS = 0.01;  // s: a WASAPI period
    // speed: s of the file per s of wall clock (tests play faster than real time).
    explicit WavAudioInputBackend(std::filesystem::path path, double speed = 1.0);
    ~WavAudioInputBackend() override;
    std::vector<AudioInputDevice> devices() override;
    bool supports(const AudioInputDevice& device, const CaptureFormat& format) override;
    std::optional<std::string> open(const AudioInputDevice& device, const CaptureFormat& format, Bytes on_bytes, Failure on_failure) override;
    void close() override;
    // The file's frames played so far (silence after it not counted).
    std::uint64_t played() const;

private:
    struct Player;
    std::filesystem::path path_;
    double speed_;
    int rate_ = 0, channels_ = 0;
    std::unique_ptr<Player> player_;
    std::atomic<std::uint64_t> played_{0};
};

class SoundCardInput : public QObject {
    Q_OBJECT

public:
    // The device's own buffer asked for, s. Heuristic: 0.1 s, five WASAPI periods: this thread only moves bytes, so the margin is
    // against a busy machine's scheduling; the latency it adds (at most 0.1 s) is small beside the decoder's (section 9).
    static constexpr double kDeviceBufferS = 0.1;

    explicit SoundCardInput(std::shared_ptr<AudioInputBackend> backend, QObject* parent = nullptr);
    ~SoundCardInput() override;  // closes and joins its thread

    AudioInputBackend& backend() { return *backend_; }

    struct Opened {
        std::shared_ptr<AudioCapture> capture;
        CaptureFormat format;
        std::string device;  // its name
    };
    // Opens the device named `name` (pick_audio_device: exactly that name, alone) for `channel` (kAllChannels: the mean of all), on
    // the input's thread, and waits for that. The capture's audio then comes as the device delivers it. Returns why it could not.
    std::variant<Opened, std::string> start(const std::string& name, int channel);
    // Closes the device; the capture gets no more audio.
    void stop();
    bool running() const { return running_; }

signals:
    // The device stopped by itself (unplugged, taken by another program in exclusive mode): the capture says so too (AudioCapture::fail).
    void failed(QString message);

private:
    std::shared_ptr<AudioInputBackend> backend_;
    QThread thread_;
    QObject* worker_ = nullptr;  // lives on thread_
    bool running_ = false;
};

}  // namespace kz4ap::app
