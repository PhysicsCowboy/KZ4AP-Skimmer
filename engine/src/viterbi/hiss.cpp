#include "kz4ap/viterbi/hiss.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace kz4ap::viterbi {

namespace {

// Derived (hiss.hpp, stage 4): the correlation of the powers of one bin in two frames a hop of fft_size / 2 apart, the
// square of the periodic Hann window's amplitude correlation 1/6.
constexpr double kSuccessivePowerCorrelation = 1.0 / 36.0;

// Derived (hiss.hpp, stage 5): the equivalent noise bandwidth of one bin of the Hann window, in bins.
constexpr double kHannEnbwBins = 1.5;

// dB re 1 FS^2 (hiss.hpp, stage 1): a reading at or below this is an exact zero. SpectrumAnalyzer reads zero power as
// 10 log10(1e-20) = -200 dB re 1 FS^2; this is 0.01 dB above it.
constexpr double kZeroReadingDb = -199.99;

// The weights of the average stop changing, to the double's precision, once the step has been the pole's alpha for m
// frames with (1 - alpha)^(2 m) = exp(-2 m hop_s / tau) below 2^-53 = 1.1e-16, that is for 2 m hop_s / tau above this
// many nepers (e^-37 = 8.5e-17).
constexpr double kSettleNepers = 37.0;

// The receiver profile's least value, FS^2 per bin (ReceiverProfileConfig): its logarithmic update cannot climb from 0. 1e-30
// FS^2 (-300 dB re 1 FS^2) is far below any reading the analyzer makes from samples (its own guard is 1e-20 FS^2; derived).
constexpr double kProfileFloorFs2 = 1.0e-30;

// Stage 1c: a frame counts as key-down at a bin when its power exceeds this many times the bin's noise quantile S_n: 50 x the noise's
// 10% quantile is 5.27 x its mean, which noise alone exceeds with chance e^-5.27 = 0.0051 (derived), and a key-down at 0 dB S500
// (11.5 dB per bin) nearly always does. Heuristic: 50.
constexpr double kKeyDownRatio = 50.0;
// Stage 3: a bin whose key-down share h exceeds this is left out of R(k): 30 x noise's own 0.0051, which a noise bin reaches
// only with its S 4.4 dB low (e^(-5.27 x) = 0.15 at x = 0.36; derived), so that the noise bins left are not those whose S reads
// high; heuristic.
constexpr double kKeyedBin = 0.15;
constexpr std::size_t kMinUnkeyed = 3;  // heuristic
// Stage 1d: a bin's share of frames under its S, averaged over mismatch_s, is q on its noise; under this or over that it is
// mismatched (heuristics: a new steady carrier reads 0, a bin whose noise has gone 1).
constexpr double kMismatchLow = 0.02;
constexpr double kMismatchHigh = 0.8;
// Stage 1d: a station's bin is tonal, its power's 1 s moments M2 / M1^2 under kTonal (derived: 2 for noise, exponential; 1 for
// a steady tone; 1/h for a tone keyed down a share h of the frames; 1 + N^2/(T+N)^2 for a tone T over noise N). kTonal = 1.4
// between them: heuristic. A tonal bin and those its leakage reaches (kSkirt) are a station's: they never count toward a shape
// change, and are no neighbor's noise in R(k).
constexpr double kTonal = 1.4;
// Stage 1d: a pumped frame, the passband's noise as a whole under kPumped x its profile (an AGC's pumping by a strong station, a
// receiver muted in a QSK key-down), within bridge_s of a frame that was not, is learned into neither S nor S_n and left out of
// the shape test: a scale that comes and goes with keying, not a shape. kPumped = 1/4 (-6 dB re the profile): heuristic. The median of p / S_n over the passband's
// bins that are not tonal is divided by ln 2 / xi = 6.58 (its value on noise, derived) to give that gain.
constexpr double kPumped = 0.25;
// Stage 1d: the shortest run of adjacent mismatched bins that counts, 4 bins = 94 Hz (about the narrowest CW filter's width):
// heuristic.
constexpr int kRunBins = 4;
constexpr double kSkirt = 0.05;  // a lift of a twentieth of the noise: half the 0.1 that mismatches, a margin of 2 (heuristic)
// Stage 4: R(k) leaves out a tonal bin and those a tonal bin's leakage lifts by a quarter of their noise or more (1 dB: a bin
// lifted less reads its a / S_n at most 1 dB high): heuristic.
constexpr double kRegionLift = 0.25;
constexpr double kKeyedCap = 4.0;  // a keyed bin's level at most +6 dB re its key-up noise (profile_level): heuristic

bool positive_and_finite(double x) { return x > 0.0 && std::isfinite(x); }

// The series and the fraction of the incomplete gamma function stop at this relative size of their last term, or after
// this many terms. Near x = a the terms fall as exp(-n^2 / (2 a)), so a shape a needs about 8.6 sqrt(a) of them for 1e-16
// (derived): 81 at the steady state's shape of 89, 2 700 at 1e5.
constexpr double kSeriesEpsilon = 1.0e-16;
constexpr int kMaxTerms = 100000;

// ln of x^a e^-x / Gamma(a), the factor of the incomplete gamma function's series and fraction, for a > 0 and x > 0. Its
// three terms are each about a ln a in size, so it carries a rounding error of about 1e-16 a ln a (derived): 4e-14 at the
// steady state's shape of 89, 1e-10 at 1e5.
double log_gamma_factor(double a, double x) { return a * std::log(x) - x - std::lgamma(a); }

// P(a, x), the regularized lower incomplete gamma function, a > 0 and x >= 0: the probability that a Gamma variate of
// shape a and scale 1 is at most x. Below x = a + 1 by its power series,
//     P = x^a e^-x / Gamma(a) sum_(n >= 0) x^n / (a (a + 1) ... (a + n)),
// and above by Lentz's continued fraction for Q = 1 - P,
//     Q = x^a e^-x / Gamma(a) / (x + 1 - a - 1 (1 - a) / (x + 3 - a - 2 (2 - a) / (x + 5 - a - ...))),
// each converging fast in its own region (Press et al., Numerical Recipes, section 6.2).
double regularized_gamma_p(double a, double x) {
    if (!(x > 0.0)) return 0.0;
    const double factor = std::exp(log_gamma_factor(a, x));
    if (x < a + 1.0) {
        double term = 1.0 / a;
        double sum = term;
        for (int n = 1; n < kMaxTerms; ++n) {
            term *= x / (a + n);
            sum += term;
            if (term < sum * kSeriesEpsilon) break;
        }
        return factor * sum;
    }
    const double tiny = std::numeric_limits<double>::min() / kSeriesEpsilon;
    double b = x + 1.0 - a;
    double c = 1.0 / tiny;
    double d = 1.0 / b;
    double fraction = d;
    for (int i = 1; i < kMaxTerms; ++i) {
        const double numerator = -i * (i - a);
        b += 2.0;
        d = numerator * d + b;
        if (std::fabs(d) < tiny) d = tiny;
        c = b + numerator / c;
        if (std::fabs(c) < tiny) c = tiny;
        d = 1.0 / d;
        const double change = d * c;
        fraction *= change;
        if (std::fabs(change - 1.0) < kSeriesEpsilon) break;
    }
    return 1.0 - factor * fraction;
}

// The p-quantile of the Gamma distribution of shape a and scale 1, 0 < p < 1: the x with P(a, x) = p. Newton's method
// (the derivative is the density x^(a-1) e^-x / Gamma(a)) from the mean, inside a bracket that every evaluation
// narrows, with a bisection step wherever Newton's leaves it. The bracket starts at [0, a + 1], doubled upward until
// P(a, upper end) reaches p. It stops when a step is below 1e-13 of x; the answer is then good to 1e-12 relative or
// better (the plan asks 1e-6), limited by the incomplete gamma function's own accuracy.
double gamma_quantile(double a, double p) {
    double low = 0.0;
    double high = a + 1.0;
    while (regularized_gamma_p(a, high) < p) {
        low = high;
        high *= 2.0;
    }
    double x = std::clamp(a, low, high);
    if (!(x > 0.0)) x = 0.5 * (low + high);
    for (int iteration = 0; iteration < 200; ++iteration) {
        const double excess = regularized_gamma_p(a, x) - p;
        if (excess < 0.0)
            low = x;
        else
            high = x;
        const double density = std::exp(log_gamma_factor(a, x) - std::log(x));
        double next = x - excess / density;
        if (!(next > low && next < high)) next = 0.5 * (low + high);
        const bool done = std::fabs(next - x) <= 1.0e-13 * next;
        x = next;
        if (done) break;
    }
    return x;
}

}  // namespace

HissEstimator::HissEstimator(int sample_rate, int fft_size, const ViterbiConfig& config)
    : fft_size_(fft_size), half_bins_(0), fraction_(0.0), alpha_(0.0), enbw_hz_(0.0), settled_frames_(0) {
    if (sample_rate < 1) throw std::invalid_argument("hiss: sample_rate must be at least 1 (Hz)");
    if (fft_size < 2) throw std::invalid_argument("hiss: fft_size must be at least 2 (bins)");
    if (!(config.hiss_half_width_hz >= 0.0) || !std::isfinite(config.hiss_half_width_hz))
        throw std::invalid_argument("hiss: hiss_half_width_hz must be finite and not negative (Hz)");
    if (!(config.hiss_percentile > 0.0 && config.hiss_percentile < 100.0))
        throw std::invalid_argument("hiss: hiss_percentile must lie in (0, 100) (percent)");
    if (!positive_and_finite(config.hiss_average_s))
        throw std::invalid_argument("hiss: hiss_average_s must be positive and finite (s)");

    const double bin_hz = static_cast<double>(sample_rate) / fft_size;
    const double hop_s = static_cast<double>(fft_size / 2) / sample_rate;
    const double decay = hop_s / config.hiss_average_s;  // nepers per frame: 1 - alpha = exp(-decay)
    alpha_ = -std::expm1(-decay);
    // The neighborhood's half-width in bins, the floor of its Hz (the 1e-9 guards a quotient a rounding below a whole
    // number), at most the whole span.
    half_bins_ = static_cast<int>(
        std::min(std::floor(config.hiss_half_width_hz / bin_hz + 1.0e-9), static_cast<double>(fft_size)));
    fraction_ = config.hiss_percentile / 100.0;
    enbw_hz_ = kHannEnbwBins * bin_hz;
    // The frame from which the step is alpha for good, 1 / alpha rounded up, and the frames after it that the weights
    // need to settle; clamped well below the largest 64-bit integer for a time constant far beyond any recording.
    const double settle = std::ceil(1.0 / alpha_) + std::ceil(kSettleNepers / (2.0 * decay)) + 1.0;
    settled_frames_ = static_cast<std::int64_t>(std::min(settle, 4.0e18));
    average_.assign(static_cast<std::size_t>(fft_size), 0.0);
    sample_rate_ = sample_rate;
    band_first_ = 0;
    band_last_ = fft_size - 1;
}

void HissEstimator::set_band(double lo_hz, double hi_hz) {
    if (!std::isfinite(lo_hz) || !std::isfinite(hi_hz)) throw std::invalid_argument("hiss: the passband's edges must be finite (Hz)");
    const BinRange band = band_bins(lo_hz, hi_hz, sample_rate_, fft_size_);
    band_first_ = band.first;
    band_last_ = band.last;
}

void HissEstimator::advance(Weights& weights, double step) {
    const double keep = 1.0 - step;
    weights.sum_squares = keep * keep * weights.sum_squares + step * step;
    weights.sum_products = keep * keep * weights.sum_products + keep * step * weights.last_step;
    weights.last_step = step;
}

double HissEstimator::beta_of(const Weights& weights) const {
    const double variance = weights.sum_squares + 2.0 * kSuccessivePowerCorrelation * weights.sum_products;
    const double shape = 1.0 / variance;
    return gamma_quantile(shape, fraction_) / shape;
}

// |W(d - 1/2)|^2 / |W(1/2)|^2 for the Hann window (lift_of): at a half-integer offset sin^2 = 1.
static double hann_leak_ratio(int d) {
    const auto w = [](double x) { return 1.0 / (std::numbers::pi * std::numbers::pi * x * x * (1.0 - x * x) * (1.0 - x * x)); };
    return w(static_cast<double>(d) - 0.5) / w(0.5);
}

template <class Power>
double HissEstimator::lift_of(int k, const std::vector<int>& sources, const Power& power) const {
    // Stage 1d's reach: the most that any source bin j's power lifts bin k through the band spectrum's Hann window, as a share of
    // k's noise (S_n / xi). A tone delta bins off a bin's center puts |W(delta)|^2 = sin^2(pi delta) / (pi^2 delta^2 (1 - delta^2)^2)
    // of its power there (the Hann window's exact response, derived); with the tone half a bin from j toward k (the worst case), k
    // gets |W(d - 1/2)|^2 / |W(1/2)|^2 of j's power, d = |k - j|: 1 beside j, 0.040 at d = 2, 0.14 / (d - 1/2)^6 for large d.
    double most = 0.0;
    const double noise = profile_noise_[static_cast<std::size_t>(k)] / profile_xi_;
    for (const int j : sources) {
        if (j == k) continue;
        most = std::max(most, hann_leak_ratio(std::abs(k - j)) * power(j) / noise);
    }
    return most;
}

void HissEstimator::push(const SpectrumFrame& frame) {
    if (frame.power_db.size() != average_.size())
        throw std::invalid_argument("hiss: the frame must hold fft_size bins");
    // A frame of exact zeros in every bin is missing data, not a measurement (hiss.hpp, stage 2): it is not counted and
    // changes nothing.
    if (std::all_of(frame.power_db.begin(), frame.power_db.end(), [](float db) { return db <= kZeroReadingDb; }))
        return;
    ++frames_;
    const double step = std::max(alpha_, 1.0 / static_cast<double>(frames_));
    const bool linear = frame.power_fs2.size() == average_.size();
    for (std::size_t i = 0; i < average_.size(); ++i) {
        const double power = frame.power_db[i] <= kZeroReadingDb ? 0.0
                             : linear                            ? static_cast<double>(frame.power_fs2[i])
                                                                 : std::pow(10.0, frame.power_db[i] / 10.0);
        average_[i] += step * (power - average_[i]);
    }
    if (frames_ <= settled_frames_) {
        advance(weights_, step);
        beta_ = beta_of(weights_);
        if (profile_on_) rank_biases(weights_, rank_bias_);
    }
    if (!profile_on_) return;
    // The fast average for N0 (ReceiverProfileConfig::level_s), with its own weights and median bias.
    const double fast_step = std::max(fast_alpha_, 1.0 / static_cast<double>(frames_));
    for (int k = band_first_; k <= band_last_; ++k) {
        const auto i = static_cast<std::size_t>(k);
        const double power = frame.power_db[i] <= kZeroReadingDb ? 0.0
                             : linear                            ? static_cast<double>(frame.power_fs2[i])
                                                                 : std::pow(10.0, frame.power_db[i] / 10.0);
        average_fast_[i] += fast_step * (power - average_fast_[i]);
    }
    if (frames_ <= fast_settled_frames_) {
        advance(weights_fast_, fast_step);
        rank_biases(weights_fast_, rank_bias_fast_);
    }
    // The profile (ReceiverProfileConfig, stage 1), over the band's bins.
    const auto power_at = [&](int k) {
        const auto i = static_cast<std::size_t>(k);
        return frame.power_db[i] <= kZeroReadingDb ? 0.0 : linear ? static_cast<double>(frame.power_fs2[i]) : std::pow(10.0, frame.power_db[i] / 10.0);
    };
    const auto bins = static_cast<std::size_t>(band_last_ - band_first_ + 1);
    const double q = profile_config_.quantile;
    double card = 0.0;  // the card's own floor, FS^2 (stage 1b)
    if (profile_frames_ >= profile_start_frames_) {
        // Silence (stage 1b): a frame with the whole band near the card's floor, in the filter and out of it alike (the receiver
        // muted, transmitting, off). Its shape is no noise to learn: everything holds, through the frames within bridge_s after such
        // a frame too (a transmitter's sidetone keyed into the muted audio: its key-downs, one tone, are bridged by its key-ups), up
        // to hold_s in all.
        double band = 0.0, expected = 0.0, highest = 0.0;
        std::vector<double> noise;
        noise.reserve(bins);
        for (int k = band_first_; k <= band_last_; ++k) {
            const auto i = static_cast<std::size_t>(k);
            band += power_at(k);
            expected += profile_noise_[i];
            highest = std::max(highest, power_at(k));  // this frame's: a sidetone's key-up is silence at once
            noise.push_back(profile_noise_[i]);
        }
        expected /= profile_xi_;
        const auto rank = std::max<std::ptrdiff_t>(0, static_cast<std::ptrdiff_t>(std::ceil(0.1 * static_cast<double>(noise.size()))) - 1);
        std::nth_element(noise.begin(), noise.begin() + rank, noise.end());
        card = noise[static_cast<std::size_t>(rank)] / profile_xi_;  // the band's lowest noise: the card's own floor
        const bool silent = band < expected * silence_ratio_ && highest < card * silence_contrast_;
        since_silent_ = silent ? 0 : since_silent_ + 1;
        const bool holding = silent || (silent_frames_ > 0 && since_silent_ <= silence_bridge_frames_);
        silent_frames_ = holding ? silent_frames_ + 1 : 0;
        if (holding && silent_frames_ <= silence_hold_frames_) return;  // all held, S~ too
    }
    ++profile_frames_;
    for (int k = band_first_; k <= band_last_; ++k) {  // stage 1d's moments, over mismatch_s
        const auto i = static_cast<std::size_t>(k);
        const double p = power_at(k);
        moment1_[i] += profile_below_alpha_ * (p - moment1_[i]);
        moment2_[i] += profile_below_alpha_ * (p * p - moment2_[i]);
    }
    const auto n_frames = static_cast<double>(profile_frames_);
    const double hit_step = std::max(profile_hit_alpha_, 1.0 / n_frames);  // the key-down share's average (stage 1c)
    if (profile_frames_ <= profile_start_frames_) {
        // The (re)start: xi x the bin's mean so far, the frames kept, and at the last of them their own q-quantile.
        for (int k = band_first_; k <= band_last_; ++k) {
            const auto i = static_cast<std::size_t>(k);
            const double p = power_at(k);
            restart_mean_[i] += (p - restart_mean_[i]) / n_frames;
            profile_[i] = std::max(profile_xi_ * restart_mean_[i], kProfileFloorFs2);
            profile_noise_[i] = profile_[i];
            start_frames_.push_back(p);
            keyed_[i] += hit_step * ((p > kKeyDownRatio * profile_[i] ? 1.0 : 0.0) - keyed_[i]);
        }
        if (profile_frames_ == profile_start_frames_) {
            const std::size_t n = start_frames_.size() / bins;
            const auto rank = static_cast<std::size_t>(std::clamp(std::ceil(q * static_cast<double>(n) - 1e-9), 1.0, static_cast<double>(n))) - 1;
            std::vector<double> column(n);
            for (std::size_t b = 0; b < bins; ++b) {
                for (std::size_t f = 0; f < n; ++f) column[f] = start_frames_[f * bins + b];
                std::nth_element(column.begin(), column.begin() + static_cast<std::ptrdiff_t>(rank), column.end());
                profile_[static_cast<std::size_t>(band_first_) + b] = std::max(column[rank], kProfileFloorFs2);
                profile_noise_[static_cast<std::size_t>(band_first_) + b] = profile_[static_cast<std::size_t>(band_first_) + b];
            }
            start_frames_.clear();
            std::fill(below_.begin(), below_.end(), q);
        }
    } else {
        // The step falls as 1 / n from the (re)start until it reaches time_s's (Robbins-Monro's decreasing gain).
        const double eta = profile_eta_ * std::max(1.0, profile_steady_frames_ / n_frames);
        const double up = std::exp(eta * q);
        const double down = std::exp(-eta * (1.0 - q));
        // Stage 1d's tonal bins, from the moments over mismatch_s.
        for (int k = band_first_; k <= band_last_; ++k) {
            const auto i = static_cast<std::size_t>(k);
            const double m1 = moment1_[i], m2 = moment2_[i];
            tonal_[i] = m1 > 0.0 && m2 < kTonal * m1 * m1 ? 1 : 0;
        }
        // A pumped frame (stage 1d: an AGC pumped by a strong station, a receiver muted in a QSK key-down), within bridge_s of one
        // that was not, is a scale that comes and goes with keying: S and S_n hold through it and it is left out of the shape test.
        gains_.clear();
        for (int k = band_first_; k <= band_last_; ++k) {
            const auto i = static_cast<std::size_t>(k);
            if (!tonal_[i] && profile_noise_[i] > profile_xi_ * card * silence_contrast_) gains_.push_back(power_at(k) / profile_noise_[i]);
        }
        bool pumped = false;
        if (gains_.size() >= static_cast<std::size_t>(kMinUnkeyed)) {
            const auto mid = gains_.begin() + static_cast<std::ptrdiff_t>(gains_.size() / 2);
            std::nth_element(gains_.begin(), mid, gains_.end());
            pumped = *mid * profile_xi_ / std::log(2.0) < kPumped;
        }
        since_unpumped_ = pumped ? since_unpumped_ + 1 : 0;
        const bool learn = !pumped || since_unpumped_ > silence_bridge_frames_;
        for (int k = band_first_; k <= band_last_; ++k) {
            const auto i = static_cast<std::size_t>(k);
            const double p = power_at(k);
            double& s = profile_[i];
            const bool below = p < s;
            const bool key_down = p > kKeyDownRatio * profile_noise_[i];  // against the noise's own quantile
            keyed_[i] += hit_step * ((key_down ? 1.0 : 0.0) - keyed_[i]);
            if (!learn) continue;
            below_[i] += profile_below_alpha_ * ((below ? 1.0 : 0.0) - below_[i]);
            // Stage 1c: S_n, the same quantile of the key-up frames only (a frame over kKeyDownRatio x S is a station's key-down),
            // so that a keyed station's own bins keep their noise's quantile, not its mixture's, -ln(1 - q / f) / xi times it. A
            // station's bin by stage 1d that is not itself keyed (lifted by a tone's leakage in every frame: last frame's mark) holds
            // its S_n, so that no tone's leakage is learned as noise; a keyed one goes on learning from its key-ups.
            if (!key_down && !(station_[i] && keyed_[i] <= kKeyedBin)) {
                double& sn = profile_noise_[i];
                sn = std::max(p < sn ? sn * down : sn * up, kProfileFloorFs2);
            }
            s = std::max(below ? s * down : s * up, kProfileFloorFs2);
        }
        // A shape change (stage 1d): a new filter, a radio come on: bins persistently above or below their profile, stations'
        // bins (tonal ones and those their leakage reaches) left out, pumped frames not counted. Learned afresh.
        // Only runs of kRunBins or more adjacent bins mismatched the same way count: a filter's passband or edge, never one bin's
        // below-share wandering on noise alone (its 1 s average's standard deviation, sqrt(alpha q (1 - q) / (2 - alpha)), is 0.03).
        // A station: its tonal bins, and any bin that a tonal bin's leakage could lift by kSkirt x its noise or more (lift_of: the
        // Hann window's exact response, the tone at the worst offset); a lift of 0.1 x the noise already takes a bin's below-share
        // under kMismatchLow. Each tonal bin's power is its 1 s mean, the bin's noise its S_n / xi.
        tonal_bins_.clear();
        for (int k = band_first_; k <= band_last_; ++k)
            if (tonal_[static_cast<std::size_t>(k)]) tonal_bins_.push_back(k);
        const auto mean_of = [&](int j) { return moment1_[static_cast<std::size_t>(j)]; };
        for (int k = band_first_; k <= band_last_; ++k) {
            const auto i = static_cast<std::size_t>(k);
            lift_[i] = tonal_[i] ? std::numeric_limits<double>::infinity() : lift_of(k, tonal_bins_, mean_of);
            station_[i] = lift_[i] >= kSkirt ? 1 : 0;
        }
        int mismatched = 0, run = 0, run_sign = 0;
        for (int k = band_first_; k <= band_last_ + 1; ++k) {
            int sign = 0;
            if (k <= band_last_) {
                const auto i = static_cast<std::size_t>(k);
                sign = station_[i] ? 0 : below_[i] < kMismatchLow ? 1 : below_[i] > kMismatchHigh ? -1 : 0;
            }
            if (sign != 0 && sign == run_sign) {
                ++run;
                continue;
            }
            if (run >= kRunBins) mismatched += run;
            run = sign != 0 ? 1 : 0;
            run_sign = sign;
        }
        // The mismatch must hold for mismatch_s on end (a tone's onset: its bins turn tonal within 1.6 s, as its far leakage over a
        // deep filter's surroundings takes their below-share under kMismatchLow; heuristic).
        mismatched_frames_ = mismatched >= profile_config_.mismatch_bins ? mismatched_frames_ + 1 : 0;
        if (mismatched_frames_ > profile_mismatch_frames_) {
            profile_frames_ = 0;
            mismatched_frames_ = 0;
            ++restarts_;
            std::fill(restart_mean_.begin(), restart_mean_.end(), 0.0);
            std::fill(keyed_.begin(), keyed_.end(), 0.0);
        }
    }
    // Stage 2: S~(k), from S_n (stage 1c).
    const int w = profile_config_.smooth_bins;
    double window[64];
    for (int k = band_first_; k <= band_last_; ++k) {
        const int lo = std::max(band_first_, k - w), hi = std::min(band_last_, k + w);
        const int n = hi - lo + 1;
        std::copy(profile_noise_.begin() + lo, profile_noise_.begin() + hi + 1, window);
        std::nth_element(window, window + n / 2, window + n);
        profile_smooth_[static_cast<std::size_t>(k)] = window[n / 2];
    }
}

void HissEstimator::set_receiver_profile(const ReceiverProfileConfig& config) {
    if (!(config.quantile > 0.0 && config.quantile < 1.0)) throw std::invalid_argument("hiss: the profile's quantile must lie in (0, 1)");
    if (!positive_and_finite(config.time_s) || !positive_and_finite(config.region_hz) || !positive_and_finite(config.region_db) ||
        !positive_and_finite(config.level_s) || !positive_and_finite(config.silence_db) || !positive_and_finite(config.hold_s) ||
        !positive_and_finite(config.silence_contrast_db) || !positive_and_finite(config.mismatch_s) || config.mismatch_bins < 1 ||
        !positive_and_finite(config.bridge_s) || !(config.level_rank > 0.0 && config.level_rank < 1.0) ||
        !(config.own_factor > 0.0 && std::isfinite(config.own_factor)) || config.smooth_bins < 0 || config.smooth_bins > 31)
        throw std::invalid_argument("hiss: the profile needs a positive, finite time_s, level_s, region_hz and region_db and 0-31 smooth_bins");
    profile_on_ = true;
    profile_config_ = config;
    const double hop_s = static_cast<double>(fft_size_ / 2) / sample_rate_;
    profile_xi_ = -std::log1p(-config.quantile);
    profile_eta_ = hop_s / (config.time_s * profile_xi_ * std::exp(-profile_xi_));
    profile_steady_frames_ = config.time_s / hop_s;
    silence_ratio_ = std::pow(10.0, -config.silence_db / 10.0);
    silence_hold_frames_ = static_cast<std::int64_t>(std::ceil(config.hold_s / hop_s));
    silent_frames_ = 0;
    silence_contrast_ = std::pow(10.0, config.silence_contrast_db / 10.0);
    silence_bridge_frames_ = static_cast<std::int64_t>(std::ceil(config.bridge_s / hop_s));
    since_silent_ = 0;
    start_frames_.clear();
    profile_frames_ = 0;
    restarts_ = 0;
    profile_hit_alpha_ = hop_s / config.time_s;
    profile_below_alpha_ = -std::expm1(-hop_s / config.mismatch_s);
    profile_start_frames_ = static_cast<std::int64_t>(std::ceil(1.0 / alpha_));  // the running mean's frames (stage 2)
    profile_region_bins_ = static_cast<int>(std::floor(config.region_hz / (static_cast<double>(sample_rate_) / fft_size_) + 1.0e-9));
    profile_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    profile_smooth_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    profile_noise_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    restart_mean_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    keyed_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    below_.assign(static_cast<std::size_t>(fft_size_), config.quantile);
    moment1_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    moment2_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    tonal_.assign(static_cast<std::size_t>(fft_size_), 0);
    station_.assign(static_cast<std::size_t>(fft_size_), 0);
    lift_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    since_unpumped_ = 0;
    mismatched_frames_ = 0;
    profile_mismatch_frames_ = static_cast<int>(std::ceil(config.mismatch_s / hop_s));
    const double fast_decay = hop_s / config.level_s;
    fast_alpha_ = -std::expm1(-fast_decay);
    fast_settled_frames_ = static_cast<std::int64_t>(std::ceil(1.0 / fast_alpha_) + std::ceil(kSettleNepers / (2.0 * fast_decay)) + 1.0);
    average_fast_.assign(static_cast<std::size_t>(fft_size_), 0.0);
    weights_fast_ = Weights{};
    rank_bias_fast_.clear();
    frames_ = 0;
    weights_ = Weights{};
    beta_ = 1.0;
    rank_bias_.clear();
    std::fill(average_.begin(), average_.end(), 0.0);
}

double HissEstimator::profile_level(int index, std::vector<double>& scratch, bool fast) const {
    const std::vector<double>& average = fast ? average_fast_ : average_;
    if (index < band_first_ || index > band_last_) return 0.0;
    const double center = profile_smooth_[static_cast<std::size_t>(index)];
    if (!(center > kProfileFloorFs2)) return 0.0;
    const double span = std::pow(10.0, profile_config_.region_db / 10.0);
    const double lowest = center / span, highest = center * span;
    scratch.clear();
    const int lo = std::max(band_first_, index - profile_region_bins_), hi = std::min(band_last_, index + profile_region_bins_);
    // A keyed bin (a station's, its sidebands': stage 1c's share of key-down frames over kKeyedBin) or a station's by stage 1d (tonal,
    // or in a tone's main lobe or within its leakage's reach: its 10% quantile lifted with its mean, its a / S_n low) is no
    // neighbor's noise (k itself stays unless it is a station's by stage 1d), and if fewer than kMinUnkeyed bins are left (a strong station's sidebands over a
    // narrow filter), all stay.
    for (const bool unkeyed_only : {true, false}) {
        scratch.clear();
        for (int j = lo; j <= hi; ++j) {
            const double s = profile_noise_[static_cast<std::size_t>(j)];
            if (j != index && (s < lowest || s > highest)) continue;
            if (j == index && unkeyed_only && lift_[static_cast<std::size_t>(j)] >= kRegionLift) continue;
            if (j != index && unkeyed_only && (keyed_[static_cast<std::size_t>(j)] > kKeyedBin || lift_[static_cast<std::size_t>(j)] >= kRegionLift))
                continue;
            scratch.push_back(average[static_cast<std::size_t>(j)] / s);
        }
        if (scratch.size() >= kMinUnkeyed) break;
    }
    // The value of rank r = ceil(level_rank x count) from the smallest, over its bias on noise at p = r / (count + 1), where that
    // order statistic sits on average (stage 4; the bias table, rank_biases).
    const std::size_t count = scratch.size();
    const std::size_t rank = rank_of(count) - 1;
    std::nth_element(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(rank), scratch.end());
    const std::vector<double>& bias = fast ? rank_bias_fast_ : rank_bias_;
    const double level = center * scratch[rank] / (count < bias.size() ? bias[count] : 1.0);
    // A keyed bin's level is at most kKeyedCap x its key-up noise (S_n / xi): where a strong station's leakage fills the region (a
    // QSK sidetone 60 dB over the noise, its 90% dashes: +33 dB at the sidetone's bin before), its own key-ups still say what the
    // noise is. kKeyedCap = 4 (+6 dB): heuristic.
    const auto u = static_cast<std::size_t>(index);
    return keyed_[u] > kKeyedBin ? std::min(level, kKeyedCap * profile_noise_[u] / profile_xi_) : level;
}

std::size_t HissEstimator::rank_of(std::size_t count) const {
    return static_cast<std::size_t>(std::clamp(std::ceil(profile_config_.level_rank * static_cast<double>(count) - 1e-9), 1.0,
                                               static_cast<double>(count)));
}

void HissEstimator::rank_biases(const Weights& weights, std::vector<double>& out) const {
    // For each count n of R(k)'s bins: Q(K, r / (n + 1)) / K, K the average's Gamma shape (stage 4), r = rank_of(n).
    const double shape = 1.0 / (weights.sum_squares + 2.0 * kSuccessivePowerCorrelation * weights.sum_products);
    const auto top = static_cast<std::size_t>(2 * profile_region_bins_ + 1);
    out.assign(top + 1, 1.0);
    for (std::size_t n = 1; n <= top; ++n)
        out[n] = gamma_quantile(shape, static_cast<double>(rank_of(n)) / static_cast<double>(n + 1)) / shape;
}

double HissEstimator::fast_level_fs2(int index) const {
    if (!profile_on_ || frames_ == 0) return 0.0;
    std::vector<double> scratch;
    scratch.reserve(static_cast<std::size_t>(2 * profile_region_bins_ + 1));
    return profile_level(index, scratch, true);
}

double HissEstimator::percentile_level(int index) const {
    int first = std::max(band_first_, index - half_bins_);
    int last = std::min(band_last_, index + half_bins_);
    if (last < first) {
        // A channel outside the passband (set_band): the passband's own bins.
        first = band_first_;
        last = band_last_;
    }
    const int count = last - first + 1;
    // The rank from the smallest, ceil(fraction x count); the 1e-9 guards a product a rounding above a whole number.
    const int rank = std::clamp(static_cast<int>(std::ceil(fraction_ * count - 1.0e-9)), 1, count);
    std::vector<double> window(average_.begin() + first, average_.begin() + last + 1);
    std::nth_element(window.begin(), window.begin() + (rank - 1), window.end());
    const double percentile = window[static_cast<std::size_t>(rank - 1)];
    if (!(percentile > 0.0)) return 0.0;
    return percentile / beta_;
}

double HissEstimator::level_fs2(int index) const {
    if (index < 0 || index >= fft_size_) throw std::out_of_range("hiss: a frame bin must lie in [0, fft_size)");
    if (frames_ == 0) return 0.0;
    if (!profile_on_) return percentile_level(index);
    std::vector<double> scratch;
    scratch.reserve(static_cast<std::size_t>(2 * profile_region_bins_ + 1));
    return profile_level(index, scratch, false);
}

double HissEstimator::own_floor_fs2(int index) const {
    if (!profile_on_ || index < band_first_ || index > band_last_ || frames_ == 0) return 0.0;
    return own_floor_fs2(index, level_fs2(index));
}

double HissEstimator::own_floor_fs2(int index, double level) const {
    if (!profile_on_ || index < band_first_ || index > band_last_ || frames_ == 0) return 0.0;
    // Scaled with the noise now (rho = xi L / S~, 1 when the noise is as the profile has it), never up: a gain step down or a hold
    // through silence leaves no own floor over the new noise.
    const double center = profile_smooth_[static_cast<std::size_t>(index)];
    const double rho = center > kProfileFloorFs2 ? profile_xi_ * level / center : 1.0;
    return profile_config_.own_factor * profile_[static_cast<std::size_t>(index)] * std::min(1.0, rho);
}

void HissEstimator::levels_fs2(std::vector<double>& out) const {
    out.assign(static_cast<std::size_t>(fft_size_), 0.0);
    if (frames_ == 0) return;
    std::vector<double> scratch;
    scratch.reserve(static_cast<std::size_t>(2 * profile_region_bins_ + 1));
    for (int k = band_first_; k <= band_last_; ++k)
        out[static_cast<std::size_t>(k)] = profile_on_ ? profile_level(k, scratch, false) : percentile_level(k);
}

double HissEstimator::noise_density_fs2_per_hz(int center_bin) const {
    const int half = fft_size_ / 2;
    if (center_bin < -half || center_bin >= fft_size_ - half)
        throw std::out_of_range("hiss: center_bin must lie in [-fft_size / 2, fft_size / 2) (channelizer bins)");
    const int index = center_bin + half;  // the frame's bin: bin i is at (i - fft_size / 2) bins from 0 Hz
    if (frames_ == 0) return 0.0;
    if (profile_on_) {
        // A channel outside the band reads the band's nearest bin.
        return fast_level_fs2(std::clamp(index, band_first_, band_last_)) / enbw_hz_;
    }
    return percentile_level(index) / enbw_hz_;
}

double HissEstimator::bias(int frames) const {
    if (frames < 1) throw std::invalid_argument("hiss: bias needs at least 1 frame");
    Weights weights;
    const std::int64_t last = std::min<std::int64_t>(frames, settled_frames_);
    for (std::int64_t n = 1; n <= last; ++n) advance(weights, std::max(alpha_, 1.0 / static_cast<double>(n)));
    return beta_of(weights);
}

}  // namespace kz4ap::viterbi
