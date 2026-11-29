#include "receiver_audio.hpp"

#include "kz4ap/receiver_audio_source.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace kz4ap::app {

namespace {

float sample_at(const unsigned char* p, PcmFormat format) {
    switch (format) {
        case PcmFormat::UInt8: return (static_cast<float>(p[0]) - 128.0f) / 128.0f;
        case PcmFormat::Int16: {
            std::int16_t s;
            std::memcpy(&s, p, 2);
            return static_cast<float>(s) / 32768.0f;
        }
        case PcmFormat::Int32: {
            std::int32_t s;
            std::memcpy(&s, p, 4);
            return static_cast<float>(static_cast<double>(s) / 2147483648.0);
        }
        case PcmFormat::Float: {
            float f;
            std::memcpy(&f, p, 4);
            return f;
        }
    }
    return 0.0f;
}

}  // namespace

PcmToMono::PcmToMono(PcmFormat format, int channels, int channel) : format_(format), channels_(channels), channel_(channel) {
    if (channels < 1 || channel < kAllChannels || channel >= channels)
        throw std::invalid_argument("receiver audio: the device has " + std::to_string(channels) + " channels, not channel " + std::to_string(channel + 1));
    frame_ = pcm_bytes(format) * static_cast<std::size_t>(channels);
}

void PcmToMono::push(std::span<const unsigned char> bytes, std::vector<float>& out) {
    const std::size_t width = pcm_bytes(format_);
    const auto frame = [&](const unsigned char* p) {
        if (channel_ != kAllChannels) return sample_at(p + width * static_cast<std::size_t>(channel_), format_);
        double sum = 0.0;
        for (int c = 0; c < channels_; ++c) sum += sample_at(p + width * static_cast<std::size_t>(c), format_);
        return static_cast<float>(sum / channels_);
    };
    std::size_t at = 0;
    if (!partial_.empty()) {
        const std::size_t need = std::min(frame_ - partial_.size(), bytes.size());
        partial_.insert(partial_.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(need));
        at = need;
        if (partial_.size() < frame_) return;
        out.push_back(frame(partial_.data()));
        partial_.clear();
    }
    for (; at + frame_ <= bytes.size(); at += frame_) out.push_back(frame(bytes.data() + at));
    partial_.assign(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end());
}

std::vector<std::string> device_pick_names(const std::vector<AudioInputDevice>& devices) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        std::size_t same = 0, before = 0;
        for (std::size_t j = 0; j < devices.size(); ++j) {
            if (devices[j].name != devices[i].name) continue;
            ++same;
            if (j < i) ++before;
        }
        out.push_back(same > 1 ? devices[i].name + " #" + std::to_string(before + 1) : devices[i].name);
    }
    return out;
}

DevicePick pick_audio_device(const std::vector<AudioInputDevice>& devices, const std::string& name) {
    const std::vector<std::string> names = device_pick_names(devices);
    std::string listed;
    for (const std::string& n : names) listed += (listed.empty() ? "" : "; ") + n;
    const std::string there = devices.empty() ? "no sound input device is there" : "the sound input devices are: " + listed;
    if (name.empty()) return {std::nullopt, "no sound device chosen: pick one by its name (" + there + ")"};
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return {i, {}};
    return {std::nullopt, "no sound input device is named " + name + " (" + there + ")"};
}

std::optional<CaptureFormat> choose_capture_format(const AudioInputDevice& device, int channel,
                                                   const std::function<bool(const CaptureFormat&)>& supported) {
    std::vector<std::pair<int, PcmFormat>> bases;
    if (device.preferred_format && receiver_audio_rate_ok(device.preferred_rate)) bases.emplace_back(device.preferred_rate, *device.preferred_format);
    for (const int rate : {48000, 44100})
        for (const PcmFormat format : {PcmFormat::Int16, PcmFormat::Float}) bases.emplace_back(rate, format);
    std::vector<int> counts = {device.preferred_channels};
    if (device.max_channels >= 2) counts.push_back(2);
    counts.push_back(1);
    for (const auto& [rate, format] : bases) {
        std::vector<int> tried;
        for (const int channels : counts) {
            if (channels < 1 || std::find(tried.begin(), tried.end(), channels) != tried.end()) continue;
            tried.push_back(channels);
            if (channel != kAllChannels && channel >= channels) continue;
            const CaptureFormat f{rate, channels, format};
            if (supported(f)) return f;
        }
    }
    return std::nullopt;
}

std::optional<std::string> LiveInputs::refusal(LiveInput wanted, const void* owner) const {
    if (wanted == LiveInput::ReceiverAudio && running(LiveInput::Sdr))
        return "the SDR is running: receiver audio and the SDR share the one antenna, so they never run at once. Stop the radio first.";
    if (wanted == LiveInput::Sdr && running(LiveInput::ReceiverAudio))
        return "receiver audio is running: the SDR and receiver audio share the one antenna, so they never run at once. Stop the "
               "receiver audio first.";
    if (wanted == LiveInput::ReceiverAudio && running_elsewhere(LiveInput::ReceiverAudio, owner))
        return "receiver audio is running in another window: the program runs one receiver-audio input at a time. Stop it there first.";
    return std::nullopt;
}

void LiveInputs::claim(LiveInput input, const void* owner) {
    const std::pair<LiveInput, const void*> entry{input, owner};
    if (std::find(held_.begin(), held_.end(), entry) == held_.end()) held_.push_back(entry);
}

void LiveInputs::release(LiveInput input, const void* owner) {
    std::erase(held_, std::pair<LiveInput, const void*>{input, owner});
}

bool LiveInputs::running(LiveInput input) const {
    return std::any_of(held_.begin(), held_.end(), [input](const auto& e) { return e.first == input; });
}

bool LiveInputs::running_elsewhere(LiveInput input, const void* owner) const {
    return std::any_of(held_.begin(), held_.end(), [input, owner](const auto& e) { return e.first == input && e.second != owner; });
}

LiveInputs& live_inputs() {
    static LiveInputs inputs;
    return inputs;
}
std::string channel_name(int channel) {
    if (channel == kAllChannels) return "Both (mean)";
    if (channel == 0) return "Left";
    if (channel == 1) return "Right";
    return "Channel " + std::to_string(channel + 1);
}

}  // namespace kz4ap::app
