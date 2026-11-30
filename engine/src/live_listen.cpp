#include "kz4ap/live_listen.hpp"

#include "kz4ap/listen.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>

namespace kz4ap {
namespace {

// Phi^-1(kNoiseQuantile): the standard normal's 20th percentile.
constexpr double kQuantileZ = -0.8416212335729143;
// A phasor kept by multiplication drifts off the unit circle by rounding; it is put back every so many samples (heuristic: the
// drift in double is about 1e-16 a step).
constexpr std::size_t kNormalizeEvery = 1024;
// Kaiser's design value for the resamplers' stopband, dB re the passband: as the engine's resampler and the listening filter.
constexpr double kResamplerAttenuationDb = 82.0;

double db_to_amplitude(double db) { return std::pow(10.0, db / 20.0); }

void normalize(std::complex<double>& p) { p /= std::abs(p); }

}  // namespace

// ---- CwAgc ----

CwAgc::CwAgc(const CwAgcConfig& config, double rate, double noise_bandwidth_hz) : config_(config), rate_(rate) {
    if (!(rate > 0.0) || !(noise_bandwidth_hz > 0.0)) throw std::invalid_argument("the AGC's rate and noise bandwidth must be positive");
    if (config.enabled && (!(config.target_fs > 0.0) || !(config.attack_s > 0.0) || !(config.decay_s > 0.0) || !(config.hang_s >= 0.0) ||
                           !(config.lookahead_s >= 0.0) || !std::isfinite(config.noise_below_target_db)))
        throw std::invalid_argument("the AGC's target, attack and decay must be positive, its hang and look-ahead not negative");
    attack_ = 1.0 - std::exp(-1.0 / (config.attack_s * rate));
    decay_ = std::exp(-1.0 / (config.decay_s * rate));
    hang_samples_ = static_cast<std::uint64_t>(std::llround(config.hang_s * rate));
    below_ = db_to_amplitude(-config.noise_below_target_db);
    fixed_ = db_to_amplitude(config.fixed_gain_db);
    max_gain_ = db_to_amplitude(kMaxGainDb);
    if (config.enabled) delay_.assign(static_cast<std::size_t>(std::llround(config.lookahead_s * rate)), Sample(0.0f, 0.0f));
    block_samples_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::llround(kNoiseBlockS * rate)));
    blocks_.assign(static_cast<std::size_t>(std::llround(kNoiseWindowS / kNoiseBlockS)), 0.0);
    noise_bandwidth_hz_ = noise_bandwidth_hz;
    ratio_ = noise_quantile_ratio(2.0 * noise_bandwidth_hz * static_cast<double>(block_samples_) / rate);
    gain_ = config.enabled ? 0.0 : fixed_;
}

double CwAgc::noise_quantile_ratio(double k) {
    // Wilson and Hilferty (1931): chi^2_k / k is near (1 - 2/(9k) + z sqrt(2/(9k)))^3 at the normal's quantile z.
    k = std::max(k, 1.0);
    const double v = 2.0 / (9.0 * k);
    const double c = 1.0 - v + kQuantileZ * std::sqrt(v);
    return std::max(1e-3, c * c * c);
}

std::optional<double> CwAgc::noise_power_fs2() const { return noise_; }

void CwAgc::restart(double noise_bandwidth_hz) {
    peak_ = 0.0;
    hang_ = 0;
    // The look-ahead holds the old station's last samples: played at the new gain they would be a burst (the review: up to
    // 13.9 FS). The new station starts from silence, as the filters do.
    std::fill(delay_.begin(), delay_.end(), Sample(0.0f, 0.0f));
    delay_at_ = 0;
    // The noise estimate starts afresh too: the old band's blocks hold the old station's filter tails between its elements (a
    // strong station's 200 Hz ringing fills 60 ms gaps), which would hold a weaker new station under its level for up to 3 s.
    // Until the new band's first block, the gain is 0.
    blocks_kept_ = 0;
    ring_at_ = 0;
    block_sum_ = 0.0;
    in_block_ = 0;
    noise_.reset();
    noise_bandwidth_hz_ = noise_bandwidth_hz;
    ratio_ = noise_quantile_ratio(2.0 * noise_bandwidth_hz * static_cast<double>(block_samples_) / rate_);
}

void CwAgc::end_block() {
    blocks_[ring_at_] = block_sum_ / static_cast<double>(block_samples_);
    ring_at_ = (ring_at_ + 1) % blocks_.size();
    blocks_kept_ = std::min(blocks_kept_ + 1, blocks_.size());
    block_sum_ = 0.0;
    in_block_ = 0;
    // The ring's oldest entries are at ring_at_ on once it is full; before that the first blocks_kept_ hold everything.
    scratch_.assign(blocks_.begin(), blocks_.begin() + static_cast<std::ptrdiff_t>(blocks_kept_));
    const auto at = static_cast<std::ptrdiff_t>(std::floor(kNoiseQuantile * static_cast<double>(blocks_kept_ - 1)));
    std::nth_element(scratch_.begin(), scratch_.begin() + at, scratch_.end());
    noise_ = scratch_[static_cast<std::size_t>(at)] / ratio_;
}

void CwAgc::process(std::span<Sample> x) {
    if (!config_.enabled) {
        for (Sample& v : x) v *= static_cast<float>(fixed_);
        gain_ = fixed_;
        return;
    }
    const double target = config_.target_fs;
    for (Sample& v : x) {
        const double power = std::norm(std::complex<double>(v));
        if (skip_ > 0) {
            --skip_;
        } else {
            block_sum_ += power;
            if (++in_block_ == block_samples_) end_block();
        }
        const double e = std::sqrt(power);
        if (e > peak_) {
            peak_ += attack_ * (e - peak_);
            hang_ = hang_samples_;
        } else if (hang_ > 0) {
            --hang_;
        } else {
            peak_ *= decay_;
        }
        // Until the first block gives the noise, nothing: no cap is known, and the output's ramp has not begun.
        const double cap = !noise_ ? 0.0 : *noise_ > 0.0 ? std::min(max_gain_, target * below_ / std::sqrt(*noise_)) : max_gain_;
        gain_ = peak_ > 0.0 ? std::min(target / peak_, cap) : cap;
        Sample delayed = v;
        if (!delay_.empty()) {
            delayed = delay_[delay_at_];
            delay_[delay_at_] = v;
            delay_at_ = delay_at_ + 1 == delay_.size() ? 0 : delay_at_ + 1;
        }
        v = delayed * static_cast<float>(gain_);
    }
}

// ---- LiveListener ----

std::vector<double> LiveListener::cw_filter_taps(double bandwidth_hz) { return listen_filter_taps(bandwidth_hz, kBasebandRate); }

double LiveListener::noise_bandwidth_hz(const std::vector<double>& taps) {
    double s = 0.0;
    for (const double h : taps) s += h * h;
    return kBasebandRate * s;
}

namespace {

void check_pitch_and_bandwidth(double pitch_hz, double bandwidth_hz) {
    if (!(pitch_hz >= LiveListener::kMinPitchHz && pitch_hz <= LiveListener::kMaxPitchHz))
        throw std::invalid_argument("the pitch must be 200 to 1500 Hz, not " + std::to_string(pitch_hz) + " Hz");
    const double widest = LiveListener::max_bandwidth_hz(pitch_hz);
    if (!(bandwidth_hz >= LiveListener::kMinBandwidthHz && bandwidth_hz <= widest))
        throw std::invalid_argument("the CW filter's width must be 100 to " + std::to_string(static_cast<int>(widest)) +
                                    " Hz at this pitch, not " + std::to_string(bandwidth_hz) + " Hz");
}

void check_volume(double volume_db) {
    if (!(volume_db >= LiveListener::kMinVolumeDb && volume_db <= 0.0))
        throw std::invalid_argument("the volume must be -60 to 0 dB re the AGC's level, not " + std::to_string(volume_db) + " dB");
}

}  // namespace

LiveListener::LiveListener(const LiveListenConfig& config) : config_(config) {
    if (config.input_rate < 8000 || config.output_rate < 8000)
        throw std::invalid_argument("listening needs input and output rates of at least 8000 samples/s");
    check_pitch_and_bandwidth(config.pitch_hz, config.bandwidth_hz);
    check_volume(config.volume_db);
    ramp_step_ = 1.0 / (kRampS * config.output_rate);
    started_ = !config.agc.enabled;
    build();
}

void LiveListener::build() {
    // The filter's center: the pitch, or high enough that the band's stopband edge stays above 0 Hz.
    center_hz_ = std::max(config_.pitch_hz, 0.7 * config_.bandwidth_hz);
    // Of the baseband rate: the transition from kDecimatorPassHz to half the baseband rate (derived from that passband).
    const double ratio = (0.5 * kBasebandRate - kDecimatorPassHz) / kBasebandRate;
    decimator_ = std::make_unique<RationalResampler>(config_.input_rate, kBasebandRate, ratio, kResamplerAttenuationDb);
    interpolator_ = std::make_unique<RationalResampler>(kBasebandRate, config_.output_rate, ratio, kResamplerAttenuationDb);
    taps_ = cw_filter_taps(config_.bandwidth_hz);
    taps_f_.resize(taps_.size());
    std::transform(taps_.begin(), taps_.end(), taps_f_.begin(), [](double h) { return static_cast<float>(h); });
    history_.assign(taps_.size() - 1, Sample(0.0f, 0.0f));
    const double bn = noise_bandwidth_hz(taps_);
    if (agc_) agc_->restart(bn);
    else agc_ = std::make_unique<CwAgc>(config_.agc, kBasebandRate, bn);
    // The filters start from zeros: their first outputs (the CW filter's length, and the decimator's at the baseband rate) hold
    // less than the band's power and would bias the noise estimate low, its cap high (a burst of noise at the start).
    agc_->skip_noise(taps_.size() - 1 + static_cast<std::size_t>(decimator_->taps_per_phase() * kBasebandRate / config_.input_rate) + 1);
    phasor_ = {1.0, 0.0};
    since_normalized_ = 0;
    out_phasor_ = {1.0, 0.0};
    out_since_normalized_ = 0;
    out_step_ = std::polar(1.0, 2.0 * std::numbers::pi * center_hz_ / config_.output_rate);
    set_mixer();
}

void LiveListener::set_mixer() {
    // The station at offset comes out at C - (C - pitch) = pitch: mixed by the frequency that lands at C (derived).
    const double f_m = tuned_.value_or(0.0) + (center_hz_ - config_.pitch_hz);
    step_ = std::polar(1.0, -2.0 * std::numbers::pi * f_m / config_.input_rate);
    out_of_band_ = tuned_ && std::abs(f_m) + 0.7 * config_.bandwidth_hz > 0.5 * config_.input_rate;
}

double LiveListener::level_target() const {
    if (!started_ || silent_ || !tuned_ || out_of_band_ || restart_pending_) return 0.0;
    return db_to_amplitude(config_.volume_db);
}

void LiveListener::tune(std::optional<double> offset_hz, bool new_signal) {
    if (!offset_hz) {
        silent_ = true;
        return;
    }
    if (restart_pending_) {
        pending_hz_ = offset_hz;
    } else if (new_signal || !tuned_) {
        restart_pending_ = true;
        pending_hz_ = offset_hz;
    } else if (std::abs(*offset_hz - *tuned_) > kDriftDeadbandHz) {
        tuned_ = offset_hz;
        set_mixer();
    }
    silent_ = false;
}

void LiveListener::set_pitch_and_bandwidth(double pitch_hz, double bandwidth_hz) {
    check_pitch_and_bandwidth(pitch_hz, bandwidth_hz);
    if (!restart_pending_) pending_hz_ = tuned_;
    restart_pending_ = true;
    pending_params_ = true;
    pending_pitch_ = pitch_hz;
    pending_bandwidth_ = bandwidth_hz;
}

void LiveListener::set_volume_db(double volume_db) {
    check_volume(volume_db);
    config_.volume_db = volume_db;
}

double LiveListener::delay_s() const {
    return decimator_->delay_s() + 0.5 * static_cast<double>(taps_.size() - 1) / kBasebandRate + agc_->delay_s() + interpolator_->delay_s();
}

void LiveListener::push(std::span<const Sample> iq, std::vector<float>& out) {
    if (restart_pending_ && level_ == 0.0) {
        if (pending_params_) {
            config_.pitch_hz = pending_pitch_;
            config_.bandwidth_hz = pending_bandwidth_;
            pending_params_ = false;
        }
        tuned_ = pending_hz_;
        restart_pending_ = false;
        build();
    }
    // 1. Mix.
    // The products written out: std::complex's operator* also guards infinities and NaNs, which a phasor never holds.
    mixed_.resize(iq.size());
    double pr = phasor_.real(), pi = phasor_.imag();
    const double sr = step_.real(), si = step_.imag();
    for (std::size_t i = 0; i < iq.size(); ++i) {
        const double xr = iq[i].real(), xi = iq[i].imag();
        mixed_[i] = Sample(static_cast<float>(xr * pr - xi * pi), static_cast<float>(xr * pi + xi * pr));
        const double nr = pr * sr - pi * si;
        pi = pr * si + pi * sr;
        pr = nr;
        if (++since_normalized_ == kNormalizeEvery) {
            const double m = 1.0 / std::sqrt(pr * pr + pi * pi);
            pr *= m;
            pi *= m;
            since_normalized_ = 0;
        }
    }
    phasor_ = {pr, pi};
    // 2. Decimate.
    baseband_.clear();
    decimator_->push(mixed_, baseband_);
    // 3. The CW filter. Its taps are symmetric (h[k] = h[t - 1 - k], t odd), so each pair of samples they weigh alike is added
    // first: half the multiplications. Float, in four partial sums for the processor's pipelines, as the resampler's (its
    // rounding, about 1e-7 of the passband, lies far under the stopband's 80 dB re the passband).
    history_.insert(history_.end(), baseband_.begin(), baseband_.end());
    const std::size_t t = taps_.size();
    const std::size_t half = t / 2;
    filtered_.clear();
    for (std::size_t i = t - 1; i < history_.size(); ++i) {
        const float* x = reinterpret_cast<const float*>(history_.data() + (i - (t - 1)));
        const float* y = x + 2 * (t - 1);  // the last sample, walked backward
        float re[4] = {0.0f, 0.0f, 0.0f, 0.0f}, im[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        std::size_t k = 0;
        for (; k + 4 <= half; k += 4)
            for (std::size_t j = 0; j < 4; ++j) {
                const std::size_t m = k + j;
                re[j] += taps_f_[m] * (x[2 * m] + y[-2 * static_cast<std::ptrdiff_t>(m)]);
                im[j] += taps_f_[m] * (x[2 * m + 1] + y[-2 * static_cast<std::ptrdiff_t>(m) + 1]);
            }
        for (; k < half; ++k) {
            re[0] += taps_f_[k] * (x[2 * k] + y[-2 * static_cast<std::ptrdiff_t>(k)]);
            im[0] += taps_f_[k] * (x[2 * k + 1] + y[-2 * static_cast<std::ptrdiff_t>(k) + 1]);
        }
        re[0] += taps_f_[half] * x[2 * half];
        im[0] += taps_f_[half] * x[2 * half + 1];
        filtered_.emplace_back((re[0] + re[1]) + (re[2] + re[3]), (im[0] + im[1]) + (im[2] + im[3]));
    }
    history_.erase(history_.begin(), history_.end() - static_cast<std::ptrdiff_t>(t - 1));
    // 4. The AGC.
    agc_->process(filtered_);
    if (!started_ && agc_->noise_power_fs2()) started_ = true;
    // 5. Interpolate.
    upsampled_.clear();
    interpolator_->push(filtered_, upsampled_);
    // 6. Up to the pitch, the real part, the level ramped.
    const double target = level_target();
    out.reserve(out.size() + upsampled_.size());
    for (const Sample& z : upsampled_) {
        if (level_ < target) level_ = std::min(target, level_ + ramp_step_);
        else if (level_ > target) level_ = std::max(target, level_ - ramp_step_);
        const double y = static_cast<double>(z.real()) * out_phasor_.real() - static_cast<double>(z.imag()) * out_phasor_.imag();
        // The safety clip: whatever the AGC does, no sample passes kSafetyClipFs.
        const double v = level_ * y;
        if (std::abs(v) > kSafetyClipFs) ++clipped_;
        out.push_back(static_cast<float>(std::clamp(v, -kSafetyClipFs, kSafetyClipFs)));
        out_phasor_ *= out_step_;
        if (++out_since_normalized_ == kNormalizeEvery) {
            normalize(out_phasor_);
            out_since_normalized_ = 0;
        }
    }
}

namespace {

void check_gain(double gain_db) {
    if (!(gain_db >= AudioPassThrough::kMinGainDb && gain_db <= AudioPassThrough::kMaxGainDb))
        throw std::invalid_argument("the volume must be -40 to +20 dB re the recording's level, not " + std::to_string(gain_db) + " dB");
}

}  // namespace

AudioPassThrough::AudioPassThrough(int input_rate, int output_rate, double gain_db) : input_rate_(input_rate), output_rate_(output_rate) {
    if (input_rate < 8000 || output_rate < 8000)
        throw std::invalid_argument("listening needs input and output rates of at least 8000 samples/s");
    check_gain(gain_db);
    gain_ = db_to_amplitude(gain_db);
    ramp_step_ = 1.0 / (LiveListener::kRampS * output_rate);
    if (input_rate != output_rate) resampler_ = std::make_unique<RationalResampler>(input_rate, output_rate);
}

void AudioPassThrough::set_gain_db(double gain_db) {
    check_gain(gain_db);
    gain_ = db_to_amplitude(gain_db);
}

void AudioPassThrough::restart() {
    level_ = 0.0;
    if (resampler_) resampler_ = std::make_unique<RationalResampler>(input_rate_, output_rate_);
}

double AudioPassThrough::delay_s() const { return resampler_ ? resampler_->delay_s() : 0.0; }

void AudioPassThrough::push(std::span<const Sample> x, std::vector<float>& out) {
    std::span<const Sample> z = x;
    if (resampler_) {
        resampled_.clear();
        resampler_->push(x, resampled_);
        z = resampled_;
    }
    out.reserve(out.size() + z.size());
    for (const Sample& s : z) {
        // The level ramps linearly toward the gain, so that any change (a start, a restart, a new volume) takes at most kRampS.
        const double step = ramp_step_ * std::max(gain_, level_);
        if (level_ < gain_) level_ = std::min(gain_, level_ + step);
        else if (level_ > gain_) level_ = std::max(gain_, level_ - step);
        const double v = level_ * static_cast<double>(s.real());
        if (std::abs(v) > 1.0) ++clipped_;
        out.push_back(static_cast<float>(std::clamp(v, -1.0, 1.0)));
    }
}

}  // namespace kz4ap
