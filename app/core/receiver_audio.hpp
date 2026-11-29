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

// The names the user picks devices by, one per device in the system's order: its name, or, when two or more devices share a name, the
// name and " #k", k = 1, 2, ... among those, in the system's order (coordinator's ruling, 2026-11-29: either of two same-named
// devices can be picked). A saved " #k" stands for the k-th of that name as the system then lists them.
std::vector<std::string> device_pick_names(const std::vector<AudioInputDevice>& devices);

// The device picked by exactly `name` (device_pick_names), or why there is none to open: none named (the user must pick one: no device
// is ever opened by default), or none of that name (a shared name without its " #k" among them). The message names the choices.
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
// preferred rate and sample format if the engine takes its rate (receiver_audio_rate_ok) and PcmToMono reads the format, then 48 kHz,
// then 44.1 kHz, each in 16-bit integers and then 32-bit floats; for each, the preferred number of channels, then two if the device
// has them (max_channels: the right channel of a device that prefers mono), then one. None if none is.
std::optional<CaptureFormat> choose_capture_format(const AudioInputDevice& device, int channel,
                                                   const std::function<bool(const CaptureFormat&)>& supported);

// The program's live inputs: the SDR and receiver audio. They share the one antenna, so neither starts while the other runs, in
// any window of this program (another program's use is not seen). One of these per program; the GUI's thread only.
enum class LiveInput { Sdr, ReceiverAudio };
class LiveInputs {
public:
    // Why `wanted` may not start now for `owner`, for the user; none if it may. Refused: receiver audio while the SDR runs and the
    // reverse (one antenna), and a second receiver-audio input in another window (coordinator's ruling, 2026-11-29: one a program).
    // What the owner itself runs (a restart with new settings) is no reason.
    std::optional<std::string> refusal(LiveInput wanted, const void* owner) const;
    // `owner` runs it now / no longer (a window, any address that names it). Releasing what an owner does not hold does nothing.
    void claim(LiveInput input, const void* owner);
    void release(LiveInput input, const void* owner);
    bool running(LiveInput input) const;
    bool running_elsewhere(LiveInput input, const void* owner) const;

private:
    std::vector<std::pair<LiveInput, const void*>> held_;
};
// The program's one.
LiveInputs& live_inputs();

// A running sound card's health, for the windows' status lines (the radio's no-delivery watch is DeliveryWatch, 5 s).
// Exact zeros this long warn: a muted or privacy-blocked input sends them, a receiver's line output never does. Heuristic, as the
// no-delivery watch's 5 s.
inline constexpr double kZerosWarnS = 5.0;
// The clock check: the audio received against what the wall clock says is due since the input started, so that losses Qt cannot
// count (a WASAPI overrun, which Qt 6.8.3 does not report) still show. Its allowance: the device's buffer (what it may hold back), plus
// kClockSlackS for the device's start and its first poll, plus kClockDriftPpm of the time (the sound card's clock against the
// computer's, each within about 100 ppm). Heuristics.
inline constexpr double kClockSlackS = 0.5;
inline constexpr double kClockDriftPpm = 200.0;
// s: elapsed_s - received / rate (negative: ahead of the clock).
double clock_shortfall_s(std::uint64_t received, int rate, double elapsed_s);
double clock_allowance_s(double buffer_s, double elapsed_s);
// The warnings for the status line, most urgent first; none when all is well. silent: the no-delivery watch has fired (silent_s the
// time since the last delivery); trailing_zeros: AudioCapture::trailing_zeros.
std::vector<std::string> sound_card_warnings(bool silent, double silent_s, std::uint64_t received, std::uint64_t trailing_zeros, int rate,
                                             double shortfall_s, double allowance_s);

// What the controls take for receiver audio, and the text a channel choice is shown as. The pitch box's range, Hz, and the dial
// box's, kHz.
inline constexpr double kMinRadioPitchHz = 100.0, kMaxRadioPitchHz = 3000.0;
inline constexpr double kMinDialKhz = 1.0, kMaxDialKhz = 2000000.0;
std::string channel_name(int channel);

}  // namespace kz4ap::app
