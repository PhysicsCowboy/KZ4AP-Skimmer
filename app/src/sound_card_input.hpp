// Receiver audio from a sound card (design section 3.3), the device's side only, kept thin: list the input devices when asked, open
// the one the user named, and move its bytes, as mono audio (core/receiver_audio.hpp, PcmToMono), into an AudioCapture that the
// pipeline reads through a ReceiverAudioSource (kz4ap/receiver_audio_source.hpp). Everything here runs on the GUI's thread, where Qt
// Multimedia's device list lives and where its Windows source polls the device from a timer (docs/decision-log.md, 2026-11-29); the
// callback only converts and pushes into the ring, and the device's own buffer (kDeviceBufferS) covers a busy GUI thread. The system's
// devices come through an AudioInputBackend, made afresh for each input by a factory, so that no two inputs share one; tests give a
// factory of stand-ins that play WAV files (WavAudioInputBackend): no test opens or lists a device.
#pragma once

#include "receiver_audio.hpp"

#include "kz4ap/receiver_audio_source.hpp"

#include <QObject>
#include <QString>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace kz4ap::app {

// Where the input devices come from. Every member is called on the GUI's thread, which also hears the bytes and the failures.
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
    // The device's own buffer as granted when it opened, s (0 when not known).
    virtual double buffer_s() const { return 0.0; }
};

// A new backend each call: one for each input and one for each listing (coordinator's ruling, 2026-11-29: nothing shared).
using AudioInputBackendFactory = std::function<std::unique_ptr<AudioInputBackend>()>;

// The system's sound devices through Qt Multimedia (QMediaDevices, QAudioSource), or, in a build without it, backends that list none
// and say why. Making one touches no device and lists none.
AudioInputBackendFactory system_audio_input_backends();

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
    std::uint64_t played() const { return played_; }
    // Opens so far: tests check that a refused start opened nothing.
    int opens() const { return opens_; }
    double buffer_s() const override { return kPieceS; }
    // Deliver nothing, as a device that goes quiet does, until set false (the file then goes on from where the clock has reached).
    void set_quiet(bool quiet) { quiet_ = quiet; }
    // Deliver exact zeros, as a muted or privacy-blocked input does, until set false.
    void set_zeros(bool zeros) { zeros_ = zeros; }

private:
    struct Player;
    std::filesystem::path path_;
    double speed_;
    int rate_ = 0, channels_ = 0;
    std::unique_ptr<Player> player_;
    std::uint64_t played_ = 0;
    int opens_ = 0;
    bool quiet_ = false, zeros_ = false;
};

class SoundCardInput : public QObject {
    Q_OBJECT

public:
    // The device's own buffer aimed at, s (the one granted is read back: Opened::buffer_s). Heuristic: 1 s. Qt's Windows source reads
    // the device only when its buffer is half full (qwindowsaudiosource.cpp, 6.8.3, lines 167-171), so the GUI's thread, which hears the
    // device, may stall for about half the buffer without a loss; the latency it adds is about as much, beside the decoder's second
    // (section 9).
    static constexpr double kDeviceBufferS = 1.0;

    // backends: makes this input's own backend, once, now.
    explicit SoundCardInput(const AudioInputBackendFactory& backends, QObject* parent = nullptr);
    ~SoundCardInput() override;  // closes the device

    AudioInputBackend& backend() { return *backend_; }

    struct Opened {
        std::shared_ptr<AudioCapture> capture;
        CaptureFormat format;
        std::string device;  // its name as picked (device_pick_names)
        double buffer_s = 0.0;  // the device's own buffer as granted, s (0 when not known)
    };
    // Opens the device picked by `name` (pick_audio_device: exactly that name; " #k" for one of several of a name) for `channel`
    // (kAllChannels: the mean of all). The capture's audio then comes as the device delivers it. Returns why it could not.
    std::variant<Opened, std::string> start(const std::string& name, int channel);
    // Closes the device; the capture gets no more audio.
    void stop();
    // Hears every delivery's mono audio (FS, at the card's rate) as it goes into the capture, on the GUI's thread: the plain decoder's
    // recording (core/wav_recorder.hpp). Empty: none. Kept across starts.
    void set_tap(std::function<void(std::span<const float>)> tap) { tap_ = std::move(tap); }
    bool running() const { return running_; }

signals:
    // The device stopped by itself (unplugged, taken by another program in exclusive mode): the capture says so too (AudioCapture::fail).
    void failed(QString message);

private:
    std::unique_ptr<AudioInputBackend> backend_;
    std::optional<PcmToMono> decoder_;
    std::shared_ptr<AudioCapture> capture_;
    std::vector<float> mono_;
    std::function<void(std::span<const float>)> tap_;
    bool running_ = false;
};

}  // namespace kz4ap::app
