#include "kz4ap/segmental/word_space.hpp"

#include "kz4ap/callsign.hpp"
#include "kz4ap/segmental/error_sign.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace kz4ap::segmental {

namespace {

constexpr int kStar = 63;  // the index of "*"
static_assert(kLmAlphabet.size() == kLmSymbols, "the alphabet holds 64 symbols");
static_assert(kLmAlphabet[kStar] == '*', "\"*\" is the alphabet's last symbol");

// The byte's index in the alphabet, -1 if none.
int index_of_byte(char c) {
    const std::size_t i = kLmAlphabet.find(c);
    return i == std::string_view::npos ? -1 : static_cast<int>(i);
}

}  // namespace

int lm_index(std::string_view s) {
    if (s.size() == 1) {
        const char c = s[0];
        // Lower-case bytes stand for prosigns; a one-byte symbol is upper case, a digit or punctuation.
        if (c >= 'a' && c <= 'z') return kStar;
        const int i = index_of_byte(c);
        return i < 0 ? kStar : i;
    }
    static constexpr std::array<std::pair<std::string_view, char>, 12> kProsigns{{
        {"<AA>", 'a'}, {"<AR>", 'r'}, {"<AS>", 's'}, {"BK", 'k'}, {"<BT>", 'b'}, {"<CL>", 'c'},
        {"<HH>", 'h'}, {"<KA>", 't'}, {"<KN>", 'n'}, {"<SK>", 'x'}, {"<SN>", 'v'}, {"<SOS>", 'o'},
    }};
    for (const auto& [text, byte] : kProsigns)
        if (s == text) return index_of_byte(byte);
    return kStar;
}

char lm_byte(std::string_view symbol) { return kLmAlphabet[static_cast<std::size_t>(lm_index(symbol))]; }

// --- The character model ---

std::uint64_t CharLm::key(std::string_view ngram) {
    if (ngram.empty() || ngram.size() > 8) return 0;
    std::uint64_t k = static_cast<std::uint64_t>(ngram.size()) << 56;
    for (std::size_t i = 0; i < ngram.size(); ++i) {
        const int idx = index_of_byte(ngram[i]);
        if (idx < 0) return 0;
        k |= static_cast<std::uint64_t>(idx) << (6 * i);
    }
    return k;
}

CharLm::CharLm(std::span<const Row> rows) {
    std::vector<std::pair<std::uint64_t, std::size_t>> order;
    order.reserve(rows.size());
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const std::string_view g = rows[r].ngram != nullptr ? std::string_view(rows[r].ngram) : std::string_view();
        const std::uint64_t k = key(g);
        if (k == 0) throw std::invalid_argument("CharLm: a row's n-gram is empty, longer than 8 or outside the alphabet");
        order.emplace_back(k, r);
        order_ = std::max(order_, static_cast<int>(g.size()));
    }
    std::sort(order.begin(), order.end());
    for (std::size_t i = 1; i < order.size(); ++i)
        if (order[i].first == order[i - 1].first) throw std::invalid_argument("CharLm: an n-gram is repeated");
    keys_.reserve(order.size());
    logp_.reserve(order.size());
    backoff_.reserve(order.size());
    for (const auto& [k, r] : order) {
        keys_.push_back(k);
        logp_.push_back(static_cast<float>(rows[r].logp_millinats) * 1e-3f);
        backoff_.push_back(static_cast<float>(rows[r].backoff_millinats) * 1e-3f);
    }
    for (int s = 0; s < kLmSymbols; ++s) {
        const char c = kLmAlphabet[static_cast<std::size_t>(s)];
        if (find(key(std::string_view(&c, 1))) < 0) throw std::invalid_argument("CharLm: a symbol has no unigram");
    }
}

std::ptrdiff_t CharLm::find(std::uint64_t k) const {
    const auto it = std::lower_bound(keys_.begin(), keys_.end(), k);
    return it == keys_.end() || *it != k ? -1 : it - keys_.begin();
}

double CharLm::log_p(std::string_view context, char w) const {
    if (order_ == 0) return -std::log(static_cast<double>(kLmSymbols));
    const std::size_t keep = static_cast<std::size_t>(order_ - 1);
    if (context.size() > keep) context.remove_prefix(context.size() - keep);
    std::array<char, 9> buffer{};
    double backoff = 0.0;
    for (std::size_t j = 0; j <= context.size(); ++j) {
        const std::string_view h = context.substr(j);
        std::copy(h.begin(), h.end(), buffer.begin());
        buffer[h.size()] = w;
        if (const std::ptrdiff_t e = find(key(std::string_view(buffer.data(), h.size() + 1))); e >= 0) return backoff + logp_[static_cast<std::size_t>(e)];
        if (!h.empty())
            if (const std::ptrdiff_t b = find(key(h)); b >= 0) backoff += backoff_[static_cast<std::size_t>(b)];
    }
    return backoff - std::log(static_cast<double>(kLmSymbols));  // unreachable for a byte of the alphabet
}

// --- The rule ---

void validate(const WordSpaceRule& r) {
    const auto bad = [](const char* what) { throw std::invalid_argument(std::string("segmental: word_space_") + what); };
    if (r.mode != 0 && r.mode != 1) bad("mode must be 0 (off) or 1");
    if (r.mode == 0) return;
    if (!(r.lm_weight >= 0.0) || !std::isfinite(r.lm_weight)) bad("lm_weight must be finite and not negative");
    if (r.lookback_letters < 1) bad("lookback_letters must be at least 1");
    if (r.gap_memory < 4) bad("gap_memory must be at least 4 boundaries");
    if (r.gap_min < 0) bad("gap_min must not be negative");
    if (r.dot_letters < 1) bad("dot_letters must be at least 1");
    if (!(r.ratio_prior > 0.0 && r.ratio_prior_sigma > 0.0) || !std::isfinite(r.ratio_prior + r.ratio_prior_sigma))
        bad("ratio_prior and ratio_prior_sigma must be positive and finite (ln)");
    if (!(r.sigma_min > 0.0 && r.sigma_max >= r.sigma_min && r.sigma_prior >= r.sigma_min && r.sigma_prior <= r.sigma_max) ||
        !std::isfinite(r.sigma_max))
        bad("sigma_min, sigma_prior and sigma_max must be positive, finite and in that order (ln)");
    if (!(r.sigma_prior_weight >= 0.0) || !std::isfinite(r.sigma_prior_weight)) bad("sigma_prior_weight must be finite and not negative");
    if (!(r.ratio_min > 0.0 && r.ratio_min < r.ratio_prior)) bad("ratio_min must be positive and below ratio_prior (ln)");
    if (!(r.share_prior > 0.0 && r.share_prior < 1.0)) bad("share_prior must lie in (0, 1)");
    if (!(r.share_prior_weight >= 0.0) || !std::isfinite(r.share_prior_weight)) bad("share_prior_weight must be finite and not negative");
    if (r.em_iterations < 1) bad("em_iterations must be at least 1");
    if (!(r.search_bonus_nats >= 0.0) || !std::isfinite(r.search_bonus_nats)) bad("search_bonus_nats must be finite and not negative");
    if (r.digit_guard_letters < 0) bad("digit_guard_letters must not be negative");
    if (r.call_guard != 0 && r.call_guard != 1) bad("call_guard must be 0 or 1");
    if (!(r.digit_bonus_nats >= 0.0) || !std::isfinite(r.digit_bonus_nats)) bad("digit_bonus_nats must be finite and not negative");
}

// --- The sender's gaps ---

double GapFit::word_llr(double x) const {
    return (mu_word - mu_letter) * (2.0 * x - mu_letter - mu_word) / (2.0 * sigma * sigma);
}

namespace {

// One EM run of the mixture from (mu_l, mu_w); returns the fit and its log posterior (up to a constant).
std::pair<GapFit, double> em(const WordSpaceRule& rule, const std::vector<double>& xs, double mu_l0, double mu_w0) {
    GapFit fit;
    fit.mu_letter = mu_l0;
    fit.mu_word = mu_w0;
    fit.gaps = static_cast<int>(xs.size());
    const double n = static_cast<double>(xs.size());
    const double s0 = rule.sigma_prior * rule.sigma_prior, nu0 = rule.sigma_prior_weight;
    const double c = 1.0 / (rule.ratio_prior_sigma * rule.ratio_prior_sigma);
    const double v_lo = rule.sigma_min * rule.sigma_min, v_hi = rule.sigma_max * rule.sigma_max;
    double var_l = s0, var_w = s0, share = rule.share_prior;
    double n_l = n, n_w = 0.0;
    std::vector<double> r(xs.size());
    for (int it = 0; it < rule.em_iterations; ++it) {
        double sw = 0.0, sxw = 0.0, sl = 0.0, sxl = 0.0;
        for (std::size_t i = 0; i < xs.size(); ++i) {
            const double dl = xs[i] - fit.mu_letter, dw = xs[i] - fit.mu_word;
            const double ll = std::log(1.0 - share) - 0.5 * std::log(var_l) - dl * dl / (2.0 * var_l);
            const double lw = std::log(share) - 0.5 * std::log(var_w) - dw * dw / (2.0 * var_w);
            r[i] = 1.0 / (1.0 + std::exp(ll - lw));
            sw += r[i];
            sxw += r[i] * xs[i];
            sl += 1.0 - r[i];
            sxl += (1.0 - r[i]) * xs[i];
        }
        n_w = sw;
        n_l = sl;
        const double m_l = sl > 1e-9 ? sxl / sl : fit.mu_letter;
        const double m_w = sw > 1e-9 ? sxw / sw : fit.mu_word;
        double ql = 0.0, qw = 0.0;
        for (std::size_t i = 0; i < xs.size(); ++i) {
            ql += (1.0 - r[i]) * (xs[i] - m_l) * (xs[i] - m_l);
            qw += r[i] * (xs[i] - m_w) * (xs[i] - m_w);
        }
        var_l = std::clamp((nu0 * s0 + ql) / (nu0 + sl), v_lo, v_hi);
        var_w = std::clamp((nu0 * s0 + qw) / (nu0 + sw), v_lo, v_hi);
        // The means with the prior on their difference (MAP): minimize a (mu_l - m_l)^2 + b (mu_w - m_w)^2 + c (mu_w - mu_l - d0)^2.
        const double a = std::max(sl, 1e-6) / var_l, b = std::max(sw, 1e-6) / var_w, d0 = rule.ratio_prior;
        const double det = a * b + a * c + b * c;
        const double rhs_l = a * m_l - c * d0, rhs_w = b * m_w + c * d0;
        double mu_l = ((b + c) * rhs_l + c * rhs_w) / det;
        double mu_w = (c * rhs_l + (a + c) * rhs_w) / det;
        if (mu_w - mu_l < rule.ratio_min) {
            const double mid = 0.5 * (mu_l + mu_w);
            mu_l = mid - 0.5 * rule.ratio_min;
            mu_w = mid + 0.5 * rule.ratio_min;
        }
        fit.mu_letter = mu_l;
        fit.mu_word = mu_w;
        share = std::clamp((sw + rule.share_prior_weight * rule.share_prior) / (n + rule.share_prior_weight), 0.01, 0.99);
    }
    fit.sigma_letter = std::sqrt(var_l);
    fit.sigma_word = std::sqrt(var_w);
    fit.sigma = std::clamp(std::sqrt((n_l * var_l + n_w * var_w) / std::max(n_l + n_w, 1e-9)), rule.sigma_min, rule.sigma_max);
    fit.word_share = share;
    // The log posterior: the mixture's likelihood, the prior on the ratio, on the share (Beta) and on each variance (scaled
    // inverse chi-square, nu0 pseudo-gaps at s0).
    double lp = 0.0;
    for (const double x : xs) {
        const double dl = x - fit.mu_letter, dw = x - fit.mu_word;
        const double ll = std::log(1.0 - share) - 0.5 * std::log(var_l) - dl * dl / (2.0 * var_l);
        const double lw = std::log(share) - 0.5 * std::log(var_w) - dw * dw / (2.0 * var_w);
        lp += std::max(ll, lw) + std::log1p(std::exp(-std::fabs(ll - lw)));
    }
    const double dd = fit.mu_word - fit.mu_letter - rule.ratio_prior;
    lp -= 0.5 * c * dd * dd;
    lp += rule.share_prior_weight * (rule.share_prior * std::log(share) + (1.0 - rule.share_prior) * std::log(1.0 - share));
    for (const double v : {var_l, var_w}) lp -= 0.5 * (nu0 + 2.0) * std::log(v) + 0.5 * nu0 * s0 / v;
    return {fit, lp};
}

}  // namespace

GapFit fit_gaps(const WordSpaceRule& rule, std::span<const double> xs_in) {
    GapFit fit;
    fit.sigma = fit.sigma_letter = fit.sigma_word = rule.sigma_prior;
    fit.word_share = rule.share_prior;
    if (xs_in.empty()) return fit;
    std::vector<double> sorted(xs_in.begin(), xs_in.end());
    std::sort(sorted.begin(), sorted.end());
    const double q25 = sorted[(sorted.size() - 1) / 4];
    const double q85 = sorted[(sorted.size() - 1) * 85 / 100];
    fit.mu_letter = q25;
    fit.mu_word = q25 + rule.ratio_prior;
    // Gaps far outside both classes (a pause inside an over, two letters run together) are decided but not fitted: from ln(1/3.3)
    // below the 25th percentile to ln 3.3 above the larger of the 85th and the standard word gap's place (heuristic).
    std::vector<double> xs;
    xs.reserve(sorted.size());
    const double top = std::max(q25 + rule.ratio_prior, q85) + 1.2;
    for (const double x : sorted)
        if (x > q25 - 1.2 && x < top) xs.push_back(x);
    fit.gaps = static_cast<int>(xs.size());
    if (xs.empty()) return fit;
    // Two starts, the word class at the standard ratio above the letter class's and at the 85th percentile (a sender whose word gaps
    // stand farther out); the one with the higher posterior is kept (EM finds a local optimum).
    auto best = em(rule, xs, q25, q25 + rule.ratio_prior);
    if (q85 > q25 + rule.ratio_prior) {
        const auto other = em(rule, xs, q25, q85);
        if (other.second > best.second) best = other;
    }
    return best.first;
}

// --- The decision ---

void read_word_spaces(const WordSpaceRule& rule, const CharLm& lm, const GapFit& fit, std::span<const DecodedSymbol> letters,
                      std::span<const Boundary> boundaries, std::size_t from, std::string_view context,
                      std::vector<DecodedSymbol>& out) {
    if (from >= letters.size()) return;
    const bool use_lm = rule.lm_weight > 0.0 && lm.order() > 0;
    const bool timing = fit.gaps >= rule.gap_min;
    const std::size_t keep = static_cast<std::size_t>(std::max(lm.order() - 1, 0));
    const double ln_word = std::log(fit.word_share), ln_letter = std::log(1.0 - fit.word_share);
    struct State {
        std::string ctx;
        double score;
        std::size_t parent;  // index in the previous step's states
        bool space;
    };
    std::vector<std::vector<State>> steps;
    steps.reserve(letters.size() - from + 1);
    {
        std::string ctx(context);
        if (ctx.size() > keep) ctx.erase(0, ctx.size() - keep);
        steps.push_back({State{std::move(ctx), 0.0, 0, false}});
    }
    constexpr double kBeamNats = 20.0;  // heuristic: past any one boundary's evidence that matters
    constexpr std::size_t kMaxStates = 64;
    // Near a digit (WordSpaceRule::digit_guard_letters): no text model, and a bonus for the search's decision.
    std::vector<char> near_digit(letters.size(), 0);
    if (rule.digit_guard_letters > 0) {
        const auto g = static_cast<std::size_t>(rule.digit_guard_letters);
        for (std::size_t q = 0; q < letters.size(); ++q) {
            const std::string& t = letters[q].text;
            if (t.size() != 1 || t[0] < '0' || t[0] > '9') continue;
            for (std::size_t i = q + 1 > g ? q + 1 - g : 0; i <= std::min(letters.size() - 1, q + g); ++i) near_digit[i] = 1;
        }
    }
    for (std::size_t i = from; i < letters.size(); ++i) {
        const char byte = lm_byte(letters[i].text);
        const std::vector<State>& prev = steps.back();
        std::vector<State> next;
        next.reserve(prev.size() * 2);
        const bool has_boundary = i > 0;
        const Boundary b = has_boundary ? boundaries[i] : Boundary{};
        const bool guarded = near_digit[i] != 0;
        const double weight = guarded ? 0.0 : rule.lm_weight;
        for (std::size_t p = 0; p < prev.size(); ++p) {
            for (int space = 0; space <= 1; ++space) {
                if (space && !has_boundary) continue;
                if (has_boundary) {
                    if (b.forced && !space) continue;
                    if (!b.forced && !timing && space != static_cast<int>(b.search_space)) continue;
                    if (b.locked && space != static_cast<int>(b.search_space)) continue;
                }
                State s{prev[p].ctx, prev[p].score, p, space == 1};
                if (has_boundary && !b.forced && timing && space == static_cast<int>(b.search_space))
                    s.score += rule.search_bonus_nats + (guarded ? rule.digit_bonus_nats : 0.0);
                if (space) {
                    if (!b.forced && timing) s.score += fit.word_llr(b.x) + (use_lm ? 0.0 : ln_word);
                    if (use_lm) s.score += weight * lm.log_p(s.ctx, ' ');
                    s.ctx.push_back(' ');
                } else if (has_boundary && timing && !use_lm) {
                    s.score += ln_letter;
                }
                if (use_lm) s.score += weight * lm.log_p(s.ctx, byte);
                s.ctx.push_back(byte);
                if (s.ctx.size() > keep) s.ctx.erase(0, s.ctx.size() - keep);
                const auto same = std::find_if(next.begin(), next.end(), [&](const State& o) { return o.ctx == s.ctx; });
                if (same == next.end()) next.push_back(std::move(s));
                else if (s.score > same->score) *same = std::move(s);
            }
        }
        double best = -std::numeric_limits<double>::infinity();
        for (const State& s : next) best = std::max(best, s.score);
        std::erase_if(next, [&](const State& s) { return s.score < best - kBeamNats; });
        if (next.size() > kMaxStates) {
            std::nth_element(next.begin(), next.begin() + kMaxStates, next.end(),
                             [](const State& x, const State& y) { return x.score > y.score; });
            next.resize(kMaxStates);
        }
        steps.push_back(std::move(next));
    }
    // Trace the best path back.
    std::vector<bool> spaces(letters.size() - from);
    std::size_t at = 0;
    {
        const std::vector<State>& last = steps.back();
        for (std::size_t s = 1; s < last.size(); ++s)
            if (last[s].score > last[at].score) at = s;
    }
    for (std::size_t step = steps.size() - 1; step >= 1; --step) {
        const State& s = steps[step][at];
        spaces[step - 1] = s.space;
        at = s.parent;
    }
    for (std::size_t i = from; i < letters.size(); ++i) {
        if (spaces[i - from]) {
            DecodedSymbol space;
            space.text = " ";
            // The search's own space keeps its margin; one the reader adds is no surer than the letters it parts (heuristic).
            const Boundary& b = boundaries[i];
            space.probability = b.search_space ? b.search_probability : std::min(letters[i - 1].probability, letters[i].probability);
            space.start_s = letters[i - 1].end_s;
            space.end_s = letters[i].start_s;
            out.push_back(std::move(space));
        }
        out.push_back(letters[i]);
    }
}

// --- The reader over a list ---

void WordSpaceReader::reset() {
    out_.clear();
    letter_out_.clear();
    letter_in_.clear();
    fit_ = GapFit{};
}

std::size_t WordSpaceReader::update(std::span<const DecodedSymbol> in, std::size_t changed_from) {
    // The letters before the first one at or after changed_from are as they were; decide again from lookback_letters before it.
    const std::size_t f = static_cast<std::size_t>(std::lower_bound(letter_in_.begin(), letter_in_.end(), changed_from) - letter_in_.begin());
    const std::size_t start = f > static_cast<std::size_t>(rule_.lookback_letters) ? f - static_cast<std::size_t>(rule_.lookback_letters) : 0;
    letter_in_.resize(start);
    letter_out_.resize(start);
    for (std::size_t i = start > 0 ? letter_in_.back() + 1 : 0; i < in.size(); ++i)
        if (in[i].text != " ") letter_in_.push_back(i);
    const std::size_t n = letter_in_.size();
    // Where out_ is cut: after the letter before `start` (its following space is decided again), or at the start.
    const std::size_t cut = start > 0 ? letter_out_[start - 1] + 1 : 0;
    std::vector<DecodedSymbol> old_tail(out_.begin() + static_cast<std::ptrdiff_t>(std::min(cut, out_.size())), out_.end());
    out_.resize(std::min(cut, out_.size()));
    if (start == 0)
        for (std::size_t i = 0; i < (n > 0 ? letter_in_[0] : in.size()); ++i) out_.push_back(in[i]);  // spaces before the first letter
    if (n > start) {
        // The letters read: those the fit and the dots need before `start`, and the rest.
        const std::size_t reach = static_cast<std::size_t>(std::max(rule_.gap_memory, rule_.dot_letters));
        const std::size_t lo = std::min(start > 0 ? start - 1 : 0, n > reach ? n - reach : 0);
        const std::size_t lo_dots = lo > static_cast<std::size_t>(rule_.dot_letters) ? lo - static_cast<std::size_t>(rule_.dot_letters) : 0;
        std::vector<double> dots;
        for (std::size_t k = lo_dots; k < n; ++k) dots.push_back(letter_dot_s(in[letter_in_[k]]));
        std::vector<DecodedSymbol> letters;
        std::vector<Boundary> boundaries;
        std::vector<double> xs;
        const std::size_t half = static_cast<std::size_t>(rule_.dot_letters) / 2;
        std::vector<double> window;
        for (std::size_t k = lo; k < n; ++k) {
            letters.push_back(in[letter_in_[k]]);
            Boundary b;
            if (k > 0) {
                const DecodedSymbol& before = in[letter_in_[k - 1]];
                const DecodedSymbol& after = in[letter_in_[k]];
                for (std::size_t j = letter_in_[k - 1] + 1; j < letter_in_[k]; ++j) {
                    b.search_space = true;
                    b.search_probability = std::min(b.search_probability, in[j].probability);
                    if (!(in[j].end_s > in[j].start_s)) b.forced = true;  // a birth's or an over's end's zero-length space
                }
                window.clear();
                const std::size_t a = k > half ? k - half : 0;
                for (std::size_t q = std::max(a, lo_dots); q < std::min(n, k + half); ++q)
                    if (dots[q - lo_dots] > 0.0) window.push_back(dots[q - lo_dots]);
                const double gap = after.start_s - before.end_s;
                if (window.empty()) {
                    b.forced = b.search_space;  // no dot: the search's decision stands
                    b.x = 0.0;
                    if (!b.search_space) b.x = -1e9;
                } else {
                    std::nth_element(window.begin(), window.begin() + static_cast<std::ptrdiff_t>(window.size() / 2), window.end());
                    const double dot = window[window.size() / 2];
                    b.x = std::log(std::max(gap, 1e-3 * dot) / dot);
                    if (!b.forced) xs.push_back(b.x);
                }
            }
            boundaries.push_back(b);
        }
        if (rule_.call_guard != 0) {
            // The search's words (letters with no space between them in the input) that have a call's form keep the search's spacing
            // inside them and at both their edges (WordSpaceRule::call_guard), from the word that holds letter lo on.
            const auto spaced_before = [&](std::size_t k) { return letter_in_[k] > letter_in_[k - 1] + 1; };
            std::size_t s = lo;
            while (s > 0 && !spaced_before(s)) --s;
            std::string word;
            while (s < n) {
                std::size_t e = s;
                while (e + 1 < n && !spaced_before(e + 1)) ++e;
                word.clear();
                for (std::size_t q = s; q <= e && word.size() <= 16; ++q) word += in[letter_in_[q]].text;
                if (word.size() <= 16 && callsign::parse_call(word)) {
                    for (std::size_t k = s; k <= std::min(e + 1, n - 1); ++k)
                        if (k > lo) boundaries[k - lo].locked = true;
                }
                s = e + 1;
            }
        }
        // The fit: the last gap_memory boundaries.
        const std::size_t memory = static_cast<std::size_t>(rule_.gap_memory);
        const std::span<const double> fitted(xs.data() + (xs.size() > memory ? xs.size() - memory : 0), std::min(xs.size(), memory));
        fit_ = fit_gaps(rule_, fitted);
        std::string context;
        if (start == 0) context = " ";
        for (std::size_t j = out_.size() > 8 ? out_.size() - 8 : 0; j < out_.size(); ++j) context.push_back(lm_byte(out_[j].text));
        const std::size_t first = out_.size();
        read_word_spaces(rule_, *lm_, fit_, letters, boundaries, start - lo, context, out_);
        for (std::size_t j = first; j < out_.size(); ++j)
            if (out_[j].text != " ") letter_out_.push_back(j);
    }
    // A space after the last letter (a word gap or an over's end the search has closed) goes out as the search has it.
    if (n > 0)
        for (std::size_t i = letter_in_.back() + 1; i < in.size(); ++i) out_.push_back(in[i]);
    // The first symbol out that changed.
    std::size_t d = 0;
    while (d < old_tail.size() && cut + d < out_.size() && old_tail[d].text == out_[cut + d].text &&
           old_tail[d].probability == out_[cut + d].probability && old_tail[d].start_s == out_[cut + d].start_s)
        ++d;
    if (d == old_tail.size() && cut + d == out_.size()) return out_.size();
    return cut + d;
}

}  // namespace kz4ap::segmental

namespace kz4ap::segmental {

CharLm CharLm::from_text(std::string_view text) {
    std::vector<std::string> grams;
    std::vector<Row> rows;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (line.empty()) continue;
        const std::size_t t1 = line.find('\t'), t2 = t1 == std::string_view::npos ? t1 : line.find('\t', t1 + 1);
        if (t2 == std::string_view::npos) throw std::invalid_argument("CharLm: a row is not n-gram, ln P and backoff");
        grams.emplace_back(line.substr(0, t1));
        const auto number = [](std::string_view s) {
            const long v = std::stol(std::string(s));
            if (v < -32767 || v > 32767) throw std::invalid_argument("CharLm: a value is out of range (millinats)");
            return static_cast<std::int16_t>(v);
        };
        rows.push_back({nullptr, number(line.substr(t1 + 1, t2 - t1 - 1)), number(line.substr(t2 + 1))});
    }
    for (std::size_t i = 0; i < rows.size(); ++i) rows[i].ngram = grams[i].c_str();
    return CharLm(rows);
}

}  // namespace kz4ap::segmental
