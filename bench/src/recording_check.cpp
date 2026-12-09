// The offline check of one recording (rec-check-1): see recording_check.hpp. A port of the scratch audit of 2026-12-09
// (build/rec-audit-1/audit.cpp, ft8an.py, ft8fine.py, period.py) with its thresholds; each is labeled derived, measured or
// heuristic where it is defined. Departures from the audit are marked "Departure:".
#include "recording_check.hpp"

#include "kz4ap/utc_time.hpp"

#include <pocketfft_hdronly.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <numbers>
#include <random>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace kz4ap::reccheck {
namespace {

using u64 = std::uint64_t;
using i64 = std::int64_t;
using u32 = std::uint32_t;
using cd = std::complex<double>;

constexpr double kPi = std::numbers::pi;

// numpy's median: the mean of the two middle values of an even count; NaN when empty.
double median(std::vector<double> v) {
    if (v.empty()) return std::nan("");
    const std::size_t h = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(h), v.end());
    const double upper = v[h];
    if (v.size() % 2 == 1) return upper;
    const double lower = *std::max_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(h));
    return 0.5 * (lower + upper);
}

// numpy's percentile with its default linear interpolation, p in [0, 100].
double percentile(std::vector<double> v, double p) {
    if (v.empty()) return std::nan("");
    std::sort(v.begin(), v.end());
    const double pos = p / 100.0 * static_cast<double>(v.size() - 1);
    const auto lo = static_cast<std::size_t>(std::floor(pos));
    if (lo + 1 >= v.size()) return v.back();
    return v[lo] + (pos - static_cast<double>(lo)) * (v[lo + 1] - v[lo]);
}

// Python's x % p for p > 0: the result in [0, p).
double mod_pos(double x, double p) {
    double r = std::fmod(x, p);
    if (r != 0.0 && r < 0.0) r += p;
    return r;
}

double sign(double x) { return x > 0 ? 1.0 : (x < 0 ? -1.0 : 0.0); }

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
Codes read_codes(const std::filesystem::path& path, WavRecordingInfo* info) {
    Codes x;
    const int channels = wav_channels(path);
    constexpr std::size_t kChunk = 1 << 20;
    if (channels == 2) {
        WavIqReader reader(path);
        if (reader.sample_format() != WavSampleFormat::Int16)
            throw std::runtime_error(path_text(path) + ": needs 16-bit PCM samples (the thresholds are in 16-bit codes)");
        x.rate_hz = reader.sample_rate();
        x.channels = 2;
        if (info) *info = reader.info();
        x.iq.reserve(2 * reader.total_samples());
        std::vector<Sample> buf(kChunk);
        while (true) {
            const std::size_t got = reader.read(buf);
            if (got == 0) break;
            for (std::size_t k = 0; k < got; ++k) {
                // The reader scales a code v to v / 32768 exactly (a float holds every 16-bit code times 2^-15).
                x.iq.push_back(static_cast<std::int16_t>(std::lrint(buf[k].real() * 32768.0f)));
                x.iq.push_back(static_cast<std::int16_t>(std::lrint(buf[k].imag() * 32768.0f)));
            }
        }
    } else if (channels == 1) {
        WavAudioReader reader(path, 0);
        if (reader.sample_format() != WavSampleFormat::Int16)
            throw std::runtime_error(path_text(path) + ": needs 16-bit PCM samples (the thresholds are in 16-bit codes)");
        x.rate_hz = reader.sample_rate();
        x.channels = 1;
        if (info) *info = reader.info();
        x.iq.reserve(2 * reader.total_samples());
        std::vector<float> buf(kChunk);
        while (true) {
            const std::size_t got = reader.read(buf);
            if (got == 0) break;
            for (std::size_t k = 0; k < got; ++k) {
                x.iq.push_back(static_cast<std::int16_t>(std::lrint(buf[k] * 32768.0f)));
                x.iq.push_back(0);
            }
        }
    } else {
        throw std::runtime_error(path_text(path) + ": needs 1 or 2 channels, found " + std::to_string(channels));
    }
    return x;
}

// ---------------------------------------------------------------------------------------------------------------------
double effective_step(const Codes& x) {
    // Heuristic (the audit's): a recording scaled up after quantization (N2GZ's "+32 dB") occupies only every q-th code; its
    // residuals are then in steps of q codes, so the repeat search's threshold scales with q. Measured on the first 5e7
    // samples of I (enough to fill the codes within +-1.5 rms of any of our recordings).
    const u64 m = std::min<u64>(x.samples(), 50'000'000);
    double ss = 0.0;
    for (u64 k = 0; k < m; ++k) ss += static_cast<double>(x.i(k)) * x.i(k);
    const int r = static_cast<int>(std::max(8.0, std::min(1000.0, 1.5 * std::sqrt(ss / static_cast<double>(std::max<u64>(m, 1))))));
    std::vector<char> occ(static_cast<std::size_t>(2 * r + 1), 0);
    for (u64 k = 0; k < m; ++k) {
        const int v = x.i(k);
        if (v >= -r && v <= r) occ[static_cast<std::size_t>(v + r)] = 1;
    }
    int o = 0;
    for (const char c : occ) o += c;
    return (o > 0 && o < r) ? (2.0 * r + 1.0) / o : 1.0;
}

CheapChecks cheap_checks(const Codes& x) {
    CheapChecks c;
    const u64 n = x.samples();
    u64 zrun = 0, zstart = 0, frun = 0, fstart = 0;
    for (u64 k = 0; k < n; ++k) {
        const int i = x.i(k), q = x.q(k);
        if (i == 32767 || i == -32768) ++c.clipped_i;
        if (x.channels == 2 && (q == 32767 || q == -32768)) ++c.clipped_q;
        c.max_abs_code = std::max({c.max_abs_code, std::abs(i), std::abs(q)});
        if (i == 0 && q == 0) {
            ++c.zero_samples;
            if (zrun == 0) zstart = k;
            ++zrun;
        } else {
            if (zrun >= kMinRun) {
                c.zero_runs.push_back({zstart, zrun});
                c.zero_run_samples += zrun;
            }
            zrun = 0;
        }
        const bool same = k > 0 && i == x.i(k - 1) && q == x.q(k - 1) && !(i == 0 && q == 0);
        if (same) {
            if (frun == 0) {
                fstart = k - 1;
                frun = 2;
            } else {
                ++frun;
            }
        } else {
            if (frun >= kMinRun) {
                c.frozen_runs.push_back({fstart, frun});
                c.frozen_run_samples += frun;
            }
            frun = 0;
        }
    }
    if (zrun >= kMinRun) {
        c.zero_runs.push_back({zstart, zrun});
        c.zero_run_samples += zrun;
    }
    if (frun >= kMinRun) {
        c.frozen_runs.push_back({fstart, frun});
        c.frozen_run_samples += frun;
    }
    c.q_eff_codes = effective_step(x);
    return c;
}

// ---------------------------------------------------------------------------------------------------------------------
Spectra spectra(const Codes& x, std::optional<double> center_hz) {
    Spectra s;
    const u64 n = x.samples();
    const double fs = x.rate_hz;
    s.rate_hz = fs;
    int nfft = 1;
    while (fs / nfft > 50.0) nfft <<= 1;  // bins <= 50 Hz (heuristic: resolves the FT8 sub-bands of 250 Hz)
    s.fft_n = nfft;
    s.hop = static_cast<int>(std::lround(fs / 100.0));  // 10 ms frames (heuristic: 1/50 of an FT8 slot's 0.5 s start)
    if (n <= static_cast<u64>(std::max(nfft, 8192)) || s.hop < 1) return s;

    // The FT8 dials whose band lies in the span, in either orientation (the audit's rule: dial + 2 kHz within
    // rate / 2 - 3.5 kHz of the center). Departure: the audit also required rate >= 96 kHz; here any rate with a known center.
    if (center_hz)
        for (const double d : kFt8DialsKhz) {
            const double off = d * 1000.0 - *center_hz;
            if (std::fabs(off + 2000.0) <= fs / 2 - 3500.0 || std::fabs(-off - 2000.0) <= fs / 2 - 3500.0) s.dials_khz.push_back(d);
        }
    struct BinRange { int b0, b1; };
    std::vector<BinRange> ranges;  // [dial][orientation][sub-band 3 .. 10]
    for (const double d : s.dials_khz)
        for (int o = 0; o < 2; ++o)
            for (int k = 3; k <= 10; ++k) {
                const double f0 = d * 1000.0 - 500.0 + 250.0 * k, f1 = f0 + 250.0;
                double o0 = f0 - *center_hz, o1 = f1 - *center_hz;
                if (o) {
                    const double t = -o1;
                    o1 = -o0;
                    o0 = t;
                }
                ranges.push_back({static_cast<int>(std::ceil(o0 * nfft / fs)), static_cast<int>(std::floor(o1 * nfft / fs))});
            }
    for (int o = 0; o < 2; ++o) s.ft8_db[o].assign(s.dials_khz.size(), {});

    std::vector<float> w(static_cast<std::size_t>(nfft));
    double ws = 0.0;
    for (int i = 0; i < nfft; ++i) {
        w[static_cast<std::size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(2 * kPi * (i + 0.5) / nfft));
        ws += static_cast<double>(w[static_cast<std::size_t>(i)]) * w[static_cast<std::size_t>(i)];
    }
    pocketfft::detail::pocketfft_c<float> plan(static_cast<std::size_t>(nfft));
    std::vector<std::complex<float>> a(static_cast<std::size_t>(nfft));
    std::vector<float> p(static_cast<std::size_t>(nfft)), tmp;
    std::vector<double> floors;
    const u64 every = static_cast<u64>(std::max<long long>(1, std::llround(fs / s.hop)));  // one floor a second
    u64 frames = 0;
    for (u64 st = 0; st + static_cast<u64>(nfft) <= n; st += static_cast<u64>(s.hop), ++frames) {
        for (int i = 0; i < nfft; ++i) {
            const u64 k = st + static_cast<u64>(i);
            const float wi = w[static_cast<std::size_t>(i)] / 32768.0f;
            a[static_cast<std::size_t>(i)] = {x.i(k) * wi, x.q(k) * wi};
        }
        plan.exec(reinterpret_cast<pocketfft::detail::cmplx<float>*>(a.data()), 1.0f, true);
        for (int i = 0; i < nfft; ++i) p[static_cast<std::size_t>(i)] = static_cast<float>(std::norm(a[static_cast<std::size_t>(i)]) / ws);
        std::size_t r = 0;
        for (std::size_t d = 0; d < s.dials_khz.size(); ++d)
            for (int o = 0; o < 2; ++o) {
                double sum_means = 0.0;
                for (int k = 0; k < 8; ++k, ++r) {
                    double sum = 0.0;
                    int cnt = 0;
                    for (int b = ranges[r].b0; b <= ranges[r].b1; ++b) {
                        sum += p[static_cast<std::size_t>(((b % nfft) + nfft) % nfft)];
                        ++cnt;
                    }
                    sum_means += cnt ? static_cast<double>(static_cast<float>(sum / cnt)) : 0.0;
                }
                s.ft8_db[o][d].push_back(static_cast<float>(10.0 * std::log10(sum_means / 8.0 + 1e-20)));
            }
        if (frames % every == 0) {
            // Derived: for white complex Gaussian noise of variance sigma^2 per sample, a bin's power is exponential with mean
            // sigma^2 (this normalization), so its median is sigma^2 ln 2; the median over the band is robust to signals.
            tmp = p;
            std::nth_element(tmp.begin(), tmp.begin() + nfft / 2, tmp.end());
            const double sigma2 = tmp[static_cast<std::size_t>(nfft / 2)] / std::log(2.0);  // FS^2 per complex sample
            floors.push_back(std::sqrt(sigma2) * 32768.0);
        }
    }
    s.frames = frames;
    if (!floors.empty()) {
        std::sort(floors.begin(), floors.end());
        s.floor_p5_codes = floors[floors.size() / 20];
        s.floor_p50_codes = floors[floors.size() / 2];
        s.have_floor = true;
    }
    return s;
}

// ---------------------------------------------------------------------------------------------------------------------
// Repeat search (the audit's method, unchanged). A window of B = 33 G samples, G = 16 (sub-blocks), is fingerprinted by the
// 32 signs of E_{j+1} - E_j, E_j = sum |x|^2 over sub-block j: invariant to any complex factor c exactly (|c x|^2 = |c|^2
// |x|^2) and to conjugation, robust to requantization except near ties. A second fingerprint on sub-blocks offset by G/2
// (31 signs) must agree within 3 bits. Every sample position is a query; every S-th position is indexed once its window
// lies wholly before the query's. A fingerprint hit is verified on the samples by the least-squares c (and against
// conj(x)); a verified pair is extended in 32-sample blocks, then to the sample. All of G, B, S, the 4 entries per key, the
// 3 bits, the block of 32 and the acceptance bounds below are the audit's heuristics, kept because its positive controls
// passed with them (40/40, 60/60 and 59/60 injected copies found in real recordings; 71 runs, 9.48 s, in the HDSDR file).
RepeatResult find_repeats(const Codes& x, double q, std::optional<double> floor_p5, const RepeatOptions& opt) {
    RepeatResult res;
    const u64 n = x.samples();
    constexpr int G = 16, J = 32, B = (J + 1) * G, S = 61, BL = 32;
    // Acceptance: residual rms per complex sample r <= r_acc = min(3 q_eff, 0.35 x the 5th-percentile noise floor).
    // Derived part: a false match between independent noise leaves about sqrt(2) x the floor; 0.35 x the floor is 12 dB
    // under that (heuristic margin). 3 q_eff (heuristic) bounds it where the floor is far above the quantization: rounding
    // a rotated copy to codes leaves about q / sqrt(6) rms per complex sample (derived), 7x below 3 q.
    const double r_acc = floor_p5 ? std::min(3.0 * q, 0.35 * *floor_p5) : 3.0 * q;
    res.accept_resid_rms_codes = r_acc;
    if (n < static_cast<u64>(4 * B + S)) return res;
    res.searched = true;
    // Windows quieter than 3 q_eff rms (heuristic) or with more than one tie among their sub-block energies are not searched:
    // there the signs are set by rounding and match by chance.
    const double min_rms = opt.min_window_rms_codes > 0 ? opt.min_window_rms_codes : 3.0 * q;
    const double min_w = min_rms * min_rms * B;

    u64 cap = 1;
    while (cap < 2 * (n / S) + 1024) cap <<= 1;
    const int bits_h = std::countr_zero(cap);
    std::vector<u32> hk(cap, 0), h2(cap, 0), hp(cap, 0);  // key, second key, position / S + 1 (0 = empty)
    auto slot = [&](u32 key) { return static_cast<u64>((key * 0x9E3779B97F4A7C15ull) >> (64 - bits_h)); };
    auto insert = [&](u32 key, u32 key2, u64 pos) {
        u64 s = slot(key);
        int same = 0;
        while (hp[s]) {
            if (hk[s] == key && ++same >= 4) return;  // at most 4 entries per key (structured content)
            s = (s + 1) & (cap - 1);
        }
        hk[s] = key;
        h2[s] = key2;
        hp[s] = static_cast<u32>(pos / S + 1);
    };
    auto cplx = [&](u64 k) { return cd(x.i(k), x.q(k)); };
    // Least-squares c for x[q0 + i] ~ c x[p0 + i] (or c conj(x[p0 + i])): residual power R and the target's power Saa.
    auto fit = [&](u64 p0, u64 q0, u64 len, bool cj, cd& c, double& R, double& Saa) {
        cd sab = 0;
        double sbb = 0;
        Saa = 0;
        for (u64 i = 0; i < len; ++i) {
            const cd av = cplx(q0 + i);
            cd bv = cplx(p0 + i);
            if (cj) bv = std::conj(bv);
            sab += av * std::conj(bv);
            sbb += std::norm(bv);
            Saa += std::norm(av);
        }
        c = sbb > 0 ? sab / sbb : cd(0);
        R = std::max(0.0, Saa - (sbb > 0 ? std::norm(sab) / sbb : 0.0));
    };
    auto block_resid = [&](u64 p0, u64 q0, int len, bool cj, cd c, double& pw) {
        double r = 0;
        pw = 0;
        for (int i = 0; i < len; ++i) {
            const cd av = cplx(q0 + static_cast<u64>(i));
            cd bv = cplx(p0 + static_cast<u64>(i));
            if (cj) bv = std::conj(bv);
            r += std::norm(av - c * bv);
            pw += std::norm(av);
        }
        return r;
    };
    auto energy = [&](u64 t) {
        const i64 a = x.i(t), b = x.q(t);
        return static_cast<u64>(a * a + b * b);
    };

    std::unordered_map<i64, u64> covered;  // per lag, the end of the last run found: hits inside it are not verified again
    constexpr u64 kChunk = 1 << 22;
    std::vector<u64> E;
    std::vector<u32> fp, fp2;
    std::vector<char> ok;
    for (u64 c0 = 0; c0 < n; c0 += kChunk) {
        // Fingerprints for positions [c0 - B, hi); E for sub-blocks starting at [c0 - B, hi + B + G).
        const i64 lo = static_cast<i64>(c0) - B;
        u64 hi = std::min<u64>(n, c0 + kChunk);
        if (hi + B > n) hi = n > static_cast<u64>(B) ? n - B : 0;
        if (static_cast<i64>(hi) <= lo) break;
        const u64 m = static_cast<u64>(static_cast<i64>(hi) - lo);
        // Departure: E is computed for every sub-block the second fingerprint reads (the audit left the last 8 of each
        // chunk's positions reading zeros there).
        E.assign(m + B + G, 0);
        fp.assign(m, 0);
        fp2.assign(m, 0);
        ok.assign(m, 0);
        bool have_prev = false;
        for (u64 k = 0; k < m + B + G; ++k) {
            const i64 s = lo + static_cast<i64>(k);
            if (s < 0) continue;
            if (!have_prev) {
                u64 e = 0;
                for (int i = 0; i < G; ++i) {
                    const u64 t = static_cast<u64>(s + i);
                    if (t < n) e += energy(t);
                }
                E[k] = e;
                have_prev = true;
            } else {
                const u64 t0 = static_cast<u64>(s - 1), t1 = static_cast<u64>(s - 1 + G);
                u64 e = E[k - 1] - (t0 < n ? energy(t0) : 0);
                if (t1 < n) e += energy(t1);
                E[k] = e;
            }
        }
        for (u64 k = 0; k < m; ++k) {
            if (lo + static_cast<i64>(k) < 0) continue;
            u64 W = 0;
            int ties = 0;
            u32 f = 0, f2 = 0;
            for (int j = 0; j <= J; ++j) W += E[k + static_cast<u64>(j * G)];
            for (int j = 0; j < J; ++j) {
                const u64 e0 = E[k + static_cast<u64>(j * G)], e1 = E[k + static_cast<u64>((j + 1) * G)];
                if (e1 > e0) f |= 1u << j;
                else if (e1 == e0) ++ties;
            }
            for (int j = 0; j < 31; ++j)
                if (E[k + G / 2 + static_cast<u64>((j + 1) * G)] > E[k + G / 2 + static_cast<u64>(j * G)]) f2 |= 1u << j;
            fp[k] = f;
            fp2[k] = f2;
            ok[k] = (static_cast<double>(W) >= min_w && ties <= opt.max_ties);
        }
        for (u64 qq = c0; qq < hi; ++qq) {
            const u64 kq = static_cast<u64>(static_cast<i64>(qq) - lo);
            if (qq >= static_cast<u64>(B)) {
                const u64 pp = qq - B;
                if (pp % S == 0 && ok[kq - B]) insert(fp[kq - B], fp2[kq - B], pp);
            }
            if (!ok[kq]) {
                ++res.invalid_windows;
                continue;
            }
            ++res.lookups;
            const u32 key = fp[kq], key2 = fp2[kq];
            u64 cand[4];
            int seen = 0, nkey = 0;
            for (u64 t = slot(key); hp[t] && nkey < 4; t = (t + 1) & (cap - 1))
                if (hk[t] == key) {
                    ++nkey;
                    if (std::popcount(h2[t] ^ key2) <= 3) cand[seen++] = static_cast<u64>(hp[t] - 1) * S;
                }
            for (int ci = 0; ci < seen; ++ci) {
                ++res.fingerprint_hits;
                const u64 pp = cand[ci];
                const i64 L = static_cast<i64>(qq - pp);
                const auto it = covered.find(L);
                if (it != covered.end() && qq < it->second) continue;
                cd c0c, c1c;
                double R0, R1, Saa;
                fit(pp, qq, B, false, c0c, R0, Saa);
                fit(pp, qq, B, true, c1c, R1, Saa);
                const bool cj = R1 < R0;
                const double R = cj ? R1 : R0;
                const cd c = cj ? c1c : c0c;
                const double r = std::sqrt(R / B), rel = Saa > 0 ? R / Saa : 1.0;
                // Accept: r <= r_acc and residual power <= 5% of the window's (heuristic: a match must explain 95% of it).
                if (!(r <= r_acc && rel <= 0.05)) {
                    ++res.rejected;
                    res.min_rejected_resid_codes = std::min(res.min_rejected_resid_codes, r);
                    if (floor_p5 && r <= 0.5 * std::numbers::sqrt2 * *floor_p5) ++res.near_misses;
                    continue;
                }
                // Extension (heuristics): a 32-sample block continues the run while its residual rms <= 1.5 r_acc and its
                // residual power <= 10% of its power; then single samples while |x - c x_lag| <= 3 r_acc.
                const u64 lag = static_cast<u64>(L);
                u64 e = qq + B;
                double pw;
                while (e + BL <= n) {
                    const double rr = block_resid(e - lag, e, BL, cj, c, pw);
                    if (rr / BL > 2.25 * r_acc * r_acc || rr > 0.1 * pw) break;
                    e += BL;
                }
                auto good = [&](u64 qi) {
                    if (qi >= n) return false;
                    cd bv = cplx(qi - lag);
                    if (cj) bv = std::conj(bv);
                    return std::abs(cplx(qi) - c * bv) <= 3 * r_acc;
                };
                while (e < n && good(e)) ++e;
                u64 st = qq;
                while (st >= lag + BL) {
                    const double rr = block_resid(st - BL - lag, st - BL, BL, cj, c, pw);
                    if (rr / BL > 2.25 * r_acc * r_acc || rr > 0.1 * pw) break;
                    st -= BL;
                }
                while (st > lag && good(st - 1)) --st;
                double Rr, Sr;
                cd cr;
                const u64 len = std::min<u64>(e - st, 2'000'000);
                fit(st - lag, st, len, cj, cr, Rr, Sr);
                double Rm = 1, Sm = 1, Rp = 1, Sp = 1;
                cd cm, cpl;
                if (pp >= 1) fit(pp - 1, qq, B, cj, cm, Rm, Sm);
                if (pp + 1 + B <= qq) fit(pp + 1, qq, B, cj, cpl, Rp, Sp);
                RepeatRun run;
                run.start = st;
                run.end = e;
                run.lag = L;
                run.gain_db = 20 * std::log10(std::abs(cr) + 1e-30);
                run.phase_deg = std::arg(cr) * 180 / kPi;
                run.conj = cj;
                run.resid_rms_codes = std::sqrt(Rr / static_cast<double>(len));
                run.signal_rms_codes = std::sqrt(Sr / static_cast<double>(len));
                run.rel_resid_lag_m1 = Sm > 0 ? Rm / Sm : 1.0;
                run.rel_resid_lag_p1 = Sp > 0 ? Rp / Sp : 1.0;
                res.runs.push_back(run);
                covered[L] = e;
            }
        }
    }
    return res;
}

namespace {
// A uniform draw in [0, 1) from the generator's raw 64 bits (std::uniform_real_distribution differs between libraries).
double uniform01(std::mt19937_64& rng) { return static_cast<double>(rng() >> 11) * 0x1.0p-53; }
}  // namespace

std::vector<Injection> inject_copies(Codes& x, int k, std::uint64_t seed, std::uint64_t min_len, std::uint64_t max_len) {
    constexpr u64 B = 528;
    std::vector<Injection> inj;
    const u64 n = x.samples();
    std::mt19937_64 rng(seed);
    for (int j = 0; j < k; ++j) {
        for (int tries = 0; tries < 1000; ++tries) {
            const double u0 = uniform01(rng), u1 = uniform01(rng), u2 = uniform01(rng), u3 = uniform01(rng), u4 = uniform01(rng),
                         u5 = uniform01(rng);
            const u64 len = static_cast<u64>(std::exp(std::log(static_cast<double>(min_len)) +
                                                      u0 * (std::log(static_cast<double>(max_len)) - std::log(static_cast<double>(min_len)))));
            if (len + 1 >= n) continue;
            const u64 src = static_cast<u64>(u1 * static_cast<double>(n - len - 1)), dst = static_cast<u64>(u2 * static_cast<double>(n - len - 1));
            if ((src > dst ? src - dst : dst - src) < len + B) continue;
            auto ov = [&](u64 a0, u64 a1, u64 b0, u64 b1) { return a0 < b1 + B && b0 < a1 + B; };
            bool clash = false;
            for (const Injection& o : inj)
                if (ov(dst, dst + len, o.dst, o.dst + o.length) || ov(dst, dst + len, o.src, o.src + o.length) ||
                    ov(src, src + len, o.dst, o.dst + o.length))
                    clash = true;
            if (clash) continue;
            const double ph = u3 * 2 * kPi, g = 0.7 + 0.3 * u4;
            const bool cj = u5 < 0.2;
            const cd c = std::polar(g, ph);
            for (u64 i = 0; i < len; ++i) {
                cd v(x.i(src + i), x.q(src + i));
                if (cj) v = std::conj(v);
                v *= c;
                x.iq[2 * (dst + i)] = static_cast<std::int16_t>(std::clamp(std::round(v.real()), -32768.0, 32767.0));
                x.iq[2 * (dst + i) + 1] = static_cast<std::int16_t>(std::clamp(std::round(v.imag()), -32768.0, 32767.0));
            }
            inj.push_back({src, dst, len, 20 * std::log10(g), ph * 180 / kPi, cj});
            break;
        }
    }
    return inj;
}

std::uint64_t injection_found_samples(const Injection& j, const std::vector<RepeatRun>& runs) {
    const i64 lag = std::llabs(static_cast<i64>(j.dst) - static_cast<i64>(j.src));
    const u64 a0 = std::max(j.dst, j.src), a1 = a0 + j.length;
    u64 cov = 0;
    for (const RepeatRun& r : runs)
        if (r.lag == lag) {
            const u64 o0 = std::max(a0, r.start), o1 = std::min(a1, r.end);
            if (o1 > o0) cov += o1 - o0;
        }
    return cov;
}

// ---------------------------------------------------------------------------------------------------------------------
// FT8 slot-grid timeline (ft8an.py and ft8fine.py, ported). x(t), the FT8 band's power in dB every 10 ms, is cut into
// windows of nfold slots of P = 15 s; each window's profile (x less its median, averaged over its slots) is correlated with
// the template T = +1 where ((t - phi) mod 15 s) lies in [0.5, 13.14) s (an FT8 transmission starts 0.5 s into its slot and
// lasts 12.64 s: the protocol's numbers, derived) and the rest -1, mean removed; phi_hat maximizes it on the 10 ms grid.
// dev = phi_hat - phi_expected, wrapped to (-7.5, 7.5] s, phi_expected = (-start_utc_s) mod 15 s, is the file's time error
// there: minus the samples missing so far over the rate, plus the stations' common clock offset. Windows whose contrast
// (mean of the on part minus the off part) is under 1.5 dB are not used (heuristic: no FT8 activity resolved).
namespace {

constexpr double kSlotS = 15.0, kOn0 = 0.5, kOn1 = 13.14, kMinContrastDb = 1.5;

double period_score(const std::vector<double>& x, double P, double dt) {
    // The period-P pattern's strength: folded profile's (p95 - p5), dB, median over 300 s windows (heuristic measure).
    const auto n = static_cast<std::size_t>(std::lround(P / dt));
    const auto w = static_cast<std::size_t>(300.0 / dt);
    std::vector<double> out, col, prof(n);
    if (x.size() <= w || n == 0) return 0.0;
    for (std::size_t a = 0; a < x.size() - w; a += w) {
        const std::size_t rows = w / n;
        if (rows < 1) continue;
        col.resize(rows);
        for (std::size_t j = 0; j < n; ++j) {
            for (std::size_t r = 0; r < rows; ++r) col[r] = x[a + r * n + j];
            prof[j] = median(col);
        }
        out.push_back(percentile(prof, 95) - percentile(prof, 5));
    }
    return out.empty() ? 0.0 : median(out);
}

struct SlotRow { double tc, ph, contrast; };

std::vector<SlotRow> slot_rows(const std::vector<double>& x, const Spectra& sp, int nfold, int step) {
    const double dt = sp.dt(), P = kSlotS;
    const auto n = static_cast<std::size_t>(std::lround(P / dt));
    std::vector<SlotRow> rows;
    if (n == 0) return rows;
    // The template at phi = 0: on where (i dt) mod P lies in [on0, on1).
    std::vector<char> on0(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double ph = mod_pos(static_cast<double>(i) * dt, P);
        on0[i] = ph >= kOn0 && ph < kOn1;
    }
    std::vector<std::pair<std::size_t, std::size_t>> on_ranges;  // [i, j) where on0 holds
    for (std::size_t i = 0; i < n;) {
        if (!on0[i]) {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j < n && on0[j]) ++j;
        on_ranges.emplace_back(i, j);
        i = j;
    }
    std::vector<double> seg(n), wv, pref(2 * n + 1);
    const std::size_t span = n * static_cast<std::size_t>(nfold);
    for (std::size_t a = 0; a + span < x.size(); a += n * static_cast<std::size_t>(step)) {
        wv.assign(x.begin() + static_cast<std::ptrdiff_t>(a), x.begin() + static_cast<std::ptrdiff_t>(a + span));
        const double med = median(wv);
        std::fill(seg.begin(), seg.end(), 0.0);
        for (int r = 0; r < nfold; ++r)
            for (std::size_t i = 0; i < n; ++i) seg[i] += x[a + static_cast<std::size_t>(r) * n + i] - med;
        for (double& v : seg) v /= nfold;
        // c[s] = sum_i seg[(i + s) mod n] T0[i] = (sum over the on part shifted by s) - mean(T0 on) x sum(seg): its argmax is
        // that of the shifted on part's sum, computed with circular prefix sums (the audit used an FFT; same maximum).
        pref[0] = 0;
        for (std::size_t i = 0; i < 2 * n; ++i) pref[i + 1] = pref[i] + seg[i % n];
        std::size_t best_s = 0;
        double best = -std::numeric_limits<double>::infinity();
        for (std::size_t s = 0; s < n; ++s) {
            double sum = 0.0;
            for (const auto& [i, j] : on_ranges) sum += pref[s + j] - pref[s + i];
            if (sum > best) {
                best = sum;
                best_s = s;
            }
        }
        const double ph_abs = mod_pos(sp.frame_t(a) + static_cast<double>(best_s) * dt, P);
        double son = 0, soff = 0;
        int non = 0, noff = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const double ph = mod_pos(static_cast<double>(i) * dt - static_cast<double>(best_s) * dt, P);
            if (ph >= kOn0 && ph < kOn1) {
                son += seg[i];
                ++non;
            } else {
                soff += seg[i];
                ++noff;
            }
        }
        const double contrast = (non ? son / non : 0) - (noff ? soff / noff : 0);
        rows.push_back({sp.frame_t(a) + P * nfold / 2.0, ph_abs, contrast});
    }
    return rows;
}

// numpy.unwrap(p, period=P).
std::vector<double> unwrap(const std::vector<double>& p, double P) {
    std::vector<double> u(p);
    double corr = 0.0;
    for (std::size_t i = 1; i < p.size(); ++i) {
        const double dd = p[i] - p[i - 1];
        double ddmod = mod_pos(dd + P / 2, P) - P / 2;
        if (ddmod == -P / 2 && dd > 0) ddmod = P / 2;
        double pc = ddmod - dd;
        if (std::fabs(dd) < P / 2) pc = 0.0;
        corr += pc;
        u[i] = p[i] + corr;
    }
    return u;
}

Timeline timeline(const std::vector<double>& x, const Spectra& sp, int nfold, int step, std::optional<double> s0) {
    Timeline tl;
    tl.fold_slots = nfold;
    tl.step_slots = step;
    const double P = kSlotS;
    const std::vector<SlotRow> rows = slot_rows(x, sp, nfold, step);
    if (rows.empty()) return tl;
    std::vector<double> dev(rows.size());
    std::vector<char> good(rows.size());
    std::vector<double> ph_good;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        good[i] = rows[i].contrast >= kMinContrastDb;
        if (good[i]) ph_good.push_back(rows[i].ph);
    }
    const double ref = s0 ? mod_pos(-*s0, P) : (ph_good.empty() ? 0.0 : median(ph_good));
    for (std::size_t i = 0; i < rows.size(); ++i) dev[i] = mod_pos(rows[i].ph - ref + P / 2, P) - P / 2;
    // Follow the timeline through more than P / 2 of accumulated error: each change between used windows is wrapped into
    // (-7.5, 7.5] s (so a true change of more than 7.5 s between two used windows cannot be followed).
    std::vector<std::size_t> gi;
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (good[i]) gi.push_back(i);
    if (gi.size() >= 2) {
        std::vector<double> dg(gi.size());
        for (std::size_t j = 0; j < gi.size(); ++j) dg[j] = dev[gi[j]];
        const std::vector<double> u = unwrap(dg, P);
        const std::size_t h = std::min<std::size_t>(5, u.size());
        const double anchor = median(std::vector<double>(u.begin(), u.begin() + static_cast<std::ptrdiff_t>(h))) -
                              median(std::vector<double>(dg.begin(), dg.begin() + static_cast<std::ptrdiff_t>(h)));
        for (std::size_t j = 0; j < gi.size(); ++j) dev[gi[j]] = u[j] - anchor;
    }
    for (std::size_t i = 0; i < rows.size(); ++i) tl.rows.push_back({rows[i].tc, dev[i], rows[i].contrast, good[i] != 0});
    tl.used = static_cast<int>(gi.size());
    if (gi.size() < 6) return tl;  // heuristic: too few windows for edge medians and steps
    tl.has_stats = true;
    std::vector<double> dv, tt;
    for (const std::size_t i : gi) {
        dv.push_back(dev[i]);
        tt.push_back(rows[i].tc);
    }
    const std::size_t m = dv.size();
    // Edge medians over W = min(300 s, span / 5) at each end (heuristic: 300 s holds 20 slots, enough to outvote which
    // stations dominate a slot, a systematic effect of about 0.1 to 0.3 s per slot in our files).
    const double W = std::min(300.0, (tt.back() - tt.front()) / 5.0);
    std::vector<double> a, b;
    for (std::size_t i = 0; i < m; ++i) {
        if (tt[i] < tt.front() + W) a.push_back(dv[i]);
        if (tt[i] > tt.back() - W) b.push_back(dv[i]);
    }
    tl.edge_window_s = W;
    tl.dev_start_s = median(a);
    tl.dev_end_s = median(b);
    tl.dev_median_s = median(dv);
    {
        std::vector<double> ad(m);
        for (std::size_t i = 0; i < m; ++i) ad[i] = std::fabs(dv[i] - tl.dev_median_s);
        tl.dev_mad_s = median(ad);
    }
    // Steps: the median of the next k windows minus the previous k (k = 5, heuristic); a step is kept only if the medians
    // over 300 s on either side of it differ by the threshold too (persistent, not a passing station; heuristic).
    constexpr int k = 5;
    struct St { double t, d; std::size_t i; };
    std::vector<St> steps;
    for (std::size_t i = k; i + k <= m; ++i) {
        const double ma = median(std::vector<double>(dv.begin() + static_cast<std::ptrdiff_t>(i - k), dv.begin() + static_cast<std::ptrdiff_t>(i)));
        const double mb = median(std::vector<double>(dv.begin() + static_cast<std::ptrdiff_t>(i), dv.begin() + static_cast<std::ptrdiff_t>(i + k)));
        steps.push_back({0.5 * (tt[i - 1] + tt[i]), mb - ma, i});
    }
    {
        std::vector<double> d1;
        for (std::size_t i = 1; i < m; ++i) d1.push_back(std::fabs(dv[i] - dv[i - 1]));
        // One window's scatter: 1.4826 MAD of the window-to-window changes / sqrt 2 (derived for Gaussian scatter).
        tl.window_scatter_s = 1.4826 * median(d1) / std::numbers::sqrt2;
    }
    // Threshold: 5 standard errors of a difference of two medians of k (the median's error 1.2533 sigma / sqrt k, derived),
    // and at least 0.1 s (heuristic: the station-mix floor in our files).
    tl.step_threshold_s = std::max(0.1, 5 * 1.2533 * tl.window_scatter_s * std::sqrt(2.0 / k));
    const double thr = tl.step_threshold_s;
    for (std::size_t i = 0; i < steps.size();) {
        if (std::fabs(steps[i].d) < thr) {
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j + 1 < steps.size() && std::fabs(steps[j + 1].d) >= thr && sign(steps[j + 1].d) == sign(steps[i].d)) ++j;
        std::size_t mi = i;
        for (std::size_t q = i; q <= j; ++q)
            if (std::fabs(steps[q].d) > std::fabs(steps[mi].d)) mi = q;
        const double ts = steps[mi].t;
        std::vector<double> pre, post;
        for (std::size_t q = 0; q < m; ++q) {
            if (tt[q] < ts && tt[q] >= ts - 300) pre.push_back(dv[q]);
            if (tt[q] > ts && tt[q] <= ts + 300) post.push_back(dv[q]);
        }
        if (!pre.empty() && !post.empty()) {
            const double d300 = median(post) - median(pre);
            if (std::fabs(d300) >= thr && sign(d300) == sign(steps[mi].d)) {
                // Departure (added): the step's place, the adjacent pair of used windows near the run of large k-median
                // differences (its boundaries, widened by one) with the largest change in the step's direction.
                const std::size_t q0 = std::max<std::size_t>(1, steps[i].i - 1), q1 = std::min(m - 1, steps[j].i + 1);
                std::size_t bq = q0;
                double bc = -std::numeric_limits<double>::infinity();
                for (std::size_t q = q0; q <= q1; ++q) {
                    const double ch = (dv[q] - dv[q - 1]) * sign(d300);
                    if (ch > bc) {
                        bc = ch;
                        bq = q;
                    }
                }
                tl.steps.push_back({ts, d300, tt[bq - 1], tt[bq], dv[bq] - dv[bq - 1]});
            }
        }
        i = j + 1;
    }
    // Slope after removing the steps: one offset per stretch between steps and one common slope, least squares (the
    // within-stretch regression); its 1-sigma from 1.4826 MAD of the residuals.
    {
        std::vector<int> seg(m, 0);
        for (const TimelineStep& s : tl.steps)
            for (std::size_t i = 0; i < m; ++i) seg[i] += tt[i] >= s.t_s ? 1 : 0;
        const int ns = *std::max_element(seg.begin(), seg.end()) + 1;
        std::vector<double> st(static_cast<std::size_t>(ns), 0), sd(static_cast<std::size_t>(ns), 0), cnt(static_cast<std::size_t>(ns), 0);
        for (std::size_t i = 0; i < m; ++i) {
            st[static_cast<std::size_t>(seg[i])] += tt[i];
            sd[static_cast<std::size_t>(seg[i])] += dv[i];
            cnt[static_cast<std::size_t>(seg[i])] += 1;
        }
        double sxy = 0, sxx = 0;
        for (std::size_t i = 0; i < m; ++i) {
            const auto g = static_cast<std::size_t>(seg[i]);
            const double tm = st[g] / cnt[g], dm = sd[g] / cnt[g];
            sxy += (tt[i] - tm) * (dv[i] - dm);
            sxx += (tt[i] - tm) * (tt[i] - tm);
        }
        const double slope = sxx > 0 ? sxy / sxx : 0.0;
        std::vector<double> res(m);
        for (std::size_t i = 0; i < m; ++i) {
            const auto g = static_cast<std::size_t>(seg[i]);
            res[i] = dv[i] - (sd[g] / cnt[g] + slope * (tt[i] - st[g] / cnt[g]));
        }
        const double rm = median(res);
        for (double& r : res) r = std::fabs(r - rm);
        const double sig = 1.4826 * median(res);
        tl.slope_with_steps_ppm = slope * 1e6;
        tl.slope_with_steps_ppm_1sigma = sxx > 0 ? sig / std::sqrt(sxx) * 1e6 : 0.0;
    }
    tl.total_change_s = tl.dev_end_s - tl.dev_start_s;
    tl.span_s = tt.back() - tt.front();
    tl.mean_rate_ppm = tl.total_change_s / std::max(1.0, tl.span_s - W) * 1e6;  // edge medians sit W / 2 in from each end
    // Theil-Sen slope over far pairs (at least half the span apart; heuristic), with its 16th and 84th percentiles: a loss
    // spread evenly through the file (N2GZ's) shows here with no step.
    {
        std::vector<double> sl;
        for (std::size_t i = 0; i < m; ++i)
            for (std::size_t j = i + 1; j < m; ++j)
                if (tt[j] - tt[i] >= tl.span_s / 2 && tt[j] > tt[i]) sl.push_back((dv[j] - dv[i]) / (tt[j] - tt[i]) * 1e6);
        if (!sl.empty()) {
            tl.theil_sen_ppm = median(sl);
            tl.theil_sen_ppm_p16 = percentile(sl, 16);
            tl.theil_sen_ppm_p84 = percentile(sl, 84);
        }
    }
    return tl;
}

// The period (s of file time) that best folds x: a sample-rate error e shows as 15 s x (1 + e); samples missing evenly as
// a shorter period. Folded profile of 300 bins, contrast p95 - p5 (dB); scanned 12 to 18 s in 2 ms steps (period.py), then
// to 0.1 ms within 2 ms of the best (added).
void best_period(const std::vector<double>& x, const Spectra& sp, double& best_p, double& best_c) {
    std::vector<double> xm(x);
    const double med = median(x);
    for (double& v : xm) v -= med;
    constexpr int kBins = 300;
    std::vector<double> sum(kBins), cnt(kBins), prof(kBins);
    const double dt = sp.dt(), t0 = sp.frame_t(0);
    auto contrast = [&](double P) {
        std::fill(sum.begin(), sum.end(), 0.0);
        std::fill(cnt.begin(), cnt.end(), 0.0);
        double ph = mod_pos(t0, P);
        for (const double v : xm) {
            const int b = std::min(kBins - 1, static_cast<int>(ph / P * kBins));
            sum[static_cast<std::size_t>(b)] += v;
            cnt[static_cast<std::size_t>(b)] += 1;
            ph += dt;
            if (ph >= P) ph -= P;
        }
        for (int b = 0; b < kBins; ++b) prof[static_cast<std::size_t>(b)] = sum[static_cast<std::size_t>(b)] / std::max(1.0, cnt[static_cast<std::size_t>(b)]);
        return percentile(prof, 95) - percentile(prof, 5);
    };
    best_c = -1e30;
    best_p = 15.0;
    for (int i = 0; i < 3000; ++i) {
        const double P = 12.0 + 0.002 * i;
        const double c = contrast(P);
        if (c > best_c) {
            best_c = c;
            best_p = P;
        }
    }
    const double coarse = best_p;
    for (int i = -20; i <= 20; ++i) {
        const double P = coarse + 0.0001 * i;
        const double c = contrast(P);
        if (c > best_c) {
            best_c = c;
            best_p = P;
        }
    }
}

}  // namespace

std::vector<Ft8Result> ft8_timelines(const Spectra& sp, std::optional<double> s0) {
    std::vector<Ft8Result> out;
    if (sp.frames == 0) return out;
    const double t_last = sp.frame_t(sp.frames - 1);
    for (std::size_t d = 0; d < sp.dials_khz.size(); ++d) {
        Ft8Result r;
        r.dial_khz = sp.dials_khz[d];
        std::vector<double> xs[2];
        double sc[2];
        for (int o = 0; o < 2; ++o) {
            xs[o].assign(sp.ft8_db[o][d].begin(), sp.ft8_db[o][d].end());
            sc[o] = period_score(xs[o], kSlotS, sp.dt());
        }
        const int o = sc[1] > sc[0] ? 1 : 0;  // the orientation with the stronger 15 s pattern
        r.mirrored = o == 1;
        r.period_contrast_db = sc[o];
        // Folds (heuristic, the audit's): files over 1 200 s, 8 slots stepped 4 for the net change; 2 stepped 1 for steps.
        if (t_last > 1200.0) r.coarse = timeline(xs[o], sp, 8, 4, s0);
        r.fine = timeline(xs[o], sp, 2, 1, s0);
        if (t_last <= 1200.0) r.coarse = r.fine;
        best_period(xs[o], sp, r.best_period_s, r.best_period_contrast_db);
        out.push_back(std::move(r));
    }
    return out;
}

const Ft8Result* chosen_dial(const std::vector<Ft8Result>& results) {
    const Ft8Result* best = nullptr;
    for (const Ft8Result& r : results)
        if (r.coarse.has_stats && (!best || r.period_contrast_db > best->period_contrast_db)) best = &r;
    return best;
}

// ---------------------------------------------------------------------------------------------------------------------
std::optional<std::int64_t> parse_iso_utc(std::string_view text) {
    // YYYY-MM-DDTHH:MM:SS[.fff][Z], anything after it ignored.
    auto digits = [&](std::size_t at, std::size_t n, int& out) {
        if (at + n > text.size()) return false;
        out = 0;
        for (std::size_t i = at; i < at + n; ++i) {
            if (text[i] < '0' || text[i] > '9') return false;
            out = out * 10 + (text[i] - '0');
        }
        return true;
    };
    int y, mo, d, h, mi, se;
    if (!digits(0, 4, y) || text.size() < 19 || text[4] != '-' || !digits(5, 2, mo) || text[7] != '-' || !digits(8, 2, d) ||
        text[10] != 'T' || !digits(11, 2, h) || text[13] != ':' || !digits(14, 2, mi) || text[16] != ':' || !digits(17, 2, se))
        return std::nullopt;
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return std::nullopt;
    double frac = 0.0, scale = 0.1;
    for (std::size_t i = 20; text.size() > 19 && text[19] == '.' && i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i, scale /= 10)
        frac += (text[i] - '0') * scale;
    return unix_ms_from_civil(y, mo, d, h, mi, se, 0) + std::llround(frac * 1000.0);
}

namespace {
bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
std::string after(const std::string& s, const char* p) {
    std::string v = s.substr(std::strlen(p));
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
    while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
    return v;
}
std::optional<double> num(const std::string& v) {
    try {
        std::size_t used = 0;
        const double x = std::stod(v, &used);
        if (used == 0) return std::nullopt;
        return x;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}
std::optional<std::uint64_t> count(const std::string& v) {
    try {
        std::size_t used = 0;
        const unsigned long long x = std::stoull(v, &used);
        if (used == 0) return std::nullopt;
        return static_cast<std::uint64_t>(x);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}
}  // namespace

RunReport parse_run_report(std::istream& in) {
    RunReport r;
    r.found = true;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (starts(line, "wall_s:")) r.wall_s = num(after(line, "wall_s:"));
        else if (starts(line, "center_hz:")) r.center_hz = num(after(line, "center_hz:"));
        else if (starts(line, "radio_received_samples:")) r.radio_received_samples = count(after(line, "radio_received_samples:"));
        else if (starts(line, "pipeline_lost_samples:")) r.pipeline_lost_samples = count(after(line, "pipeline_lost_samples:"));
        else if (starts(line, "recording_dropped:")) r.recording_dropped = count(after(line, "recording_dropped:"));
        else if (starts(line, "stream_start_utc:")) r.stream_start_unix_ms = parse_iso_utc(after(line, "stream_start_utc:"));
        else if (starts(line, "transport: wall ")) {
            // "transport: wall W s, stream S s: STEP"
            std::optional<double> w, s;
            std::size_t used = 0;
            try {
                std::size_t a = 0, b = 0;
                const std::string t1 = line.substr(std::strlen("transport: wall "));
                w = std::stod(t1, &a);
                const char* mid = " s, stream ";
                if (t1.compare(a, std::strlen(mid), mid) == 0) {
                    const std::string t2 = t1.substr(a + std::strlen(mid));
                    s = std::stod(t2, &b);
                    if (t2.compare(b, 4, " s: ") == 0) used = line.size() - t2.size() + b + 4;
                }
            } catch (const std::exception&) {
                used = 0;
            }
            if (used > 0 && w && s) {
                const std::string rest = line.substr(static_cast<std::size_t>(used));
                if (starts(rest, "record=") && !r.wall_record_s) {
                    r.wall_record_s = *w;
                    r.stream_record_s = *s;
                } else if (starts(rest, "stoprecord") && r.wall_record_s && !r.wall_stop_s) {
                    r.wall_stop_s = *w;
                    r.stream_stop_s = *s;
                }
            }
        }
    }
    return r;
}

RecordingNote parse_recording_note(std::istream& in) {
    RecordingNote n;
    n.found = true;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF && static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF)
            line.erase(0, 3);  // a byte-order mark
        if (starts(line, "recording_start_utc:")) n.recording_start_unix_ms = parse_iso_utc(after(line, "recording_start_utc:"));
        else if (starts(line, "center_khz:")) {
            if (const auto v = num(after(line, "center_khz:"))) n.center_hz = *v * 1000.0;
        }
    }
    return n;
}

ReportHints report_hints(const RunReport& r, double rate_hz, std::uint64_t samples) {
    ReportHints h;
    if (!r.found || rate_hz <= 0) return h;
    if (r.wall_s && r.radio_received_samples) h.wall_minus_delivered_s = *r.wall_s - static_cast<double>(*r.radio_received_samples) / rate_hz;
    if (r.wall_record_s && r.wall_stop_s) {
        h.wall_record_to_stop_s = *r.wall_stop_s - *r.wall_record_s;
        h.wall_minus_file_s = *h.wall_record_to_stop_s - static_cast<double>(samples) / rate_hz;
        if (r.stream_record_s && r.stream_stop_s) h.wall_minus_stream_s = *h.wall_record_to_stop_s - (*r.stream_stop_s - *r.stream_record_s);
    }
    return h;
}

// ---------------------------------------------------------------------------------------------------------------------
// The verdict. Thresholds (heuristics, set on the audit's 47 recordings, rec-audit-1):
//   kLossMinS = 0.3 s: twice the largest |net change| among the 27 clean spare-radio files (0.14 s), under the smallest
//     loss found (0.77 s, 80 m 2026-11-17 1013Z).
//   A loss needs net change <= -max(kLossMinS, kLossStepFactor x the timeline's step threshold), the factor 3 so that a
//     coarse 2017 timeline (step threshold 0.2 to 0.4 s) needs about 0.6 to 1.2 s; clean needs |net change| under
//     max(kLossMinS, the step threshold); between the two, or a gain of time beyond it, is unknown.
//   kPeriodLossPpm = -5 000 ppm: a fold period that much short of 15 s is samples missing evenly (N2GZ: -56 300 ppm);
//     far beyond a sample clock's error (the RSP1A's measured within 20 ppm) and the scan's 2 ms step (133 ppm).
//   kClockNotePpm = 300 ppm: a fold period off by more is noted (W3OA: +500 to +1 100 ppm), not judged.
//   The run report is a hint only (the owner's ruling): it decides nothing while the FT8 timeline is there.
Verdict judge(const CheckInputs& in) {
    Verdict v;
    std::ostringstream ev;
    auto f = [](double x, int p) {
        char b[64];
        std::snprintf(b, sizeof b, "%.*f", p, x);
        return std::string(b);
    };
    auto sf = [&](double x, int p) { return (x > 0 ? "+" : "") + f(x, p); };
    auto add = [&](const std::string& s) {
        if (ev.tellp() > 0) ev << "; ";
        ev << s;
    };
    const double fs = in.rate_hz;
    bool spliced = false;
    if (in.repeats && in.repeats->searched) {
        const auto& runs = in.repeats->runs;
        if (!runs.empty()) {
            spliced = true;
            std::map<i64, double> by_lag;
            double total = 0;
            for (const RepeatRun& r : runs) {
                by_lag[r.lag] += static_cast<double>(r.end - r.start) / fs;
                total += static_cast<double>(r.end - r.start) / fs;
            }
            std::string lags;
            for (const auto& [lag, s] : by_lag)
                lags += (lags.empty() ? "" : ", ") + std::to_string(lag) + " samples (" + f(static_cast<double>(lag) / fs, 3) + " s): " + f(s, 3) + " s";
            add(std::to_string(runs.size()) + " repeated runs, " + f(total, 3) + " s, at lag " + lags);
        } else {
            add("no repeats (" + f(100.0 * in.repeats->unsearched_share(), 2) + " % of windows too quiet to search)");
        }
    } else {
        add("repeat search not run");
    }
    if (in.cheap) {
        const auto& c = *in.cheap;
        if (c.clipped_i + c.clipped_q) add(std::to_string(c.clipped_i + c.clipped_q) + " clipped codes");
        if (!c.zero_runs.empty()) add(std::to_string(c.zero_runs.size()) + " zero runs >= 16 samples, " + f(static_cast<double>(c.zero_run_samples) / fs * 1000.0, 1) + " ms");
        if (!c.frozen_runs.empty()) add(std::to_string(c.frozen_runs.size()) + " frozen runs >= 16 samples, " + f(static_cast<double>(c.frozen_run_samples) / fs * 1000.0, 1) + " ms");
    }
    bool loss = false, undecided = false, have_ft8 = false;
    if (in.ft8 && in.ft8->coarse.has_stats) {
        have_ft8 = true;
        const Timeline& t = in.ft8->coarse;
        const double thr_loss = std::max(kLossMinS, kLossStepFactor * t.step_threshold_s);
        const double thr_clean = std::max(kLossMinS, t.step_threshold_s);
        std::string s = "FT8 " + f(in.ft8->dial_khz, 0) + " kHz net change " + sf(t.total_change_s, 2) + " s (loss at <= -" +
                        f(thr_loss, 2) + " s)";
        if (!in.ft8->fine.steps.empty()) {
            s += ", steps";
            for (const TimelineStep& st : in.ft8->fine.steps)
                s += " " + f(st.from_s, 0) + "-" + f(st.to_s, 0) + " s " + sf(st.size_s, 2) + " s";
        }
        add(s);
        const double ppm = in.ft8->period_rate_ppm();
        std::string ps = "fold period " + f(in.ft8->best_period_s, 4) + " s (" + sf(ppm, 0) + " ppm re 15 s)";
        if (t.total_change_s <= -thr_loss) loss = true;
        else if (std::fabs(t.total_change_s) >= thr_clean) undecided = true;
        if (ppm <= kPeriodLossPpm) {
            loss = true;
            undecided = false;
            ps += ": samples missing throughout";
        } else if (std::fabs(ppm) >= kClockNotePpm && !loss) {
            ps += ": sample clock off, or losses spread out";
        }
        add(ps);
    }
    if (in.hints) {
        const auto& h = *in.hints;
        std::string s;
        if (h.wall_minus_file_s) s += "wall minus file length " + sf(*h.wall_minus_file_s, 2) + " s";
        if (h.wall_minus_delivered_s) s += std::string(s.empty() ? "" : ", ") + "wall minus delivered " + sf(*h.wall_minus_delivered_s, 2) + " s";
        if (!s.empty()) {
            const bool hint_loss = (h.wall_minus_file_s && *h.wall_minus_file_s >= kLossMinS);
            if (have_ft8 && hint_loss != loss) s += " (disagrees; the FT8 timeline decides)";
            add("report (hint): " + s);
            if (!have_ft8 && hint_loss) undecided = true;
        }
    }
    if (spliced && loss) v.verdict = "spliced and losing samples";
    else if (spliced) v.verdict = "spliced";
    else if (loss) v.verdict = "losing samples";
    else if (undecided) v.verdict = "unknown";
    else if (!have_ft8) v.verdict = "clean (repeat search and cheap checks only)";
    else v.verdict = "clean";
    v.evidence = ev.str();
    return v;
}

}  // namespace kz4ap::reccheck
