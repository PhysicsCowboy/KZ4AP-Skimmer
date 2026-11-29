// The new decoder's hiss estimator: N0, FS^2/Hz, the density of the noise around a channel, read from the spectrum frames
// the engine already makes (design notes, topic 3, item 3; plan section 2.8). It works at channel level, not inside a
// decoder: the engine feeds it every SpectrumFrame, in oracle mode too, where the signal detector does not run, and asks
// it for each channel's N0 before each block. It reimplements the detector's averaging rule and does not touch the
// detector. White noise of total power sigma^2 (FS^2 per complex sample) at the sample rate fs (Hz) has N0 = sigma^2 /
// fs, FS^2/Hz.
//
// A frame, then a query, meet these stages in order.
//
// 1. Reading to power. A SpectrumFrame holds fft_size bins, lowest frequency first, bin i at (i - fft_size / 2) x
//    sample_rate / fft_size Hz, each in dB re 1 FS^2 (a tone of amplitude A reads 20 log10 A). A reading P becomes the
//    power p = 10^(P / 10), FS^2 per bin. A reading at or below -199.99 dB re 1 FS^2 becomes p = 0, an exact zero: the
//    -200 dB re 1 FS^2 is derived from the analyzer's guard (SpectrumAnalyzer computes 10 log10(power + 1e-20), so a bin
//    of exactly zero power reads -200 dB re 1 FS^2), and the 0.01 dB margin above it is heuristic: it need only exceed
//    the float rounding of that reading and stay far below any recording's noise per bin (about -130 dB re 1 FS^2 for
//    16-bit samples at 2 048 bins); a power below 2.3e-23 FS^2 (-226 dB re 1 FS^2) reads within it. A frame made by hand
//    with -infinity converts to 0 as well.
//
// 2. Average, per bin. A frame that reads exact zeros in every bin (stage 1) is missing data, not a measurement, as the
//    bank decoder treats exact zeros (docs/signal-processing.md, A.8c: a receiver's output always carries noise, so
//    exact zeros are padding or a dead channel): it is not counted and changes nothing, so that the estimate after a
//    run of them is the one the frames after it alone give. The n-th frame counted (n = 1 for the first) moves every
//    bin's average toward its p by the step
//        a_n = max(alpha, 1 / n),    average += a_n (p - average),
//    with alpha = 1 - exp(-hop_s / tau) (derived), hop_s = (fft_size / 2) / sample_rate, s, the engine's hop, and
//    tau = hiss_average_s, s. This is the signal detector's rule (engine/src/signal_detector.cpp), a plain running mean
//    while 1 / n exceeds alpha and a one-pole average after: the first frame sets the average, and with the default
//    tau = 1 s (heuristic, the detector's value) and the engine's bins of 23.4375 Hz (hop_s = 21.333 ms at 48 kHz with
//    2 048 bins and at 192 kHz with 8 192), alpha = 0.021107, the mean runs through n = 47 and the pole takes over at
//    n = 48. The estimator keeps one average per bin of the span, FS^2.
//
// 3. The station's neighborhood and its percentile (placeholders, heuristic; design notes, topic 3, item 3). The
//    channelizer's signed bin c, in [-fft_size / 2, fft_size / 2), is bin c + fft_size / 2 of the frame. The neighborhood
//    is the bins within W = floor(hiss_half_width_hz x fft_size / sample_rate) bins of it, clipped at the span's edges:
//    W = 85 bins (+/-1 992 Hz, the floor of 2 000 / 23.4375) and 171 bins, fewer at an edge. Of the c_n bins left, the
//    one of rank r = ceil(hiss_percentile / 100 x c_n) from the smallest is taken, the 43rd of 171 (43 / 172 = 0.25, so
//    that on average the order statistic sits at the lower quartile of its bins' distribution). A bin that stations lift
//    above the rank costs nothing, but each that would have been under it moves the rank up the noise's own distribution:
//    with a quarter of the bins lifted the estimate reads about 2.6% high, with half 7.3% (design notes, derived for
//    independent bins; see "Known limitation").
//
// 4. The bias of the percentile (derived; the Gamma form is an approximation, ours, which the simulation in
//    hiss_test.cpp checks). On noise alone a bin's frame power is exponentially distributed (a bin of the Hann-windowed
//    transform of white noise is a complex Gaussian). Its average over frames, mean mu, has the relative variance
//        v = sum w_i^2 + 2 rho sum w_i w_(i+1),
//    w_i the weights of the average (sum w_i = 1) and rho the correlation of the powers of one bin in successive
//    frames: the window's overlap at the hop fft_size / 2 gives the amplitudes the correlation sum_m w[m] w[m + N / 2] /
//    sum w^2 = (N / 16) / (3 N / 8) = 1/6 for the periodic Hann window, exactly, and a pair of jointly Gaussian
//    complex amplitudes has the powers' correlation the square of theirs, rho = 1/36; frames two hops apart share no
//    samples. For the step a_n of stage 2 the sums follow, frame by frame, from A_0 = C_0 = 0 and a_0 = 0:
//        A_n = (1 - a_n)^2 A_(n-1) + a_n^2,
//        C_n = (1 - a_n)^2 C_(n-1) + (1 - a_n) a_n a_(n-1),
//        v_n = A_n + 2 rho C_n,        (A_1 = 1, C_1 = 0, v_1 = 1)
//    A_n being sum w_i^2 and C_n sum w_i w_(i+1) after n frames. The average is then taken as Gamma distributed with
//    mean mu and relative variance v_n, of shape k = 1 / v_n. The percentile of the bins therefore reads low, by
//        beta = Q(k, p) / k,
//    Q(k, p) the p-quantile of the Gamma distribution of shape k and scale 1, p = hiss_percentile / 100: after 1 frame
//    k = 1, an exponential, and beta = ln(4/3) = 0.2877; after 10, k = 9.52 and beta = 0.7667; after 47, k = 44.6 and
//    beta = 0.8953; in steady state A = alpha / (2 - alpha), C = (1 - alpha) alpha / (2 - alpha), k = 88.92 and beta =
//    0.92658. The estimate is divided by beta. Q comes from the regularized incomplete gamma function (a power series
//    below its argument k + 1, Lentz's continued fraction above), inverted by Newton's method inside a bisection
//    bracket that stops at a step of 1e-13 relative, so better than 1e-12 (tested against 13-digit values from a
//    different algorithm at 1e-10; the plan asks 1e-6). The approximation is checked by simulation on real analyzer
//    frames (hiss_test.cpp: 20 000 frames of white noise, every disjoint window of 171 bins): the 43rd smallest over the
//    mean bin exceeds beta by +0.96% at n = 1, +0.23% at 5, +0.03% at 10, -0.06% at 47 and -0.07% in steady state. The
//    plan asks 0.5% and meets it from n = 5 on; at n = 1 it does not, and the reason is not the arithmetic. beta is the
//    population quantile and the simulation the mean of an order statistic of 171 bins, which sits above it, by +0.34%
//    at n = 1 for independent bins (a numerical integral; 2 000 000 windows of independent exponentials gave +0.32%) and
//    within 0.1% from n = 2 on; and the Hann window's neighboring bins are correlated (4/9 in power between adjacent
//    bins, 1/36 two apart; derived), which adds about +0.6% at n = 1 (40 000 frames gave +0.93% in all: +0.85% at 2,
//    +0.48% at 3). That correlation also widens the percentile's spread: at n = 1 the relative standard deviation of an
//    estimate is 17.7% on real frames against 15.3% for independent bins (scratch; the design notes say about 40% more).
//
// 5. Per hertz. N0 = (the r-th smallest average / beta) / ENBW, with ENBW = 1.5 x sample_rate / fft_size Hz the
//    equivalent noise bandwidth of one bin of the Hann window (derived: fft_size x sum w^2 / (sum w)^2 = 1.5 bins; 35.156
//    Hz at the engine's bins; docs/signal-processing.md, section 4), the width over which the noise density N0 makes one
//    bin's power. N0 = 0 before any frame is counted, and when the selected average is exactly zero (every counted
//    frame read exact zeros in at least the rank's number of the neighborhood's bins): the decoder decodes nothing while
//    N0 = 0.
//
// Values. hiss_average_s = 1 s: heuristic (the detector's). hiss_half_width_hz = 2 000 Hz and hiss_percentile = 25%:
// placeholders, heuristic. The hop, fft_size / 2 samples: the engine's. alpha, the 1/36 and 1/6, ENBW, k and beta:
// derived. The exact zero: its -200 dB re 1 FS^2 derived, its 0.01 dB margin heuristic (stage 1); a frame of them
// missing data: derived (stage 2). Nothing here is measured; the tests measure how well it works.
//
// Accuracy on noise alone (hiss_test.cpp, MeasuresTheGeneratorsNoise: the generator's white noise, sigma = 0.02 FS, 8
// realizations pooled, 100 channels each spread over the band): the mean estimate is within 0.25% of sigma^2 / fs at every
// second from 1 s to 6 s at 48 kHz (2 048 bins) and at 192 kHz (8 192 bins), and the rms deviation of the estimates from
// it is 2.0% and 2.1% at 1 s and 1.3% to 1.5% from 2 s on. One realization's own spread is wider (over 40 other
// seeds the rms deviation at 1 s was 1.98% with a standard deviation of 0.34% at 48 kHz, and the mean of the 100
// channels had one of 0.48%), because the 100 neighborhoods overlap.
//
// Limits. The estimate is of white noise: a floor that is not flat across the neighborhood (a passband edge, a slope)
// reads at its lower quartile, not its mean, and the 1 / beta correction does not cover that. It is the average of the
// power: a short burst of interference lifts every bin for about tau. The rank r of c bins sits, on average, at the level
// r / (c + 1) of their distribution, which is the 25% that beta assumes only when c leaves 3 over a multiple of 4, as 171
// does; at the span's edge, where the neighborhood is clipped (22 / 87 = 25.3% at the edge's 86 bins, 23 / 90 = 25.6% at
// 89), and at other bin widths (185 bins at 44.1 kHz, 47 / 186 = 25.27%; 129 at 32 kHz, 33 / 130 = 25.38%) it does not;
// that moves the estimate by at most 0.19% in steady state (0.27% at n = 47) for 86 to 171 bins (scratch, 2026-10-20),
// and is not corrected. It is noisy in the
// first second or so: the relative standard deviation of one estimate (one window of 171 bins of real frames; scratch,
// 2026-10-20) is 17.7% after 1 frame, 6.7% after 5, 4.6% after 10 and 2.0% after 47, and the design leaves it to the
// decoder to decide how much to trust it then.
//
// Known limitation (measured). The percentile ignores stations only while they leave most of the neighborhood alone,
// and a strong station does not. A keyed carrier at +30 dB S500 with 5 ms edges (the generator's) stands more than 0.5 dB
// over the noise out to about +/-280 Hz in an 8 s average, 22 to 24 of the 171 bins and 13 to 15 of them more than 3 dB
// over the noise (scratch run, 15 and 25 WPM), so four such stations within +/-2 kHz lift more than half of the
// neighborhood and the
// estimate reads 7.2% high on average over 8 noise realizations (4.7% to 11.2%; the plan asks at most 5%). One station
// adds 0.6% to the estimate of the same noise alone, two 2.5% and four 8.3% (hiss_test.cpp, ToleratesNeighbors and
// NeighborsLiftTheEstimateByWhatTheirSkirtsOccupy). In scratch runs of one realization the excess grew with the level
// (+2%, +6%, +9%, +13% at +10, +20, +30, +40 dB S500) and was smaller, 4% to 5%, when the four stations sat close together
// or near the window's edges, where their skirts fall outside it. The excess depends on the density of stations, the
// share of the neighborhood's bins their sidebands lift, not on the neighborhood's width (owner, 2026-10-20), and the
// rank is the lever: in scratch runs (12 realizations, mean excess of four stations at +30 dB S500) the 10th percentile
// read 5.7% high where the 25th read 8.3%, both at +/-2 kHz. Runs that widened the neighborhood kept the same four
// stations, so they lowered the density (3.8% at +/-3 kHz and 2.8% at +/-4 kHz at the 25th percentile, 2.5% at the
// 10th and +/-3 kHz): they do not show that width helps in a band as full at every width. The design notes give the
// scatter of the 25th percentile as +/-2.2%, +/-1.6%, +/-1.1% and +/-0.7% over +/-0.5, 1, 2 and 5 kHz. The range and
// the rank are placeholders to be set by measurement on real recordings (design notes, topic 3, item 3).
#pragma once

#include "kz4ap/spectrum.hpp"
#include "kz4ap/viterbi/config.hpp"

#include <cstdint>
#include <vector>

namespace kz4ap::viterbi {

// Receiver audio's noise floor (HissEstimator::set_receiver_profile; docs/signal-processing.md, section 6 and A.8d). A
// receiver's audio holds its noise only within its own filter, shaped by it, and its AGC moves that noise's level with the
// stations': the percentile across +/-2 kHz above then reads the near-silence outside a CW filter, tens of dB low. So, per
// bin k of the band (in order, each frame that is not all exact zeros):
//   1. The profile S(k), FS^2: a recursive estimate of the q-quantile over time of the bin's frame power p (stochastic
//      approximation, as in quantile-based noise estimation: Stahl, Fischer and Bippus, ICASSP 2000), on ln S:
//      ln S += eta (q - [p < S]), eta = hop_s / (time_s xi e^-xi), xi = -ln(1 - q) (derived: about the exponential's
//      q-quantile the update relaxes by eta xi e^-xi a frame, so time_s is its time constant). For the first
//      ceil(1 / alpha) = 48 frames (1.02 s) it is xi x the bin's running mean (derived: an exponential's q-quantile is xi x its
//      mean), and at the 48th the empirical q-quantile of those frames (the ceil(q n)-th smallest, the 5th of 48), so that a
//      steady tone present from the start is its own power at once; from then on frame n's step is eta x max(1, (time_s / hop_s) / n), falling as 1 / n to eta (the decreasing
//      gain of Robbins and Monro's stochastic approximation, 1951), so that the profile settles in seconds and then remembers
//      time_s. It falls fast (eta (1 - q) nepers a frame while the power stays below it) and rises slowly (eta q), so a
//      station's bin keeps the noise of its key-ups.
//      1b. Silence (the receiver muted, transmitting, off): a frame whose band power is silence_db under the profile's noise and
//      in which no bin stands silence_contrast_db over the card's floor (the band's lowest noise) holds everything, as do the
//      frames within bridge_s after one (a sidetone keyed into muted audio), up to hold_s.
//      1c. S_n(k): the same quantile over the bin's key-up frames only (a frame over kKeyDownRatio x S_n is a key-down), which
//      stages 2-4 read in place of S, so that a keyed station's own bins keep their noise's quantile; h(k), the share of such
//      frames, leaves keyed bins out of R(k).
//      1d. A shape change (a new filter, a radio come on): when mismatch_bins bins, in runs of 4 or more adjacent bins, have had
//      their share of frames under S (over mismatch_s) under 0.02, or over 0.8, for mismatch_s on end, the profile starts afresh
//      (the 48-frame start, the 1/n steps). A station's bins (tonal ones, their power's moments M2 / M1^2 under 1.4, and those
//      their Hann leakage lifts by a twentieth of the noise or more) never count, and are no neighbor's noise in R(k) when
//      lifted by a quarter or more (a keyed bin's level at most +6 dB re its key-up noise); a pumped frame (the passband's noise as a whole under -6 dB re its profile: an AGC's
//      pumping, QSK's muting) within bridge_s of one that was not is learned into neither S, S_n nor the shares.
//      docs/signal-processing.md, A.8d, has the derivations and measurements.
//   2. Its value at a channel, S~(k): the median of S_n over k +/- smooth_bins (clipped to the band), which a carrier's own
//      bin or two do not move.
//   3. The neighbors that share k's place in the receiver's filter, R(k): the band's bins within region_hz of k whose S(j)
//      lies within region_db of S~(k) either way (k itself always).
//   4. The level now: the median over R(k) of a(j) / S(j), a(j) the bin's average power (stage 2 below: one-pole of
//      hiss_average_s), divided by its bias on noise beta_50 (stage 4's beta at p = 0.5, the Gamma median; derived), times
//      S~(k): L(k), FS^2 per bin, the noise in the filter around k now, carried to k through the profile's shape. A
//      station and its keying's sidebands lift only their own few bins; the AGC, common to the whole filter, moves all of
//      R(k) at once, and L(k) with it. The detector reads L(k) with the 1 s average; N0 = L_f(k) / ENBW (stage 5) reads it
//      with an average of level_s (64 ms, 3 hops), so that within a key-down, where an AGC lowers the noise with the
//      signal, the decoder's noise is lowered as the signal is, and rises again with the noise in the gaps.
// Values: q, time_s, smooth_bins, region_hz, region_db, level_s, silence_db, hold_s and own_factor heuristics; the forms
// derived or standard as stated.
struct ReceiverProfileConfig {
    double quantile = 0.10;     // q
    double time_s = 10.0;       // s
    int smooth_bins = 2;        // bins either side (23.4 Hz each at the engine's 48 kHz)
    double region_hz = 500.0;   // Hz
    double region_db = 10.0;    // dB re S~(k)
    double level_s = 0.064;     // s: the time constant of the average a(j) that N0's level (stage 4) reads
    double level_rank = 0.50;   // the rank of a(j) / S(j) over R(k) that the level reads, as a fraction of R(k)'s bins (stage 4)
    double silence_db = 10.0;   // dB re the profile's noise over the band: silence below it (stage 1b)
    double silence_contrast_db = 10.0;  // dB re the band's lowest noise: in silence no bin's average stands over it (stage 1b)
    double hold_s = 120.0;      // s: the longest silence the profile holds through (stage 1b)
    double bridge_s = 0.5;      // s: frames this soon after a silent or unpumped one are held too (stages 1b, 1d)
    double mismatch_s = 1.0;    // s: the time constant of each bin's share under S and moments, and the mismatch's hold (stage 1d)
    int mismatch_bins = 4;      // bins: mismatched bins that make the profile start afresh (stage 1d)
    double own_factor = 0.5;    // c: the detector's own floor c S(k) (own_floor_fs2)
};

class HissEstimator {
public:
    // sample_rate, Hz, and fft_size, bins, are those of the spectrum frames (SpectrumAnalyzer(sample_rate, fft_size,
    // fft_size / 2): the hop is half the transform); the configuration's hiss_half_width_hz, hiss_percentile and
    // hiss_average_s are read. Throws std::invalid_argument for a sample_rate below 1, an fft_size below 2, a
    // hiss_half_width_hz that is negative or not finite, a hiss_percentile outside (0, 100), and a hiss_average_s that is
    // not positive and finite.
    HissEstimator(int sample_rate, int fft_size, const ViterbiConfig& config);

    // Adds one frame to the averages (stages 1 and 2) and updates the bias; a frame of exact zeros in every bin is not
    // counted and changes nothing. Throws std::invalid_argument, changing nothing, if the frame does not hold fft_size
    // bins.
    void push(const SpectrumFrame& frame);

    // N0, FS^2/Hz, around the channel whose center is the channelizer's signed bin center_bin (Channelizer::hz_to_bin,
    // in [-fft_size / 2, fft_size / 2)): stages 3 to 5. 0 before any frame, and on exact zeros. Throws std::out_of_range
    // for a center_bin outside that range.
    double noise_density_fs2_per_hz(int center_bin) const;

    // A receiver's passband, Hz from the span's center (EngineConfig::passband_lo_hz, passband_hi_hz): from now on stage 3's
    // neighborhood is also clipped to the bins whose centers lie within [lo_hz, hi_hz] (band_bins), so that the near-silence
    // outside a receiver's filter does not pull the percentile down; a channel whose neighborhood lies wholly outside it reads
    // the passband's bins. hi_hz <= lo_hz: the whole span again (the default). Throws std::invalid_argument for an edge that
    // is not finite.
    void set_band(double lo_hz, double hi_hz);

    // beta after `frames` frames (stage 4): the factor by which the percentile reads low on noise alone, 0.2877 after 1
    // frame (the exponential's ln(4/3)) and 0.92658 in steady state at the defaults. The recursion runs up to the frame
    // where it has reached its fixed point (to the double's precision) and stops there, so the cost is bounded for any
    // `frames`. Throws std::invalid_argument for frames below 1.
    double bias(int frames) const;

    // Receiver audio (ReceiverProfileConfig above): from now on N0 comes from the profile and the neighbors in the receiver's
    // filter, within the band set_band gave (the whole span if none). Throws std::invalid_argument for a quantile outside
    // (0, 1), a time_s or region_hz not positive and finite, a negative smooth_bins or a region_db not positive.
    void set_receiver_profile(const ReceiverProfileConfig& config);
    bool receiver_profile() const { return profile_on_; }
    // The noise power per bin at frame bin `index` (0 ... fft_size - 1) now, FS^2: with a receiver profile its L(k) (0 for
    // a bin outside the band), else the percentile's (stages 3 to 4) power. 0 before any frame.
    double level_fs2(int index) const;
    // The level that N0 reads (with a receiver profile): stage 4's with a(j) the one-pole average of time constant level_s instead
    // of hiss_average_s, and its own bias beta_50, so that N0 follows an AGC within its own time constant. 0 without a profile.
    double fast_level_fs2(int index) const;
    // Every bin's level_fs2 at once (cheaper than one call a bin), into `out` (fft_size values).
    void levels_fs2(std::vector<double>& out) const;
    // With a receiver profile: the bin's own floor c S(k), FS^2 (c = own_factor, 0.5). A steady tone (a sound card's or a
    // receiver's own) has S at its own power, so it stands 1 / c = 3 dB over this floor, under the detector's 7 dB, and opens
    // no track: at once if present from the start (stage 1's start quantile); one that starts later once S has risen from the
    // noise's q-quantile to 0.40 of the tone (1/(c 10^0.7)), ln(0.40 p / S) / (eta q) frames, about 56 s for a tone 20 dB over the
    // noise (derived). A bin keyed by a station keeps its key-ups' noise in S, xi' = -ln(1 - q / f) times the noise's mean for a
    // key-up share f, so c S stays under the noise level L while f >= 0.12 (0.5 xi' < 1; derived): the detector's floor, the
    // larger of L and c S, is then L, and keyed stations lose nothing. 0 without a profile or outside the band.
    double own_floor_fs2(int index) const;
    // The same, given the bin's level_fs2 (computed once for both by the engine).
    double own_floor_fs2(int index, double level) const;
    // Shape changes the profile has started afresh for (stage 1d).
    std::int64_t profile_restarts() const { return restarts_; }
    // The band's first and last frame bin (set_band).
    int band_first() const { return band_first_; }
    int band_last() const { return band_last_; }

private:
    // The sums of stage 4 after some frames: A (the sum of the weights' squares), C (the sum of products of successive
    // weights) and the latest step.
    struct Weights {
        double sum_squares = 0.0;
        double sum_products = 0.0;
        double last_step = 0.0;
    };

    static void advance(Weights& weights, double step);
    double beta_of(const Weights& weights) const;

    int fft_size_;
    int sample_rate_ = 0;
    int band_first_ = 0;                  // the passband's bins (set_band), first and last; else the whole span
    int band_last_ = 0;
    int half_bins_;                      // W: the neighborhood's half-width, bins
    double fraction_;                     // hiss_percentile / 100
    double alpha_;                        // the pole's step per frame
    double enbw_hz_;                      // one bin's equivalent noise bandwidth, Hz
    std::int64_t settled_frames_;         // from this frame on the weights no longer change (to the double's precision)
    std::int64_t frames_ = 0;             // frames pushed
    Weights weights_;                     // after frames_ frames, or after settled_frames_ once past it
    double beta_ = 1.0;                   // beta for weights_
    std::vector<double> average_;         // FS^2: the average of each bin's power
    // The receiver profile (set_receiver_profile).
    bool profile_on_ = false;
    ReceiverProfileConfig profile_config_;
    double profile_xi_ = 0.0;                // -ln(1 - q)
    double profile_eta_ = 0.0;               // nepers per frame, from time_s / hop_s frames on
    double profile_steady_frames_ = 1.0;     // time_s / hop_s
    std::int64_t profile_start_frames_ = 0;  // frames of the running-mean start
    std::vector<double> start_frames_;       // their powers, the band's bins frame after frame
    std::int64_t profile_frames_ = 0;        // frames since the profile's (re)start
    std::int64_t restarts_ = 0;              // shape changes so far (stage 1d)
    double profile_hit_alpha_ = 0.0;         // the key-down share's step, hop / time_s
    double profile_below_alpha_ = 0.0;       // the share under S's step, 1 - e^(-hop / mismatch_s)
    double silence_contrast_ = 10.0;         // 10^(silence_contrast_db / 10)
    std::int64_t silence_bridge_frames_ = 0; // bridge_s in frames
    std::int64_t since_silent_ = 0;          // frames since the last silent one
    std::vector<double> profile_noise_;      // S_n(k), FS^2: the profile as the noise's (stage 1c)
    std::vector<double> restart_mean_;       // each bin's mean since the (re)start, FS^2
    std::vector<double> keyed_;              // each bin's key-down share h (stage 1c)
    std::vector<double> below_;              // each bin's share of frames under S (stage 1d)
    std::vector<double> moment1_, moment2_;  // each bin's power's first and second moments over mismatch_s (stage 1d), FS^2, FS^4
    std::vector<unsigned char> tonal_;       // a tonal bin (stage 1d)
    std::vector<unsigned char> station_;     // a station's bin: tonal, or in its main lobe or skirt (stage 1d)
    std::vector<int> tonal_bins_;            // scratch: the tonal bins' indices (stage 1d)
    std::vector<double> lift_;               // each bin's most lift by a tonal bin's leakage, a share of its noise (stage 1d)
    template <class Power>
    double lift_of(int k, const std::vector<int>& sources, const Power& power) const;
    std::vector<double> gains_;              // scratch: the passband's p / S_n (stage 1d)
    int since_unpumped_ = 0;                 // frames since one not pumped (stage 1d)
    int mismatched_frames_ = 0;              // frames the shape test has failed on end (stage 1d)
    int profile_mismatch_frames_ = 0;        // mismatch_s in frames
    double silence_ratio_ = 0.1;             // 10^(-silence_db / 10)
    std::int64_t silence_hold_frames_ = 0;   // hold_s in frames
    std::int64_t silent_frames_ = 0;         // frames of silence so far
    std::vector<double> rank_bias_;          // stage 4's bias of R(k)'s rank, by R(k)'s count, for weights_
    int profile_region_bins_ = 0;
    std::vector<double> profile_;            // S(k), FS^2
    std::vector<double> profile_smooth_;     // S~(k), FS^2, refreshed by each push
    double percentile_level(int index) const;
    double profile_level(int index, std::vector<double>& scratch, bool fast) const;
    std::size_t rank_of(std::size_t count) const;
    void rank_biases(const Weights& weights, std::vector<double>& out) const;
    // The fast average for N0 (ReceiverProfileConfig::level_s).
    double fast_alpha_ = 0.0;
    std::int64_t fast_settled_frames_ = 0;
    std::vector<double> average_fast_;
    Weights weights_fast_;
    std::vector<double> rank_bias_fast_;     // the same for the fast average
};

}  // namespace kz4ap::viterbi
