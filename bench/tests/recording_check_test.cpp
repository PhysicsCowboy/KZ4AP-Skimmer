// The offline recording check (rec-check-1): on generated I/Q at 16 000 samples/s (white noise, three steady carriers and an
// FT8-like band of stations keyed 0.5 to 13.14 s into each 15 s UTC slot), each fault the audit found is injected and must be
// found: copies at a lag with a gain and a phase (the audit's positive controls in spirit), deleted samples (a net loss and
// its place), a time base short throughout (N2GZ's), zero runs, frozen runs and clipping; the clean signal must be judged
// clean. The tool itself runs once as a program (exit status, the files it writes, the sidecars it reads) and refuses bad
// arguments.
#include "recording_check.hpp"

#include "temp_dir.hpp"

#include "kz4ap/utc_time.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace kz4ap::reccheck;

constexpr double kRate = 16000.0;                 // samples/s
constexpr double kDialHz = 14074000.0;            // the FT8 dial on 20 m
constexpr double kCenterHz = kDialHz + 3000.0;    // the FT8 band (dial + 250 to + 2 250 Hz) at -2 750 to -750 Hz
constexpr double kStartSOfDay = 12 * 3600 + 3.25; // the first sample at 12:00:03.250 UTC
constexpr double kNoiseCodes = 100.0;             // rms per component: the noise holds most of the power, as in a wide band

double uniform01(std::mt19937_64& rng) { return static_cast<double>(rng() >> 11) * 0x1.0p-53; }

struct Gen {
    double seconds = 300.0;
    double period_s = 15.0;  // the slot period in file time: 15 s for a true sample clock
    std::uint64_t seed = 11;
};

// The generated band as 16-bit codes. FT8-like stations: in each slot, up to five tones between dial + 400 and dial + 2 100
// Hz, 50 to 100 codes, each keyed on 0.5 s + its own offset (-0.1 to +0.2 s) into the slot for 12.64 s; three steady
// carriers of 30 codes outside the FT8 band.
Codes make_band(const Gen& g) {
    Codes x;
    x.rate_hz = kRate;
    const auto n = static_cast<std::uint64_t>(g.seconds * kRate);
    x.iq.resize(2 * n);
    std::mt19937_64 rng(g.seed);
    const double carriers[3] = {-5000.0, 3000.0, 6000.0};
    std::complex<double> cz[3] = {1.0, 1.0, 1.0}, cw[3];
    for (int c = 0; c < 3; ++c) cw[c] = std::polar(1.0, 2 * std::numbers::pi * carriers[c] / kRate);
    struct Station { double amp, on0, freq; bool present; std::complex<double> z, w; };
    Station st[5];
    long long slot = -1;
    for (std::uint64_t k = 0; k < n; ++k) {
        const double t = static_cast<double>(k) / kRate;
        const double u = kStartSOfDay + t * 15.0 / g.period_s;  // UTC s of day
        const auto s = static_cast<long long>(std::floor(u / 15.0));
        if (s != slot) {
            slot = s;
            std::mt19937_64 srng(static_cast<std::uint64_t>(s) * 7919u + g.seed);
            for (int j = 0; j < 5; ++j) {
                st[j].present = uniform01(srng) < 0.8;
                st[j].amp = 50.0 + 50.0 * uniform01(srng);
                st[j].on0 = 0.5 + (-0.1 + 0.3 * uniform01(srng));
                st[j].freq = kDialHz + 400.0 + 340.0 * j + 200.0 * uniform01(srng) - kCenterHz;
                st[j].z = std::polar(1.0, 2 * std::numbers::pi * uniform01(srng));
                st[j].w = std::polar(1.0, 2 * std::numbers::pi * st[j].freq / kRate * 15.0 / g.period_s);
            }
        }
        const double within = u - 15.0 * static_cast<double>(s);
        // Box-Muller from the generator's raw bits, so every platform makes the same band.
        const double r = std::sqrt(-2.0 * std::log(1.0 - uniform01(rng))), a = 2 * std::numbers::pi * uniform01(rng);
        std::complex<double> v(kNoiseCodes * r * std::cos(a), kNoiseCodes * r * std::sin(a));
        for (int c = 0; c < 3; ++c) {
            v += 30.0 * cz[c];
            cz[c] *= cw[c];
        }
        for (Station& j : st) {
            if (j.present && within >= j.on0 && within < j.on0 + 12.64) v += j.amp * j.z;
            j.z *= j.w;
        }
        if (k % 4096 == 0)
            for (int c = 0; c < 3; ++c) cz[c] /= std::abs(cz[c]);
        x.iq[2 * k] = static_cast<std::int16_t>(std::clamp(std::lround(v.real()), -32768L, 32767L));
        x.iq[2 * k + 1] = static_cast<std::int16_t>(std::clamp(std::lround(v.imag()), -32768L, 32767L));
    }
    return x;
}

// Removes `count` samples at file time `at_s` (a loss: everything after it comes `count` samples early).
void delete_samples(Codes& x, double at_s, std::uint64_t count) {
    const auto k = static_cast<std::ptrdiff_t>(2 * std::llround(at_s * kRate));
    x.iq.erase(x.iq.begin() + k, x.iq.begin() + k + static_cast<std::ptrdiff_t>(2 * count));
}

// Overwrites `len` samples at `dst` with c times the samples `lag` earlier, rounded to codes.
void copy_at_lag(Codes& x, std::uint64_t dst, std::uint64_t len, std::uint64_t lag, double gain_db, double phase_deg) {
    const std::complex<double> c = std::polar(std::pow(10.0, gain_db / 20.0), phase_deg * std::numbers::pi / 180.0);
    for (std::uint64_t i = 0; i < len; ++i) {
        const std::complex<double> v = c * std::complex<double>(x.i(dst + i - lag), x.q(dst + i - lag));
        x.iq[2 * (dst + i)] = static_cast<std::int16_t>(std::clamp(std::lround(v.real()), -32768L, 32767L));
        x.iq[2 * (dst + i) + 1] = static_cast<std::int16_t>(std::clamp(std::lround(v.imag()), -32768L, 32767L));
    }
}

struct Checked {
    CheapChecks cheap;
    Spectra spectra;
    RepeatResult repeats;
    std::vector<Ft8Result> ft8;
    Verdict verdict;
    const Ft8Result* chosen() const { return chosen_dial(ft8); }
};

Checked check(const Codes& x) {
    Checked c;
    c.cheap = cheap_checks(x);
    c.spectra = spectra(x, kCenterHz);
    c.repeats = find_repeats(x, c.cheap.q_eff_codes, c.spectra.floor_p5_codes);
    c.ft8 = ft8_timelines(c.spectra, kStartSOfDay);
    const ReportHints none;
    c.verdict = judge({&c.cheap, &c.repeats, chosen_dial(c.ft8), &none, x.rate_hz});
    return c;
}

TEST(RecordingCheck, JudgesTheCleanBandClean) {
    const Codes x = make_band({});
    const Checked c = check(x);
    EXPECT_EQ(c.verdict.verdict, "clean") << c.verdict.evidence;
    EXPECT_TRUE(c.repeats.searched);
    EXPECT_TRUE(c.repeats.runs.empty());
    EXPECT_EQ(c.cheap.clipped_i + c.cheap.clipped_q, 0u);
    EXPECT_TRUE(c.cheap.zero_runs.empty());
    EXPECT_TRUE(c.cheap.frozen_runs.empty());
    EXPECT_DOUBLE_EQ(c.cheap.q_eff_codes, 1.0);
    // The floor: white noise of 100 codes per component is 141.4 codes rms per complex sample.
    EXPECT_NEAR(c.spectra.floor_p50_codes, kNoiseCodes * std::numbers::sqrt2, 5.0);
    ASSERT_EQ(c.spectra.dials_khz.size(), 1u);
    EXPECT_DOUBLE_EQ(c.spectra.dials_khz[0], 14074.0);
    const Ft8Result* f = c.chosen();
    ASSERT_NE(f, nullptr);
    EXPECT_FALSE(f->mirrored);
    EXPECT_NEAR(f->coarse.total_change_s, 0.0, 0.05);
    EXPECT_NEAR(f->coarse.dev_median_s, 0.0, 0.15);  // the stations' mean offset into the slot: +0.05 s
    EXPECT_TRUE(f->fine.steps.empty());
    EXPECT_NEAR(f->best_period_s, 15.0, 0.005);
    EXPECT_EQ(f->coarse.used, static_cast<int>(f->coarse.rows.size()));
}

TEST(RecordingCheck, FindsACopyAtALagWithItsGainAndPhase) {
    Codes x = make_band({});
    const std::uint64_t lag = 16128, dst = 100 * 16000, len = 8000;  // 1.008 s, as 20 m 1855Z's 193 536 at 192 kHz
    copy_at_lag(x, dst, len, lag, -1.5, 40.0);
    const Checked c = check(x);
    EXPECT_EQ(c.verdict.verdict, "spliced") << c.verdict.evidence;
    ASSERT_FALSE(c.repeats.runs.empty());
    std::uint64_t covered = 0;
    for (const RepeatRun& r : c.repeats.runs) {
        EXPECT_EQ(r.lag, static_cast<std::int64_t>(lag));
        EXPECT_GE(r.start + 600, dst);
        EXPECT_LE(r.end, dst + len + 600);
        EXPECT_NEAR(r.gain_db, -1.5, 0.05);
        EXPECT_NEAR(r.phase_deg, 40.0, 0.5);
        EXPECT_FALSE(r.conj);
        EXPECT_LT(r.resid_rms_codes, 1.0);  // rounding to codes leaves about 0.41 codes rms
        covered += std::min(r.end, dst + len) - std::max(r.start, dst);
    }
    EXPECT_GE(covered, len * 95 / 100);
    EXPECT_NEAR(c.chosen()->coarse.total_change_s, 0.0, 0.05);  // a copy over the samples moves no time
}

TEST(RecordingCheck, FindsRandomCopiesAsTheAuditsPositiveControlsDid) {
    Codes x = make_band({.seconds = 240.0});
    const std::vector<Injection> inj = inject_copies(x, 12, 7, 800, 30000);
    ASSERT_EQ(inj.size(), 12u);
    const Checked c = check(x);
    int found = 0, conj = 0;
    for (const Injection& j : inj) {
        if (2 * injection_found_samples(j, c.repeats.runs) >= j.length) ++found;
        conj += j.conj ? 1 : 0;
    }
    EXPECT_EQ(found, 12) << c.verdict.evidence;
    EXPECT_GE(conj, 1);  // the draws include a conjugated copy
    EXPECT_EQ(c.verdict.verdict, "spliced");
    for (const RepeatRun& r : c.repeats.runs) {
        const bool matches = std::any_of(inj.begin(), inj.end(), [&](const Injection& j) {
            return r.lag == std::llabs(static_cast<std::int64_t>(j.dst) - static_cast<std::int64_t>(j.src));
        });
        EXPECT_TRUE(matches) << "a run at lag " << r.lag << " matches no copy";
    }
}

TEST(RecordingCheck, FindsDeletedSamplesAndWhereTheyWent) {
    Codes x = make_band({});
    delete_samples(x, 150.0, 16000);  // 1.000 s lost at 150 s
    const Checked c = check(x);
    EXPECT_EQ(c.verdict.verdict, "losing samples") << c.verdict.evidence;
    EXPECT_TRUE(c.repeats.runs.empty());
    const Ft8Result* f = c.chosen();
    ASSERT_NE(f, nullptr);
    EXPECT_NEAR(f->coarse.total_change_s, -1.0, 0.06);
    ASSERT_EQ(f->fine.steps.size(), 1u);
    const TimelineStep& s = f->fine.steps[0];
    EXPECT_NEAR(s.size_s, -1.0, 0.1);  // medians over 300 s either side, the window that holds the loss among them
    EXPECT_GE(s.from_s, 120.0);
    EXPECT_LE(s.to_s, 180.0);
    EXPECT_NEAR(s.to_s - s.from_s, 15.0, 0.01);
    EXPECT_LE(s.from_s, 150.0 + 15.0);
    EXPECT_GE(s.to_s, 150.0 - 15.0);
}

TEST(RecordingCheck, JudgesALossTooSmallForTheTimelineClean) {
    Codes x = make_band({});
    delete_samples(x, 150.0, 1600);  // 0.1 s: under the 0.3 s threshold
    const Checked c = check(x);
    EXPECT_EQ(c.verdict.verdict, "clean") << c.verdict.evidence;
    EXPECT_NEAR(c.chosen()->coarse.total_change_s, -0.1, 0.05);
}

TEST(RecordingCheck, FindsASpliceThatAlsoLosesSamplesAs20m1855ZDid) {
    Codes x = make_band({});
    delete_samples(x, 120.0, 12800);                     // 0.8 s lost at 120 s
    copy_at_lag(x, 120 * 16000, 8000, 16128, 0.0, 0.0);  // then 0.5 s of stale samples 1.008 s old
    const Checked c = check(x);
    EXPECT_EQ(c.verdict.verdict, "spliced and losing samples") << c.verdict.evidence;
    EXPECT_NEAR(c.chosen()->coarse.total_change_s, -0.8, 0.1);
    ASSERT_FALSE(c.repeats.runs.empty());
    for (const RepeatRun& r : c.repeats.runs) {
        EXPECT_EQ(r.lag, 16128);
        EXPECT_NEAR(r.gain_db, 0.0, 0.01);
    }
}

TEST(RecordingCheck, FindsATimeBaseShortThroughoutByItsFoldPeriod) {
    // 5 % of the samples missing evenly (N2GZ lost about 6 %): the slots repeat every 14.25 s of file time.
    const Codes x = make_band({.period_s = 14.25});
    const Checked c = check(x);
    EXPECT_EQ(c.verdict.verdict, "losing samples") << c.verdict.evidence;
    const Ft8Result* f = c.chosen();
    ASSERT_NE(f, nullptr);
    // The fold resolves about a profile bin (14.25 s / 300) over the 21 periods of 300 s: 2 ms, more with the stations'
    // offsets; an hour resolves 12 times finer.
    EXPECT_NEAR(f->best_period_s, 14.25, 0.02);
    EXPECT_NEAR(f->period_rate_ppm(), -50000.0, 1500.0);
    EXPECT_LT(f->coarse.total_change_s, -5.0);
}

TEST(RecordingCheck, FindsZeroRunsFrozenRunsAndClippedCodes) {
    Codes x = make_band({.seconds = 60.0});
    for (std::uint64_t k = 50 * 16000; k < 50 * 16000 + 160; ++k) x.iq[2 * k] = x.iq[2 * k + 1] = 0;
    for (std::uint64_t k = 20 * 16000; k < 20 * 16000 + 15; ++k) x.iq[2 * k] = x.iq[2 * k + 1] = 0;  // under 16: not a run
    for (std::uint64_t k = 30 * 16000; k < 30 * 16000 + 40; ++k) {
        x.iq[2 * k] = 123;
        x.iq[2 * k + 1] = -45;
    }
    for (std::uint64_t k = 40 * 16000; k < 40 * 16000 + 5; ++k) x.iq[2 * k] = 32767;
    for (std::uint64_t k = 41 * 16000; k < 41 * 16000 + 3; ++k) x.iq[2 * k + 1] = -32768;
    const CheapChecks c = cheap_checks(x);
    ASSERT_EQ(c.zero_runs.size(), 1u);
    EXPECT_EQ(c.zero_runs[0].start, 50u * 16000);
    EXPECT_EQ(c.zero_runs[0].length, 160u);
    EXPECT_EQ(c.zero_run_samples, 160u);
    EXPECT_GE(c.zero_samples, 175u);
    ASSERT_EQ(c.frozen_runs.size(), 1u);
    EXPECT_EQ(c.frozen_runs[0].start, 30u * 16000);
    EXPECT_EQ(c.frozen_runs[0].length, 40u);
    EXPECT_EQ(c.clipped_i, 5u);
    EXPECT_EQ(c.clipped_q, 3u);
    EXPECT_EQ(c.max_abs_code, 32768);
    const ReportHints none;
    const RepeatResult rep = find_repeats(x, c.q_eff_codes, std::nullopt);
    const Verdict v = judge({&c, &rep, nullptr, &none, kRate});
    EXPECT_NE(v.evidence.find("1 zero runs >= 16 samples, 10.0 ms"), std::string::npos) << v.evidence;
    EXPECT_NE(v.evidence.find("8 clipped codes"), std::string::npos) << v.evidence;
    EXPECT_NE(v.evidence.find("1 frozen runs"), std::string::npos) << v.evidence;
}

TEST(RecordingCheck, FindsTheStepOfAQuantizationScaledUpAndKeepsItsThreshold) {
    // A recording scaled up after quantization (N2GZ's +32 dB) occupies every q-th code: q_eff is q.
    Codes x = make_band({.seconds = 30.0});
    for (std::int16_t& v : x.iq) v = static_cast<std::int16_t>(std::clamp(v * 8, -32768, 32767));
    EXPECT_NEAR(effective_step(x), 8.0, 0.5);
}

TEST(RecordingCheck, ReadsTheRunReportAndTheRecordingsNote) {
    std::istringstream report(
        "recording: SDRplay RSP1A\ncenter_hz: 14050000.0\nstream_start_utc: none\nwall_s: 4204.11\npipeline_lost_samples: 0\n"
        "radio_received_samples: 806748768\nrecording_dropped: 0\n"
        "transport: wall 5.03 s, stream 2.98 s: record=C:\\x\\20m.wav\n"
        "transport: wall 4205.06 s, stream 4200.84 s: stoprecord\ntrack 1 freq_hz 1 text record=\n");
    const RunReport r = parse_run_report(report);
    ASSERT_TRUE(r.wall_s && r.radio_received_samples && r.wall_record_s && r.wall_stop_s);
    EXPECT_DOUBLE_EQ(*r.center_hz, 14050000.0);
    EXPECT_FALSE(r.stream_start_unix_ms);
    const ReportHints h = report_hints(r, 192000.0, 805964418);  // 20 m 2026-11-18 1855Z's numbers
    EXPECT_NEAR(*h.wall_minus_delivered_s, 2.29, 0.005);
    EXPECT_NEAR(*h.wall_record_to_stop_s, 4200.03, 1e-9);
    EXPECT_NEAR(*h.wall_minus_file_s, 2.30, 0.005);
    EXPECT_NEAR(*h.wall_minus_stream_s, 4200.03 - 4197.86, 1e-9);
    std::istringstream note("\xEF\xBB\xBF" "file: 20m.wav\ncenter_khz: 14050\n"
                            "recording_start_utc: 2026-11-18T18:55:05.440Z (launch + 5.03 s)\n");
    const RecordingNote n = parse_recording_note(note);
    EXPECT_DOUBLE_EQ(*n.center_hz, 14050000.0);
    EXPECT_EQ(*n.recording_start_unix_ms, kz4ap::unix_ms_from_civil(2026, 11, 18, 18, 55, 5, 440));
    EXPECT_FALSE(parse_iso_utc("none"));
    EXPECT_EQ(*parse_iso_utc("2017-08-21T18:00:00Z"), kz4ap::unix_ms_from_civil(2017, 8, 21, 18, 0, 0, 0));
}

TEST(RecordingCheck, UsesTheReportOnlyAsAHint) {
    const Codes x = make_band({.seconds = 150.0});
    Checked c = check(x);
    ReportHints h;
    h.wall_minus_file_s = 1.5;  // the report says 1.5 s were lost; the timeline says none
    Verdict v = judge({&c.cheap, &c.repeats, c.chosen(), &h, kRate});
    EXPECT_EQ(v.verdict, "clean") << v.evidence;
    EXPECT_NE(v.evidence.find("disagrees; the FT8 timeline decides"), std::string::npos) << v.evidence;
    // Without FT8 the same hint makes the verdict unknown; without a hint, clean by the repeat search and cheap checks only.
    v = judge({&c.cheap, &c.repeats, nullptr, &h, kRate});
    EXPECT_EQ(v.verdict, "unknown") << v.evidence;
    const ReportHints none;
    v = judge({&c.cheap, &c.repeats, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "clean (repeat search and cheap checks only)") << v.evidence;
}

// ---- the program
void put_u16(std::string& b, std::uint16_t v) {
    b.push_back(static_cast<char>(v & 0xFF));
    b.push_back(static_cast<char>(v >> 8));
}
void put_u32(std::string& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

void write_wav(const fs::path& path, const Codes& x, int bits = 16) {
    std::string data;
    for (const std::int16_t v : x.iq) {
        if (bits == 24) data.push_back(0);
        put_u16(data, static_cast<std::uint16_t>(v));
    }
    std::string fmt;
    put_u16(fmt, 1);
    put_u16(fmt, 2);
    put_u32(fmt, static_cast<std::uint32_t>(kRate));
    put_u32(fmt, static_cast<std::uint32_t>(kRate * 2 * bits / 8));
    put_u16(fmt, static_cast<std::uint16_t>(2 * bits / 8));
    put_u16(fmt, static_cast<std::uint16_t>(bits));
    std::string body = "WAVEfmt ";
    put_u32(body, static_cast<std::uint32_t>(fmt.size()));
    body += fmt + "data";
    put_u32(body, static_cast<std::uint32_t>(data.size()));
    body += data;
    std::string file = "RIFF";
    put_u32(file, static_cast<std::uint32_t>(body.size()));
    file += body;
    std::ofstream(path, std::ios::binary).write(file.data(), static_cast<std::streamsize>(file.size()));
}

std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

class RecordingCheckTool : public ::testing::Test {
protected:
    fs::path dir_;
    void SetUp() override {
        dir_ = kz4ap::test::temp_path(std::string("kz4ap_reccheck_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(dir_);
        fs::create_directories(dir_);
    }
    void TearDown() override {
        std::error_code ignored;
        fs::remove_all(dir_, ignored);
    }
    struct Outcome { int status = -1; std::string out, err; };
    Outcome run(const std::vector<std::string>& arguments) {
        std::string command = quoted(fs::path(KZ4AP_RECORDING_CHECK_EXE).make_preferred().string());
        for (const std::string& a : arguments) command += " " + quoted(a);
        const fs::path out = dir_ / "stdout.txt", err = dir_ / "stderr.txt";
        command += " > " + quoted(out.string()) + " 2> " + quoted(err.string());
#ifdef _WIN32
        command = "\"" + command + "\"";  // cmd /c removes the first and the last quote of a command that has more
#endif
        const int raw = std::system(command.c_str());
        Outcome o;
#ifdef _WIN32
        o.status = raw;
#else
        o.status = WIFEXITED(raw) ? WEXITSTATUS(raw) : -1;
#endif
        o.out = slurp(out);
        o.err = slurp(err);
        return o;
    }
    void expect_refused(const std::vector<std::string>& arguments, const std::string& message) {
        const Outcome o = run(arguments);
        EXPECT_EQ(o.status, 1) << o.err;
        EXPECT_EQ(o.out, "");
        EXPECT_EQ(std::count(o.err.begin(), o.err.end(), '\n'), 1) << o.err;
        EXPECT_NE(o.err.find(message), std::string::npos) << o.err;
    }
};

TEST_F(RecordingCheckTool, RefusesBadArgumentsAndAFileThatIsNot16Bit) {
    const std::string missing = (dir_ / "none.wav").string(), out = (dir_ / "out").string();
    expect_refused({missing}, "--out DIR is required");
    expect_refused({missing, "--out"}, "--out needs a value");
    expect_refused({missing, "--out", out, "--width", "3"}, "unknown option --width");
    expect_refused({missing, "--out", out, "--center-hz", "7x"}, "--center-hz needs a finite number");
    expect_refused({missing, "--out", out, "--start-utc", "noon"}, "--start-utc needs a UTC time");
    expect_refused({missing, "--out", out}, "cannot open");
    const fs::path wide = dir_ / "wide.wav";
    write_wav(wide, make_band({.seconds = 1.0}), 24);
    expect_refused({wide.string(), "--out", out}, "needs 16-bit PCM samples");
}

TEST_F(RecordingCheckTool, ChecksARecordingWithItsNoteAndReportBesideIt) {
    Codes x = make_band({.seconds = 240.0});
    delete_samples(x, 120.0, 16000);
    const fs::path wav = dir_ / "20m_20261209_1200Z_14077kHz.wav";  // the center from the name
    write_wav(wav, x);
    std::ofstream(dir_ / "20m_20261209_1200Z_14077kHz.txt") << "center_khz: 14077\nrecording_start_utc: 2026-12-09T12:00:03.250Z (launch + 5 s)\n";
    const double length = static_cast<double>(x.samples()) / kRate;
    std::ofstream(dir_ / "20m_20261209_1200Z_14077kHz-report.txt")
        << "wall_s: " << length + 6.0 << "\nradio_received_samples: " << x.samples() << "\npipeline_lost_samples: 0\nrecording_dropped: 0\n"
        << "transport: wall 5.00 s, stream 4.90 s: record=x.wav\ntransport: wall " << 5.0 + length + 1.0 << " s, stream "
        << 4.90 + length << " s: stoprecord\n";
    const fs::path out = dir_ / "out";
    const Outcome o = run({wav.string(), "--out", out.string(), "--name", "rec"});
    ASSERT_EQ(o.status, 0) << o.err;
    const std::string row = slurp(out / "rec.check.csv");
    EXPECT_NE(row.find("\nrec,losing samples,"), std::string::npos) << row;
    EXPECT_NE(row.find(",2026-12-09T12:00:03.250Z,note,14077000,file name,"), std::string::npos) << row;
    EXPECT_NE(row.find("wall minus file length +1.00 s"), std::string::npos) << row;
    EXPECT_NE(row.find("kz4ap-recording-check "), std::string::npos) << row;
    for (const char* f : {"rec.runs.csv", "rec.timeline.csv", "rec.steps.csv", "rec.code-runs.csv"}) EXPECT_TRUE(fs::exists(out / f)) << f;
    const std::string steps = slurp(out / "rec.steps.csv");
    EXPECT_EQ(std::count(steps.begin(), steps.end(), '\n'), 2) << steps;  // the header and one step
    EXPECT_NE(o.out.find("rec: losing samples"), std::string::npos) << o.out;
}

}  // namespace
