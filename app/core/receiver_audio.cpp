#include "receiver_audio.hpp"

#include "kz4ap/receiver_audio_source.hpp"

#include <algorithm>
#include <cstdio>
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
    std::optional<std::size_t> found;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] != name) continue;
        // A device whose own name is a generated one ("X #1" beside two named X): neither is opened.
        if (found) return {std::nullopt, "more than one sound input device goes by " + name + ": none is opened (" + there + ")"};
        found = i;
    }
    if (!found) return {std::nullopt, "no sound input device is named " + name + " (" + there + ")"};
    return {found, {}};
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
void DeliveryClock::update(std::uint64_t received, int rate, double now_s, double buffer_s) {
    if (!started_) {
        if (received == 0) return;
        started_ = true;
        t0_ = now_s;
        n0_ = received;
    }
    now_ = now_s;
    const double t = now_s - t0_;
    double s = t - static_cast<double>(received - n0_) / rate - lost_s_;
    while (!recent_.empty() && recent_.front().first < t - kWindowS) recent_.pop_front();
    double lowest = s;
    for (const auto& [rt, rs] : recent_) lowest = std::min(lowest, rs);
    if (s - lowest > buffer_s / 2.0 + kJumpToleranceS) {
        const double jump = s - lowest;
        lost_s_ += jump;
        last_jump_s_ = jump;
        last_jump_at_ = now_s;
        s -= jump;
        recent_.clear();  // the next jump is measured from here
    }
    recent_.emplace_back(t, s);
    sum_n_ += 1.0;
    sum_t_ += t;
    sum_s_ += s;
    sum_tt_ += t * t;
    sum_ts_ += t * s;
}

std::optional<double> DeliveryClock::recent_loss_s() const {
    if (!last_jump_at_ || now_ - *last_jump_at_ >= kWindowS) return std::nullopt;
    return last_jump_s_;
}

std::optional<double> DeliveryClock::rate_ppm() const {
    if (span_s() < kRateAfterS) return std::nullopt;
    const double d = sum_n_ * sum_tt_ - sum_t_ * sum_t_;
    if (!(d > 0.0)) return std::nullopt;
    // s rises at the rate the card falls behind: a card slow by x (a fraction) gives ds/dt = x.
    return -1e6 * (sum_n_ * sum_ts_ - sum_t_ * sum_s_) / d;
}

std::vector<std::string> sound_card_warnings(bool silent, double silent_s, std::uint64_t received, std::uint64_t trailing_zeros, int rate,
                                             const DeliveryClock& clock) {
    std::vector<std::string> out;
    char text[200];
    if (silent) {
        std::snprintf(text, sizeof text, "THE SOUND CARD HAS DELIVERED NOTHING FOR %.0f s", silent_s);
        out.emplace_back(text);
    } else if (received > 0 && static_cast<double>(trailing_zeros) / rate >= kZerosWarnS) {
        std::snprintf(text, sizeof text, "the sound card sends only zeros (%.0f s): muted, or blocked in Windows' privacy settings?",
                      static_cast<double>(trailing_zeros) / rate);
        out.emplace_back(text);
    }
    if (const std::optional<double> lost = clock.recent_loss_s(); lost && !silent) {
        std::snprintf(text, sizeof text, "a gap in the sound card's deliveries: about %.2f s of audio lost (%.2f s in all)", *lost,
                      clock.lost_s());
        out.emplace_back(text);
    }
    return out;
}
std::string channel_name(int channel) {
    if (channel == kAllChannels) return "Both (mean)";
    if (channel == 0) return "Left";
    if (channel == 1) return "Right";
    return "Channel " + std::to_string(channel + 1);
}

}  // namespace kz4ap::app
