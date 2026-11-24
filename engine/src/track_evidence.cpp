#include "kz4ap/track_evidence.hpp"

#include "kz4ap/viterbi/symbol_prior.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace kz4ap {

namespace {

// The prior's floor, as config.hpp's symbol_prior_floor; 62 the tree's symbols.
constexpr double kPriorFloor = 0.002;
constexpr double kUniform = 1.0 / 62.0;

// The tiny pieces' shares: measured on a real recording's junk (speech and wide signals on 40 m, 4 968 symbols: E 0.635, I 0.133,
// T 0.072, S 0.046, N 0.024, A 0.014), T raised for the tones and carriers that read T and the rest kept above the measured
// tail. The remainder, 0.03, goes to the other symbols in proportion to the prior.
constexpr std::pair<std::string_view, double> kTinyShares[] = {{"E", 0.55}, {"T", 0.20}, {"I", 0.11}, {"S", 0.045}, {"N", 0.025}, {"A", 0.02}, {"H", 0.01}, {"U", 0.005}, {"R", 0.005}};
constexpr double kTinyRest = 0.03;

struct Ratios {
    double tiny;     // ln(q / p), nats
    double garbage;  // ln(1/62 / p), nats
};

struct Tables {
    std::unordered_map<std::string_view, Ratios> by_symbol;
    Ratios unknown{};

    Tables() {
        double total = 0.0;
        for (const viterbi::SymbolCount& s : viterbi::on_air_symbol_counts()) total += s.count;
        unknown.tiny = std::log(kTinyRest);
        unknown.garbage = std::log(kUniform / kPriorFloor);
        for (const viterbi::SymbolCount& s : viterbi::on_air_symbol_counts()) {
            const double p = std::max(s.count / total, kPriorFloor);
            double q = kTinyRest * p;
            for (const auto& [symbol, share] : kTinyShares)
                if (symbol == s.symbol) q = share;
            by_symbol.emplace(s.symbol, Ratios{std::log(q / p), std::log(kUniform / p)});
        }
    }
};

const Tables& tables() {
    static const Tables t;
    return t;
}

}  // namespace

bool TextEvidence::plausible() const {
    return lowest_tiny_nats <= -kPlausibleNats && highest_garbage_nats < kGarbageJunkNats;
}

namespace {

void add_symbol(TextEvidence& out, const std::string& symbol, const Tables& t) {
    if (symbol == " ") return;
    const auto it = t.by_symbol.find(symbol);
    const Ratios& r = it != t.by_symbol.end() ? it->second : t.unknown;
    out.tiny_nats = std::max(-kTextFloorNats, out.tiny_nats + r.tiny);
    out.garbage_nats = std::max(-kTextFloorNats, out.garbage_nats + r.garbage);
    out.lowest_tiny_nats = std::min(out.lowest_tiny_nats, out.tiny_nats);
    out.highest_garbage_nats = std::max(out.highest_garbage_nats, out.garbage_nats);
    ++out.symbols;
}

}  // namespace

TextEvidence text_evidence(std::span<const std::string> symbols) {
    const Tables& t = tables();
    TextEvidence out;
    for (const std::string& symbol : symbols) add_symbol(out, symbol, t);
    return out;
}

void RunningTextEvidence::back_to(std::size_t index) {
    if (index >= read_) return;
    // A state saved after k x kCheckpointEvery symbols holds only symbols before index if k x kCheckpointEvery <= index.
    const std::size_t k = index / kCheckpointEvery;
    sum_ = k == 0 ? TextEvidence{} : checkpoints_[k - 1];
    read_ = k * kCheckpointEvery;
    checkpoints_.resize(k);
}

void RunningTextEvidence::changed_from(std::size_t index) { back_to(index); }

const TextEvidence& RunningTextEvidence::update(std::span<const std::string> symbols) {
    back_to(symbols.size());
    const Tables& t = tables();
    for (; read_ < symbols.size(); ++read_) {
        add_symbol(sum_, symbols[read_], t);
        if ((read_ + 1) % kCheckpointEvery == 0) checkpoints_.push_back(sum_);
    }
    return sum_;
}

TrackJudge::TrackJudge(int streams, double quiet_new_s, double unproven_s, double early_quiet_s) : streams_(streams) {
    // The quiet test reads the evidence quiet_new_s ago from a history of kHistory entries a second apart: whole seconds.
    const auto valid = [](double s) {
        return s == 0.0 || (s >= 1.0 && s <= static_cast<double>(kHistory - 1) && s == std::floor(s));
    };
    if (!valid(quiet_new_s) || !valid(unproven_s) || !valid(early_quiet_s))
        throw std::invalid_argument("TrackJudge: quiet_new_s, unproven_s and early_quiet_s must be 0 or a whole number of s from 1 to 31");
    if (quiet_new_s > 0.0) quiet_new_s_ = quiet_new_s;
    if (unproven_s > 0.0) unproven_s_ = unproven_s;
    early_quiet_s_ = early_quiet_s;
}

TrackJudge::Verdict TrackJudge::update(const KeyingEvidence& evidence, std::span<const std::string> symbols) {
    history_[count_ % kHistory] = evidence;
    ++count_;
    const TextEvidence& text = text_.update(symbols);
    proven_ = proven_ || text.plausible();
    const double age_s = static_cast<double>(count_ - 1);  // a second between entries
    const auto ago = [&](double seconds) -> const KeyingEvidence& {
        const std::size_t back = std::min(count_ - 1, static_cast<std::size_t>(seconds));
        return history_[(count_ - 1 - back) % kHistory];
    };
    const auto retire = [](TrackEnd end, double hold_s) {
        Verdict v;
        v.retire = true;
        v.end = end;
        v.hold_s = hold_s;
        return v;
    };

    const KeyingEvidence& before = ago(kWindowS);
    const double window_s = std::min(age_s, kWindowS);
    // One view's R and E over the window, from its own S and F at both ends.
    const auto view = [&](double morse_now, double free_now, double morse_then, double free_then) {
        const double morse_window = morse_now - morse_then;
        const double free_window = free_now - free_then;
        return std::make_pair(window_s > 0.0 ? (morse_window - std::max(0.0, free_window)) / window_s : 0.0,
                              window_s > 0.0 ? morse_window / window_s : 0.0);
    };
    const auto widest = view(evidence.morse_nats, evidence.free_key_nats, before.morse_nats, before.free_key_nats);
    double rate = widest.first, earning = widest.second;
    if (streams_ == 1) {
        for (std::size_t i = 0; i < KeyingEvidence::kOtherStreams; ++i) {
            const double values[] = {evidence.other_morse_nats[i], evidence.other_free_key_nats[i], before.other_morse_nats[i],
                                     before.other_free_key_nats[i]};
            if (!std::all_of(std::begin(values), std::end(values), [](double v) { return std::isfinite(v); })) continue;
            const auto other = view(values[0], values[1], values[2], values[3]);
            if (other.first > rate) std::tie(rate, earning) = other;
        }
    }
    earning_ = widest.second;
    rate_ = rate;
    const auto held_to_it = [&](double shortfall, double earned) {
        return !proven_ || (earned >= kStrongRate && -shortfall > kShortfallShare * earned);
    };

    // The text reads junk, and the signal does not insist otherwise.
    if (age_s >= kFirstVerdictS && rate < kKeyedRate && (text.tiny_nats >= kTinyJunkNats || text.garbage_nats >= kGarbageJunkNats))
        return retire(TrackEnd::NotMorse, kHoldS);
    // A tone, FT8, a carrier: timing earns nothing, a whole window long.
    if (age_s >= kWindowS && rate < kNotKeyedRate && held_to_it(rate, earning)) return retire(TrackEnd::NotMorse, kHoldS);
    if (!proven_ && rate < kKeyedRate) {
        // The early test (early_quiet_s > 0): nothing keyed at all, neither a Morse story nor a free key earning on any view.
        if (early_quiet_s_ > 0.0 && age_s >= early_quiet_s_) {
            const KeyingEvidence& then = ago(early_quiet_s_);
            const double bar = kQuietNewNatsPerS * early_quiet_s_;
            bool quiet = evidence.morse_nats - then.morse_nats < bar && evidence.free_key_nats - then.free_key_nats < bar;
            for (std::size_t i = 0; quiet && i < KeyingEvidence::kOtherStreams; ++i) {
                const double values[] = {evidence.other_morse_nats[i], evidence.other_free_key_nats[i], then.other_morse_nats[i],
                                         then.other_free_key_nats[i]};
                if (!std::all_of(std::begin(values), std::end(values), [](double v) { return std::isfinite(v); })) continue;
                quiet = values[0] - values[2] < bar && values[1] - values[3] < bar;
            }
            if (quiet) {
                // Its place held at once, the first time too (what the detector still sees there is the same signal, and a new
                // track would only be retired again), but no region: its many short tracks on a wide signal would close the
                // stations around it.
                Verdict v = retire(TrackEnd::Quiet, kHoldS);
                v.region = false;
                v.may_open = false;
                return v;
            }
        }
        if (age_s >= quiet_new_s_ && evidence.morse_nats - ago(quiet_new_s_).morse_nats < kQuietNewNatsPerS * quiet_new_s_)
            return retire(TrackEnd::Quiet, kHoldS);
        if (age_s >= unproven_s_) return retire(TrackEnd::NotMorse, kHoldS);
    } else if (proven_ && age_s >= kQuietOldS && evidence.morse_nats - ago(kQuietOldS).morse_nats < kQuietOldNatsPerS * kQuietOldS) {
        return retire(TrackEnd::Quiet, 0.0);
    }
    return {};
}

const char* track_end_name(TrackEnd end) {
    switch (end) {
        case TrackEnd::Faded: return "faded";
        case TrackEnd::Merged: return "merged";
        case TrackEnd::NotMorse: return "not_morse";
        case TrackEnd::Quiet: return "quiet";
        case TrackEnd::Shed: return "shed";
        case TrackEnd::Copy: return "copy";
    }
    return "?";
}

}  // namespace kz4ap
