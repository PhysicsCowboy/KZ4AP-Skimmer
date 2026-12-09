// The offline recording check (rec-check-1): on generated I/Q at 16 000 samples/s (white noise, three steady carriers and an
// FT8-like band of stations keyed 0.5 to 13.14 s into each 15 s UTC slot), each fault the audit found is injected and must be
// found: copies at a lag with a gain and a phase (the audit's positive controls in spirit; across the search's chunk
// boundary; on a quantization scaled up), deleted samples (a net loss, its place, steps less than 300 s apart, a gradual
// loss, losses that add up to more than 7.5 s within a coarse window), a time gain, a time base short throughout (N2GZ's),
// zero runs, frozen runs and clipping; the clean signal must be judged clean. The verdict's rules are also tested on
// timelines made by hand. The tool itself runs as a program (exit status, the files it writes, the sidecars it reads, the
// options it records, an injected test) and refuses bad arguments; the mapped file must give the readers' codes.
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
        const std::uint64_t o0 = std::max(r.start, dst), o1 = std::min(r.end, dst + len);
        covered += o1 > o0 ? o1 - o0 : 0;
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
    EXPECT_NEAR(s.size_s, -1.0, 0.06);  // medians of the windows before and after the change, up to 300 s each
    EXPECT_LT(s.size_err_s, 0.03);
    // Its place: between the centers of two windows one window step (15 s) apart, give or take the 1 s a window whose
    // center lies near the loss may read either level by (here the loss is 0.016 s before a center).
    EXPECT_FALSE(s.gradual);
    EXPECT_LE(s.from_s, 150.0 + 1.0);
    EXPECT_GE(s.to_s, 150.0 - 1.0);
    EXPECT_NEAR(s.to_s - s.from_s, 15.0, 0.01);
    EXPECT_LT(s.local_change_s, -0.5);  // the largest change between adjacent windows carries most of it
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
    // The runs are dropouts; 8 clipped codes of 1.92e6 (4.2e-6) are under the 1e-5 that makes clipping.
    EXPECT_EQ(v.verdict, "dropouts (no FT8 check)") << v.evidence;
    EXPECT_EQ(dropouts(c, kRate), (std::pair<std::uint64_t, std::uint64_t>{2, 200}));
}

TEST(RecordingCheck, IgnoresRunsAtStartUpAndJudgesClippingByItsShare) {
    Codes x = make_band({.seconds = 20.0});
    for (std::uint64_t k = 100; k < 100 + 400; ++k) x.iq[2 * k] = x.iq[2 * k + 1] = 0;  // 25 ms from 6 ms: start-up
    for (std::uint64_t k = 1500; k < 1500 + 20; ++k) {                                // frozen, starting at 94 ms
        x.iq[2 * k] = 7;
        x.iq[2 * k + 1] = 7;
    }
    const ReportHints none;
    RepeatResult searched;
    searched.searched = true;
    CheapChecks c = cheap_checks(x);
    ASSERT_EQ(c.zero_runs.size(), 1u);
    ASSERT_EQ(c.frozen_runs.size(), 1u);
    Verdict v = judge({&c, &searched, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "clean (no FT8 check)") << v.evidence;
    EXPECT_NE(v.evidence.find("1 zero runs >= 16 samples in the first 0.1 s, 25.0 ms (start-up, ignored)"), std::string::npos)
        << v.evidence;
    // A frozen run that starts at 0.1 s is a dropout.
    for (std::uint64_t k = 1600; k < 1600 + 20; ++k) {
        x.iq[2 * k] = 9;
        x.iq[2 * k + 1] = 9;
    }
    c = cheap_checks(x);
    v = judge({&c, &searched, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "dropouts (no FT8 check)") << v.evidence;
    // Clipping: 3 codes in 640 000 (4.7e-6) are under 1e-5; 7 (1.1e-5) are over it.
    c.clipped_i = 3;
    v = judge({&c, &searched, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "dropouts (no FT8 check)") << v.evidence;
    c.clipped_q = 4;
    v = judge({&c, &searched, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "dropouts, clipping (no FT8 check)") << v.evidence;
    c.zero_runs.clear();
    c.frozen_runs.clear();
    v = judge({&c, &searched, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "clipping (no FT8 check)") << v.evidence;
    v = judge({&c, nullptr, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "clipping (no repeat search, no FT8 check)") << v.evidence;
}

TEST(RecordingCheck, TellsChanceRunsInAQuietFileFromAZeroFill) {
    // White noise of 0.3 codes rms per component: 90.4 % of the codes are 0, so a sample after (0, 0) is (0, 0) again with
    // p = 0.9044^2 = 0.818 and runs of 16 zeros occur by chance (N P(v) (1 - p) p^15 with P(v) = p, about 2 300 in 20 s);
    // zero fills of 400 samples do not (N p^399 is about 1e-29). In a loud file, zero fills 20 ms apart (the clusters
    // N2GZ's file shows) stay
    // dropouts: each lies in the other's neighborhood, where (0, 0) otherwise never occurs, and left in it would make p 1.
    Codes x;
    x.rate_hz = kRate;
    const std::uint64_t n = 20 * 16000;
    x.iq.resize(2 * n);
    std::mt19937_64 rng(5);
    for (std::uint64_t k = 0; k < n; ++k) {
        const double r = std::sqrt(-2.0 * std::log(1.0 - uniform01(rng))), a = 2 * std::numbers::pi * uniform01(rng);
        x.iq[2 * k] = static_cast<std::int16_t>(std::lround(0.3 * r * std::cos(a)));
        x.iq[2 * k + 1] = static_cast<std::int16_t>(std::lround(0.3 * r * std::sin(a)));
    }
    RepeatResult searched;
    searched.searched = true;
    const ReportHints none;
    CheapChecks c = cheap_checks(x);
    ASSERT_GE(c.zero_runs.size(), 100u);  // chance runs
    for (const CodeRun& r : c.zero_runs) {
        EXPECT_NEAR(r.p_equal, 0.818, 0.015);  // pass 1 alone gives about 0.79
        EXPECT_GT(r.chance_expected, 0.01) << r.start << " " << r.length;
    }
    Verdict v = judge({&c, &searched, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "clean (no FT8 check)") << v.evidence;
    EXPECT_NE(v.evidence.find("likely chance"), std::string::npos) << v.evidence;
    // Zero fills of 400 samples (25 ms) at 10 s and 10.045 s (20 ms apart) are dropouts.
    for (const std::uint64_t at : {10 * 16000, 10 * 16000 + 720})
        for (std::uint64_t k = at; k < at + 400; ++k) x.iq[2 * k] = x.iq[2 * k + 1] = 0;
    x.iq[2 * (10 * 16000 + 400)] = 1;  // a nonzero sample after each fill, so the fills stay two runs
    x.iq[2 * (10 * 16000 + 1120)] = 1;
    c = cheap_checks(x);
    int fills = 0;
    for (const CodeRun& r : c.zero_runs)
        if (r.length >= 400) {
            ++fills;
            EXPECT_LT(r.chance_expected, 1e-20) << r.start;
            EXPECT_NEAR(r.p_equal, 0.818, 0.015) << r.start;
        }
    EXPECT_EQ(fills, 2);
    EXPECT_EQ(dropouts(c, kRate).first, 2u);
    // The same fills in loud noise (100 codes rms): no (0, 0) outside them, so p = 0 and both are dropouts.
    auto in_fill = [](std::uint64_t k) {
        return (k >= 10 * 16000 && k < 10 * 16000 + 400) || (k >= 10 * 16000 + 720 && k < 10 * 16000 + 1120);
    };
    for (std::uint64_t k = 0; k < n; ++k)
        if (!in_fill(k)) {
            const double r = std::sqrt(-2.0 * std::log(1.0 - uniform01(rng))), a = 2 * std::numbers::pi * uniform01(rng);
            x.iq[2 * k] = static_cast<std::int16_t>(std::lround(100.0 * r * std::cos(a)));
            x.iq[2 * k + 1] = static_cast<std::int16_t>(std::lround(100.0 * r * std::sin(a)));
        }
    c = cheap_checks(x);
    ASSERT_EQ(c.zero_runs.size(), 2u);
    for (const CodeRun& r : c.zero_runs) {
        EXPECT_EQ(r.p_equal, 0.0) << r.start;
        EXPECT_EQ(r.chance_expected, 0.0) << r.start;
    }
    EXPECT_EQ(dropouts(c, kRate).first, 2u);
    v = judge({&c, &searched, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "dropouts (no FT8 check)") << v.evidence;
}

TEST(RecordingCheck, JudgesFrozenRunsByTheirValuesChanceAndARunEndingTheFileAsATruncation) {
    // Quiet noise about a DC offset: I = round(0.3 n + 1), Q = round(0.3 n), so (1, 0) is the commonest value, P = 0.818,
    // and frozen runs of it occur by chance (p = 0.818 > 0). A frozen fill of 400 samples of (1, 0) at 10 s is a dropout
    // (N p^399 about 1e-29); 320 samples of zeros ending the file are a truncation, reported, not a dropout.
    Codes x;
    x.rate_hz = kRate;
    const std::uint64_t n = 20 * 16000;
    x.iq.resize(2 * n);
    std::mt19937_64 rng(9);
    for (std::uint64_t k = 0; k < n; ++k) {
        const double r = std::sqrt(-2.0 * std::log(1.0 - uniform01(rng))), a = 2 * std::numbers::pi * uniform01(rng);
        x.iq[2 * k] = static_cast<std::int16_t>(std::lround(0.3 * r * std::cos(a) + 1.0));
        x.iq[2 * k + 1] = static_cast<std::int16_t>(std::lround(0.3 * r * std::sin(a)));
    }
    RepeatResult searched;
    searched.searched = true;
    const ReportHints none;
    CheapChecks c = cheap_checks(x);
    ASSERT_GE(c.frozen_runs.size(), 100u);  // chance runs of (1, 0)
    for (const CodeRun& r : c.frozen_runs) {
        EXPECT_NEAR(r.p_equal, 0.818, 0.015) << r.start;
        EXPECT_GT(r.chance_expected, 0.01) << r.start << " " << r.length;
    }
    EXPECT_EQ(judge({&c, &searched, nullptr, &none, kRate}).verdict, "clean (no FT8 check)");
    for (std::uint64_t k = 10 * 16000; k < 10 * 16000 + 400; ++k) {
        x.iq[2 * k] = 1;
        x.iq[2 * k + 1] = 0;
    }
    x.iq[2 * (10 * 16000 + 400)] = 5;  // the fill's end
    x.iq[2 * (10 * 16000 - 1)] = 5;    // and its start
    for (std::uint64_t k = n - 320; k < n; ++k) x.iq[2 * k] = x.iq[2 * k + 1] = 0;
    x.iq[2 * (n - 321)] = 5;
    c = cheap_checks(x);
    int fills = 0;
    for (const CodeRun& r : c.frozen_runs)
        if (r.length >= 400) {
            ++fills;
            EXPECT_NEAR(r.p_equal, 0.818, 0.015);  // the fill itself left out
            EXPECT_LT(r.chance_expected, 1e-20);
            EXPECT_TRUE(is_dropout(r, kRate));
        }
    EXPECT_EQ(fills, 1);
    ASSERT_FALSE(c.zero_runs.empty());
    const CodeRun& tail = c.zero_runs.back();
    EXPECT_EQ(tail.start + tail.length, n);
    EXPECT_TRUE(tail.ends_file);
    EXPECT_FALSE(is_dropout(tail, kRate));
    EXPECT_EQ(dropouts(c, kRate).first, 1u);
    const Verdict v = judge({&c, &searched, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "dropouts (no FT8 check)") << v.evidence;
    EXPECT_NE(v.evidence.find("a zero run of 320 samples ends the file, 20.0 ms (truncation, not a dropout)"), std::string::npos)
        << v.evidence;
}

TEST(RecordingCheck, FindsTheStepOfAQuantizationScaledUpAndKeepsItsThreshold) {
    // A recording scaled up after quantization (N2GZ's +32 dB re unity gain) occupies every 8th code: q_eff is 8, and a copy rounded to
    // codes before the scaling leaves 8 x 0.41 = 3.3 codes rms per complex sample, over the 3 codes a step of 1 accepts.
    Codes x = make_band({.seconds = 30.0});
    const std::uint64_t dst = 10 * 16000, len = 8000, lag = 50000;
    copy_at_lag(x, dst, len, lag, -1.5, 40.0);
    for (std::int16_t& v : x.iq) v = static_cast<std::int16_t>(std::clamp(v * 8, -32768, 32767));
    const CheapChecks c = cheap_checks(x);
    EXPECT_NEAR(c.q_eff_codes, 8.0, 0.5);
    const Spectra sp = spectra(x, kCenterHz);
    ASSERT_TRUE(sp.have_floor);
    const RepeatResult at_q = find_repeats(x, c.q_eff_codes, sp.floor_p5_codes);
    EXPECT_DOUBLE_EQ(at_q.accept_resid_rms_codes, 3.0 * c.q_eff_codes);  // 0.35 x the floor (about 400 codes) is larger
    std::uint64_t covered = 0;
    for (const RepeatRun& r : at_q.runs) {
        EXPECT_EQ(r.lag, static_cast<std::int64_t>(lag));  // no false runs at q = 8
        const std::uint64_t o0 = std::max(r.start, dst), o1 = std::min(r.end, dst + len);
        covered += o1 > o0 ? o1 - o0 : 0;
    }
    EXPECT_GE(covered, len * 95 / 100);
    // With a step of 1 the same copy is rejected: the threshold must scale with q_eff.
    const RepeatResult at_1 = find_repeats(x, 1.0, sp.floor_p5_codes);
    EXPECT_DOUBLE_EQ(at_1.accept_resid_rms_codes, 3.0);
    EXPECT_TRUE(at_1.runs.empty());
}

TEST(RecordingCheck, FindsCopiesAcrossTheSearchsChunkBoundary) {
    // The search works in chunks of 4 194 304 samples (262.144 s here); a copy that straddles the boundary, and a copy of
    // it whose source therefore straddles it, must be found to the sample (the second also at lag 50 000 from the first's
    // source: a copy of a copy).
    Codes x = make_band({});
    constexpr std::uint64_t kChunk = 4194304, len = 1000, dst1 = kChunk - 300, dst2 = dst1 + 30000;
    copy_at_lag(x, dst1, len, 20000, -1.0, 70.0);
    copy_at_lag(x, dst2, len, 30000, 0.0, -120.0);
    const CheapChecks c = cheap_checks(x);
    const Spectra sp = spectra(x, kCenterHz);
    const RepeatResult rep = find_repeats(x, c.q_eff_codes, sp.floor_p5_codes);
    ASSERT_EQ(rep.runs.size(), 3u);
    for (const auto& [lag, dst] : {std::pair<std::int64_t, std::uint64_t>{20000, dst1}, {30000, dst2}, {50000, dst2}}) {
        const auto r = std::find_if(rep.runs.begin(), rep.runs.end(), [&](const RepeatRun& q) { return q.lag == lag; });
        ASSERT_NE(r, rep.runs.end()) << "lag " << lag;
        EXPECT_EQ(r->start, dst) << "lag " << lag;
        EXPECT_EQ(r->end, dst + len) << "lag " << lag;
    }
}

// The FT8 part alone (the repeat search marked as run and empty), for the timeline tests.
Checked check_ft8(const Codes& x) {
    Checked c;
    c.cheap = cheap_checks(x);
    c.spectra = spectra(x, kCenterHz);
    c.repeats.searched = true;
    c.ft8 = ft8_timelines(c.spectra, kStartSOfDay);
    const ReportHints none;
    c.verdict = judge({&c.cheap, &c.repeats, chosen_dial(c.ft8), &none, x.rate_hz});
    return c;
}

TEST(RecordingCheck, MeasuresStepsLessThan300sApartEachBetweenItsNeighbors) {
    Codes x = make_band({.seconds = 420.0});
    delete_samples(x, 240.0, 8000);   // 0.5 s lost at 240 s (239 s once the next is deleted)
    delete_samples(x, 120.0, 16000);  // and 1.0 s at 120 s
    const Checked c = check_ft8(x);
    EXPECT_EQ(c.verdict.verdict, "losing samples") << c.verdict.evidence;
    const Ft8Result* f = c.chosen();
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(f->fine.steps.size(), 2u) << c.verdict.evidence;
    const TimelineStep &s0 = f->fine.steps[0], &s1 = f->fine.steps[1];
    EXPECT_NEAR(s0.size_s, -1.0, 0.06);  // medians over 300 s would count the other step in part
    EXPECT_NEAR(s1.size_s, -0.5, 0.06);
    EXPECT_LE(s0.from_s, 120.0 + 1.0);
    EXPECT_GE(s0.to_s, 120.0 - 1.0);
    EXPECT_LE(s1.from_s, 239.0 + 1.0);
    EXPECT_GE(s1.to_s, 239.0 - 1.0);
    EXPECT_NEAR(s0.size_s + s1.size_s, f->coarse.total_change_s, 0.06);
}

TEST(RecordingCheck, CoversLossesLessThanAWindowRunApartWithOneSpanAndListsTheParts) {
    // 0.8 s lost at 210 s and 3.0 s at 255 s, 45 s apart (three windows, under the detector's 5): one detector run, which
    // the level-line-level fit alone placed at the larger loss and sized as both (the HDSDR file, 210-315 s).
    Codes x = make_band({.seconds = 540.0});
    delete_samples(x, 255.0, 48000);
    delete_samples(x, 210.0, 12800);
    const Checked c = check_ft8(x);
    const Ft8Result* f = c.chosen();
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(f->fine.steps.size(), 1u) << c.verdict.evidence;
    const TimelineStep& s = f->fine.steps[0];
    EXPECT_TRUE(s.gradual);
    EXPECT_NEAR(s.size_s, -3.8, 0.1);
    EXPECT_LE(s.from_s, 210.0 + 1.0);  // the span covers both losses (the second at 254.2 s once the first is deleted)
    EXPECT_GE(s.to_s, 254.2 - 1.0);
    ASSERT_EQ(s.parts.size(), 2u) << c.verdict.evidence;
    EXPECT_NEAR(s.parts[0].change_s, -0.8, 0.15);  // one window pair: its scatter, not a median's
    EXPECT_NEAR(s.parts[1].change_s, -3.0, 0.15);
    EXPECT_LE(s.parts[0].from_s, 210.0 + 1.0);
    EXPECT_GE(s.parts[0].to_s, 210.0 - 1.0);
    EXPECT_LE(s.parts[1].from_s, 254.2 + 1.0);
    EXPECT_GE(s.parts[1].to_s, 254.2 - 1.0);
    EXPECT_NE(c.verdict.evidence.find("2 parts"), std::string::npos) << c.verdict.evidence;
    // Over 0.75 s, so certain on its own; the register's text lists the parts.
    EXPECT_FALSE(step_uncertain(s, &c.repeats, kRate));
    EXPECT_NE(step_text(s, &c.repeats, kRate).find(" parts "), std::string::npos) << step_text(s, &c.repeats, kRate);
    // A change of 0.5 s is uncertain on its own, unless a repeated run lies within 15 s of its span.
    TimelineStep small;
    small.from_s = 300.0;
    small.to_s = 315.0;
    small.size_s = -0.5;
    RepeatResult rr;
    rr.searched = true;
    EXPECT_TRUE(step_uncertain(small, &rr, kRate));
    EXPECT_NE(step_text(small, &rr, kRate).find(" uncertain"), std::string::npos);
    rr.runs.push_back({.start = 329 * 16000, .end = 330 * 16000});
    EXPECT_FALSE(step_uncertain(small, &rr, kRate));
    rr.runs[0] = {.start = 331 * 16000, .end = 332 * 16000};
    EXPECT_TRUE(step_uncertain(small, &rr, kRate));
}

TEST(RecordingCheck, ReportsAGradualChangeAsOneSpan) {
    Codes x = make_band({.seconds = 420.0});
    for (int k = 5; k >= 0; --k) delete_samples(x, 150.0 + 15.0 * k, 1600);  // 0.1 s lost each slot from 150 to 224.5 s
    const Checked c = check_ft8(x);
    const Ft8Result* f = c.chosen();
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(f->fine.steps.size(), 1u) << c.verdict.evidence;
    const TimelineStep& s = f->fine.steps[0];
    EXPECT_TRUE(s.gradual);
    EXPECT_NEAR(s.size_s, -0.6, 0.08);
    EXPECT_LE(s.from_s, 165.0);
    EXPECT_GE(s.to_s, 210.0);
    EXPECT_NEAR(f->coarse.total_change_s, -0.6, 0.08);
}

TEST(RecordingCheck, JudgesATimeGainUnknown) {
    // 1 s of fresh noise inserted at 150 s: the file gains time, which no loss of samples explains.
    Codes x = make_band({});
    const Codes extra = make_band({.seconds = 1.0, .seed = 99});
    x.iq.insert(x.iq.begin() + 2 * 150 * 16000, extra.iq.begin(), extra.iq.end());
    const Checked c = check_ft8(x);
    EXPECT_EQ(c.verdict.verdict, "unknown") << c.verdict.evidence;
    EXPECT_NEAR(c.chosen()->coarse.total_change_s, 1.0, 0.06);
}

TEST(RecordingCheck, UnwrapsTheCoarseTimelineSlotToSlot) {
    // 3 s lost in each of 4 slots running (12 s within 45 s): the 8-slot timeline's windows, 60 s apart, would read the
    // change as +3 s; the 2-slot timeline, one slot apart, follows it, and the 8-slot one is unwrapped onto it.
    Codes x = make_band({.seconds = 1320.0});
    for (int k = 3; k >= 0; --k) delete_samples(x, 600.0 + 18.0 * k, 48000);  // at 600, 615, 630 and 645 s of the file
    const Checked c = check_ft8(x);
    const Ft8Result* f = c.chosen();
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(f->coarse.fold_slots, 8);
    EXPECT_NEAR(f->fine.total_change_s, -12.0, 0.1);
    EXPECT_NEAR(f->coarse.total_change_s, -12.0, 0.1);
    EXPECT_EQ(c.verdict.verdict, "losing samples") << c.verdict.evidence;
}

// A timeline result made by hand, for the verdict's rules.
Ft8Result synthetic_ft8(double net_s, double step_threshold_s, double period_ppm, int fold_slots = 8, double span_s = 3600.0) {
    Ft8Result r;
    r.dial_khz = 14074;
    r.coarse.fold_slots = fold_slots;
    r.coarse.has_stats = true;
    r.coarse.used = 100;
    r.coarse.step_threshold_s = step_threshold_s;
    r.coarse.total_change_s = net_s;
    r.coarse.span_s = span_s;
    r.fine.fold_slots = 2;
    r.best_period_s = 15.0 * (1.0 + period_ppm * 1e-6);
    return r;
}

TEST(RecordingCheck, JudgesTheFoldPeriodOnlyWithTheTimeline) {
    const CheapChecks cheap;
    RepeatResult searched;
    searched.searched = true;
    const ReportHints none;
    auto verdict = [&](const Ft8Result& r) { return judge({&cheap, &searched, &r, &none, kRate}); };
    // A net change of -0.4 s with a step threshold of 0.2 s: past -0.3 s, short of the -0.6 s a loss needs alone.
    EXPECT_EQ(verdict(synthetic_ft8(-0.4, 0.2, 0.0)).verdict, "unknown");
    // A fold period 6 000 ppm short implies -0.72 s over 120 s of FT8: a net change of -0.4 s agrees in size (over half),
    // so the loss is decided.
    const Verdict agree = verdict(synthetic_ft8(-0.4, 0.2, -6000.0, 8, 120.0));
    EXPECT_EQ(agree.verdict, "losing samples") << agree.evidence;
    EXPECT_NE(agree.evidence.find("net change is 56 % of the -0.72 s the period implies over 120 s"), std::string::npos)
        << agree.evidence;
    // The same period over 3 600 s implies -21.6 s: -0.4 s agrees in sign only, so the period is doubted: unknown.
    const Verdict small = verdict(synthetic_ft8(-0.4, 0.2, -6000.0));
    EXPECT_EQ(small.verdict, "unknown") << small.evidence;
    EXPECT_NE(small.evidence.find("does not show the -21.60 s the period implies over 3600 s"), std::string::npos)
        << small.evidence;
    // The same period with no net change disagrees with the timeline (an 8-slot fold smears it by only 0.72 s): unknown.
    const Verdict disagree = verdict(synthetic_ft8(0.0, 0.1, -6000.0));
    EXPECT_EQ(disagree.verdict, "unknown") << disagree.evidence;
    // 60 000 ppm short smears an 8-slot fold by 7.2 s: too fast for the timeline to see, so the period decides, even where
    // the net change is large (N2GZ's case: tested first, and said so, not "agrees").
    for (const double net : {0.0, -75.0}) {
        const Verdict blind = verdict(synthetic_ft8(net, 0.1, -60000.0));
        EXPECT_EQ(blind.verdict, "losing samples") << blind.evidence;
        EXPECT_NE(blind.evidence.find("too fast for the timeline to measure"), std::string::npos) << blind.evidence;
    }
    // A gain of time, and a net change between clean and loss, are unknown; a clean timeline is clean.
    EXPECT_EQ(verdict(synthetic_ft8(+0.5, 0.1, 0.0)).verdict, "unknown");
    EXPECT_EQ(verdict(synthetic_ft8(-0.1, 0.1, 0.0)).verdict, "clean");
    // A hinted loss 7.5 s or more beyond the timeline's may be a single loss the timeline read 15 s less: unknown.
    ReportHints h;
    h.wall_minus_file_s = 15.2;
    const Ft8Result flat = synthetic_ft8(0.1, 0.1, 0.0);
    const Verdict wrapped = judge({&cheap, &searched, &flat, &h, kRate});
    EXPECT_EQ(wrapped.verdict, "unknown") << wrapped.evidence;
    EXPECT_NE(wrapped.evidence.find("7.5 s or more beyond the timeline"), std::string::npos) << wrapped.evidence;
    // The auxi chunk's span is a hint too.
    const Verdict auxi = judge({&cheap, &searched, &flat, &none, kRate, 1.2});
    EXPECT_EQ(auxi.verdict, "clean") << auxi.evidence;
    EXPECT_NE(auxi.evidence.find("auxi span minus length +1.20 s (disagrees; the FT8 timeline decides)"), std::string::npos)
        << auxi.evidence;
    // An injected test says so.
    const Verdict injected = judge({&cheap, &searched, &flat, &none, kRate, std::nullopt, 3});
    EXPECT_EQ(injected.verdict, "injected test (3 copies), not a verdict: clean");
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
    // Without FT8 the same hint makes the verdict unknown; without a hint, clean with no FT8 check.
    v = judge({&c.cheap, &c.repeats, nullptr, &h, kRate});
    EXPECT_EQ(v.verdict, "unknown (no FT8 check)") << v.evidence;
    const ReportHints none;
    v = judge({&c.cheap, &c.repeats, nullptr, &none, kRate});
    EXPECT_EQ(v.verdict, "clean (no FT8 check)") << v.evidence;
}

// ---- the program
void put_u16(std::string& b, std::uint16_t v) {
    b.push_back(static_cast<char>(v & 0xFF));
    b.push_back(static_cast<char>(v >> 8));
}
void put_u32(std::string& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}

// A WAV file of the codes: stereo I, Q, or mono (I only); an odd-sized chunk before the data (padded, as RIFF requires)
// so that the data chunk's offset is not a round number.
void write_wav(const fs::path& path, const Codes& x, int bits = 16, int channels = 2) {
    std::string data;
    for (std::size_t k = 0; k < x.iq.size(); ++k) {
        if (channels == 1 && k % 2 == 1) continue;
        if (bits == 24) data.push_back(0);
        put_u16(data, static_cast<std::uint16_t>(x.iq[k]));
    }
    std::string fmt;
    put_u16(fmt, 1);
    put_u16(fmt, static_cast<std::uint16_t>(channels));
    put_u32(fmt, static_cast<std::uint32_t>(kRate));
    put_u32(fmt, static_cast<std::uint32_t>(kRate * channels * bits / 8));
    put_u16(fmt, static_cast<std::uint16_t>(channels * bits / 8));
    put_u16(fmt, static_cast<std::uint16_t>(bits));
    std::string body = "WAVEfmt ";
    put_u32(body, static_cast<std::uint32_t>(fmt.size()));
    body += fmt + "note";
    put_u32(body, 3);
    body += std::string("abc") + '\0';
    body += "data";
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
    expect_refused({missing, "--out", out, "--max-ties", "1.5"}, "--max-ties needs a whole number from 0 to 32");
    expect_refused({missing, "--out", out, "--inject", "3", "-1"}, "--inject needs a whole number from 0 to");
    expect_refused({missing, "--out", out, "--inject", "3", "1e30"}, "--inject needs a whole number from 0 to");
    expect_refused({missing, "--out", out}, "cannot open");
    const fs::path wide = dir_ / "wide.wav";
    write_wav(wide, make_band({.seconds = 1.0}), 24);
    expect_refused({wide.string(), "--out", out}, "needs 16-bit PCM samples");
}

TEST_F(RecordingCheckTool, MapsTheFileToTheSameCodesTheReadersGive) {
    const Codes x = make_band({.seconds = 3.0});
    for (const int channels : {2, 1}) {
        const fs::path wav = dir_ / (channels == 2 ? "iq.wav" : "mono.wav");
        write_wav(wav, x, 16, channels);
        const Codes mapped = read_codes(wav), copied = read_codes_copied(wav);
        ASSERT_NE(mapped.mapped, nullptr) << channels;
        ASSERT_EQ(copied.mapped, nullptr);
        EXPECT_EQ(mapped.channels, channels);
        EXPECT_DOUBLE_EQ(mapped.rate_hz, kRate);
        ASSERT_EQ(mapped.samples(), x.samples());
        ASSERT_EQ(copied.samples(), x.samples());
        std::uint64_t differ = 0;
        for (std::uint64_t k = 0; k < x.samples(); ++k) {
            const int q = channels == 2 ? x.q(k) : 0;
            differ += (mapped.i(k) != x.i(k) || mapped.q(k) != q || copied.i(k) != x.i(k) || copied.q(k) != q) ? 1 : 0;
        }
        EXPECT_EQ(differ, 0u) << channels;
        Codes owned = read_codes(wav);
        owned.own();  // what --inject does before changing the codes
        EXPECT_EQ(owned.mapped, nullptr);
        EXPECT_EQ(owned.iq, copied.iq);
    }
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
    EXPECT_NE(row.find("kz4ap-recording-check " + std::string(kToolVersion) + ",,"), std::string::npos) << row;  // no options
    // Every option that changes a result is recorded; an injected test says so in its verdict.
    const Outcome i = run({wav.string(), "--out", out.string(), "--name", "inj", "--min-rms", "2", "--inject", "3", "1"});
    ASSERT_EQ(i.status, 0) << i.err;
    const std::string irow = slurp(out / "inj.check.csv");
    EXPECT_NE(irow.find("\ninj,\"injected test (3 copies), not a verdict: spliced and losing samples\","), std::string::npos)
        << irow;
    EXPECT_NE(irow.find(",--min-rms 2 --inject 3 1,"), std::string::npos) << irow;
    EXPECT_TRUE(fs::exists(out / "inj.inject.csv"));
    EXPECT_NE(i.out.find("injected copies found (half their length or more): 3/3"), std::string::npos) << i.out;
}

}  // namespace
