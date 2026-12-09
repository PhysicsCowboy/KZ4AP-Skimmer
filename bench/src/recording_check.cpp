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
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <numbers>
#include <random>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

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
// Departure: the audit read the whole file into memory (4 bytes a sample, 2.8 GB for an hour at 192 kHz); the file is now
// mapped read-only, so its pages are the operating system's cache, dropped and read again as needed, and the tool's own
// memory is the repeat search's table (about 0.4 GB) and its per-chunk arrays. The codes are the same bytes either way.
namespace {

struct Mapping {
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE, map = nullptr;
#else
    int fd = -1;
    std::size_t length = 0;
#endif
    void* base = nullptr;
    std::uint64_t size = 0;
    Mapping() = default;
    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;
    ~Mapping() {
#ifdef _WIN32
        if (base) UnmapViewOfFile(base);
        if (map) CloseHandle(map);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
#else
        if (base) munmap(base, length);
        if (fd >= 0) close(fd);
#endif
    }
};

std::shared_ptr<Mapping> map_file(const std::filesystem::path& path) {
    auto m = std::make_shared<Mapping>();
#ifdef _WIN32
    m->file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m->file == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(m->file, &size) || size.QuadPart <= 0) return nullptr;
    m->size = static_cast<std::uint64_t>(size.QuadPart);
    m->map = CreateFileMappingW(m->file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!m->map) return nullptr;
    m->base = MapViewOfFile(m->map, FILE_MAP_READ, 0, 0, 0);
#else
    m->fd = open(path.c_str(), O_RDONLY);
    if (m->fd < 0) return nullptr;
    struct stat st {};
    if (fstat(m->fd, &st) != 0 || st.st_size <= 0) return nullptr;
    m->size = static_cast<std::uint64_t>(st.st_size);
    m->length = static_cast<std::size_t>(st.st_size);
    void* p = mmap(nullptr, m->length, PROT_READ, MAP_SHARED, m->fd, 0);
    m->base = p == MAP_FAILED ? nullptr : p;
#endif
    return m->base ? m : nullptr;
}

std::uint32_t le32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<std::uint32_t>(p[3]) << 24); }
std::uint64_t le64(const unsigned char* p) { return le32(p) | (static_cast<std::uint64_t>(le32(p + 4)) << 32); }

// The data chunk's offset and size in bytes of a RIFF or RF64 WAVE file, or none.
std::optional<std::pair<std::uint64_t, std::uint64_t>> data_chunk(const unsigned char* b, std::uint64_t size) {
    if (size < 12 || (std::memcmp(b, "RIFF", 4) != 0 && std::memcmp(b, "RF64", 4) != 0) || std::memcmp(b + 8, "WAVE", 4) != 0)
        return std::nullopt;
    std::optional<std::uint64_t> ds64_data;
    for (std::uint64_t at = 12; at + 8 <= size;) {
        const unsigned char* c = b + at;
        std::uint64_t len = le32(c + 4);
        if (std::memcmp(c, "ds64", 4) == 0 && at + 8 + 16 <= size) ds64_data = le64(c + 8 + 8);
        if (std::memcmp(c, "data", 4) == 0) {
            if (len == 0xFFFFFFFFu && ds64_data) len = *ds64_data;
            return std::pair{at + 8, std::min(len, size - (at + 8))};
        }
        at += 8 + len + (len & 1);
    }
    return std::nullopt;
}

}  // namespace

void Codes::own() {
    if (!mapped) return;
    const CodeView v = view();
    std::vector<std::int16_t> out(2 * v.n);
    for (std::uint64_t k = 0; k < v.n; ++k) {
        out[2 * k] = static_cast<std::int16_t>(v.i(k));
        out[2 * k + 1] = static_cast<std::int16_t>(v.q(k));
    }
    iq = std::move(out);
    mapped = nullptr;
    mapped_samples = 0;
    mapping.reset();
}

Codes read_codes(const std::filesystem::path& path, WavRecordingInfo* info) {
    // The format is checked, and the rate, the sample count and the header read, by the engine's readers.
    const int channels = wav_channels(path);
    Codes x;
    std::uint64_t total = 0;
    if (channels == 2) {
        WavIqReader reader(path);
        if (reader.sample_format() != WavSampleFormat::Int16)
            throw std::runtime_error(path_text(path) + ": needs 16-bit PCM samples (the thresholds are in 16-bit codes)");
        x.rate_hz = reader.sample_rate();
        total = reader.total_samples();
        if (info) *info = reader.info();
    } else if (channels == 1) {
        WavAudioReader reader(path, 0);
        if (reader.sample_format() != WavSampleFormat::Int16)
            throw std::runtime_error(path_text(path) + ": needs 16-bit PCM samples (the thresholds are in 16-bit codes)");
        x.rate_hz = reader.sample_rate();
        total = reader.total_samples();
        if (info) *info = reader.info();
    } else {
        throw std::runtime_error(path_text(path) + ": needs 1 or 2 channels, found " + std::to_string(channels));
    }
    x.channels = channels;
    if (auto m = map_file(path)) {
        const auto* b = static_cast<const unsigned char*>(m->base);
        const auto d = data_chunk(b, m->size);
        const std::uint64_t bytes = total * 2 * static_cast<std::uint64_t>(channels);
        // Mapped only where the readers' count fits the data chunk and the codes are aligned (chunks start on even bytes).
        if (d && d->second >= bytes && d->first % 2 == 0) {
            x.mapped = reinterpret_cast<const std::int16_t*>(b + d->first);
            x.mapped_samples = total;
            x.mapping = std::move(m);
            return x;
        }
    }
    return read_codes_copied(path, info);
}

Codes read_codes_copied(const std::filesystem::path& path, WavRecordingInfo* info) {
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
double effective_step(const Codes& xc) {
    const CodeView x = xc.view();
    // Heuristic (the audit's): a recording scaled up after quantization (N2GZ's +32 dB re unity gain) occupies only every
    // q-th code; its residuals are then in steps of q codes, so the repeat search's threshold scales with q. Measured on
    // the first 5e7 samples of I (enough to fill the codes within +-1.5 rms of any of our recordings).
    const u64 m = std::min<u64>(x.n, 50'000'000);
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

CheapChecks cheap_checks(const Codes& xc) {
    const CodeView x = xc.view();
    CheapChecks c;
    const u64 n = x.n;
    u64 zrun = 0, zstart = 0, frun = 0, fstart = 0;
    // Per block of 0.1 s (by the later sample k of each pair): pairs whose predecessor is (0, 0), and those whose sample
    // is (0, 0) too, for the zero runs' chance below.
    const u64 blk = std::max<u64>(1, static_cast<u64>(std::llround(xc.rate_hz / 10.0)));
    std::vector<u64> zprev_blocks(n / blk + 1, 0), zsame_blocks(n / blk + 1, 0);
    for (u64 k = 0; k < n; ++k) {
        const int i = x.i(k), q = x.q(k);
        if (k > 0 && x.i(k - 1) == 0 && x.q(k - 1) == 0) {
            ++zprev_blocks[k / blk];
            if (i == 0 && q == 0) ++zsame_blocks[k / blk];
        }
        if (i == 32767 || i == -32768) ++c.clipped_i;
        if (xc.channels == 2 && (q == 32767 || q == -32768)) ++c.clipped_q;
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
    // A run reaching the file's end is a truncation (marked ends_file; not a dropout).
    if (zrun >= kMinRun) {
        c.zero_runs.push_back({zstart, zrun});
        c.zero_runs.back().ends_file = true;
        c.zero_run_samples += zrun;
    }
    if (frun >= kMinRun) {  // Departure: the audit flushed only a trailing zero run, not a trailing frozen run
        c.frozen_runs.push_back({fstart, frun});
        c.frozen_runs.back().ends_file = true;
        c.frozen_run_samples += frun;
    }
    // Each run's chance (the coordinating session's ruling of 2026-12-09, with p conditioned on the run's value): p = the
    // share of pairs (k - 1, k) whose sample k equals its predecessor, among the pairs whose predecessor k - 1 holds the
    // run's (I, Q) value, about 1 s either side of the run, the run's own pairs excluded; E = N p^(L - 1), an upper bound
    // on the number of runs of at least L samples expected by chance in the file's N samples (CodeRun's comment derives
    // it). No such pair outside the run gives p = 0 and E = 0: nothing in the neighborhood says the value occurs.
    //   Why conditioned: in a quiet file the run's value is the commonest, so the share over all values understates p (white
    // noise of 0.3 codes rms per component: 0.68 over all values, 0.82 after (0, 0)) and E by orders of magnitude.
    //   Two passes, because other runs in the neighborhood bias p either way: a dropout beside it (N2GZ's fills come in
    // clusters with gaps of 3 to 29 ms) makes p near 1, and leaving out the chance runs of a quiet file makes p too low
    // (0.79 instead of 0.82 above). Pass 1 leaves out every run of kMinRun or more; pass 2 leaves out the run itself and
    // the runs pass 1 judged dropouts (E < kChanceMax), and its E is the run's. p is a one-step estimate: in band-limited
    // audio a run that has lasted may be likelier to go on than p says, so E may be low there (a known limitation).
    //   Neighborhood, by the later sample k of each pair: zero runs, the whole 0.1 s blocks from the run's first block less
    // 10 to its last plus 10 (1 to 1.1 s either side; counted per block in the loop above); frozen runs, 1 s either side by a
    // direct scan for the run's value (frozen runs are few: a value other than (0, 0) is rarely common enough for chance
    // runs of 16).
    const u64 one_s = static_cast<u64>(std::llround(xc.rate_hz));
    auto chances = [&](std::vector<CodeRun>& runs, bool zero) {
        struct Hood {
            u64 s0, s1, prev, same;
        };
        std::vector<Hood> hood(runs.size());
        for (std::size_t j = 0; j < runs.size(); ++j) {
            const CodeRun& r = runs[j];
            Hood& h = hood[j];
            h.prev = h.same = 0;
            if (zero) {
                const u64 b0 = r.start / blk >= 10 ? r.start / blk - 10 : 0;
                const u64 b1 = std::min<u64>(zprev_blocks.size() - 1, (r.start + r.length) / blk + 10);
                h.s0 = b0 * blk;
                h.s1 = std::min<u64>(n, (b1 + 1) * blk);
                for (u64 b = b0; b <= b1; ++b) {
                    h.prev += zprev_blocks[b];
                    h.same += zsame_blocks[b];
                }
            } else {
                const int vi = x.i(r.start), vq = x.q(r.start);
                h.s0 = std::max<u64>(1, r.start >= one_s ? r.start - one_s : 0);
                h.s1 = std::min<u64>(n, r.start + r.length + one_s + 1);
                for (u64 k = h.s0; k < h.s1; ++k)
                    if (x.i(k - 1) == vi && x.q(k - 1) == vq) {
                        ++h.prev;
                        if (x.i(k) == vi && x.q(k) == vq) ++h.same;
                    }
            }
        }
        // The pairs of run m inside [s0, s1): predecessors in the run, k from start + 1 to start + L (the last only if it
        // is in the file), equal for k up to start + L - 1.
        auto overlap = [](u64 lo, u64 hi, u64 s0, u64 s1) -> u64 {  // [lo, hi] with [s0, s1)
            const u64 a = std::max(lo, s0), b = std::min(hi + 1, s1);
            return b > a ? b - a : 0;
        };
        auto estimate = [&](std::size_t j, const std::vector<char>& leave_out) {
            const Hood& h = hood[j];
            double prev = static_cast<double>(h.prev), same = static_cast<double>(h.same);
            const int vi = x.i(runs[j].start), vq = x.q(runs[j].start);
            auto take = [&](std::size_t m) {
                const CodeRun& o = runs[m];
                if (!zero && (x.i(o.start) != vi || x.q(o.start) != vq)) return;
                prev -= static_cast<double>(overlap(o.start + 1, std::min<u64>(o.start + o.length, n - 1), h.s0, h.s1));
                same -= static_cast<double>(overlap(o.start + 1, o.start + o.length - 1, h.s0, h.s1));
            };
            for (std::size_t m = j + 1; m-- > 0 && runs[m].start + runs[m].length + 1 > h.s0;)
                if (m == j || leave_out[m]) take(m);
            for (std::size_t m = j + 1; m < runs.size() && runs[m].start < h.s1; ++m)
                if (leave_out[m]) take(m);
            const double p = prev > 0.5 ? std::clamp(same / prev, 0.0, 1.0) : 0.0;
            return std::pair{p, static_cast<double>(n) * std::pow(p, static_cast<double>(runs[j].length - 1))};
        };
        std::vector<char> all(runs.size(), 1), judged(runs.size(), 0);
        for (std::size_t j = 0; j < runs.size(); ++j) judged[j] = estimate(j, all).second < kChanceMax;
        for (std::size_t j = 0; j < runs.size(); ++j) std::tie(runs[j].p_equal, runs[j].chance_expected) = estimate(j, judged);
    };
    chances(c.zero_runs, true);
    chances(c.frozen_runs, false);
    c.q_eff_codes = effective_step(xc);
    c.samples = n;
    c.channels = xc.channels;
    return c;
}

// ---------------------------------------------------------------------------------------------------------------------
Spectra spectra(const Codes& xc, std::optional<double> center_hz) {
    const CodeView x = xc.view();
    Spectra s;
    const u64 n = x.n;
    const double fs = xc.rate_hz;
    s.rate_hz = fs;
    int nfft = 1;
    while (fs / nfft > 50.0) nfft <<= 1;  // bins <= 50 Hz (heuristic: resolves the FT8 sub-bands of 250 Hz)
    s.fft_n = nfft;
    s.hop = static_cast<int>(std::lround(fs / 100.0));  // 10 ms frames (heuristic: 1/50 of an FT8 slot's 0.5 s start)
    if (n <= static_cast<u64>(std::max(nfft, 8192)) || s.hop < 1) return s;

    // The FT8 dials whose band lies in the span (the audit's rule: dial + 2 kHz within rate / 2 - 3.5 kHz of the center; the
    // mirrored band lies at the negated offset, so one test covers both orientations). Departure: the audit also required
    // rate >= 96 kHz; here any rate with a known center. Departure: the audit knew 5 dials (3 573, 7 074, 10 136, 14 074 and
    // 21 074 kHz); here 11 (kFt8DialsKhz), which changes the span of none of its 47 recordings.
    if (center_hz)
        for (const double d : kFt8DialsKhz) {
            const double off = d * 1000.0 - *center_hz;
            if (std::fabs(off + 2000.0) <= fs / 2 - 3500.0) s.dials_khz.push_back(d);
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
// What it cannot find, by construction: a lag under B = 528 samples (2.75 ms at 192 kHz), since an indexed window must lie
// wholly before the query's; and it is sure to find only repeats of B + S - 1 = 588 samples or more (3.1 ms at 192 kHz),
// which always hold an indexed window.
RepeatResult find_repeats(const Codes& xc, double q, std::optional<double> floor_p5, const RepeatOptions& opt) {
    const CodeView x = xc.view();
    RepeatResult res;
    const u64 n = x.n;
    constexpr int G = 16, J = 32, B = (J + 1) * G, S = 61, BL = 32;
    // Acceptance: residual rms per complex sample r <= r_acc = min(3 q_eff, 0.35 x the 5th-percentile noise floor).
    // Derived part: a false match between independent noise leaves about sqrt(2) x the floor; 0.35 x the floor is 12 dB
    // under that (heuristic margin). 3 q_eff (heuristic) bounds it where the floor is far above the quantization: rounding
    // a rotated copy to codes leaves about q / sqrt(6) rms per complex sample (derived), 7x below 3 q.
    const double r_acc = floor_p5 ? std::min(3.0 * q, 0.35 * *floor_p5) : 3.0 * q;
    res.accept_resid_rms_codes = r_acc;
    // Departure: the audit searched files of more than 100 000 samples; here any of at least 4 B + S = 2 173 samples.
    if (n < static_cast<u64>(4 * B + S)) return res;
    res.searched = true;
    // Windows quieter than 3 q_eff rms (heuristic) or with more than one tie among their sub-block energies are not searched:
    // there the signs are set by rounding and match by chance.
    const double min_rms = opt.min_window_rms_codes > 0 ? opt.min_window_rms_codes : 3.0 * q;
    const double min_w = min_rms * min_rms * B;

    u64 cap = 1;
    while (cap < 2 * (n / S) + 1024) cap <<= 1;
    const int bits_h = std::countr_zero(cap);
    // Key, second key, position / S + 1 (0 = empty). Departure: the audit stored the position itself in 32 bits, which wraps
    // past 4.3e9 samples; position / S + 1 holds files to 2.6e11 samples.
    std::vector<u32> hk(cap, 0), h2(cap, 0), hp(cap, 0);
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
    if (k <= 0) return inj;
    x.own();  // the copies go into memory, never into the file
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
// FT8 slot-grid timeline (ft8an.py and ft8fine.py, ported). x(t), the FT8 band's power in dB re 1 FS² per bin every 10 ms,
// is cut into windows of nfold slots of P = 15 s; each window's profile (x less its median, averaged over its slots) is correlated with
// the template T = +1 where ((t - phi) mod 15 s) lies in [0.5, 13.14) s (an FT8 transmission starts 0.5 s into its slot and
// lasts 12.64 s: the protocol's numbers, derived) and the rest -1, mean removed; phi_hat maximizes it on the 10 ms grid.
// dev = phi_hat - phi_expected, wrapped to [-7.5, 7.5) s, phi_expected = (-start_utc_s) mod 15 s, is the file's time error
// there: minus the samples missing so far over the rate, plus the stations' common clock offset. Windows whose contrast
// (the mean band level of the on part minus that of the off part, dB re the off part's level) is under 1.5 dB are not used
// (heuristic: no FT8 activity resolved).
namespace {

constexpr double kSlotS = 15.0, kOn0 = 0.5, kOn1 = 13.14, kMinContrastDb = 1.5;

double period_score(const std::vector<double>& x, double P, double dt) {
    // The period-P pattern's strength: the folded profile's p95 - p5, dB re its p5 level, median over 300 s windows
    // (heuristic measure).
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

// The changes' places and sizes. Each change the detector kept (a run of large k-median differences, confirmed by 300 s
// medians) is placed at a < b, window indices into the used windows: a the last at the old level, b the first at the new.
// The levels are medians over the stretch before a (back to 300 s before it, never past the previous change's b) and after b
// (to 300 s after it, never past the next change's a), so a neighbor less than 300 s away is not counted twice and the sizes
// add up. Given the levels, (a, b) minimizes, over the windows near the detector's run, sum |dev - model| + lambda (b - a - 1),
// the model the old level to a, the new from b and a straight line between (L1, robust to a garbled window); lambda = one
// window's scatter (heuristic: a window between the levels must bring the fit more than its own scatter to widen the
// change). Levels and places are refitted in turn until they stop changing (at most 8 rounds); a change whose size falls
// under the step threshold, or turns against the detector's sign, is dropped.
namespace {

struct Change {
    std::size_t q0 = 0, q1 = 0;  // the detector's boundaries (boundary q lies between windows q - 1 and q), widened by one
    double sgn = 0.0, t = 0.0, d = 0.0;
    std::size_t a = 0, b = 0;
    double lb = 0.0, la = 0.0;
    int nb = 0, na = 0;
    std::vector<std::pair<std::size_t, double>> parts;  // each part: q, the pair (q - 1, q), and its change, s
};

void place_changes(std::vector<Change>& ch, const std::vector<double>& dv, const std::vector<double>& tt, double thr,
                   double lambda) {
    const std::size_t m = dv.size();
    auto bounds = [&](std::size_t k) {
        return std::pair{k > 0 ? ch[k - 1].b : std::size_t{0}, k + 1 < ch.size() ? ch[k + 1].a : m - 1};
    };
    auto levels = [&](std::size_t k) {
        Change& c = ch[k];
        const auto [lo, hi] = bounds(k);
        std::vector<double> before, after;
        for (std::size_t j = lo; j <= c.a; ++j)
            if (tt[j] >= tt[c.a] - 300.0) before.push_back(dv[j]);
        for (std::size_t j = c.b; j <= hi; ++j)
            if (tt[j] <= tt[c.b] + 300.0) after.push_back(dv[j]);
        c.lb = median(before);
        c.la = median(after);
        c.nb = static_cast<int>(before.size());
        c.na = static_cast<int>(after.size());
    };
    for (int round = 0; round < 8 && !ch.empty(); ++round) {
        bool moved = false;
        for (std::size_t k = 0; k < ch.size(); ++k) {
            Change& c = ch[k];
            levels(k);
            const auto [lo, hi] = bounds(k);
            // Refit the place in [r0, r1]: the detector's run, two windows wider each side, inside the neighbors.
            const std::size_t r0 = std::max(lo, c.q0 >= 3 ? c.q0 - 3 : 0), r1 = std::min(hi, c.q1 + 2);
            if (r1 <= r0) continue;
            double best = std::numeric_limits<double>::infinity();
            std::size_t ba = c.a, bb = c.b;
            for (std::size_t a = r0; a < r1; ++a)
                for (std::size_t b = a + 1; b <= r1; ++b) {
                    double cost = lambda * static_cast<double>(b - a - 1);
                    for (std::size_t j = r0; j <= r1; ++j) {
                        const double mdl = j <= a ? c.lb : (j >= b ? c.la : c.lb + (c.la - c.lb) * (tt[j] - tt[a]) / (tt[b] - tt[a]));
                        cost += std::fabs(dv[j] - mdl);
                    }
                    if (cost < best - 1e-12) {
                        best = cost;
                        ba = a;
                        bb = b;
                    }
                }
            if (ba != c.a || bb != c.b) moved = true;
            c.a = ba;
            c.b = bb;
        }
        for (std::size_t k = 0; k < ch.size(); ++k) levels(k);
        const std::size_t before_drop = ch.size();
        std::erase_if(ch, [&](const Change& c) { return std::fabs(c.la - c.lb) < thr || sign(c.la - c.lb) != c.sgn; });
        if (!moved && ch.size() == before_drop) break;
    }
    for (std::size_t k = 0; k < ch.size(); ++k) levels(k);
    // Parts (added after the rec-check-1 re-review: two losses closer than about k windows fall in one detector run, and
    // the fit above, one old level, one line, one new level, places a single sharp step at the larger). A part is a pair
    // of adjacent windows (q - 1, q) whose change in the change's direction is at least the step threshold measured
    // across both neighbors: the least of dev[j] - dev[i] over i in {q - 2, q - 1} and j in {q, q + 1}, times the sign
    // (so one garbled window, or the second window after a sharp step, is not a part); that least change is the part's
    // size, a single window's scatter rather than a median's. Parts are looked for where the
    // place was fitted (the detector's run, widened by 3 and 2 windows, inside the neighbors); the span is widened to
    // cover every part, and the levels, so the size, are measured outside it again.
    for (std::size_t k = 0; k < ch.size(); ++k) {
        Change& c = ch[k];
        const auto [lo, hi] = bounds(k);
        const std::size_t r0 = std::max(lo, c.q0 >= 3 ? c.q0 - 3 : 0), r1 = std::min(hi, c.q1 + 2);
        c.parts.clear();
        for (std::size_t q = std::max<std::size_t>(r0 + 1, 1); q <= r1; ++q) {
            double least = std::numeric_limits<double>::infinity();
            for (const std::size_t i : {q >= 2 && q - 2 >= lo ? q - 2 : q - 1, q - 1})
                for (const std::size_t j : {q, q + 1 <= hi ? q + 1 : q}) least = std::min(least, (dv[j] - dv[i]) * c.sgn);
            if (least >= thr) c.parts.push_back({q, least * c.sgn});
        }
        if (!c.parts.empty()) {
            c.a = std::min(c.a, c.parts.front().first - 1);
            c.b = std::max(c.b, c.parts.back().first);
        }
    }
    for (std::size_t k = 0; k < ch.size(); ++k) levels(k);
}

}  // namespace

Timeline timeline(const std::vector<double>& x, const Spectra& sp, int nfold, int step, std::optional<double> s0,
                  const Timeline* guide) {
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
    // [-7.5, 7.5) s, so a true change of 7.5 s or more between two used windows reads 15 s less (a loss of 9 s as a gain of
    // 6 s, a loss of 15 s as none).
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
    // Departure (added): unwrapped slot to slot. The coarse timeline's windows are 4 slots (60 s) apart, so losses adding up
    // to 7.5 s or more within 60 s would be wrapped; each of its windows is moved by the multiple of 15 s that brings it
    // nearest the median of the fine timeline's used windows (one slot apart) within its own span, where there are any.
    // Losses arrive in pieces far under 7.5 s a slot in every file seen, so only a single loss of 7.5 s or more within one
    // slot pair of the fine timeline (or across a stretch of its unused windows) stays ambiguous.
    if (guide)
        for (const std::size_t i : gi) {
            std::vector<double> close_by;
            for (const TimelineRow& g : guide->rows)
                if (g.used && std::fabs(g.t_s - rows[i].tc) <= P * nfold / 2.0) close_by.push_back(g.dev_s);
            if (!close_by.empty()) dev[i] += P * std::round((median(close_by) - dev[i]) / P);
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
    std::vector<Change> changes;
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
                // Departure (added): the change's first place, the adjacent pair of used windows in the run of large
                // k-median differences (its boundaries, widened by one) with the largest change in its direction;
                // place_changes then refits the place and measures the size between the neighbors.
                Change c;
                c.q0 = std::max<std::size_t>(1, steps[i].i - 1);
                c.q1 = std::min(m - 1, steps[j].i + 1);
                c.sgn = sign(d300);
                c.t = ts;
                c.d = d300;
                double bc = -std::numeric_limits<double>::infinity();
                for (std::size_t q = c.q0; q <= c.q1; ++q) {
                    const double chg = (dv[q] - dv[q - 1]) * c.sgn;
                    if (chg > bc) {
                        bc = chg;
                        c.b = q;
                    }
                }
                c.a = c.b - 1;
                if (changes.empty() || c.a >= changes.back().b) changes.push_back(c);
                else if (std::fabs(c.d) > std::fabs(changes.back().d)) changes.back() = c;  // the same pair: keep the larger
            }
        }
        i = j + 1;
    }
    place_changes(changes, dv, tt, thr, std::max(tl.window_scatter_s, 0.01));
    for (const Change& c : changes) {
        TimelineStep st;
        st.t_s = c.t;
        st.size_s = c.la - c.lb;
        st.windows_before = c.nb;
        st.windows_after = c.na;
        st.size_err_s = 1.2533 * tl.window_scatter_s * std::sqrt(1.0 / std::max(1, c.nb) + 1.0 / std::max(1, c.na));
        st.from_s = tt[c.a];
        st.to_s = tt[c.b];
        st.gradual = c.b > c.a + 1;
        for (const auto& [q, change] : c.parts) st.parts.push_back({tt[q - 1], tt[q], change});
        double best = -std::numeric_limits<double>::infinity();
        for (std::size_t q = c.a + 1; q <= c.b; ++q)
            if ((dv[q] - dv[q - 1]) * c.sgn > best) {
                best = (dv[q] - dv[q - 1]) * c.sgn;
                st.local_change_s = dv[q] - dv[q - 1];
            }
        tl.steps.push_back(st);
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
// a shorter period. Folded profile of 300 bins, contrast p95 - p5 (dB re its p5 level); scanned 12 to 18 s in 2 ms steps
// (period.py), then to 0.1 ms within 2 ms of the best (Departure: added).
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
        r.fine = timeline(xs[o], sp, 2, 1, s0, nullptr);
        if (t_last > 1200.0) r.coarse = timeline(xs[o], sp, 8, 4, s0, &r.fine);
        if (t_last <= 1200.0) r.coarse = r.fine;
        best_period(xs[o], sp, r.best_period_s, r.best_period_contrast_db);
        out.push_back(std::move(r));
    }
    return out;
}

const Ft8Result* chosen_dial(const std::vector<Ft8Result>& results) {
    const Ft8Result* best = nullptr;
    for (const Ft8Result& r : results)
        if ((r.coarse.has_stats || r.fine.has_stats) && (!best || r.period_contrast_db > best->period_contrast_db)) best = &r;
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

std::string step_text(const TimelineStep& s, const RepeatResult* repeats, double rate_hz) {
    auto f = [](double x, int p) {
        char b[64];
        std::snprintf(b, sizeof b, "%.*f", p, x);
        return std::string(b);
    };
    std::string t = f(s.from_s, 1) + "-" + f(s.to_s, 1) + "s" + (s.gradual ? " gradual" : "") + ":" + f(s.size_s, 3) + "s+-" +
                    f(s.size_err_s, 3) + "s";
    if (s.parts.size() >= 2) {
        t += " parts";
        for (std::size_t i = 0; i < s.parts.size(); ++i)
            t += (i ? "/" : " ") + f(s.parts[i].from_s, 0) + "-" + f(s.parts[i].to_s, 0) + ":" + f(s.parts[i].change_s, 2);
    }
    if (step_uncertain(s, repeats, rate_hz)) t += " uncertain";
    return t;
}

// ---------------------------------------------------------------------------------------------------------------------
// The verdict. Thresholds (heuristics, set on the audit's 47 recordings, rec-audit-1, unless stated):
//   kLossMinS = 0.3 s: twice the largest |net change| among the 27 clean spare-radio files (0.14 s), under the smallest
//     loss found (0.77 s, 80 m 2026-11-17 1013Z).
//   A loss needs net change <= -max(kLossMinS, kLossStepFactor x the timeline's step threshold), the factor 3 so that a
//     coarse 2017 timeline (step threshold 0.2 to 0.4 s) needs about 0.6 to 1.2 s; clean needs |net change| under
//     max(kLossMinS, the step threshold); between the two, or a gain of time beyond it, is unknown.
//   kPeriodLossPpm = -5 000 ppm: a fold period that much short of 15 s is samples missing evenly (N2GZ: -56 300 ppm);
//     far beyond a sample clock's error (the RSP1A's measured within 20 ppm) and the scan's 2 ms step (133 ppm). The period
//     gives a loss when the loss is too fast for the timeline to see (tested first): its fold of F slots smears the pattern
//     by |e| x F x 15 s, and at kBlindSmearS = 1.18 s, half the 2.36 s off part of an FT8 slot (15 - 12.64 s, the
//     protocol's numbers; the half is heuristic), its windows lose their contrast and its net change is no measure. Else
//     only when the timeline agrees in size: net change <= -kLossMinS and at least kPeriodAgreeShare = 1/2 (heuristic) of
//     the e x span the period implies (samples missing evenly at the share e lose e x span over the timeline's span).
//     Otherwise the period disagrees with the timeline (a false peak, from weak FT8 or another periodic signal, is the
//     likelier cause): unknown.
//   kClockNotePpm = 300 ppm: a fold period off by more is noted (W3OA: +500 to +1 100 ppm), not judged.
//   Dropouts: any zero or frozen run of kMinRun samples or more that starts after the first kStartupS and that chance
//     does not explain, fewer than kChanceMax runs of its length expected by chance in the file (the coordinating
//     session's rulings of 2026-12-09: a driver that fills a lost buffer with zeros loses samples without moving the time;
//     in a file as quiet as the owner's K3 audio, runs of 16 equal codes occur by chance).
//   Clipping: more than kClipShareMax of the codes at full scale.
//   The run report and the auxi chunk are hints only (the owner's ruling): they decide nothing while the FT8 timeline is
//     there, except that a hinted loss 7.5 s or more beyond the timeline's makes a clean timeline unknown (a single loss of
//     7.5 s or more within one slot reads 15 s less on the timeline).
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
    const bool searched = in.repeats && in.repeats->searched;
    if (searched) {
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
        add(in.repeats ? "repeat search not run (file too short)" : "repeat search not run");
    }
    bool dropouts = false, clipping = false;
    if (in.cheap) {
        const auto& c = *in.cheap;
        if (c.clipped_i + c.clipped_q) {
            char share[32];
            std::snprintf(share, sizeof share, "%.1e", c.clipped_share());
            clipping = c.clipped_share() > kClipShareMax;
            add(std::to_string(c.clipped_i + c.clipped_q) + " clipped codes (" + share + " of the codes" +
                (clipping ? ", above 1e-5: clipping)" : ", under 1e-5)"));
        }
        const auto startup = static_cast<std::uint64_t>(kStartupS * fs);
        auto sci = [](double x) {
            char b[32];
            std::snprintf(b, sizeof b, "%.1e", x);
            return std::string(b);
        };
        for (const auto& [kind, runs] : {std::pair{"zero", &c.zero_runs}, std::pair{"frozen", &c.frozen_runs}}) {
            std::uint64_t n_late = 0, s_late = 0, n_early = 0, s_early = 0, n_chance = 0, s_chance = 0;
            double worst = 0.0, least = std::numeric_limits<double>::infinity();
            for (const CodeRun& r : *runs) {
                if (r.ends_file && r.start >= startup) {
                    add(std::string("a ") + kind + " run of " + std::to_string(r.length) + " samples ends the file, " +
                        f(static_cast<double>(r.length) / fs * 1000.0, 1) + " ms (truncation, not a dropout)");
                } else if (r.start < startup) {
                    ++n_early;
                    s_early += r.length;
                } else if (!is_dropout(r, fs)) {
                    ++n_chance;
                    s_chance += r.length;
                    least = std::min(least, r.chance_expected);
                } else {
                    ++n_late;
                    s_late += r.length;
                    worst = std::max(worst, r.chance_expected);
                }
            }
            if (n_late) {
                dropouts = true;
                add(std::to_string(n_late) + " " + kind + " runs >= 16 samples, " + f(static_cast<double>(s_late) / fs * 1000.0, 1) +
                    " ms (chance runs expected at most " + sci(worst) + ")");
            }
            if (n_chance)
                add(std::to_string(n_chance) + " " + kind + " runs >= 16 samples, " + f(static_cast<double>(s_chance) / fs * 1000.0, 1) +
                    " ms, likely chance (at least " + sci(least) + " expected; a dropout needs under 0.01)");
            if (n_early)
                add(std::to_string(n_early) + " " + kind + " runs >= 16 samples in the first 0.1 s, " +
                    f(static_cast<double>(s_early) / fs * 1000.0, 1) + " ms (start-up, ignored)");
        }
    }
    bool loss = false, undecided = false, have_ft8 = false;
    double net = 0.0;
    if (in.ft8 && in.ft8->judged().has_stats) {
        have_ft8 = true;
        const Timeline& t = in.ft8->judged();
        net = t.total_change_s;
        const double thr_loss = std::max(kLossMinS, kLossStepFactor * t.step_threshold_s);
        const double thr_clean = std::max(kLossMinS, t.step_threshold_s);
        std::string s = "FT8 " + f(in.ft8->dial_khz, 0) + " kHz net change " + sf(t.total_change_s, 2) + " s (loss at <= -" +
                        f(thr_loss, 2) + " s)";
        if (&t == &in.ft8->fine && in.ft8->coarse.fold_slots != in.ft8->fine.fold_slots)
            s += " on the 2-slot timeline (too little FT8 for the 8-slot one)";
        if (!in.ft8->fine.steps.empty()) {
            s += ", steps";
            for (const TimelineStep& st : in.ft8->fine.steps) {
                s += " " + f(st.from_s, 0) + "-" + f(st.to_s, 0) + " s " + sf(st.size_s, 2) + " +- " + f(st.size_err_s, 2) + " s";
                std::string marks;
                if (st.gradual) marks = "gradual";
                if (st.parts.size() >= 2) {
                    marks += std::string(marks.empty() ? "" : ", ") + std::to_string(st.parts.size()) + " parts";
                    for (std::size_t i = 0; i < st.parts.size(); ++i)
                        marks += (i ? ", " : " ") + f(st.parts[i].from_s, 0) + "-" + f(st.parts[i].to_s, 0) + " s " +
                                 sf(st.parts[i].change_s, 2) + " s";
                }
                if (step_uncertain(st, in.repeats, fs)) marks += std::string(marks.empty() ? "" : ", ") + "uncertain";
                if (!marks.empty()) s += " (" + marks + ")";
            }
        }
        add(s);
        if (t.total_change_s <= -thr_loss) loss = true;
        else if (std::fabs(t.total_change_s) >= thr_clean) undecided = true;
        const double ppm = in.ft8->period_rate_ppm();
        std::string ps = "fold period " + f(in.ft8->best_period_s, 4) + " s (" + sf(ppm, 0) + " ppm re 15 s)";
        if (ppm <= kPeriodLossPpm) {
            const double smear = std::fabs(ppm) * 1e-6 * t.fold_slots * kSlotS;
            const double implied = ppm * 1e-6 * t.span_s;  // the net change samples missing evenly would give, s
            if (smear >= kBlindSmearS) {
                loss = true;
                undecided = false;
                ps += ": samples missing throughout, too fast for the timeline to measure (its " + std::to_string(t.fold_slots) +
                      "-slot fold smears by " + f(smear, 2) + " s, so its net change is no measure)";
            } else if (t.total_change_s <= -kLossMinS && t.total_change_s <= kPeriodAgreeShare * implied) {
                loss = true;
                undecided = false;
                ps += ": samples missing throughout; the timeline's net change is " +
                      f(100.0 * t.total_change_s / implied, 0) + " % of the " + sf(implied, 2) + " s the period implies over " +
                      f(t.span_s, 0) + " s";
            } else {
                if (!loss) undecided = true;
                ps += ": the timeline's net change does not show the " + sf(implied, 2) + " s the period implies over " +
                      f(t.span_s, 0) + " s (agreement needs half of it and -0.3 s; a false peak is likelier), so unknown";
            }
        } else if (std::fabs(ppm) >= kClockNotePpm && !loss) {
            ps += ": sample clock off, or losses spread out";
        }
        add(ps);
    }
    // Hints: the run report's wall time and the auxi chunk's span, each minus the file's length (a loss is positive).
    std::optional<double> hint_s;
    if (in.hints || in.auxi_span_minus_length_s) {
        std::string s;
        if (in.hints && in.hints->wall_minus_file_s) {
            s += "report wall minus file length " + sf(*in.hints->wall_minus_file_s, 2) + " s";
            hint_s = *in.hints->wall_minus_file_s;
        }
        if (in.hints && in.hints->wall_minus_delivered_s)
            s += std::string(s.empty() ? "" : ", ") + "report wall minus delivered " + sf(*in.hints->wall_minus_delivered_s, 2) + " s";
        if (in.auxi_span_minus_length_s) {
            s += std::string(s.empty() ? "" : ", ") + "auxi span minus length " + sf(*in.auxi_span_minus_length_s, 2) + " s";
            if (!hint_s) hint_s = *in.auxi_span_minus_length_s;
        }
        if (!s.empty()) {
            const bool hint_loss = hint_s && *hint_s >= kLossMinS;
            if (have_ft8 && hint_s && *hint_s + net >= 7.5) {
                s += " (7.5 s or more beyond the timeline's loss: a single loss of 7.5 s or more within one slot reads 15 s less "
                     "there)";
                if (!loss) undecided = true;
            } else if (have_ft8 && hint_s && hint_loss != loss) {
                s += " (disagrees; the FT8 timeline decides)";
            }
            add("hint: " + s);
            if (!have_ft8 && hint_loss) undecided = true;
        }
    }
    std::string verdict;
    if (spliced && loss) verdict = "spliced and losing samples";
    else if (spliced && undecided) verdict = "spliced, loss unknown";
    else if (spliced) verdict = "spliced";
    else if (loss) verdict = "losing samples";
    else if (undecided) verdict = "unknown";
    for (const auto& [on, word] : {std::pair{dropouts, "dropouts"}, std::pair{clipping, "clipping"}})
        if (on) verdict += (verdict.empty() ? "" : ", ") + std::string(word);
    if (verdict.empty()) verdict = "clean";
    if (!searched && !have_ft8) verdict += " (no repeat search, no FT8 check)";
    else if (!searched) verdict += " (no repeat search)";
    else if (!have_ft8) verdict += " (no FT8 check)";
    if (in.injected_copies >= 0)
        verdict = "injected test (" + std::to_string(in.injected_copies) + " copies), not a verdict: " + verdict;
    v.verdict = verdict;
    v.evidence = ev.str();
    return v;
}

}  // namespace kz4ap::reccheck
