// kz4ap-recording-check: the offline check of one recording before any result relies on it (rec-check-1; the owner's ruling
// of 2026-12-09, docs/backlog.md). It maps a 16-bit WAV recording (stereo I/Q, or mono audio) and reports repeats
// (splices), clipped codes, zero and frozen runs, the FT8 slot-grid timeline where FT8 lies in its span (net change, steps,
// fold period), the app's run report beside it as a hint, and a verdict. Method and thresholds: recording_check.hpp and .cpp;
// docs/developing.md, "kz4ap-recording-check".
//   kz4ap-recording-check FILE.wav --out DIR [--name NAME] [--center-hz F] [--start-utc ISO] [--min-rms CODES]
//                         [--max-ties N] [--no-repeats] [--inject K SEED]
// The center frequency comes from --center-hz, else the auxi chunk, else the file name (14050kHz), else <name>.txt's
// center_khz, else the run report's center_hz. The start UTC comes from --start-utc, else <name>.txt's recording_start_utc,
// else the run report's stream_start_utc plus the record step's stream time, else the auxi chunk's start. <name> is the
// WAV's path less ".wav"; the run report is <name>-report.txt.
// Writes, in DIR, NAME.check.csv (one row: the verdict and its numbers), NAME.runs.csv (the repeated runs),
// NAME.timeline.csv (the FT8 windows of both folds), NAME.steps.csv, NAME.code-runs.csv (zero and frozen runs, the first
// 5 000 of each) and with --inject NAME.inject.csv (positive controls: K copies injected into the samples in memory, never
// into the file; the verdict then says it is an injected test). Every option that can change a result is recorded in
// check.csv's column options. Memory: the file is mapped (the operating system's cache, not the tool's memory); the tool's
// own is about 0.5 GB for files up to about 1.5 h at 192 kHz (the repeat search's table, 0.4 GB, doubles beyond), and with
// --inject 4 bytes per sample more (the codes copied so they can be changed).
// Refused, exit status 1 and one line on stderr: no file or no --out, an unknown option or one without its value, a value
// that is not a number (or not a whole number where one is needed), a file that is not 16-bit PCM with 1 or 2 channels.
#include "recording_check.hpp"

#include "kz4ap/cpu_time.hpp"
#include "kz4ap/utc_time.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif

using namespace kz4ap;
using namespace kz4ap::reccheck;
namespace fs = std::filesystem;

namespace {

double number(const std::string& option, const std::string& value) {
    std::size_t used = 0;
    double x = 0.0;
    try {
        x = std::stod(value, &used);
    } catch (const std::exception&) {
        used = 0;
    }
    if (used == 0 || used != value.size() || !std::isfinite(x)) throw std::runtime_error(option + " needs a finite number, not \"" + value + "\"");
    return x;
}

// A whole number in [lo, hi], digits only (an optional leading minus where lo < 0).
std::int64_t whole(const std::string& option, const std::string& value, std::int64_t lo, std::int64_t hi) {
    std::size_t used = 0;
    long long x = 0;
    try {
        x = std::stoll(value, &used);
    } catch (const std::exception&) {
        used = 0;
    }
    if (used == 0 || used != value.size() || x < lo || x > hi)
        throw std::runtime_error(option + " needs a whole number from " + std::to_string(lo) + " to " + std::to_string(hi) +
                                 ", not \"" + value + "\"");
    return x;
}

// The process's peak private memory, bytes (Windows: its peak commit charge, which the mapped file does not add to); none
// elsewhere.
std::optional<double> peak_private_bytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) return static_cast<double>(pmc.PeakPagefileUsage);
#endif
    return std::nullopt;
}

std::string f(double x, int p) {
    if (!std::isfinite(x)) return "";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", p, x);
    return b;
}
std::string fo(const std::optional<double>& x, int p) { return x ? f(*x, p) : ""; }

std::string quote(const std::string& s) {
    if (s.find_first_of(",\"\n") == std::string::npos) return s;
    std::string q = "\"";
    for (const char c : s) {
        if (c == '"') q += '"';
        q += c;
    }
    return q + "\"";
}

std::ofstream open_out(const fs::path& p) {
    std::ofstream o(p, std::ios::binary);
    if (!o) throw std::runtime_error("cannot write " + path_text(p));
    return o;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const char* usage =
            "usage: kz4ap-recording-check FILE.wav --out DIR [--name NAME] [--center-hz F] [--start-utc ISO] [--min-rms CODES] "
            "[--max-ties N] [--no-repeats] [--inject K SEED]";
        if (argc < 2) throw std::runtime_error(usage);
        const fs::path wav = fs::path(argv[1]);
        fs::path out_dir;
        std::string name;
        std::optional<double> center_flag;
        std::optional<std::int64_t> start_flag;
        RepeatOptions ropt;
        bool repeats_on = true;
        int inject_k = 0;
        std::uint64_t inject_seed = 1;
        std::string options;  // every option that can change a result, as given
        auto record = [&](const std::string& s) { options += (options.empty() ? "" : " ") + s; };
        for (int i = 2; i < argc; ++i) {
            const std::string a = argv[i];
            auto value = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error(a + " needs a value");
                return argv[++i];
            };
            if (a == "--out") out_dir = fs::path(value());
            else if (a == "--name") name = value();
            else if (a == "--center-hz") {
                const std::string v = value();
                center_flag = number(a, v);
                record(a + " " + v);
            } else if (a == "--start-utc") {
                const std::string v = value();
                start_flag = parse_iso_utc(v);
                if (!start_flag) throw std::runtime_error("--start-utc needs a UTC time like 2026-11-18T18:55:05.440Z, not \"" + v + "\"");
                record(a + " " + v);
            } else if (a == "--min-rms") {
                const std::string v = value();
                ropt.min_window_rms_codes = number(a, v);
                record(a + " " + v);
            } else if (a == "--max-ties") {
                const std::string v = value();
                ropt.max_ties = static_cast<int>(whole(a, v, 0, 32));
                record(a + " " + v);
            } else if (a == "--no-repeats") {
                repeats_on = false;
                record(a);
            } else if (a == "--inject") {
                const std::string k = value(), s = value();
                inject_k = static_cast<int>(whole(a, k, 0, 100000));
                inject_seed = static_cast<std::uint64_t>(whole(a, s, 0, std::numeric_limits<std::int64_t>::max()));
                record(a + " " + k + " " + s);
            } else throw std::runtime_error("unknown option " + a + "; " + usage);
        }
        if (out_dir.empty()) throw std::runtime_error("--out DIR is required (where the CSV files go)");
        std::string stem = path_text(wav.filename());
        if (stem.size() > 4) {
            std::string ext = stem.substr(stem.size() - 4);
            for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".wav") stem.resize(stem.size() - 4);
        }
        if (name.empty()) name = stem;
        const fs::path side = wav.parent_path() / fs::path(stem);

        WavRecordingInfo info;
        double mark = process_cpu_seconds();
        std::string stages;  // CPU s per stage
        auto lap = [&](const char* what) {
            const double now = process_cpu_seconds();
            char b[64];
            std::snprintf(b, sizeof b, "%s%s %.1f s", stages.empty() ? "" : ", ", what, now - mark);
            stages += b;
            mark = now;
        };
        Codes x = read_codes(wav, &info);
        lap("read");
        const double rate = x.rate_hz;
        const std::uint64_t n = x.samples();

        RunReport report;
        if (std::ifstream in(fs::path(side).concat("-report.txt"), std::ios::binary); in) report = parse_run_report(in);
        RecordingNote note;
        if (std::ifstream in(fs::path(side).concat(".txt"), std::ios::binary); in) note = parse_recording_note(in);

        std::optional<double> center;
        std::string center_source;
        const std::optional<double> from_name = center_hz_from_file_name(path_text(wav.filename()), static_cast<int>(rate));
        if (center_flag) center = center_flag, center_source = "flag";
        else if (info.center_hz) center = info.center_hz, center_source = "auxi";
        else if (from_name) center = from_name, center_source = "file name";
        else if (note.center_hz) center = note.center_hz, center_source = "note";
        else if (report.center_hz) center = report.center_hz, center_source = "report";
        if (x.channels == 1) center.reset(), center_source = "mono: none";

        std::optional<std::int64_t> start;
        std::string start_source;
        if (start_flag) start = start_flag, start_source = "flag";
        else if (note.recording_start_unix_ms) start = note.recording_start_unix_ms, start_source = "note";
        else if (report.stream_start_unix_ms && report.stream_record_s)
            start = *report.stream_start_unix_ms + std::llround(*report.stream_record_s * 1000.0), start_source = "report";
        else if (info.start_unix_ms) start = info.start_unix_ms, start_source = "auxi";
        std::optional<double> s0;
        if (start) s0 = static_cast<double>(((*start % 86'400'000) + 86'400'000) % 86'400'000) / 1000.0;

        std::vector<Injection> inj;
        if (inject_k > 0) inj = inject_copies(x, inject_k, inject_seed);

        const CheapChecks cheap = cheap_checks(x);
        lap("cheap checks");
        const Spectra sp = spectra(x, center);
        lap("spectra");
        RepeatResult rep;
        if (repeats_on) rep = find_repeats(x, cheap.q_eff_codes, sp.have_floor ? std::optional<double>(sp.floor_p5_codes) : std::nullopt, ropt);
        lap("repeats");
        const std::vector<Ft8Result> ft8 = ft8_timelines(sp, s0);
        lap("FT8");
        const Ft8Result* chosen = chosen_dial(ft8);
        const ReportHints hints = report_hints(report, rate, n);
        std::optional<double> auxi_span;
        if (info.start_unix_ms && info.stop_unix_ms)
            auxi_span = static_cast<double>(*info.stop_unix_ms - *info.start_unix_ms) / 1000.0 - static_cast<double>(n) / rate;
        CheckInputs ci{&cheap, repeats_on ? &rep : nullptr, chosen, &hints, rate, auxi_span, inject_k > 0 ? static_cast<int>(inj.size()) : -1};
        const Verdict verdict = judge(ci);
        const double cpu_s = process_cpu_seconds();

        fs::create_directories(out_dir);
        // NAME.check.csv
        {
            double rep_s = 0;
            std::string lags, where;
            {
                std::vector<std::pair<std::int64_t, int>> lc;
                for (const RepeatRun& r : rep.runs) {
                    rep_s += static_cast<double>(r.end - r.start) / rate;
                    auto it = std::find_if(lc.begin(), lc.end(), [&](const auto& p) { return p.first == r.lag; });
                    if (it == lc.end()) lc.push_back({r.lag, 1});
                    else ++it->second;
                }
                for (const auto& [lag, c] : lc) lags += (lags.empty() ? "" : ";") + std::to_string(lag) + " x" + std::to_string(c);
                // Clusters: runs less than 2 s apart (heuristic grouping for the summary only).
                std::vector<RepeatRun> rs = rep.runs;
                std::sort(rs.begin(), rs.end(), [](const RepeatRun& a, const RepeatRun& b) { return a.start < b.start; });
                for (std::size_t i = 0; i < rs.size();) {
                    std::size_t j = i;
                    std::uint64_t end = rs[i].end;
                    while (j + 1 < rs.size() && static_cast<double>(rs[j + 1].start) <= static_cast<double>(end) + 2.0 * rate) end = std::max(end, rs[++j].end);
                    where += (where.empty() ? "" : ";") + f(static_cast<double>(rs[i].start) / rate, 2) + "-" + f(static_cast<double>(end) / rate, 2);
                    i = j + 1;
                }
            }
            const Timeline* tc = chosen ? &chosen->judged() : nullptr;
            std::string steps;
            if (chosen)
                for (const TimelineStep& s : chosen->fine.steps)
                    steps += (steps.empty() ? "" : ";") + step_text(s, repeats_on ? &rep : nullptr, rate);
            const auto [drop_runs, drop_samples] = dropouts(cheap, rate);
            char clip_share[32];
            std::snprintf(clip_share, sizeof clip_share, "%.2e", cheap.clipped_share());
            const bool searched = repeats_on && rep.searched;
            const double margin = searched && rep.min_rejected_resid_codes < 1e29 && rep.accept_resid_rms_codes > 0
                                      ? 20 * std::log10(rep.min_rejected_resid_codes / rep.accept_resid_rms_codes)
                                      : std::nan("");
            const std::string today = utc_text(system_unix_ms()).substr(0, 10);  // YYYY-MM-DD, UTC
            std::ofstream o = open_out(out_dir / fs::path(name + ".check.csv"));
            o << "name,verdict,evidence,checked_utc_date,checked_by,options,rate_hz,channels,duration_s,start_utc,start_source,"
                 "center_hz,center_source,clipped_codes,clipped_share,max_abs_code,zero_runs_ge16,zero_run_s,frozen_runs_ge16,"
                 "frozen_run_s,dropout_runs,dropout_s,q_eff_codes,"
                 "noise_floor_rms_codes_p5,noise_floor_rms_codes_p50,repeat_runs,repeat_s,repeat_lags,repeat_where_s,"
                 "repeat_accept_resid_codes,repeat_min_rejected_resid_codes,repeat_margin_dB_re_accept,"
                 "repeat_windows_unsearched_share,ft8_dial_khz,ft8_orientation,ft8_period_contrast_dB_re_p5,"
                 "ft8_timeline_fold_slots,ft8_windows_used,ft8_window_scatter_s,ft8_step_threshold_s,"
                 "ft8_dev_start_s,ft8_dev_end_s,ft8_total_change_s,ft8_span_s,ft8_mean_rate_ppm,ft8_slope_with_steps_ppm,"
                 "ft8_slope_with_steps_ppm_1sigma,ft8_theil_sen_ppm,ft8_theil_sen_ppm_p16,ft8_theil_sen_ppm_p84,ft8_steps,"
                 "ft8_fold_period_s,ft8_fold_period_rate_ppm,ft8_fold_contrast_dB_re_p5,report_wall_minus_delivered_s,"
                 "report_wall_minus_file_length_s,report_wall_minus_stream_s,report_pipeline_lost_samples,report_recording_dropped,"
                 "auxi_span_minus_length_s,cpu_s\n";
            o << quote(name) << ',' << quote(verdict.verdict) << ',' << quote(verdict.evidence) << ',' << today << ','
              << "kz4ap-recording-check " << kToolVersion << ',' << quote(options) << ',' << f(rate, 0) << ',' << x.channels << ','
              << f(static_cast<double>(n) / rate, 3) << ',' << (start ? utc_text(*start) : "") << ',' << start_source << ','
              << fo(center, 0) << ',' << quote(center_source) << ',' << (cheap.clipped_i + cheap.clipped_q) << ',' << clip_share << ','
              << cheap.max_abs_code << ',' << cheap.zero_runs.size() << ',' << f(static_cast<double>(cheap.zero_run_samples) / rate, 6) << ','
              << cheap.frozen_runs.size() << ',' << f(static_cast<double>(cheap.frozen_run_samples) / rate, 6) << ',' << drop_runs << ','
              << f(static_cast<double>(drop_samples) / rate, 6) << ','
              << f(cheap.q_eff_codes, 2) << ',' << (sp.have_floor ? f(sp.floor_p5_codes, 3) : "") << ','
              << (sp.have_floor ? f(sp.floor_p50_codes, 3) : "") << ',' << (searched ? std::to_string(rep.runs.size()) : "") << ','
              << (searched ? f(rep_s, 6) : "") << ',' << lags << ',' << where << ',' << (repeats_on ? f(rep.accept_resid_rms_codes, 3) : "")
              << ',' << (searched && rep.min_rejected_resid_codes < 1e29 ? f(rep.min_rejected_resid_codes, 3) : "") << ','
              << f(margin, 1) << ',' << (searched ? f(rep.unsearched_share(), 4) : "") << ',';
            if (chosen) {
                o << f(chosen->dial_khz, 0) << ',' << (chosen->mirrored ? "mirrored" : "normal") << ',' << f(chosen->period_contrast_db, 2)
                  << ',' << tc->fold_slots << ',' << tc->used << '/' << tc->rows.size() << ',' << f(tc->window_scatter_s, 3) << ',' << f(tc->step_threshold_s, 3)
                  << ',' << f(tc->dev_start_s, 3) << ',' << f(tc->dev_end_s, 3) << ',' << f(tc->total_change_s, 3) << ','
                  << f(tc->span_s, 1) << ',' << f(tc->mean_rate_ppm, 1) << ',' << f(tc->slope_with_steps_ppm, 2) << ','
                  << f(tc->slope_with_steps_ppm_1sigma, 2) << ',' << f(tc->theil_sen_ppm, 1) << ',' << f(tc->theil_sen_ppm_p16, 1)
                  << ',' << f(tc->theil_sen_ppm_p84, 1) << ',' << steps << ',' << f(chosen->best_period_s, 4) << ','
                  << f(chosen->period_rate_ppm(), 0) << ',' << f(chosen->best_period_contrast_db, 2) << ',';
            } else {
                o << std::string(21, ',');
            }
            o << fo(hints.wall_minus_delivered_s, 3) << ',' << fo(hints.wall_minus_file_s, 3) << ',' << fo(hints.wall_minus_stream_s, 3)
              << ',' << (report.pipeline_lost_samples ? std::to_string(*report.pipeline_lost_samples) : "") << ','
              << (report.recording_dropped ? std::to_string(*report.recording_dropped) : "") << ',' << fo(auxi_span, 3) << ','
              << f(cpu_s, 1) << '\n';
        }
        // NAME.runs.csv
        {
            std::ofstream o = open_out(out_dir / fs::path(name + ".runs.csv"));
            o << "start_s,end_s,copy_of_start_s,lag_samples,lag_s,len_samples,len_ms,gain_dB_re_unity,phase_deg,conj,resid_rms_codes,"
                 "signal_rms_codes,rel_resid_lag_m1,rel_resid_lag_p1\n";
            for (const RepeatRun& r : rep.runs)
                o << f(static_cast<double>(r.start) / rate, 6) << ',' << f(static_cast<double>(r.end) / rate, 6) << ','
                  << f(static_cast<double>(r.start - static_cast<std::uint64_t>(r.lag)) / rate, 6) << ',' << r.lag << ','
                  << f(static_cast<double>(r.lag) / rate, 6) << ',' << (r.end - r.start) << ','
                  << f(static_cast<double>(r.end - r.start) * 1000.0 / rate, 3) << ',' << f(r.gain_db, 3) << ',' << f(r.phase_deg, 2)
                  << ',' << (r.conj ? 1 : 0) << ',' << f(r.resid_rms_codes, 3) << ',' << f(r.signal_rms_codes, 2) << ','
                  << f(r.rel_resid_lag_m1, 4) << ',' << f(r.rel_resid_lag_p1, 4) << '\n';
        }
        // NAME.timeline.csv and NAME.steps.csv
        {
            std::ofstream o = open_out(out_dir / fs::path(name + ".timeline.csv"));
            std::ofstream s = open_out(out_dir / fs::path(name + ".steps.csv"));
            o << "dial_khz,orientation,fold_slots,step_slots,t_file_s,dev_s,contrast_dB_re_off,used\n";
            s << "dial_khz,fold_slots,t_s,size_s,size_err_s,windows_before,windows_after,from_s,to_s,gradual,local_change_s,"
                 "parts,uncertain\n";
            for (const Ft8Result& r : ft8) {
                std::vector<const Timeline*> tls{&r.coarse};
                if (r.fine.fold_slots != r.coarse.fold_slots) tls.push_back(&r.fine);
                for (const Timeline* t : tls) {
                    for (const TimelineRow& w : t->rows)
                        o << f(r.dial_khz, 0) << ',' << (r.mirrored ? "mirrored" : "normal") << ',' << t->fold_slots << ',' << t->step_slots
                          << ',' << f(w.t_s, 2) << ',' << f(w.dev_s, 3) << ',' << f(w.contrast_db, 2) << ',' << (w.used ? 1 : 0) << '\n';
                    for (const TimelineStep& st : t->steps) {
                        std::string parts;  // from-to:change of each part, "/" between
                        for (const TimelineStep::Part& p : st.parts)
                            parts += (parts.empty() ? "" : "/") + f(p.from_s, 1) + "-" + f(p.to_s, 1) + ":" + f(p.change_s, 3);
                        s << f(r.dial_khz, 0) << ',' << t->fold_slots << ',' << f(st.t_s, 1) << ',' << f(st.size_s, 3) << ','
                          << f(st.size_err_s, 3) << ',' << st.windows_before << ',' << st.windows_after << ',' << f(st.from_s, 2)
                          << ',' << f(st.to_s, 2) << ',' << (st.gradual ? 1 : 0) << ',' << f(st.local_change_s, 3) << ','
                          << parts << ',' << (step_uncertain(st, repeats_on ? &rep : nullptr, rate) ? 1 : 0) << '\n';
                    }
                }
            }
        }
        // NAME.code-runs.csv
        {
            std::ofstream o = open_out(out_dir / fs::path(name + ".code-runs.csv"));
            o << "kind,start_s,len_samples,len_ms,p_equal,chance_expected,ends_file,dropout\n";
            for (const auto& [kind, runs] : {std::pair{"zero", &cheap.zero_runs}, std::pair{"frozen", &cheap.frozen_runs}})
                for (std::size_t i = 0; i < runs->size() && i < 5000; ++i) {
                    const CodeRun& r = (*runs)[i];
                    char chance[32];
                    std::snprintf(chance, sizeof chance, "%.3e", r.chance_expected);
                    o << kind << ',' << f(static_cast<double>(r.start) / rate, 6) << ',' << r.length << ','
                      << f(static_cast<double>(r.length) * 1000.0 / rate, 3) << ',' << f(r.p_equal, 4) << ',' << chance << ','
                      << (r.ends_file ? 1 : 0) << ',' << (is_dropout(r, rate) ? 1 : 0) << '\n';
                }
        }
        if (!inj.empty()) {
            std::ofstream o = open_out(out_dir / fs::path(name + ".inject.csv"));
            o << "src,dst,len,gain_dB_re_unity,phase_deg,conj,found_samples\n";
            int found = 0;
            for (const Injection& j : inj) {
                const std::uint64_t cov = injection_found_samples(j, rep.runs);
                if (2 * cov >= j.length) ++found;
                o << j.src << ',' << j.dst << ',' << j.length << ',' << f(j.gain_db, 3) << ',' << f(j.phase_deg, 2) << ','
                  << (j.conj ? 1 : 0) << ',' << cov << '\n';
            }
            std::printf("injected copies found (half their length or more): %d/%zu\n", found, inj.size());
        }
        std::printf("%s: %s\n  %s\n  CPU %.1f s for %.1f s of recording (%s)\n", name.c_str(), verdict.verdict.c_str(), verdict.evidence.c_str(),
                    cpu_s, static_cast<double>(n) / rate, stages.c_str());
        if (const auto peak = peak_private_bytes())
            std::printf("  peak private memory %.2f GB (%s)\n", *peak / 1e9, x.mapped ? "the file mapped, not counted" : "the codes copied");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "kz4ap-recording-check: %s\n", e.what());
        return 1;
    }
}
