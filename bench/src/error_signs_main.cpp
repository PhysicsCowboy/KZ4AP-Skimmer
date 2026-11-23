// kz4ap-error-signs: the error signs the segmental decoder would read (segmental/error_sign.hpp) in decoded text that carries its
// characters' times: a bench result written with --symbol-times, or a live --decoded file (format_version 3 or 4). Each track's symbols
// are read as the decoder reads its story's at the channel's end (read_error_signs, the list closed). For every run of E's inside
// one word with at least the rule's min_dits (or 2 with --all) it prints one line: the file, the track, the run's start (s of
// stream), its dits, the sender's dot (ms) and the context's share of E, I and T, its gaps and marks (ms, min to max, and their
// means in dots), whether it reads as the sign, and if not the first test it fails; then the text around it. Last, the totals.
//   kz4ap-error-signs FILE.json ... [--set NAME=VALUE ...] [--all] [--quiet]
// --set: a segmental setting (error_sign_min_dits and the like), as kz4ap-bench's. --quiet prints the totals only.
#include "viterbi_json.hpp"

#include "kz4ap/segmental/config.hpp"
#include "kz4ap/segmental/error_sign.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::segmental;

namespace {

// The first test of is_error_sign a run fails, "" if none.
std::string failed_test(const ErrorSignRule& r, std::span<const DecodedSymbol> run, const ErrorSignContext& c) {
    const auto n = static_cast<int>(run.size());
    if (n < r.min_dits) return "dits < min";
    if (n > r.max_dits) return "dits > max";
    if (c.letters < r.context_min_letters) return "context short";
    if (!(c.tiny_share < r.context_tiny_max)) return "context E/I/T";
    double glo = 1e300, ghi = 0, gsum = 0, mlo = 1e300, mhi = 0, msum = 0;
    for (int k = 0; k < n; ++k) {
        const double m = run[k].end_s - run[k].start_s;
        mlo = std::min(mlo, m), mhi = std::max(mhi, m), msum += m;
        if (k + 1 < n) {
            const double g = run[k + 1].start_s - run[k].end_s;
            glo = std::min(glo, g), ghi = std::max(ghi, g), gsum += g;
        }
    }
    if (!(glo > 0 && mlo > 0)) return "no gap or mark";
    if (ghi > r.gap_ratio_max * glo) return "gaps uneven";
    if (mhi > r.mark_ratio_max * mlo) return "marks uneven";
    const double gd = gsum / (n - 1) / c.dot_s, md = msum / n / c.dot_s;
    if (gd < r.gap_min_dots) return "gaps short";
    if (gd > r.gap_max_dots) return "gaps long";
    if (md < r.mark_min_dots) return "marks short";
    if (md > r.mark_max_dots) return "marks long";
    return "";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        std::vector<std::string> files;
        SegmentalConfig config;
        bool all = false, quiet = false;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--set") {
                if (i + 1 >= argc) throw std::runtime_error("--set needs NAME=VALUE");
                bench::apply_segmental_setting(config, argv[++i]);
            } else if (a == "--all") {
                all = true;
            } else if (a == "--quiet") {
                quiet = true;
            } else if (!a.empty() && a[0] == '-') {
                throw std::runtime_error("unknown option " + a);
            } else {
                files.push_back(a);
            }
        }
        if (files.empty()) throw std::runtime_error("usage: kz4ap-error-signs FILE.json ... [--set NAME=VALUE ...] [--all] [--quiet]");
        const ErrorSignRule& rule = config.error_sign;
        validate(rule);
        const int least = all ? 2 : std::max(2, rule.min_dits);
        long runs = 0, read = 0, signs = 0, tracks = 0;
        for (const std::string& file : files) {
            std::ifstream f(file);
            if (!f) throw std::runtime_error("cannot open " + file);
            const nlohmann::json j = nlohmann::json::parse(f);
            for (const auto& t : j.at("tracks")) {
                if (!t.contains("symbols")) continue;
                ++tracks;
                std::vector<DecodedSymbol> raw;
                for (const auto& s : t.at("symbols")) {
                    DecodedSymbol d;
                    d.text = s.at(0).get<std::string>();
                    d.probability = 1.0f;
                    d.start_s = s.at(1).is_null() ? 0.0 : s.at(1).get<double>();
                    d.end_s = s.at(2).is_null() ? 0.0 : s.at(2).get<double>();
                    raw.push_back(std::move(d));
                }
                std::vector<ShownSymbol> shown;
                read_error_signs(rule, raw, 0, {}, true, shown);
                for (const ShownSymbol& s : shown) signs += s.sign;
                // Each run of E's, with the shown symbols before it as the decoder's context.
                std::size_t d = 0, r = 0;
                while (r < raw.size()) {
                    if (raw[r].text != "E") {
                        r += shown[d].raw_count;
                        ++d;
                        continue;
                    }
                    std::size_t e = r;
                    while (e < raw.size() && raw[e].text == "E") ++e;
                    const std::span<const DecodedSymbol> run(raw.data() + r, e - r);
                    const bool sign = shown[d].sign;
                    if (static_cast<int>(run.size()) >= least) {
                        ++runs;
                        read += sign;
                        const ErrorSignContext c = error_sign_context(rule, std::span<const ShownSymbol>(shown).first(d));
                        const std::string why = sign ? "" : failed_test(rule, run, c);
                        if (!quiet) {
                            double glo = 1e9, ghi = 0, gsum = 0, mlo = 1e9, mhi = 0, msum = 0;
                            for (std::size_t k = 0; k < run.size(); ++k) {
                                const double m = run[k].end_s - run[k].start_s;
                                mlo = std::min(mlo, m), mhi = std::max(mhi, m), msum += m;
                                if (k + 1 < run.size()) {
                                    const double g = run[k + 1].start_s - run[k].end_s;
                                    glo = std::min(glo, g), ghi = std::max(ghi, g), gsum += g;
                                }
                            }
                            const double n = static_cast<double>(run.size());
                            std::string before, after;
                            for (std::size_t k = r > 30 ? r - 30 : 0; k < r; ++k) before += raw[k].text;
                            for (std::size_t k = e; k < std::min(raw.size(), e + 12); ++k) after += raw[k].text;
                            const auto dots = [&](double x) { return c.dot_s > 0 ? x / c.dot_s : 0.0; };
                            std::printf("%s\ttrack %s\tt %.3f s\t%zu dits\tdot %.1f ms\tE/I/T %.2f of %d\tgaps %.0f-%.0f ms (%.2f dots)\t"
                                        "marks %.0f-%.0f ms (%.2f dots)\t%s\t[%s]%s[%s]\n",
                                        file.c_str(), t.at("id").dump().c_str(), run.front().start_s, run.size(), 1000 * c.dot_s,
                                        c.tiny_share, c.letters, 1000 * glo, 1000 * ghi, run.size() > 1 ? dots(gsum / (n - 1)) : 0.0,
                                        1000 * mlo, 1000 * mhi, dots(msum / n), sign ? "SIGN" : ("no: " + why).c_str(),
                                        before.c_str(), std::string(run.size(), 'E').c_str(), after.c_str());
                        }
                    }
                    r = e;
                    d += sign ? 1 : run.size();
                }
            }
        }
        std::printf("totals: %zu files, %ld tracks, %ld runs of %d or more E's in a word, %ld read as the sign (%ld signs)\n",
                    files.size(), tracks, runs, least, read, signs);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "kz4ap-error-signs: %s\n", e.what());
        return 1;
    }
}
