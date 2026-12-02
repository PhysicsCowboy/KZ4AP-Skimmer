// Listening to the selected signal live (design §3, C1): the I/Q stream's samples at one frequency, as a CW receiver's audio at
// the output device's rate. Mix the station to 0 Hz, decimate to a baseband rate, a CW filter, an AGC, interpolate to the output
// rate, mix up to the pitch and take the real part. docs/signal-processing.md, section 12 and A.15. The app's side
// (app/core/listen_feed.hpp) only buffers what this makes and hands it to the sound device or a file.
#pragma once

#include "kz4ap/resampler.hpp"
#include "kz4ap/types.hpp"

#include <algorithm>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace kz4ap {

struct CwAgcConfig {
    // Off: a fixed gain of fixed_gain_db, dB re unity (1 FS in, 1 FS out), and no delay (for measuring the filters).
    bool enabled = true;
    double fixed_gain_db = 0.0;
    // The envelope's peak the AGC holds, FS: the output tone's peak amplitude before the volume (-6.02 dBFS). Heuristic.
    double target_fs = 0.5;
    // The peak follows a rise of the envelope with this time constant, s. Heuristic: 1 ms is 0.6 cycle at 600 Hz, so an edge's
    // first few cycles are not cut, and the look-ahead covers 5 time constants (the peak 99.3% of a step's height by then: derived).
    double attack_s = 0.001;
    // The signal is delayed by this much behind the envelope the peak follows, s, so that the gain has fallen before a rising
    // edge reaches the output (standard look-ahead). Heuristic: 5 attack time constants.
    double lookahead_s = 0.005;
    // After the envelope falls below the peak, the peak is held this long, s, then decays. Heuristic: a word space (7 dits) at
    // 17 WPM, so the noise between characters and words of a station at 17 WPM or faster does not come up.
    double hang_s = 0.5;
    // The peak's decay after the hang, time constant, s: 17.4 dB/s (20 log10(e) / decay_s, derived). Heuristic.
    double decay_s = 0.5;
    // The gain's cap: at most the gain that puts the band's noise this far below the target, dB re the target. A signal weaker
    // than the noise plus this much is not brought up to the target; between transmissions the noise comes up to this level.
    // Heuristic (a receiver's AGC threshold).
    double noise_below_target_db = 20.0;
};

// A hang AGC with look-ahead over a complex baseband at `rate`, and a noise estimate for its cap. In order, for each sample x[n]:
//   e = |x[n]|;  if e > p: p += a (e - p), hang = H;  else if hang > 0: hang -= 1;  else p *= d;
//   g = min(target / p, cap);   out[n] = g x[n - D],
// a = 1 - exp(-1 / (attack_s rate)), d = exp(-1 / (decay_s rate)), H = hang_s rate, D = round(lookahead_s rate) samples.
// The cap: target 10^(-noise_below_target_db / 20) / sqrt(N), N the noise power estimate (FS^2): the 20th percentile of the
// mean power |x|^2 over blocks of kNoiseBlockS, over the last kNoiseWindowS, divided by that percentile's expected value for
// noise alone (chi-squared with 2 B_n kNoiseBlockS degrees of freedom, B_n the band's noise bandwidth, by the Wilson-Hilferty
// approximation), so that N is the noise's mean power. Never more than kMaxGainDb.
class CwAgc {
public:
    // Blocks of the noise estimate, s, and how many it keeps (3 s). Heuristics: 20 ms is shorter than a dit up to 60 WPM, so that
    // some blocks fall in the gaps of any keying; 3 s holds about a word at 15 WPM or more, and the 20th percentile then falls in
    // the gaps while a station keys with a duty cycle under 80% (quantile noise estimation, as speech enhancement uses it).
    static constexpr double kNoiseBlockS = 0.02;
    static constexpr double kNoiseWindowS = 3.0;
    static constexpr double kNoiseQuantile = 0.2;
    // The most gain, dB re unity: only digital silence needs it. Heuristic.
    static constexpr double kMaxGainDb = 100.0;

    // rate: samples/s of the baseband; noise_bandwidth_hz: its noise bandwidth, Hz (the CW filter's: rate x sum of its taps
    // squared). Throws std::invalid_argument for a configuration that does not fit (a non-positive time or target).
    CwAgc(const CwAgcConfig& config, double rate, double noise_bandwidth_hz);

    // In place: x[n] becomes g[n] x[n - D] (the look-ahead's first D outputs come from zeros).
    void process(std::span<Sample> x);
    // A new station (or pitch or width): the peak, the hang, the look-ahead and the noise estimate start over, the last for the
    // band's noise bandwidth, Hz; the gain is 0 until the new band's first noise block.
    void restart(double noise_bandwidth_hz);
    // The next `samples` are left out of the noise estimate (the filters' start, which reads low).
    void skip_noise(std::size_t samples) { skip_ = samples; }

    // The gain last applied, re unity.
    double gain() const { return gain_; }
    // The noise power estimate, FS^2 (none until the first kNoiseBlockS).
    std::optional<double> noise_power_fs2() const;
    // The look-ahead, s.
    double delay_s() const { return static_cast<double>(delay_.size()) / rate_; }
    // The quantile's expected value over the mean for noise alone, kNoiseQuantile, k degrees of freedom (Wilson-Hilferty).
    static double noise_quantile_ratio(double degrees_of_freedom);

private:
    void end_block();

    CwAgcConfig config_;
    double rate_;
    double attack_ = 0.0, decay_ = 0.0, below_ = 0.0, fixed_ = 1.0, max_gain_ = 0.0;
    std::uint64_t hang_samples_ = 0, hang_ = 0;
    double peak_ = 0.0;
    double gain_ = 1.0;
    std::vector<Sample> delay_;  // the look-ahead's ring
    std::size_t delay_at_ = 0;
    // The noise estimate: block powers, FS^2, the newest at ring_at_ - 1.
    std::size_t block_samples_ = 1;
    std::size_t in_block_ = 0;
    std::size_t skip_ = 0;
    double block_sum_ = 0.0;
    std::vector<double> blocks_;
    std::size_t blocks_kept_ = 0, ring_at_ = 0;
    double noise_bandwidth_hz_ = 0.0;
    double ratio_ = 1.0;  // noise_quantile_ratio for this band
    std::optional<double> noise_;
    std::vector<double> scratch_;
};

struct LiveListenConfig {
    int input_rate = 192000;  // the I/Q stream's rate, samples/s
    int output_rate = 48000;  // the device's rate, samples/s, at least 8000
    // The audio frequency the station's carrier is heard at, Hz, [kMinPitchHz, kMaxPitchHz].
    double pitch_hz = 600.0;
    // The CW filter's width at -6 dB re the passband, Hz, [kMinBandwidthHz, kMaxBandwidthHz]: listen_filter_taps at the baseband
    // rate, so its passband is |f| <= 0.3 x bandwidth_hz and its stopband |f| >= 0.7 x bandwidth_hz (at least 80 dB re the passband).
    // Default 200 Hz: the coordinator's ruling on the owner's "much narrower" (2026-11-28); rise time about 1 / B = 5 ms.
    double bandwidth_hz = 200.0;
    // The output's level, dB re the AGC's target, [kMinVolumeDb, 0].
    double volume_db = -10.0;
    CwAgcConfig agc;
};

// The listening chain. Each push takes the stream's next I/Q samples and appends the audio they complete, at output_rate, in FS:
//   1. mix: x[n] exp(-j 2 pi f_m n / input_rate), f_m = the station's offset + (C - pitch_hz), a phasor kept in double;
//   2. decimate to kBasebandRate (RationalResampler, its passband to kDecimatorPassHz, stopband from kBasebandRate / 2,
//      82 dB re the passband);
//   3. the CW filter, listen_filter_taps(bandwidth_hz, kBasebandRate), linear phase;
//   4. the AGC (CwAgc), with the filter's noise bandwidth;
//   5. interpolate to output_rate (RationalResampler, the same passband and stopband);
//   6. out[m] = v[m] Re(z[m] exp(j 2 pi C m / output_rate)), v the volume, ramped.
// C, the filter's center in the audio, is pitch_hz, or the stopband's half-width 0.7 x bandwidth_hz where that is higher, so that
// no part of the band passes 0 Hz and folds when the real part is taken (derived); the station is then still heard at pitch_hz,
// off the filter's center (as a receiver's passband shift). A complex tone of amplitude A FS at the station's frequency comes out,
// with the AGC off at 0 dB, as a real tone of amplitude A FS at pitch_hz.
// Not thread-safe: one thread pushes and tunes (the stream runner's reader thread, through ListenFeed).
class LiveListener {
public:
    static constexpr int kBasebandRate = 6000;  // samples/s; heuristic: holds the widest band (+/-700 Hz) with room for the decimator
    // The decimator's and interpolator's flat passband, Hz: above the widest stopband edge, 0.7 x kMaxBandwidthHz = 700 Hz, so the
    // CW filter alone shapes the band. Heuristic margin; the transition from it to kBasebandRate / 2 sets their taps (derived).
    static constexpr double kDecimatorPassHz = 800.0;
    static constexpr double kMinPitchHz = 200.0, kMaxPitchHz = 1500.0;
    // CW Skimmer offers 20 to 700 Hz. Below 100 Hz the linear-phase filter's delay passes 64 ms (its length goes as 1 / width);
    // above 1000 Hz the band no longer fits the decimator's passband. Heuristics.
    static constexpr double kMinBandwidthHz = 100.0, kMaxBandwidthHz = 1000.0;
    // The widest filter for a pitch is kMaxWidthPerPitch x pitch_hz: wider, C moves up by 0.7 x bandwidth_hz - pitch_hz and the
    // station would fall off the filter's flat passband (|f - C| <= 0.3 x bandwidth_hz), so it is refused (derived: 0.4 x bandwidth
    // <= pitch). It binds below a pitch of 400 Hz.
    static constexpr double kMaxWidthPerPitch = 2.5;
    // The widest filter for this pitch, Hz.
    static double max_bandwidth_hz(double pitch_hz) { return std::min(kMaxBandwidthHz, kMaxWidthPerPitch * pitch_hz); }
    static constexpr double kMinVolumeDb = -60.0;
    // A change of the output's level (volume, mute, a new station) is a linear ramp of its amplitude over at most this long, s, so
    // that it makes no click. Heuristic: 3 cycles at 600 Hz.
    static constexpr double kRampS = 0.005;
    // A drifting station's new frequency moves the mixer only when it is this far from the frequency tuned, Hz, so that the track's
    // estimate jittering does not wobble the pitch. Heuristic: under a 1% change of a 600 Hz pitch.
    static constexpr double kDriftDeadbandHz = 5.0;
    // The last stage clips every output sample to +/-kSafetyClipFs, FS, whatever the AGC does: a burst can never reach full scale.
    // 0.9 FS is +5.1 dB re the AGC's 0.5 FS target, above any level the AGC sets (its overshoot under 1 dB, tested), so it touches
    // nothing but a fault. Heuristic.
    static constexpr double kSafetyClipFs = 0.9;

    // Throws std::invalid_argument for a configuration outside the ranges above, or rates the resamplers cannot take.
    explicit LiveListener(const LiveListenConfig& config);

    // The station: its frequency, Hz from the stream's center, or none for silence (the chain keeps running, the output 0).
    // new_signal: another station: the output ramps to 0, then the filters and the AGC start afresh at the next push and the
    // output ramps up. Otherwise the same station drifting: the mixer moves, phase-continuous, beyond kDriftDeadbandHz.
    void tune(std::optional<double> offset_hz, bool new_signal);
    // A new pitch or width: applied as a new station is. Throws std::invalid_argument outside the ranges.
    void set_pitch_and_bandwidth(double pitch_hz, double bandwidth_hz);
    // Applied by a ramp; throws std::invalid_argument outside [kMinVolumeDb, 0].
    void set_volume_db(double volume_db);

    void push(std::span<const Sample> iq, std::vector<float>& out);

    // The chain's delay, s: output time t stands for the input's time t - delay_s() (each filter's group delay and the look-ahead).
    double delay_s() const;
    double filter_center_hz() const { return center_hz_; }
    const LiveListenConfig& config() const { return config_; }
    // The frequency the mixer is at, Hz from the stream's center, if any station is tuned.
    std::optional<double> tuned_hz() const { return tuned_; }
    // Whether the tuned band lies outside the band the stream holds (|f| + 0.7 x bandwidth_hz > input_rate / 2): silent then.
    bool out_of_band() const { return out_of_band_; }
    // The AGC's gain last applied, re unity, and its noise estimate, FS^2.
    double agc_gain() const { return agc_ ? agc_->gain() : 0.0; }
    // The output samples the safety clip has held at kSafetyClipFs so far.
    std::uint64_t clipped() const { return clipped_; }
    std::optional<double> noise_power_fs2() const { return agc_ ? agc_->noise_power_fs2() : std::nullopt; }

    // The CW filter's taps at kBasebandRate, and its noise bandwidth, Hz (kBasebandRate x the sum of the taps squared).
    static std::vector<double> cw_filter_taps(double bandwidth_hz);
    static double noise_bandwidth_hz(const std::vector<double>& taps);

private:
    void build();         // the filters and the AGC afresh, the mixer at tuned_
    void set_mixer();     // the mixer's step for tuned_ and center_hz_
    double level_target() const;

    LiveListenConfig config_;
    double center_hz_ = 0.0;
    std::optional<double> tuned_;
    bool out_of_band_ = false;
    // A new station, pitch or width waiting for the output's ramp to reach 0.
    bool restart_pending_ = false;
    std::optional<double> pending_hz_;
    bool pending_params_ = false;
    double pending_pitch_ = 0.0, pending_bandwidth_ = 0.0;
    bool silent_ = true;     // no station: the output ramps to 0, the chain runs on
    bool started_ = false;   // the noise estimate has its first block: the output may come up

    std::complex<double> phasor_{1.0, 0.0}, step_{1.0, 0.0};
    std::size_t since_normalized_ = 0;
    std::unique_ptr<RationalResampler> decimator_, interpolator_;
    std::vector<double> taps_;
    std::vector<float> taps_f_;  // the same, as the filter applies them
    std::vector<Sample> history_;  // the CW filter's input, its last taps - 1 samples kept between pushes
    std::unique_ptr<CwAgc> agc_;
    std::complex<double> out_phasor_{1.0, 0.0}, out_step_{1.0, 0.0};
    std::size_t out_since_normalized_ = 0;
    double level_ = 0.0;  // the output's amplitude factor now, ramped toward level_target()
    double ramp_step_ = 0.0;
    std::uint64_t clipped_ = 0;
    std::vector<Sample> mixed_, baseband_, filtered_, upsampled_;
};

// Listening to the receiver's audio itself (the plain decoder's "Receiver audio"): the stream of receiver audio, its analytic signal
// at kAudioEngineRate (kz4ap/audio_input.hpp), back to real audio at the output's rate at a gain re the recording's own level. Each
// push appends the audio its samples complete, in FS:
//   1. resample input_rate -> output_rate (RationalResampler, its defaults: the recording's resampler's; none when the rates are
//      equal);
//   2. out[m] = clip(v[m] Re(z[m]), +/-1 FS), v the gain 10^(gain_db / 20), ramped.
// Re of the analytic signal is the audio as recorded, at 48 kHz: the analytic filter's real taps w(t) sinc(t) are a pure delay (a
// unit impulse at its center, or a fractional delay), which AudioAnalytic takes out; the lower sideband's conjugate leaves it
// unchanged. At 0 dB a sample of a FS in the file plays at a FS. No AGC and no filter: what the receiver gave.
// Not thread-safe: one thread pushes (the stream runner's reader thread, through ListenFeed).
class AudioPassThrough {
public:
    // The gain's range, dB re the recording's level. Heuristic: 40 dB down for a recording near full scale, 20 dB up for one
    // recorded low (a line input at -40 dBFS); the clip at full scale (the device's) bounds the rest.
    static constexpr double kMinGainDb = -40.0, kMaxGainDb = 20.0;

    // Throws std::invalid_argument for rates below 8000 samples/s, rates the resampler cannot take or a gain outside the range.
    AudioPassThrough(int input_rate, int output_rate, double gain_db);

    // Applied by a ramp of LiveListener::kRampS; throws std::invalid_argument outside [kMinGainDb, kMaxGainDb].
    void set_gain_db(double gain_db);
    // The stream jumped (a rewind, a pause's end): the resampler starts from zeros and the output ramps up from 0, so that the jump
    // makes no click of its own.
    void restart();
    void push(std::span<const Sample> x, std::vector<float>& out);

    // The resampler's delay, s (0 without one).
    double delay_s() const;
    int input_rate() const { return input_rate_; }
    int output_rate() const { return output_rate_; }
    // Output samples clipped at full scale so far.
    std::uint64_t clipped() const { return clipped_; }

private:
    int input_rate_, output_rate_;
    double gain_ = 1.0;
    double level_ = 0.0;
    double ramp_step_ = 0.0;
    std::uint64_t clipped_ = 0;
    std::unique_ptr<RationalResampler> resampler_;
    std::vector<Sample> resampled_;
};

}  // namespace kz4ap
