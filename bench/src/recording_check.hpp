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
// named UTC; powers are FS^2 per FFT bin; contrasts are dB re the folded profile's lower level, as stated at each.
#pragma once

#include "kz4ap/wav_reader.hpp"

#include <cstdint>
#include <filesystem>
#include <istream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kz4ap::reccheck {

// Raised when the method changes in a way that can change a verdict or a number in the register
// (docs/plans/data/recording-register.csv, column checked_by).
inline constexpr const char* kToolVersion = "1";

// A whole recording in memory as its 16-bit codes, interleaved I, Q (a mono file's Q is 0).
struct Codes {
    std::vector<std::int16_t> iq;
    double rate_hz = 0.0;  // complex samples/s
    int channels = 2;
    std::uint64_t samples() const { return iq.size() / 2; }
    int i(std::uint64_t k) const { return iq[2 * k]; }
    int q(std::uint64_t k) const { return iq[2 * k + 1]; }
};

// Reads a 16-bit PCM WAV file, stereo (I, Q) or mono, with the engine's readers (kz4ap/wav_reader.hpp), back to its codes.
// Throws std::runtime_error for any other sample format: the thresholds below are in 16-bit codes.
Codes read_codes(const std::filesystem::path& path, WavRecordingInfo* info = nullptr);

// ---- 2. Cheap checks
struct CodeRun {
    std::uint64_t start = 0;   // first sample
    std::uint64_t length = 0;  // samples
};

struct CheapChecks {
    std::uint64_t clipped_i = 0, clipped_q = 0;  // codes at full scale, +32767 or -32768
    int max_abs_code = 0;
    std::uint64_t zero_samples = 0;              // samples with I = Q = 0
    std::vector<CodeRun> zero_runs;              // runs of I = Q = 0 of at least kMinRun samples
    std::vector<CodeRun> frozen_runs;            // runs of one (I, Q) other than (0, 0), at least kMinRun samples
    std::uint64_t zero_run_samples = 0, frozen_run_samples = 0;
    double q_eff_codes = 1.0;                    // the effective quantization step, codes (effective_step)
};

inline constexpr std::uint64_t kMinRun = 16;  // samples; heuristic (the audit's), 83 us at 192 kHz

CheapChecks cheap_checks(const Codes& x);

// The effective quantization step, codes: 2R + 1 over the codes occupied in [-R, R] of I, R = 1.5 x I's rms clamped to
// [8, 1000] codes, when fewer than R of them are occupied (a recording scaled up after quantization, N2GZ's +32 dB); else 1.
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
    double contrast_db = 0.0;  // mean band power inside the template's on part minus its off part, dB
    bool used = false;         // contrast >= 1.5 dB
};

struct TimelineStep {
    double t_s = 0.0;           // the step detector's place, s in the file
    double size_s = 0.0;        // the median of the windows over 300 s after minus 300 s before, s
    double from_s = 0.0;        // the centers of the two adjacent windows with the largest change in the step's
    double to_s = 0.0;          //   direction near it: the step's place to one window step
    double local_change_s = 0.0;  // that change, s
};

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
    double period_contrast_db = 0.0;  // the 15 s pattern's strength: folded profile's p95 - p5, dB, median over 300 s
    Timeline coarse;                   // 8 slots folded, stepped 4 (files over 1 200 s), else as fine: the net change
    Timeline fine;                     // 2 slots folded, stepped 1: the steps and their places
    double best_period_s = 0.0;        // the period (s of file time) that best folds the band power
    double best_period_contrast_db = 0.0;
    double period_rate_ppm() const { return (best_period_s / 15.0 - 1.0) * 1e6; }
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

struct RecordingNote {  // <name>.txt, written beside our app's recordings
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
    const RepeatResult* repeats = nullptr;
    const Ft8Result* ft8 = nullptr;  // the dial used, or none
    const ReportHints* hints = nullptr;
    double rate_hz = 0.0;
};
Verdict judge(const CheckInputs& in);

// Thresholds of the verdict (provenance in recording_check.cpp).
inline constexpr double kLossMinS = 0.3;
inline constexpr double kLossStepFactor = 3.0;
inline constexpr double kPeriodLossPpm = -5000.0;
inline constexpr double kClockNotePpm = 300.0;

// The FT8 result judged: the dial whose 15 s pattern is strongest, if its coarse timeline has statistics.
const Ft8Result* chosen_dial(const std::vector<Ft8Result>& results);

}  // namespace kz4ap::reccheck
