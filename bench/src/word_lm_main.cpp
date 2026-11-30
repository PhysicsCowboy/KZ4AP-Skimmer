// kz4ap-word-lm: the character n-gram model the segmental decoder's word-space reader uses (engine/include/kz4ap/segmental/
// word_space.hpp), built from decoded text that carries its characters' times (a live --decoded file, format_version 3 or 4, or a
// bench result written with --symbol-times), and written as the generated source engine/src/segmental/word_lm_table.cpp.
//   kz4ap-word-lm FILE.json ... [--order N] [--cutoffs C2,C3,...] [--holdout K] [--out word_lm_table.cpp]
//                 [--min-letters N] [--max-eit F] [--max-single F] [--max-ambiguous F]
// Each track's symbols become one string of the model's alphabet (word_space.hpp), a space first. A track is used only if it reads
// as text with its word spaces right (heuristics, each an option): at least --min-letters letters; E, I and T at most --max-eit of
// its letters (English 0.29; noise reads 0.5 to 1, as the error sign's context); one-letter words at most --max-single of its
// words; and at most --max-ambiguous of its letter-to-letter gaps between 4 and 6 of the sender's dots (where the search's letter
// and word gaps meet, about 4.97 dots), so that a sender whose spaces the search misreads does not teach them. Every K-th file
// (--holdout) is held out and the model's cross-entropy and its space decisions on it are printed.
// The model: interpolated Kneser-Ney (absolute discounting, D = n1 / (n1 + 2 n2) per order; Chen and Goodman 1998), the highest
// order on counts, the lower on continuation counts; then n-grams with fewer raw counts than their order's cutoff dropped
// (unigrams all kept) and the rest written in backoff form (each kept n-gram its interpolated ln P, each kept context its backoff
// weight), as an ARPA file holds a word model.
#include "kz4ap/segmental/error_sign.hpp"
#include "kz4ap/segmental/word_space.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::segmental;

namespace {

struct Options {
    std::vector<std::string> files;
    int order = 6;
    std::vector<int> cutoffs;  // per order from 2
    int holdout = 10;
    std::string out;
    std::string rows;  // --rows: the rows as plain text (CharLm::from_text), for kz4ap-word-spaces --lm
    int min_letters = 40;
    double max_eit = 0.40;
    double max_single = 0.25;
    double max_ambiguous = 0.10;
};

int idx(char c) { return static_cast<int>(kLmAlphabet.find(c)); }

std::uint64_t pack(const char* p, std::size_t n) {
    std::uint64_t k = static_cast<std::uint64_t>(n) << 56;
    for (std::size_t i = 0; i < n; ++i) k |= static_cast<std::uint64_t>(idx(p[i])) << (6 * i);
    return k;
}
std::size_t order_of(std::uint64_t k) { return static_cast<std::size_t>(k >> 56); }
std::string unpack(std::uint64_t k) {
    std::string s;
    for (std::size_t i = 0; i < order_of(k); ++i) s.push_back(kLmAlphabet[static_cast<std::size_t>((k >> (6 * i)) & 63)]);
    return s;
}
std::uint64_t context_of(std::uint64_t k) {  // drop the newest symbol
    const std::size_t n = order_of(k);
    return (static_cast<std::uint64_t>(n - 1) << 56) | (k & ((std::uint64_t{1} << (6 * (n - 1))) - 1));
}
std::uint64_t suffix_of(std::uint64_t k) {  // drop the oldest symbol
    const std::size_t n = order_of(k);
    return (static_cast<std::uint64_t>(n - 1) << 56) | ((k & ((std::uint64_t{1} << (6 * n)) - 1)) >> 6);
}
std::uint64_t last_of(std::uint64_t k) {  // the newest symbol as a unigram
    const std::size_t n = order_of(k);
    return (std::uint64_t{1} << 56) | ((k >> (6 * (n - 1))) & 63);
}

// A track's string, or "" if it fails the filters.
std::string track_text(const nlohmann::json& t, const Options& o, std::array<long, 5>& why) {
    if (!t.contains("symbols")) return {};
    std::vector<DecodedSymbol> syms;
    for (const auto& s : t.at("symbols")) {
        DecodedSymbol d;
        d.text = s.at(0).get<std::string>();
        d.start_s = s.at(1).is_null() ? 0.0 : s.at(1).get<double>();
        d.end_s = s.at(2).is_null() ? 0.0 : s.at(2).get<double>();
        syms.push_back(std::move(d));
    }
    std::vector<std::size_t> letters;
    for (std::size_t i = 0; i < syms.size(); ++i)
        if (syms[i].text != " ") letters.push_back(i);
    if (static_cast<int>(letters.size()) < o.min_letters) return ++why[0], std::string();
    int eit = 0, alpha = 0;
    for (const std::size_t i : letters) {
        const std::string& s = syms[i].text;
        if (s.size() == 1 && s[0] >= 'A' && s[0] <= 'Z') {
            ++alpha;
            eit += s == "E" || s == "I" || s == "T";
        }
    }
    if (alpha == 0 || eit > o.max_eit * alpha) return ++why[1], std::string();
    std::string text = " ";
    for (const DecodedSymbol& s : syms) {
        const char b = lm_byte(s.text);
        if (b == ' ' && text.back() == ' ') continue;
        text.push_back(b);
    }
    {
        int words = 0, single = 0;
        std::istringstream in(text);
        std::string w;
        while (in >> w) {
            ++words;
            single += w.size() == 1;
        }
        if (words == 0 || single > o.max_single * words) return ++why[2], std::string();
    }
    // The gaps in the sender's dots (the median own dot of 16 letters around each).
    std::vector<double> dots;
    for (const std::size_t i : letters) dots.push_back(letter_dot_s(syms[i]));
    int gaps = 0, ambiguous = 0;
    std::vector<double> w;
    for (std::size_t k = 1; k < letters.size(); ++k) {
        w.clear();
        for (std::size_t q = k > 8 ? k - 8 : 0; q < std::min(letters.size(), k + 8); ++q)
            if (dots[q] > 0) w.push_back(dots[q]);
        if (w.empty()) continue;
        std::nth_element(w.begin(), w.begin() + static_cast<std::ptrdiff_t>(w.size() / 2), w.end());
        const double x = (syms[letters[k]].start_s - syms[letters[k - 1]].end_s) / w[w.size() / 2];
        if (x > 20.0) continue;
        ++gaps;
        ambiguous += x > 4.0 && x < 6.0;
    }
    if (gaps == 0 || ambiguous > o.max_ambiguous * gaps) return ++why[3], std::string();
    ++why[4];
    if (text.back() != ' ') text.push_back(' ');
    return text;
}

int run(const Options& o) {
    std::vector<std::string> train, held;
    std::array<long, 5> why{};
    long chars_train = 0;
    for (std::size_t f = 0; f < o.files.size(); ++f) {
        std::ifstream in(o.files[f]);
        if (!in) throw std::runtime_error("cannot open " + o.files[f]);
        const nlohmann::json j = nlohmann::json::parse(in);
        const bool hold = o.holdout > 0 && f % static_cast<std::size_t>(o.holdout) == 0;
        for (const auto& t : j.at("tracks")) {
            std::string s = track_text(t, o, why);
            if (s.empty()) continue;
            if (hold) held.push_back(std::move(s));
            else {
                chars_train += static_cast<long>(s.size());
                train.push_back(std::move(s));
            }
        }
        std::fprintf(stderr, "\r%zu of %zu files", f + 1, o.files.size());
    }
    std::fprintf(stderr, "\n");
    std::printf("tracks: %ld too short, %ld E/I/T, %ld single letters, %ld ambiguous gaps, %ld used (%zu train, %zu held out)\n",
                why[0], why[1], why[2], why[3], why[4], train.size(), held.size());
    std::printf("training symbols: %ld\n", chars_train);
    const std::size_t N = static_cast<std::size_t>(o.order);
    // Raw counts at every order.
    std::vector<std::unordered_map<std::uint64_t, std::uint32_t>> raw(N + 1);
    for (const std::string& s : train)
        for (std::size_t i = 0; i < s.size(); ++i)
            for (std::size_t n = 1; n <= N && n <= i + 1; ++n) ++raw[n][pack(s.data() + i + 1 - n, n)];
    for (std::size_t n = 1; n <= N; ++n) std::printf("order %zu: %zu n-grams\n", n, raw[n].size());
    // The KN counts: raw at N, continuation below.
    std::vector<std::unordered_map<std::uint64_t, std::uint32_t>> kn(N + 1);
    kn[N] = raw[N];
    for (std::size_t n = N; n >= 2; --n)
        for (const auto& [k, c] : raw[n]) ++kn[n - 1][suffix_of(k)];
    for (int s = 0; s < kLmSymbols; ++s) {
        const char c = kLmAlphabet[static_cast<std::size_t>(s)];
        kn[1].try_emplace(pack(&c, 1), 0);
        raw[1].try_emplace(pack(&c, 1), 0);
    }
    std::vector<double> D(N + 1, 0.5);
    std::vector<std::unordered_map<std::uint64_t, std::pair<double, double>>> ctx(N + 1);  // order n's contexts: total, N1+
    for (std::size_t n = 1; n <= N; ++n) {
        double n1 = 0, n2 = 0;
        for (const auto& [k, c] : kn[n]) {
            n1 += c == 1;
            n2 += c == 2;
            auto& t = ctx[n][n == 1 ? 0 : context_of(k)];
            t.first += c;
            t.second += c > 0;
        }
        D[n] = n1 + 2 * n2 > 0 ? n1 / (n1 + 2 * n2) : 0.5;
        std::printf("order %zu: D = %.3f\n", n, D[n]);
    }
    // P_n(w | h), interpolated; the n-gram key's order is n.
    std::unordered_map<std::uint64_t, double> memo;
    const auto p_kn = [&](auto&& self, std::uint64_t k) -> double {
        const std::size_t n = order_of(k);
        if (n == 0) return 1.0 / kLmSymbols;
        if (const auto m = memo.find(k); m != memo.end()) return m->second;
        const std::uint64_t h = n == 1 ? 0 : context_of(k);
        const double lower = n == 1 ? 1.0 / kLmSymbols : self(self, suffix_of(k));
        double p = lower;
        if (const auto t = ctx[n].find(h); t != ctx[n].end() && t->second.first > 0) {
            const auto c = kn[n].find(k);
            const double count = c == kn[n].end() ? 0.0 : c->second;
            p = std::max(count - D[n], 0.0) / t->second.first + D[n] * t->second.second / t->second.first * lower;
        }
        memo.emplace(k, p);
        return p;
    };
    // The kept n-grams.
    std::vector<std::vector<std::uint64_t>> kept(N + 1);
    for (std::size_t n = 1; n <= N; ++n) {
        const std::uint32_t cut = n == 1 ? 0u : static_cast<std::uint32_t>(o.cutoffs[std::min(n - 2, o.cutoffs.size() - 1)]);
        for (const auto& [k, c] : raw[n])
            if (n == 1 || c >= cut) kept[n].push_back(k);
        std::sort(kept[n].begin(), kept[n].end());
    }
    // Backoff form, bottom up: ln P for each kept n-gram; for each kept context its alpha.
    std::unordered_map<std::uint64_t, double> logp, backoff;
    for (std::size_t n = 1; n <= N; ++n)
        for (const std::uint64_t k : kept[n]) logp[k] = std::log(p_kn(p_kn, k));
    const auto pruned_p = [&](auto&& self, std::uint64_t k) -> double {  // P under the backoff model, k of order >= 1
        if (const auto e = logp.find(k); e != logp.end()) return std::exp(e->second);
        const std::uint64_t h = context_of(k);
        const auto b = backoff.find(h);
        return (b == backoff.end() ? 1.0 : std::exp(b->second)) * self(self, suffix_of(k));
    };
    for (std::size_t n = 2; n <= N; ++n) {
        std::unordered_map<std::uint64_t, std::pair<double, double>> sums;  // context: sum P(w|h), sum P_lower(w|h')
        for (const std::uint64_t k : kept[n]) {
            auto& s = sums[context_of(k)];
            s.first += std::exp(logp[k]);
            s.second += pruned_p(pruned_p, suffix_of(k));
        }
        for (const auto& [h, s] : sums) {
            const double num = std::max(1.0 - s.first, 1e-9), den = std::max(1.0 - s.second, 1e-9);
            backoff[h] = std::log(num / den);
        }
    }
    std::vector<CharLm::Row> rows;
    std::vector<std::string> grams;
    for (std::size_t n = 1; n <= N; ++n)
        for (const std::uint64_t k : kept[n]) grams.push_back(unpack(k));
    std::size_t gi = 0;
    for (std::size_t n = 1; n <= N; ++n)
        for (const std::uint64_t k : kept[n]) {
            const auto b = backoff.find(k);
            const auto mn = [](double x) { return static_cast<std::int16_t>(std::clamp(std::lround(1000.0 * x), -32767L, 32767L)); };
            rows.push_back({grams[gi++].c_str(), mn(logp[k]), mn(b == backoff.end() ? 0.0 : b->second)});
        }
    for (std::size_t n = 1; n <= N; ++n) std::printf("order %zu: %zu kept\n", n, kept[n].size());
    std::printf("rows: %zu\n", rows.size());
    const CharLm lm(rows);
    // Held out: cross-entropy, and the space decisions the model alone would take between letters given the true text before.
    double nats = 0;
    long symbols = 0, boundaries = 0, right = 0, inserted = 0, deleted = 0;
    for (const std::string& s : held) {
        for (std::size_t i = 1; i < s.size(); ++i) {
            nats -= lm.log_p(std::string_view(s).substr(0, i), s[i]);
            ++symbols;
        }
        for (std::size_t i = 1; i + 1 < s.size(); ++i) {
            // a boundary: s[i] a letter, the next letter at i+1 or after one space at i+2
            if (s[i] == ' ') continue;
            const bool space = s[i + 1] == ' ';
            const std::size_t j = space ? i + 2 : i + 1;
            if (j >= s.size() || s[j] == ' ') continue;
            const std::string_view before = std::string_view(s).substr(0, i + 1);
            const std::string with = std::string(before) + ' ';
            const double ls = lm.log_p(before, ' ') + lm.log_p(with, s[j]);
            const double ln = lm.log_p(before, s[j]);
            const bool say = ls > ln;
            ++boundaries;
            right += say == space;
            inserted += say && !space;
            deleted += !say && space;
        }
    }
    std::printf("held out: %ld symbols, %.4f nats per symbol (%.3f bits); %ld boundaries, the model alone right on %.4f "
                "(spaces added %ld, lost %ld)\n",
                symbols, symbols ? nats / symbols : 0.0, symbols ? nats / symbols / std::log(2.0) : 0.0, boundaries,
                boundaries ? static_cast<double>(right) / boundaries : 0.0, inserted, deleted);
    if (!o.rows.empty()) {
        std::ofstream rows_out(o.rows, std::ios::binary);
        for (const CharLm::Row& r : rows) rows_out << r.ngram << '\t' << r.logp_millinats << '\t' << r.backoff_millinats << '\n';
        std::printf("wrote %s\n", o.rows.c_str());
    }
    if (o.out.empty()) return 0;
    std::ofstream out(o.out, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write " + o.out);
    out << "// Generated by kz4ap-word-lm (bench/src/word_lm_main.cpp); do not edit by hand.\n//\n";
    out << "// The word-space reader's character model (engine/include/kz4ap/segmental/word_space.hpp): order " << o.order
        << ", interpolated Kneser-Ney, pruned by raw count (cutoffs from order 2:";
    for (const int c : o.cutoffs) out << ' ' << c;
    out << "), in backoff form, ln values in millinats.\n";
    out << "// Source: the project's live decode-only corpus (the segmental decoder's own text of on-air CW, hourly files on 80, 40\n"
           "// and 20 m), " << o.files.size() << " files, every " << o.holdout << "th held out; tracks used " << why[4] << " (filters: at least "
        << o.min_letters << " letters, E/I/T at most " << o.max_eit << ", one-letter words at most " << o.max_single
        << ", gaps of 4 to 6 dots at most " << o.max_ambiguous << ");\n// training symbols " << chars_train << ". Held out: "
        << nats / std::max(symbols, 1L) << " nats per symbol; the model alone right on "
        << static_cast<double>(right) / std::max(boundaries, 1L) << " of " << boundaries << " letter boundaries.\n";
    out << "#include \"kz4ap/segmental/word_space.hpp\"\n\n#include <string>\n\nnamespace kz4ap::segmental {\n\nnamespace {\n\n"
           "// The rows, one a line (CharLm::from_text: the n-gram, ln P and the backoff in millinats, tab-separated), in string\n"
           "// literals of at most about 8 kB each.\n"
           "const char* const kChunks[] = {\n    \"";
    std::size_t chunk = 0;
    for (const CharLm::Row& r : rows) {
        std::string line;
        for (const char* p = r.ngram; *p; ++p) {
            if (*p == '"' || *p == '\\') line.push_back('\\');
            line.push_back(*p);
        }
        line += "\\t" + std::to_string(r.logp_millinats) + "\\t" + std::to_string(r.backoff_millinats) + "\\n";
        if (chunk + line.size() > 8000) {
            out << "\",\n    \"";
            chunk = 0;
        }
        out << line;
        chunk += line.size();
    }
    out << "\",\n};\n\n}  // namespace\n\nconst CharLm& CharLm::compiled() {\n    static const CharLm lm = [] {\n"
           "        std::string text;\n        for (const char* chunk : kChunks) text += chunk;\n        return CharLm::from_text(text);\n"
           "    }();\n    return lm;\n}\n\n}  // namespace kz4ap::segmental\n";
    std::printf("wrote %s\n", o.out.c_str());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        Options o;
        o.cutoffs = {1, 2, 3, 5, 8};
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            const auto value = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error(a + " needs a value");
                return argv[++i];
            };
            if (a == "--order") o.order = std::stoi(value());
            else if (a == "--cutoffs") {
                o.cutoffs.clear();
                std::istringstream in(value());
                std::string c;
                while (std::getline(in, c, ',')) o.cutoffs.push_back(std::stoi(c));
            } else if (a == "--holdout") o.holdout = std::stoi(value());
            else if (a == "--out") o.out = value();
            else if (a == "--rows") o.rows = value();
            else if (a == "--min-letters") o.min_letters = std::stoi(value());
            else if (a == "--max-eit") o.max_eit = std::stod(value());
            else if (a == "--max-single") o.max_single = std::stod(value());
            else if (a == "--max-ambiguous") o.max_ambiguous = std::stod(value());
            else if (!a.empty() && a[0] == '-') throw std::runtime_error("unknown option " + a);
            else o.files.push_back(a);
        }
        if (o.files.empty() || o.order < 1 || o.order > 8 || o.cutoffs.empty())
            throw std::runtime_error("usage: kz4ap-word-lm FILE.json ... [--order N (1 to 8)] [--cutoffs C2,C3,...] [--holdout K] "
                                     "[--out FILE.cpp] [--min-letters N] [--max-eit F] [--max-single F] [--max-ambiguous F]");
        return run(o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "kz4ap-word-lm: %s\n", e.what());
        return 1;
    }
}
