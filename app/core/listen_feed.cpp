#include "listen_feed.hpp"

#include "kz4ap/cpu_time.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>

namespace kz4ap::app {

void ListenFeed::set_settings(const ListenSettings& settings) {
    std::lock_guard lock(mutex_);
    if (settings == settings_) return;
    if (settings.on && !settings_.on) new_signal_ = true;
    // Listening off, or another thing heard: what plays now fades out; the other chain's audio follows after its margin.
    if (!settings.on || settings.source != settings_.source) {
        fade_out_locked();
        new_signal_ = true;
    }
    settings_ = settings;
    ++settings_revision_;
    error_.clear();
    stats_.error.clear();
}

void ListenFeed::clear_locked() {
    buffer_.clear();
    playing_ = false;
    tail_left_ = 0;
}

void ListenFeed::fade_out_locked() {
    if (tail_left_ > 0) {  // a second cut while a tail plays: drop what queued behind the tail; the tail stays faded
        buffer_.resize(std::min(tail_left_, buffer_.size()));
        return;
    }
    if (!playing_ || buffer_.empty() || output_rate_ <= 0) {
        clear_locked();
        return;
    }
    // The trim's linear cross-fade (trim_locked), into silence: w = (n - i - 0.5) / n over the n samples kept.
    const auto fade = static_cast<std::size_t>(std::max(1L, std::lround(kFadeOutS * output_rate_)));
    const std::size_t n = std::min(fade, buffer_.size());
    buffer_.resize(n);
    for (std::size_t i = 0; i < n; ++i) buffer_[i] *= (static_cast<float>(n - i) - 0.5f) / static_cast<float>(n);
    tail_left_ = n;
}

double ListenFeed::finish() {
    std::lock_guard lock(mutex_);
    if (tail_left_ > 0 || !playing_ || buffer_.empty() || output_rate_ <= 0) {
        fade_out_locked();
        return static_cast<double>(tail_left_) / std::max(1, output_rate_);
    }
    // All of it plays, its last kFadeOutS faded to 0.
    const auto fade = static_cast<std::size_t>(std::max(1L, std::lround(kFadeOutS * output_rate_)));
    const std::size_t n = std::min(fade, buffer_.size());
    const std::size_t from = buffer_.size() - n;
    for (std::size_t i = 0; i < n; ++i) buffer_[from + i] *= (static_cast<float>(n - i) - 0.5f) / static_cast<float>(n);
    tail_left_ = buffer_.size();
    return static_cast<double>(tail_left_) / output_rate_;
}

bool ListenFeed::fading() const {
    std::lock_guard lock(mutex_);
    return tail_left_ > 0;
}

ListenSettings ListenFeed::settings() const {
    std::lock_guard lock(mutex_);
    return settings_;
}

void ListenFeed::set_target(std::optional<double> freq_hz, bool new_signal) {
    std::lock_guard lock(mutex_);
    if (new_signal || (freq_hz && !target_)) new_signal_ = true;
    target_ = freq_hz;
}

void ListenFeed::set_realtime(bool realtime) {
    std::lock_guard lock(mutex_);
    if (realtime == realtime_) return;
    realtime_ = realtime;
    new_signal_ = true;  // the chain starts afresh when the audio comes back
    fade_out_locked();   // a pause's start fades; at its end the buffer is empty and the chain ramps in
}

void ListenFeed::stream_started() {
    std::lock_guard lock(mutex_);
    clear_locked();
    target_.reset();
    new_signal_ = true;
    margin_s_ = kMarginS;
    quiet_pulled_ = 0;
    window_pulled_ = 0;
    window_least_ = SIZE_MAX;
    const bool running = stats_.output_running;
    const std::string error = stats_.error;
    stats_ = ListenStats{};
    stats_.output_running = running;
    stats_.error = error;
    fill_weighted_ = 0.0;
    pulled_ = 0.0;
    blocks_ = 0;
    next_sample_.reset();
}

ListenStats ListenFeed::stats() const {
    std::lock_guard lock(mutex_);
    ListenStats s = stats_;
    s.output_rate = output_rate_;
    s.device_buffer_s = device_buffer_s_;
    s.margin_s = margin_s_;
    s.error = error_;
    if (output_rate_ > 0 && pulled_ > 0.0) s.fill_mean_s = fill_weighted_ / pulled_ / output_rate_;
    s.block_mean_s = blocks_ > 0 ? s.stream_s / static_cast<double>(blocks_) : 0.0;
    return s;
}

void ListenFeed::start_output(int rate, double device_buffer_s) {
    std::lock_guard lock(mutex_);
    output_rate_ = rate;
    device_buffer_s_ = device_buffer_s;
    clear_locked();
    new_signal_ = true;
    margin_s_ = kMarginS;
    quiet_pulled_ = 0;
    window_pulled_ = 0;
    window_least_ = SIZE_MAX;
    fill_weighted_ = 0.0;
    pulled_ = 0.0;
    stats_.fill_max_s = 0.0;
    stats_.output_running = true;
}

void ListenFeed::set_device_buffer_s(double device_buffer_s) {
    std::lock_guard lock(mutex_);
    device_buffer_s_ = device_buffer_s;
}

void ListenFeed::stop_output() {
    std::lock_guard lock(mutex_);
    output_rate_ = 0;
    device_buffer_s_ = 0.0;
    clear_locked();
    stats_.output_running = false;
}

void ListenFeed::trim_locked(std::size_t count) {
    const auto fade = static_cast<std::size_t>(std::lround(kCrossfadeS * output_rate_));
    if (buffer_.size() < count + fade) {
        if (buffer_.size() <= fade) return;
        count = buffer_.size() - fade;
    }
    // What plays next blends from the samples that would have played (buffer_[i]) into those after the cut (buffer_[count + i]).
    for (std::size_t i = 0; i < fade; ++i) {
        const float w = (static_cast<float>(i) + 0.5f) / static_cast<float>(fade);
        buffer_[count + i] = buffer_[i] * (1.0f - w) + buffer_[count + i] * w;
    }
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(count));
    ++stats_.trims;
    stats_.trimmed_s += static_cast<double>(count) / output_rate_;
}

std::size_t ListenFeed::pull(std::span<float> out) {
    std::lock_guard lock(mutex_);
    const bool expecting = expecting_locked();
    const double rate = output_rate_;
    // A faded tail (fade_out_locked, finish) plays first, whatever else holds; its end is no underrun, and the buffer then waits for
    // its margin of what came after it.
    if (tail_left_ > 0) {
        const std::size_t n = std::min({tail_left_, buffer_.size(), out.size()});
        std::copy_n(buffer_.begin(), n, out.begin());
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(n));
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(n), out.end(), 0.0f);
        tail_left_ = buffer_.empty() ? 0 : tail_left_ - n;
        if (tail_left_ == 0) playing_ = false;
        return n;
    }
    if (!playing_) {
        if (expecting && rate > 0 && static_cast<double>(buffer_.size()) >= (margin_s_ + kStartExtraS) * rate) {
            playing_ = true;
            window_pulled_ = 0;
            window_least_ = SIZE_MAX;
        } else {
            std::fill(out.begin(), out.end(), 0.0f);
            return 0;
        }
    }
    const std::size_t fill = buffer_.size();
    fill_weighted_ += static_cast<double>(fill) * static_cast<double>(out.size());
    pulled_ += static_cast<double>(out.size());
    stats_.fill_max_s = std::max(stats_.fill_max_s, static_cast<double>(fill) / rate);
    const std::size_t n = std::min(fill, out.size());
    std::copy_n(buffer_.begin(), n, out.begin());
    buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(n));
    if (n < out.size()) {
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(n), out.end(), 0.0f);
        playing_ = false;
        if (expecting) {
            ++stats_.underruns;
            margin_s_ = std::min(kMaxMarginS, margin_s_ + kMarginStepS);
            quiet_pulled_ = 0;
        }
        return n;
    }
    window_least_ = std::min(window_least_, buffer_.size());
    // A margin raised by underruns comes back down, a step each kMarginDecayEveryS of audio once kMarginQuietS have passed
    // without one; the trim below then takes the fill down to it.
    quiet_pulled_ += out.size();
    if (margin_s_ > kMarginS && static_cast<double>(quiet_pulled_) >= (kMarginQuietS + kMarginDecayEveryS) * rate) {
        margin_s_ = std::max(kMarginS, margin_s_ - kMarginStepS);
        quiet_pulled_ = static_cast<std::size_t>(kMarginQuietS * rate);
    }
    window_pulled_ += out.size();
    if (static_cast<double>(window_pulled_) >= kTrimWindowS * rate) {
        const auto keep = static_cast<std::size_t>(std::lround(margin_s_ * rate));
        if (static_cast<double>(window_least_) > (margin_s_ + kTrimSlackS) * rate) trim_locked(window_least_ - keep);
        window_pulled_ = 0;
        window_least_ = SIZE_MAX;
    }
    return n;
}

void ListenFeed::on_samples(std::span<const Sample> iq, int sample_rate, std::uint64_t first_sample) noexcept {
    ListenSettings s;
    std::optional<double> target;
    bool new_signal = false;
    std::uint64_t revision = 0;
    int out_rate = 0;
    {
        std::lock_guard lock(mutex_);
        // Where the stream is, listening or not; a block that does not follow on (a rewind) starts the chain afresh.
        const bool jump = next_sample_ && *next_sample_ != first_sample;
        next_sample_ = first_sample + iq.size();
        stats_.position_s = static_cast<double>(*next_sample_) / sample_rate;
        if (jump) {
            ++stats_.jumps;
            new_signal_ = true;
            fade_out_locked();
        }
        if (!expecting_locked()) {
            listener_.reset();
            pass_.reset();
            return;
        }
        s = settings_;
        target = target_;
        new_signal = new_signal_;
        new_signal_ = false;
        revision = settings_revision_;
        out_rate = output_rate_;
    }
    const double cpu_from = thread_cpu_precise_seconds();
    double delay_s = 0.0;
    bool out_of_band = false;
    std::uint64_t clipped = 0;
    try {
        if (s.source == ListenSource::ReceiverAudio) {
            listener_.reset();
            if (!pass_ || pass_->input_rate() != sample_rate || pass_->output_rate() != out_rate) {
                pass_ = std::make_unique<AudioPassThrough>(sample_rate, out_rate, s.receiver_volume_db);
                applied_revision_ = revision;
            } else {
                if (revision != applied_revision_) {
                    pass_->set_gain_db(s.receiver_volume_db);
                    applied_revision_ = revision;
                }
                if (new_signal) pass_->restart();
            }
            out_.clear();
            pass_->push(iq, out_);
            delay_s = pass_->delay_s();
            clipped = pass_->clipped();
        } else {
            pass_.reset();
            push_followed(iq, sample_rate, out_rate, s, target, new_signal, revision);
            delay_s = listener_->delay_s();
            out_of_band = listener_->out_of_band();
        }
    } catch (const std::exception& e) {
        std::lock_guard lock(mutex_);
        error_ = e.what();
        clear_locked();
        listener_.reset();
        pass_.reset();
        return;
    }
    const double cpu_s = thread_cpu_precise_seconds() - cpu_from;
    std::lock_guard lock(mutex_);
    buffer_.insert(buffer_.end(), out_.begin(), out_.end());
    const auto most = static_cast<std::size_t>(kMaxFillS * out_rate);
    if (buffer_.size() > most) {
        const std::size_t drop = buffer_.size() - most;
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(drop));
        tail_left_ -= std::min(tail_left_, drop);
    }
    stats_.cpu_s += cpu_s;
    stats_.stream_s += static_cast<double>(iq.size()) / sample_rate;
    ++blocks_;
    stats_.dsp_delay_s = delay_s;
    stats_.out_of_band = out_of_band;
    stats_.clipped = clipped;
}

void ListenFeed::push_followed(std::span<const Sample> iq, int sample_rate, int out_rate, const ListenSettings& s,
                               std::optional<double> target, bool new_signal, std::uint64_t revision) {
    {
        if (!listener_ || listener_->config().input_rate != sample_rate || listener_->config().output_rate != out_rate) {
            LiveListenConfig c;
            c.input_rate = sample_rate;
            c.output_rate = out_rate;
            c.pitch_hz = s.pitch_hz;
            c.bandwidth_hz = s.width_hz;
            c.volume_db = s.volume_db;
            listener_ = std::make_unique<LiveListener>(c);
            applied_revision_ = revision;
            new_signal = true;
        } else if (revision != applied_revision_) {
            if (listener_->config().pitch_hz != s.pitch_hz || listener_->config().bandwidth_hz != s.width_hz)
                listener_->set_pitch_and_bandwidth(s.pitch_hz, s.width_hz);
            listener_->set_volume_db(s.volume_db);
            applied_revision_ = revision;
        }
        listener_->tune(target, new_signal);
        out_.clear();
        listener_->push(iq, out_);
    }
}

std::size_t pcm_bytes(PcmFormat format) {
    switch (format) {
        case PcmFormat::UInt8: return 1;
        case PcmFormat::Int16: return 2;
        case PcmFormat::Int32: return 4;
        case PcmFormat::Float: return 4;
    }
    return 4;
}

void write_pcm(std::span<const float> mono, PcmFormat format, int channels, unsigned char* out) {
    const std::size_t bytes = pcm_bytes(format);
    for (const float v : mono) {
        const double c = std::clamp(static_cast<double>(v), -1.0, 1.0);
        unsigned char sample[4] = {0, 0, 0, 0};
        switch (format) {
            case PcmFormat::UInt8: {
                sample[0] = static_cast<unsigned char>(std::clamp<long long>(std::llround(c * 128.0) + 128, 0, 255));
                break;
            }
            case PcmFormat::Int16: {
                const auto s = static_cast<std::int16_t>(std::clamp<long long>(std::llround(c * 32768.0), -32768, 32767));
                std::memcpy(sample, &s, 2);
                break;
            }
            case PcmFormat::Int32: {
                const auto s = static_cast<std::int32_t>(std::clamp<long long>(std::llround(c * 2147483648.0), -2147483648LL, 2147483647LL));
                std::memcpy(sample, &s, 4);
                break;
            }
            case PcmFormat::Float: {
                const auto f = static_cast<float>(c);
                std::memcpy(sample, &f, 4);
                break;
            }
        }
        for (int ch = 0; ch < channels; ++ch) {
            std::memcpy(out, sample, bytes);
            out += bytes;
        }
    }
}

}  // namespace kz4ap::app
