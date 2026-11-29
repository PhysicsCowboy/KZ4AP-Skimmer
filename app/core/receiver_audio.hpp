// Receiver audio through a sound card, free of Qt: the device's bytes to mono audio, which device and format to open, and the rule
// that receiver audio and the SDR never run at once in this program (owner, 2026-11-28: "We can't do receiver audio while you use the
// SDR, I only have the one antenna."). The device itself is app/src/sound_card_input.hpp, kept to opening it and moving its bytes; the
// signal processing is the engine's (kz4ap/receiver_audio_source.hpp). docs/signal-processing.md, section 1 and A.1, "Receiver audio".
#pragma once

#include "listen_feed.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kz4ap::app {

// Which of a device's channels is the receiver's audio: one channel (0 the first, left), or the mean of all of them.
inline constexpr int kAllChannels = -1;

// Interleaved frames of `channels` samples in a sound device's format to mono audio, FS: one channel, or the mean of all (kAllChannels).
// Integers at 1 FS = 2^(bits - 1) counts (UInt8 offset by 128), floats as they are: the inverse of write_pcm. A frame cut between two
// deliveries is kept until its end comes.
class PcmToMono {
public:
    // Throws std::invalid_argument for channels below 1 or a channel not among them.
    PcmToMono(PcmFormat format, int channels, int channel);
    // Appends the mono samples of every whole frame in bytes (and the one completed from the last call's remainder) to out.
    void push(std::span<const unsigned char> bytes, std::vector<float>& out);
    std::size_t frame_bytes() const { return frame_; }

private:
    PcmFormat format_;
    int channels_;
    int channel_;
    std::size_t frame_;
    std::vector<unsigned char> partial_;
};

// A sound device for input as the system lists it.
struct AudioInputDevice {
    std::string id;           // the system's own id (opaque)
    std::string name;         // what the user sees and picks by, exactly
    bool is_default = false;
    int preferred_rate = 48000;     // samples/s
    int preferred_channels = 2;
    std::optional<PcmFormat> preferred_format = PcmFormat::Int16;  // none: a format this program does not read
    int max_channels = 2;
};

// The device named exactly `name`, or why there is none to open: none named (the user must pick one: no device is ever opened by
// default), none or more than one of that name. The message names the devices there are.
struct DevicePick {
    std::optional<std::size_t> index;
    std::string problem;
};
DevicePick pick_audio_device(const std::vector<AudioInputDevice>& devices, const std::string& name);

struct CaptureFormat {
    int rate = 48000;  // samples/s
    int channels = 1;
    PcmFormat format = PcmFormat::Int16;

    bool operator==(const CaptureFormat&) const = default;
};
// The format to open the device in, the first that `supported` accepts and holds `channel` (kAllChannels: any): the device's own
// preferred format if the engine takes its rate (receiver_audio_rate_ok) and its sample format is one PcmToMono reads, then 48 kHz,
// then 44.1 kHz, each in 16-bit integers and then 32-bit floats, with the preferred number of channels and then one. None if none is.
std::optional<CaptureFormat> choose_capture_format(const AudioInputDevice& device, int channel,
                                                   const std::function<bool(const CaptureFormat&)>& supported);

// The program's live inputs: the SDR and receiver audio. They share the one antenna, so neither starts while the other runs, in
// any window of this program (another program's use is not seen). One of these per program; the GUI's thread only.
enum class LiveInput { Sdr, ReceiverAudio };
class LiveInputs {
public:
    // Why `wanted` may not start now, for the user; none if it may.
    std::optional<std::string> refusal(LiveInput wanted) const;
    // `owner` runs it now / no longer (a window, any address that names it). Releasing what an owner does not hold does nothing.
    void claim(LiveInput input, const void* owner);
    void release(LiveInput input, const void* owner);
    bool running(LiveInput input) const;

private:
    std::vector<std::pair<LiveInput, const void*>> held_;
};
// The program's one.
LiveInputs& live_inputs();

// What the controls take for receiver audio, and the text a channel choice is shown as. The pitch box's range, Hz, and the dial
// box's, kHz.
inline constexpr double kMinRadioPitchHz = 100.0, kMaxRadioPitchHz = 3000.0;
inline constexpr double kMinDialKhz = 1.0, kMaxDialKhz = 2000000.0;
std::string channel_name(int channel);

}  // namespace kz4ap::app
