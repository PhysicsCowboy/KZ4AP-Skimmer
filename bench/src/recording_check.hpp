// The offline check of one recording (rec-check-1; the owner's ruling of 2026-12-09, docs/backlog.md, "check recordings
// offline, not in the app"): every recording is checked once, before any result relies on it, for
//   1. repeats: stretches whose samples equal those a fixed lag earlier times one complex factor (a splice of stale data);
//   2. cheap faults: clipped codes, runs of exact zeros, frozen runs (the same (I, Q) repeated);
//   3. lost samples: the FT8 15 s slot grid, where FT8 lies in the span, read as a timeline of the file's time error;
//   4. the app's run report beside it, as a hint only.
// It ports the scratch audit of 2026-12-09 (build/rec-audit-1: audit.cpp and the Python analysis ft8an.py, ft8fine.py,
// period.py) to the bench. Every threshold names its provenance (derived, measured or heuristic) where it is defined, in
// recording_check.cpp; docs/developing.md, "kz4ap-recording-check", describes the tool and its output.
//
// Units: samples are 16-bit codes (full scale 32768 codes = 1 FS); times are s in the file (s from its first sample) unless
// named UTC; powers are FS^2 per FFT bin; band levels are dB re 1 FS^2 per bin; contrasts are differences of band levels, so
// dB re the lower of the two levels compared, named at each.
#pragma once

#include "kz4ap/wav_reader.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <istream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <initializer_list>
#include <utility>
#include <vector>

namespace kz4ap::reccheck {

// Raised when the method changes in a way that can change a verdict or a number in the register
// (docs/plans/data/recording-register.csv, column checked_by). 2: dropouts and clipping in the verdict, steps measured
// between their neighbors, the fold-period rule checked against the timeline, the coarse timeline unwrapped slot to slot.
// 3: a zero or frozen run is a dropout only where chance is an unlikely explanation.
// 4: close changes as one span with its parts, changes marked uncertain, the fold period checked in size, a run ending the
// file a truncation.
inline constexpr const char* kToolVersion = "4";

// A read-only view of the codes: sample k's I at p[stride k], its Q at p[stride k + 1] (0 for a mono file).
struct CodeView {
    const std::int16_t* p = nullptr;
    int stride = 2;
    bool has_q = true;
    std::uint64_t n = 0;
    int i(std::uint64_t k) const { return p[static_cast<std::size_t>(stride) * k]; }
    int q(std::uint64_t k) const { return has_q ? p[static_cast<std::size_t>(stride) * k + 1] : 0; }
};

// A recording's 16-bit codes: the WAV file's data chunk mapped into memory read-only (read_codes; the operating system
// pages it in and out as needed, so a long file costs no private memory), or owned in iq, interleaved I, Q (tests,
// injected copies, or a file that cannot be mapped). A mono file's Q is 0.
struct Codes {
    std::vector<std::int16_t> iq;  // owned codes, used when nothing is mapped
    double rate_hz = 0.0;          // complex samples/s
    int channels = 2;
    std::shared_ptr<const void> mapping;   // keeps the file mapped
    const std::int16_t* mapped = nullptr;  // the data chunk: `channels` codes a sample
    std::uint64_t mapped_samples = 0;

    CodeView view() const {
        if (mapped) return {mapped, channels, channels == 2, mapped_samples};
        return {iq.data(), 2, true, iq.size() / 2};
    }
    std::uint64_t samples() const { return mapped ? mapped_samples : iq.size() / 2; }
    int i(std::uint64_t k) const { return view().i(k); }
    int q(std::uint64_t k) const { return view().q(k); }
    // Copies mapped codes into iq (interleaved, Q = 0 for mono) and unmaps the file, so they can be changed.
    void own();
};

// Maps a 16-bit PCM WAV file, stereo (I, Q) or mono, after checking its format with the engine's readers
// (kz4ap/wav_reader.hpp); a file whose data chunk cannot be mapped is read into iq instead (the same codes). Throws
// std::runtime_error for any other sample format: the thresholds below are in 16-bit codes.
Codes read_codes(const std::filesystem::path& path, WavRecordingInfo* info = nullptr);
// The same, always read through the engine's readers into iq (the reference the mapping is tested against).
Codes read_codes_copied(const std::filesystem::path& path, WavRecordingInfo* info = nullptr);

// ---- 2. Cheap checks
struct CodeRun {
    std::uint64_t start = 0;   // first sample
    std::uint64_t length = 0;  // samples
    // The run's chance: p, the share of samples equal (I and Q both) to a predecessor that holds the run's value v, about
    // 1 s either side, the run and the runs judged dropouts left out (two passes, cheap_checks); and E = N p^(L - 1),
    // which bounds the number of runs of at least L samples expected by chance in the file's N samples. For a first-order
    // Markov chain that number is N P(v) (1 - p) p^(L - 1) (a run starts where the chain enters v, at a rate P(v) (1 - p),
    // and lasts L samples with probability p^(L - 1)); for independent samples p = P(v), giving N (1 - p) p^L. E drops
    // the factor P(v) (1 - p) <= 1/4, which needs no estimate of P(v) and errs toward calling a run chance.
    double p_equal = 0.0;
    double chance_expected = 0.0;
    bool ends_file = false;  // the run reaches the file's last sample: a truncation, not a dropout
};

struct CheapChecks {
    std::uint64_t clipped_i = 0, clipped_q = 0;  // codes at full scale, +32767 or -32768
    int max_abs_code = 0;
    std::uint64_t zero_samples = 0;              // samples with I = Q = 0
    std::vector<CodeRun> zero_runs;              // runs of I = Q = 0 of at least kMinRun samples
    std::vector<CodeRun> frozen_runs;            // runs of one (I, Q) other than (0, 0), at least kMinRun samples
    std::uint64_t zero_run_samples = 0, frozen_run_samples = 0;
    double q_eff_codes = 1.0;                    // the effective quantization step, codes (effective_step)
    std::uint64_t samples = 0;                   // the file's samples
    int channels = 2;
    // Clipped codes over all codes (I and Q of a stereo file, I of a mono one).
    double clipped_share() const {
        const double all = static_cast<double>(samples) * channels;
        return all > 0 ? static_cast<double>(clipped_i + clipped_q) / all : 0.0;
    }
};

inline constexpr std::uint64_t kMinRun = 16;  // samples; heuristic (the audit's), 83 us at 192 kHz
// Zero and frozen runs that start in the file's first kStartupS are start-up, not dropouts (heuristic: the owner's K3 file
// has 25 ms of zeros and short frozen runs there).
inline constexpr double kStartupS = 0.1;
// Clipping enters the verdict above this share of codes (heuristic: 10 ppm, about 4 clipped codes a second at 192 kHz,
// rare enough to be single impulses below it; the gain tests' 1 and 4 clipped codes are 2.6e-7 and 3.5e-7 of theirs).
inline constexpr double kClipShareMax = 1e-5;

// The dropouts the verdict counts: zero and frozen runs that start after the first kStartupS, as (runs, samples).
// A run is a dropout only where chance is an unlikely explanation: fewer than kChanceMax runs of its length expected by
// chance in the file (the coordinating session's ruling of 2026-12-09; the rule is derived, 0.01 a heuristic). At a floor
// of a few codes or more p^15 is negligible and every run of 16 counts; in a file this quiet (the owner's K3 audio, 0.68
// codes rms) runs of 16 equal codes occur by chance.
inline constexpr double kChanceMax = 0.01;
// A run that ends the file is a truncation (a writer padding or repeating its last buffer), reported but not a dropout.
inline bool is_dropout(const CodeRun& r, double rate_hz) {
    return r.start >= static_cast<std::uint64_t>(kStartupS * rate_hz) && !r.ends_file && r.chance_expected < kChanceMax;
}

inline std::pair<std::uint64_t, std::uint64_t> dropouts(const CheapChecks& c, double rate_hz) {
    std::uint64_t runs = 0, samples = 0;
    for (const auto* v : {&c.zero_runs, &c.frozen_runs})
        for (const CodeRun& r : *v)
            if (is_dropout(r, rate_hz)) {
                ++runs;
                samples += r.length;
            }
    return {runs, samples};
}

CheapChecks cheap_checks(const Codes& x);

// The effective quantization step, codes: 2R + 1 over the codes occupied in [-R, R] of I, R = 1.5 x I's rms clamped to
// [8, 1000] codes, when fewer than R of them are occupied (a recording scaled up after quantization, N2GZ's +32 dB re
// unity gain); else 1.
double effective_step(const Codes& x);

// ---- Spectra: the noise floor (for the repeat search's threshold) and the FT8 band powers.
// Hann-windowed FFTs of N samples (the least power of 2 with rate / N <= 50 Hz) every H = round(rate / 100 Hz) samples.
struct Spectra {
    int fft_n = 0, hop = 0;
    double rate_hz = 0.0;
    std::uint64_t frames = 0;
    double frame_t(std::uint64_t k) const { return (static_cast<double>(k) * hop + fft_n / 2.0) / rate_hz; }  // s
    double dt() const { return hop / rate_hz; }                                                              // s
    std::vector<double> dials_khz;  // FT8 dial frequencies inside the span
    // Per dial, per orientation (0: f = center + offset; 1: mirrored, f = center - offset): 10 log10 of the mean over
    // the 8 sub-bands of 250 Hz from dial + 250 Hz to dial + 2 250 Hz of each sub-band's mean bin power, dB re 1 FS^2 per
    // bin, one value a frame.
    std::vector<std::vector<float>> ft8_db[2];
    double floor_p5_codes = 0.0, floor_p50_codes = 0.0;  // noise rms per complex sample, codes (5th and 50th percentile)
    bool have_floor = false;
};

inline constexpr double kFt8DialsKhz[] = {1840, 3573, 5357, 7074, 10136, 14074, 18100, 21074, 24915, 28074, 50313};

// center_hz: the radio's frequency at 0 Hz in the samples; none skips the FT8 band powers (the floor is measured anyway).
Spectra spectra(const Codes& x, std::optional<double> center_hz);

// ---- 1. Repeats
struct RepeatRun {
    std::uint64_t start = 0, end = 0;  // samples [start, end) equal c x[n - lag] (or c conj(x[n - lag]))
    std::int64_t lag = 0;              // samples
    double gain_db = 0.0;              // 20 log10 |c|, dB re unity
    double phase_deg = 0.0;            // arg c, degrees
    bool conj = false;                 // the copy is conjugated (mirrored spectrum)
    double resid_rms_codes = 0.0;      // rms of x[n] - c x[n - lag] per complex sample over the run (up to 2e6 samples)
    double signal_rms_codes = 0.0;     // rms of x[n] over the same samples
    double rel_resid_lag_m1 = 0.0;     // residual power / signal power at lag - 1 and lag + 1 over the first window: near 1,
    double rel_resid_lag_p1 = 0.0;     // a sharp match; near 0, smooth (narrowband) content where a false match is possible
};

struct RepeatOptions {
    double min_window_rms_codes = -1.0;  // windows quieter than this are not searched; <= 0: 3 q_eff (the audit's default)
    int max_ties = 1;                    // windows with more equal sub-block energies are not searched
};

struct RepeatResult {
    bool searched = false;
    std::vector<RepeatRun> runs;
    double accept_resid_rms_codes = 0.0;  // r_acc
    std::uint64_t lookups = 0, invalid_windows = 0, fingerprint_hits = 0, rejected = 0, near_misses = 0;
    double min_rejected_resid_codes = 1e30;  // the smallest residual of a candidate rejected, codes rms
    double unsearched_share() const {
        const double all = static_cast<double>(lookups + invalid_windows);
        return all > 0 ? static_cast<double>(invalid_windows) / all : 0.0;
    }
};

RepeatResult find_repeats(const Codes& x, double q_eff_codes, std::optional<double> floor_p5_codes,
                          const RepeatOptions& options = {});

// Positive controls: k copies of random length (log-uniform in [min_len, max_len] samples) from one place to another, each
// times a random complex gain (|c| in [0.7, 1], any phase; 1 in 5 conjugated), rounded to codes. The draws come from
// std::mt19937_64 by a fixed rule, so a seed gives the same copies on every platform.
struct Injection {
    std::uint64_t src = 0, dst = 0, length = 0;
    double gain_db = 0.0, phase_deg = 0.0;
    bool conj = false;
};
std::vector<Injection> inject_copies(Codes& x, int k, std::uint64_t seed, std::uint64_t min_len = 600,
                                     std::uint64_t max_len = 60000);
// Samples of the injection's later copy covered by runs at its lag.
std::uint64_t injection_found_samples(const Injection& injection, const std::vector<RepeatRun>& runs);

// ---- 3. FT8 slot-grid timeline
struct TimelineRow {
    double t_s = 0.0;          // the window's center, s in the file
    double dev_s = 0.0;        // the file's time error there: the fitted slot phase minus the phase the start UTC predicts
    // The mean band level (dB re 1 FS^2 per bin) over the template's on part minus that over its off part: dB re the off
    // part's mean level.
    double contrast_db = 0.0;
    bool used = false;         // contrast >= 1.5 dB re the off part's level
};

// A change of the timeline's level: a sudden step or a gradual change. Its place is between the centers of from_s, the last
// window at the old level, and to_s, the first at the new one (adjacent windows for a sudden step, one window step apart).
struct TimelineStep {
    double t_s = 0.0;             // the step detector's place, s in the file
    double size_s = 0.0;          // the median of the windows after the change minus those before it, s; each side up to
                                  //   300 s, never past a neighboring change, so sizes add up
    double size_err_s = 0.0;      // its standard error, 1.2533 sigma_w sqrt(1/n_before + 1/n_after), s
    int windows_before = 0, windows_after = 0;
    double from_s = 0.0;          // the change's place: the last window at the old level, s in the file
    double to_s = 0.0;            //   and the first at the new level
    bool gradual = false;         // windows lie between from_s and to_s (a change over several windows, or several parts)
    double local_change_s = 0.0;  // the largest change between two adjacent windows inside [from_s, to_s], s
    struct Part {
        double from_s = 0.0, to_s = 0.0;  // two adjacent windows, s in the file
        double change_s = 0.0;            // the least change across both neighbors (place_changes), s
    };
    // The pairs of adjacent windows inside the span whose change, in the change's direction and across both neighbors,
    // reaches the step threshold (place_changes); two or more mean separate losses less than about 75 s apart.
    std::vector<Part> parts;
};

// A change is uncertain on its own unless it is larger than kStationMixS (0.75 s, heuristic: the largest change in a
// clean spare-radio file in the version-2 register was 0.71 s, of either sign; which stations dominate a slot moves the
// timeline that much) or a repeated run lies within one window (15 s) of its span. Uncertain changes still add up to
// the net change; a damaged-window cut should include them.
inline constexpr double kStationMixS = 0.75;
inline bool step_uncertain(const TimelineStep& s, const RepeatResult* repeats, double rate_hz) {
    if (std::abs(s.size_s) > kStationMixS) return false;
    if (repeats)
        for (const RepeatRun& r : repeats->runs)
            if (static_cast<double>(r.end) / rate_hz >= s.from_s - 15.0 && static_cast<double>(r.start) / rate_hz <= s.to_s + 15.0)
                return false;
    return true;
}
// A change as the register writes it: "from-to s[ gradual]:size s+-error s[ parts from-to:change,...][ uncertain]".
std::string step_text(const TimelineStep& s, const RepeatResult* repeats, double rate_hz);

struct Timeline {
    int fold_slots = 0, step_slots = 0;  // slots folded per window, slots between windows
    std::vector<TimelineRow> rows;
    int used = 0;
    bool has_stats = false;  // at least 6 windows used
    double edge_window_s = 0.0, dev_start_s = 0.0, dev_end_s = 0.0, dev_median_s = 0.0, dev_mad_s = 0.0;
    double window_scatter_s = 0.0, step_threshold_s = 0.0;
    double total_change_s = 0.0;  // dev_end - dev_start: negative = samples missing (net)
    double span_s = 0.0, mean_rate_ppm = 0.0;
    double slope_with_steps_ppm = 0.0, slope_with_steps_ppm_1sigma = 0.0;
    double theil_sen_ppm = 0.0, theil_sen_ppm_p16 = 0.0, theil_sen_ppm_p84 = 0.0;
    std::vector<TimelineStep> steps;
};

struct Ft8Result {
    double dial_khz = 0.0;
    bool mirrored = false;
    // The 15 s pattern's strength: the folded profile's 95th minus 5th percentile, dB re its 5th percentile's level, median
    // over 300 s.
    double period_contrast_db = 0.0;
    Timeline coarse;                   // 8 slots folded, stepped 4 (files over 1 200 s), else as fine: the net change
    Timeline fine;                     // 2 slots folded, stepped 1: the steps and their places
    double best_period_s = 0.0;        // the period (s of file time) that best folds the band power
    double best_period_contrast_db = 0.0;  // its profile's 95th minus 5th percentile, dB re the 5th percentile's level
    double period_rate_ppm() const { return (best_period_s / 15.0 - 1.0) * 1e6; }
    // The timeline the verdict reads: the coarse one, or the fine one when FT8 is too brief for the coarse one's statistics.
    const Timeline& judged() const { return coarse.has_stats ? coarse : fine; }
};

// start_s_of_day: the recording's first sample, s after 00:00 UTC; none measures the timeline against its own median.
std::vector<Ft8Result> ft8_timelines(const Spectra& spectra, std::optional<double> start_s_of_day);

// ---- 4. The run report and the recording's note beside the WAV
struct RunReport {
    bool found = false;
    std::optional<double> wall_s, center_hz;
    std::optional<std::uint64_t> radio_received_samples, pipeline_lost_samples, recording_dropped;
    std::optional<double> wall_record_s, stream_record_s, wall_stop_s, stream_stop_s;  // transport lines, s
    std::optional<std::int64_t> stream_start_unix_ms;
};
RunReport parse_run_report(std::istream& in);

// <name>.txt, written beside the spare radio's recordings by the script that recorded them with our app (outside the
// repository): recording_start_utc is the app's launch time plus the run report's wall time to the record step, about 0.1 s
// uncertain.
struct RecordingNote {
    bool found = false;
    std::optional<std::int64_t> recording_start_unix_ms;
    std::optional<double> center_hz;
};
RecordingNote parse_recording_note(std::istream& in);

// "2026-11-18T18:55:05.440Z" (fraction optional, Z optional) as ms since 1970 UTC.
std::optional<std::int64_t> parse_iso_utc(std::string_view text);

struct ReportHints {
    std::optional<double> wall_minus_delivered_s;  // wall_s - radio_received_samples / rate
    std::optional<double> wall_record_to_stop_s;   // wall time from the record step to stoprecord
    std::optional<double> wall_minus_file_s;       // that minus the file's length
    std::optional<double> wall_minus_stream_s;     // that minus the stream time between the same steps
};
ReportHints report_hints(const RunReport& report, double rate_hz, std::uint64_t samples);

// ---- 5. The verdict
struct Verdict {
    std::string verdict;   // clean | spliced | losing samples | spliced and losing samples | unknown, with a qualifier
    std::string evidence;  // the numbers it rests on, one sentence each, "; " between
};

struct CheckInputs {
    const CheapChecks* cheap = nullptr;
    const RepeatResult* repeats = nullptr;  // none: the repeat search did not run
    const Ft8Result* ft8 = nullptr;  // the dial used, or none
    const ReportHints* hints = nullptr;
    double rate_hz = 0.0;
    std::optional<double> auxi_span_minus_length_s;  // the auxi chunk's stop minus start minus the file's length, a hint
    int injected_copies = -1;  // --inject: the copies injected (0 or more); the verdict is then a positive control's, not the file's
};
Verdict judge(const CheckInputs& in);

// Thresholds of the verdict (provenance in recording_check.cpp).
inline constexpr double kLossMinS = 0.3;
inline constexpr double kLossStepFactor = 3.0;
inline constexpr double kPeriodLossPpm = -5000.0;
inline constexpr double kClockNotePpm = 300.0;
inline constexpr double kBlindSmearS = 1.18;
inline constexpr double kPeriodAgreeShare = 0.5;

// The FT8 result judged: the dial whose 15 s pattern is strongest among those whose coarse or fine timeline has statistics.
const Ft8Result* chosen_dial(const std::vector<Ft8Result>& results);

}  // namespace kz4ap::reccheck
