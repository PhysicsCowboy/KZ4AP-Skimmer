// What a gap in a live radio's stream does to the decode after it, filled with exact zeros (SdrplaySource; docs/decision-log.md,
// 2026-12-08, sample-count-1), filled with 1e-30 FS (not exact zeros: the pipeline as before its rule for filler, kFillRunSamples) or
// spliced out: a generated band of 8 stations at 48 kHz on the app's path (segmental, its detector
// and DC blocker), gaps of 0.1, 0.5 and 2 s at 20, 35 and 50 s, scored in the 5 s after each gap ends against the text sent then.
// Labeled measurement (printed): without KZ4AP_MEASUREMENT it skips.
#include "kz4ap/decoder_name.hpp"
#include "kz4ap/engine.hpp"
#include "kz4ap/event_bus.hpp"
#include "kz4ap/morse.hpp"

#include "test_signals.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace kz4ap;

namespace {

constexpr double kRate = 48000.0;
constexpr double kDurationS = 70.0;
constexpr double kNoiseSigma = 0.02;  // FS per component
constexpr double kWindowS = 5.0;

struct Gap {
    double at_s, length_s;
};
const std::vector<Gap> kGaps = {{20.0, 0.1}, {35.0, 0.5}, {50.0, 2.0}};

struct Station {
    double freq_hz, s500_db, wpm;
};
// Spread over the band, none near the center; levels dB SNR in 500 Hz (re the noise's power in 500 Hz).
const std::vector<Station> kStations = {{-15000, 6, 22},  {-9000, 10, 28}, {-3000, 15, 18}, {1500, 20, 32},
                                        {4000, 25, 25},   {8000, 8, 20},   {12000, 12, 30}, {17000, 30, 26}};

double amplitude(double s500_db) { return kNoiseSigma * std::sqrt(500.0 / kRate) * std::pow(10.0, s500_db / 20.0); }

struct Sent {
    char c;
    double start_s;
};

// Random words of letters and digits, 2 to 6 characters, until past the recording's end.
std::string text_for(std::mt19937& rng, double wpm) {
    const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::uniform_int_distribution<int> letter(0, static_cast<int>(alphabet.size()) - 1), length(2, 6);
    std::string text;
    while (test::duration_for(text.empty() ? "E" : text, wpm, 0.0) < kDurationS + 5.0) {
        if (!text.empty()) text += ' ';
        const int n = length(rng);
        for (int i = 0; i < n; ++i) text += alphabet[static_cast<std::size_t>(letter(rng))];
    }
    return text;
}

// Each character's first mark, s.
std::vector<Sent> sent_of(const std::string& text, double wpm, double start_s) {
    const auto intervals = test::keying(text, wpm, start_s);
    std::vector<Sent> out;
    std::size_t element = 0;
    for (char c : text) {
        if (c == ' ') continue;
        out.push_back({c, intervals[element].first});
        element += morse::encode(std::string(1, c)).size();
    }
    return out;
}

struct Decoded {
    double freq_hz = 0;
    std::vector<DecodedSymbol> chars;
};

std::map<std::uint32_t, Decoded> decode(const std::vector<Sample>& x) {
    EventBus bus;
    std::map<std::uint32_t, Decoded> tracks;
    bus.subscribe([&](const Event& e) {
        const auto* d = std::get_if<DecodedTextEvent>(&e);
        if (d == nullptr) return;
        Decoded& t = tracks[d->track_id];
        t.freq_hz = d->freq_hz;
        t.chars.insert(t.chars.end(), d->chars.begin(), d->chars.end());
        for (const TextCorrection& c : d->corrections) {
            t.chars.resize(std::min(c.from_index, t.chars.size()));
            t.chars.insert(t.chars.end(), c.chars.begin(), c.chars.end());
        }
    });
    EngineConfig config = engine_config_for_decoder("segmental");
    config.sample_rate = static_cast<int>(kRate);
    config.worker_threads = 3;
    Engine engine(config, bus);
    for (std::size_t i = 0; i < x.size(); i += 4096) engine.process(std::span<const Sample>(x).subspan(i, std::min<std::size_t>(4096, x.size() - i)));
    engine.finish();
    return tracks;
}

std::size_t edits(const std::string& a, const std::string& b) {
    std::vector<std::size_t> row(b.size() + 1);
    for (std::size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (std::size_t i = 1; i <= a.size(); ++i) {
        std::size_t diagonal = row[0];
        row[0] = i;
        for (std::size_t j = 1; j <= b.size(); ++j) {
            const std::size_t up = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = up;
        }
    }
    return row[b.size()];
}

struct Score {
    std::size_t truth = 0, edits = 0, junk = 0;
};

// Scores each gap's window. to_sender: a decoded time (stream s) to the sender's time (s).
template <typename ToSender>
std::vector<Score> score(const std::map<std::uint32_t, Decoded>& tracks, const std::vector<std::vector<Sent>>& sent, ToSender to_sender) {
    std::vector<Score> out(kGaps.size());
    for (std::size_t g = 0; g < kGaps.size(); ++g) {
        const double from = kGaps[g].at_s + kGaps[g].length_s, to = from + kWindowS;
        const auto in_window = [&](double sender_s) { return sender_s >= from && sender_s < to; };
        for (std::size_t s = 0; s < kStations.size(); ++s) {
            std::string truth, got;
            for (const Sent& c : sent[s])
                if (in_window(c.start_s)) truth += c.c;
            std::vector<std::pair<double, std::string>> symbols;
            for (const auto& [id, t] : tracks) {
                if (std::abs(t.freq_hz - kStations[s].freq_hz) > 50.0) continue;
                for (const DecodedSymbol& c : t.chars)
                    if (c.text != " " && c.heard_from == 0 && in_window(to_sender(c.start_s))) symbols.emplace_back(c.start_s, c.text);
            }
            std::sort(symbols.begin(), symbols.end());
            for (const auto& [t, text] : symbols) got += text;
            out[g].truth += truth.size();
            out[g].edits += edits(truth, got);
        }
        for (const auto& [id, t] : tracks) {
            const bool near = std::any_of(kStations.begin(), kStations.end(), [&](const Station& st) { return std::abs(t.freq_hz - st.freq_hz) <= 50.0; });
            if (near) continue;
            for (const DecodedSymbol& c : t.chars)
                if (c.text != " " && in_window(to_sender(c.start_s))) ++out[g].junk;
        }
    }
    return out;
}

TEST(GapFill, Measurement) {
    if (!std::getenv("KZ4AP_MEASUREMENT")) GTEST_SKIP() << "a measurement: set KZ4AP_MEASUREMENT=1";
    const int seeds = std::getenv("KZ4AP_GAP_SEEDS") ? std::atoi(std::getenv("KZ4AP_GAP_SEEDS")) : 3;
    std::vector<Score> total_ref(kGaps.size()), total_fill(kGaps.size()), total_near(kGaps.size()), total_splice(kGaps.size());
    // Per seed and gap, the edits of fill less those of the others: for the paired differences' standard errors.
    std::vector<std::vector<double>> fill_less_near(kGaps.size()), fill_less_splice(kGaps.size());
    for (int seed = 1; seed <= seeds; ++seed) {
        std::mt19937 rng(static_cast<unsigned>(seed));
        const auto n = static_cast<std::size_t>(kDurationS * kRate);
        std::vector<Sample> x(n);
        test::add_portable_noise(x, kNoiseSigma / std::sqrt(2.0), static_cast<unsigned>(100 + seed));
        // A radio's DC offset, 0.02 FS (the noise's own size; heuristic), which the DC blocker takes out.
        for (Sample& v : x) v += Sample(0.014f, -0.014f);
        std::vector<std::vector<Sent>> sent;
        for (const Station& st : kStations) {
            const double start = std::uniform_real_distribution<double>(0.2, 1.5)(rng);
            const std::string text = text_for(rng, st.wpm);
            const auto keyed = test::keyed_signal_of(test::keying(text, st.wpm, start), kRate, kDurationS, st.freq_hz, amplitude(st.s500_db));
            for (std::size_t i = 0; i < n; ++i) x[i] += keyed[i];
            sent.push_back(sent_of(text, st.wpm, start));
        }
        std::vector<Sample> filled = x, spliced;
        for (const Gap& g : kGaps)
            std::fill(filled.begin() + static_cast<std::ptrdiff_t>(g.at_s * kRate),
                      filled.begin() + static_cast<std::ptrdiff_t>((g.at_s + g.length_s) * kRate), Sample{});
        std::vector<Sample> near = x;
        for (const Gap& g : kGaps)
            std::fill(near.begin() + static_cast<std::ptrdiff_t>(g.at_s * kRate),
                      near.begin() + static_cast<std::ptrdiff_t>((g.at_s + g.length_s) * kRate), Sample(1e-30f, 0.0f));
        std::vector<std::size_t> cut_at;  // stream index of each splice in `spliced`
        std::size_t from = 0;
        for (const Gap& g : kGaps) {
            const auto a = static_cast<std::size_t>(g.at_s * kRate), b = static_cast<std::size_t>((g.at_s + g.length_s) * kRate);
            spliced.insert(spliced.end(), x.begin() + static_cast<std::ptrdiff_t>(from), x.begin() + static_cast<std::ptrdiff_t>(a));
            from = b;
        }
        spliced.insert(spliced.end(), x.begin() + static_cast<std::ptrdiff_t>(from), x.end());
        const auto same = [](double t) { return t; };
        const auto spliced_to_sender = [](double t) {
            double sender = t, removed = 0.0;
            for (const Gap& g : kGaps) {
                if (t >= g.at_s - removed) sender += g.length_s;
                removed += g.length_s;
            }
            return sender;
        };
        const auto r = score(decode(x), sent, same), f = score(decode(filled), sent, same), nf = score(decode(near), sent, same),
                   s = score(decode(spliced), sent, spliced_to_sender);
        for (std::size_t g = 0; g < kGaps.size(); ++g) {
            std::printf("seed %d gap %.1f s: truth %zu; edits ref %zu fill %zu near %zu splice %zu; junk ref %zu fill %zu near %zu splice %zu\n",
                        seed, kGaps[g].length_s, r[g].truth, r[g].edits, f[g].edits, nf[g].edits, s[g].edits, r[g].junk, f[g].junk,
                        nf[g].junk, s[g].junk);
            fill_less_near[g].push_back(static_cast<double>(f[g].edits) - static_cast<double>(nf[g].edits));
            fill_less_splice[g].push_back(static_cast<double>(f[g].edits) - static_cast<double>(s[g].edits));
            const auto add = [&](std::vector<Score>& total, const std::vector<Score>& one) {
                total[g].truth += one[g].truth;
                total[g].edits += one[g].edits;
                total[g].junk += one[g].junk;
            };
            add(total_ref, r);
            add(total_fill, f);
            add(total_near, nf);
            add(total_splice, s);
        }
    }
    std::printf("\ngap s | truth chars | CER ref | fill | near (as before) | splice | fill - near | fill - splice | junk chars ref | fill | "
                "near | splice  (the 5 s after each gap, %d seeds; differences in CER, +/- one standard error of the paired sum over seeds)\n",
                seeds);
    for (std::size_t g = 0; g < kGaps.size(); ++g) {
        const double truth = static_cast<double>(total_ref[g].truth);
        const auto cer = [&](const Score& sc) { return truth > 0 ? static_cast<double>(sc.edits) / truth : 0.0; };
        // The sum of the n per-seed differences d_i and its standard error sqrt(n var(d)), each over the truth characters.
        const auto paired = [&](const std::vector<double>& d) {
            double sum = 0.0, squares = 0.0;
            for (double v : d) sum += v;
            const double mean = d.empty() ? 0.0 : sum / static_cast<double>(d.size());
            for (double v : d) squares += (v - mean) * (v - mean);
            const double var = d.size() > 1 ? squares / static_cast<double>(d.size() - 1) : 0.0;
            return std::pair<double, double>(sum / truth, std::sqrt(static_cast<double>(d.size()) * var) / truth);
        };
        const auto [dn, en] = paired(fill_less_near[g]);
        const auto [ds, es] = paired(fill_less_splice[g]);
        std::printf("%.1f | %zu | %.3f | %.3f | %.3f | %.3f | %+.3f +/- %.3f | %+.3f +/- %.3f | %zu | %zu | %zu | %zu\n", kGaps[g].length_s,
                    total_ref[g].truth, cer(total_ref[g]), cer(total_fill[g]), cer(total_near[g]), cer(total_splice[g]), dn, en, ds, es,
                    total_ref[g].junk, total_fill[g].junk, total_near[g].junk, total_splice[g].junk);
    }
}

}  // namespace
