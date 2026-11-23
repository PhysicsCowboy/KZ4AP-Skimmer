#include "kz4ap/segmental/error_sign.hpp"

#include "kz4ap/morse.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>

namespace kz4ap::segmental {

void validate(const ErrorSignRule& r) {
    const auto bad = [](const char* what) { throw std::invalid_argument(std::string("segmental: error_sign_") + what); };
    if (r.min_dits < 0) bad("min_dits must not be negative (0 turns the rule off)");
    if (r.min_dits == 0) return;
    if (r.min_dits < 2) bad("min_dits must be 0 or at least 2 dits");
    if (r.max_dits < r.min_dits) bad("max_dits must be at least min_dits");
    if (!(r.gap_ratio_max >= 1.0) || !std::isfinite(r.gap_ratio_max)) bad("gap_ratio_max must be a finite ratio of at least 1");
    if (!(r.mark_ratio_max >= 1.0) || !std::isfinite(r.mark_ratio_max)) bad("mark_ratio_max must be a finite ratio of at least 1");
    if (!(r.gap_min_dots > 0.0 && r.gap_max_dots > r.gap_min_dots) || !std::isfinite(r.gap_max_dots))
        bad("gap_min_dots and gap_max_dots must be positive and finite, the first below the second (dots)");
    if (!(r.mark_min_dots > 0.0 && r.mark_max_dots > r.mark_min_dots) || !std::isfinite(r.mark_max_dots))
        bad("mark_min_dots and mark_max_dots must be positive and finite, the first below the second (dots)");
    if (r.context_letters < 1 || r.context_min_letters < 1 || r.context_min_letters > r.context_letters)
        bad("context_letters and context_min_letters must be at least 1, the second at most the first (letters)");
    if (!(r.context_tiny_max > 0.0 && r.context_tiny_max <= 1.0)) bad("context_tiny_max must lie in (0, 1]");
}

double letter_dot_s(const DecodedSymbol& symbol) {
    const std::string_view code = morse::encode(symbol.text);
    const double duration_s = symbol.end_s - symbol.start_s;
    if (code.empty() || !(duration_s > 0.0)) return 0.0;
    double units = static_cast<double>(code.size()) - 1.0;  // the element gaps
    for (const char element : code) units += element == '-' ? 3.0 : 1.0;
    return duration_s / units;
}

bool is_error_sign(const ErrorSignRule& rule, std::span<const DecodedSymbol> run, double dot_s, double tiny_share, int letters) {
    const auto n = static_cast<int>(run.size());
    if (rule.min_dits == 0 || n < rule.min_dits || n > rule.max_dits) return false;
    if (letters < rule.context_min_letters || !(dot_s > 0.0) || !(tiny_share < rule.context_tiny_max)) return false;
    double gap_lo = 1e300, gap_hi = 0.0, gap_sum = 0.0, mark_lo = 1e300, mark_hi = 0.0, mark_sum = 0.0;
    for (int k = 0; k < n; ++k) {
        const double mark = run[static_cast<std::size_t>(k)].end_s - run[static_cast<std::size_t>(k)].start_s;
        mark_lo = std::min(mark_lo, mark);
        mark_hi = std::max(mark_hi, mark);
        mark_sum += mark;
        if (k + 1 < n) {
            const double gap = run[static_cast<std::size_t>(k + 1)].start_s - run[static_cast<std::size_t>(k)].end_s;
            gap_lo = std::min(gap_lo, gap);
            gap_hi = std::max(gap_hi, gap);
            gap_sum += gap;
        }
    }
    if (!(gap_lo > 0.0 && mark_lo > 0.0)) return false;
    if (gap_hi > rule.gap_ratio_max * gap_lo || mark_hi > rule.mark_ratio_max * mark_lo) return false;
    const double gap_dots = gap_sum / (n - 1) / dot_s;
    const double mark_dots = mark_sum / n / dot_s;
    return gap_dots >= rule.gap_min_dots && gap_dots <= rule.gap_max_dots && mark_dots >= rule.mark_min_dots &&
           mark_dots <= rule.mark_max_dots;
}

namespace {

bool single_dit(const DecodedSymbol& s) { return s.text == "E"; }

// The context of a run, read from `out` back and then from `before`.
ErrorSignContext context_of(const ErrorSignRule& rule, std::span<const ShownSymbol> before, std::span<const ShownSymbol> out) {
    std::vector<double> dots;
    dots.reserve(static_cast<std::size_t>(rule.context_letters));
    int tiny = 0;
    const auto take = [&](const ShownSymbol& s) {
        if (s.sign) return;
        const double dot = letter_dot_s(s.symbol);
        if (!(dot > 0.0)) return;
        dots.push_back(dot);
        tiny += s.symbol.text == "E" || s.symbol.text == "I" || s.symbol.text == "T";
    };
    const auto full = [&] { return static_cast<int>(dots.size()) >= rule.context_letters; };
    for (std::size_t i = out.size(); i-- > 0 && !full();) take(out[i]);
    for (std::size_t i = before.size(); i-- > 0 && !full();) take(before[i]);
    ErrorSignContext c;
    c.letters = static_cast<int>(dots.size());
    if (dots.empty()) return c;
    std::sort(dots.begin(), dots.end());
    const std::size_t m = dots.size();
    c.dot_s = m % 2 == 1 ? dots[m / 2] : 0.5 * (dots[m / 2 - 1] + dots[m / 2]);
    c.tiny_share = static_cast<double>(tiny) / static_cast<double>(m);
    return c;
}

}  // namespace

ErrorSignContext error_sign_context(const ErrorSignRule& rule, std::span<const ShownSymbol> before) {
    return context_of(rule, before, {});
}

void read_error_signs(const ErrorSignRule& rule, std::span<const DecodedSymbol> raw, std::size_t from,
                      std::span<const ShownSymbol> before, bool closed, std::vector<ShownSymbol>& out) {
    std::size_t i = from;
    while (i < raw.size()) {
        if (rule.min_dits == 0 || !single_dit(raw[i])) {
            out.push_back({raw[i], 1, false});
            ++i;
            continue;
        }
        std::size_t j = i;
        while (j < raw.size() && single_dit(raw[j])) ++j;
        const std::span<const DecodedSymbol> run = raw.subspan(i, j - i);
        // A run at the list's end may grow yet: it is decided when something follows it, or at the channel's end.
        const bool decided = j < raw.size() || closed;
        bool sign = false;
        if (decided && static_cast<int>(run.size()) >= rule.min_dits) {
            const ErrorSignContext c = context_of(rule, before, out);
            sign = is_error_sign(rule, run, c.dot_s, c.tiny_share, c.letters);
        }
        if (sign) {
            ShownSymbol s;
            s.symbol.text = "<HH>";
            s.symbol.start_s = run.front().start_s;
            s.symbol.end_s = run.back().end_s;
            s.symbol.probability = run.front().probability;
            for (const DecodedSymbol& e : run) s.symbol.probability = std::min(s.symbol.probability, e.probability);
            s.raw_count = run.size();
            s.sign = true;
            out.push_back(std::move(s));
        } else {
            for (const DecodedSymbol& e : run) out.push_back({e, 1, false});
        }
        i = j;
    }
}

}  // namespace kz4ap::segmental
