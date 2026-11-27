// The error sign sent as slow dits (segmental/error_sign.hpp): the rule on made-up symbols with their times, and the decoder's
// list on a keyed carrier in noise.
#include "kz4ap/channelizer.hpp"
#include "kz4ap/morse.hpp"
#include "kz4ap/segmental/error_sign.hpp"
#include "kz4ap/segmental_decoder.hpp"

#include "../test_signals.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::segmental;

namespace {

// Symbols with their times: letters at a dot of `dot` s, standard spacing, one entry per letter and word space (" "), as the
// decoder's story gives them (a letter from its first mark's start to its last mark's end).
struct Timed {
    std::vector<DecodedSymbol> symbols;
    double t = 0.0;
    double dot;
    explicit Timed(double dot_s) : dot(dot_s) {}
    void letter(const std::string& text, double gap_dots = 3.0) {
        if (!symbols.empty() && symbols.back().text != " ") t += gap_dots * dot;
        const std::string_view code = morse::encode(text);
        double units = static_cast<double>(code.size()) - 1.0;
        for (const char e : code) units += e == '-' ? 3.0 : 1.0;
        symbols.push_back({text, 1.0f, t, t + units * dot});
        t += units * dot;
    }
    void text(const std::string& s) {
        for (const auto symbol : morse::symbols(s)) {
            if (symbol == " ") {
                space();
            } else {
                letter(std::string(symbol));
            }
        }
    }
    void space() {
        symbols.push_back({" ", 1.0f, t, t + 7.0 * dot});
        t += 7.0 * dot;
    }
    // A dit of `mark_dots` after a gap of `gap_dots`, as its own letter E.
    void dit(double gap_dots, double mark_dots = 1.0) {
        t += gap_dots * dot;
        symbols.push_back({"E", 1.0f, t, t + mark_dots * dot});
        t += mark_dots * dot;
    }
};

std::string shown_text(const std::vector<ShownSymbol>& shown) {
    std::string out;
    for (const ShownSymbol& s : shown) out += s.symbol.text;
    return out;
}

std::string read(const ErrorSignRule& rule, const std::vector<DecodedSymbol>& raw, bool closed = true) {
    std::vector<ShownSymbol> shown;
    read_error_signs(rule, raw, 0, {}, closed, shown);
    return shown_text(shown);
}

const std::string kHead = "USUALLY SOST BUT YOUNG EST GETTING MAR<AA> ";

// What follows kHead in a reading.
std::string after_head(const std::string& reading) {
    return reading.compare(0, kHead.size(), kHead) == 0 ? reading.substr(kHead.size()) : "(no head) " + reading;
}

// ear17's timing: an 18.6 WPM sender (64.5 ms dot), then after a word space dits of his dot 3 dots apart.
Timed ear17_like(int dits, std::vector<double> gaps_dots = {}) {
    Timed t(0.0645);
    t.text(kHead);
    for (int k = 0; k < dits; ++k) t.dit(k == 0 ? 0.0 : (gaps_dots.empty() ? 3.0 : gaps_dots[static_cast<std::size_t>(k - 1)]));
    return t;
}

}  // namespace

TEST(ErrorSign, ReadsAnEvenRowOfDitsInOneWordAsTheSignAndTheRuleOffLeavesThem) {
    // The owner's clip ear17 as the decoder read it: "MAR<AA> EEEEE", copied by him "MAR<AA><HH>".
    const Timed t = ear17_like(5);
    const ErrorSignRule rule;
    EXPECT_EQ(read(rule, t.symbols), "USUALLY SOST BUT YOUNG EST GETTING MAR<AA> <HH>");
    std::vector<ShownSymbol> shown;
    read_error_signs(rule, t.symbols, 0, {}, true, shown);
    ASSERT_TRUE(shown.back().sign);
    EXPECT_EQ(shown.back().raw_count, 5u);
    EXPECT_DOUBLE_EQ(shown.back().symbol.start_s, t.symbols[t.symbols.size() - 5].start_s);
    EXPECT_DOUBLE_EQ(shown.back().symbol.end_s, t.symbols.back().end_s);
    ErrorSignRule off;
    off.min_dits = 0;
    EXPECT_EQ(read(off, t.symbols), "USUALLY SOST BUT YOUNG EST GETTING MAR<AA> EEEEE");
    // Four dits are the sign only with min_dits 4 (the variant).
    const Timed four = ear17_like(4);
    EXPECT_EQ(read(rule, four.symbols), "USUALLY SOST BUT YOUNG EST GETTING MAR<AA> EEEE");
    ErrorSignRule from4;
    from4.min_dits = 4;
    EXPECT_EQ(read(from4, four.symbols), "USUALLY SOST BUT YOUNG EST GETTING MAR<AA> <HH>");
}

TEST(ErrorSign, LeavesTextCrashesAndRowsOutsideItsTimingAlone) {
    const ErrorSignRule rule;
    // Real text: E's two in a row, and the dit-only letters S, H, 5, which are never read (5NN, HI, IS).
    Timed text(0.06);
    text.text("THEY SEEMED TO BE HERE 5NN HI IS SEE EEE");
    EXPECT_EQ(read(rule, text.symbols), "THEY SEEMED TO BE HERE 5NN HI IS SEE EEE");
    // A static crash's E's: irregular gaps (1.5 to 3.9 dots: max over min 2.6).
    EXPECT_EQ(after_head(read(rule, ear17_like(6, {3.0, 1.5, 3.9, 2.0, 3.0}).symbols)), "EEEEEE");
    // Even, but spaced past 4 dots (ticks a second apart) or at the element gap's 1.2 dots.
    EXPECT_EQ(after_head(read(rule, ear17_like(6, {4.5, 4.5, 4.6, 4.4, 4.5}).symbols)), "EEEEEE");
    EXPECT_EQ(after_head(read(rule, ear17_like(6, {1.2, 1.2, 1.2, 1.2, 1.2}).symbols)), "EEEEEE");
    // Marks far under the sender's dot (a crash's ticks), or uneven (one 2.5 times another).
    {
        Timed t = ear17_like(0);
        for (int k = 0; k < 6; ++k) t.dit(k == 0 ? 0.0 : 3.0, 0.3);
        EXPECT_EQ(after_head(read(rule, t.symbols)), "EEEEEE");
        Timed u = ear17_like(0);
        for (int k = 0; k < 6; ++k) u.dit(k == 0 ? 0.0 : 3.0, k == 2 ? 2.5 : 1.0);
        EXPECT_EQ(after_head(read(rule, u.symbols)), "EEEEEE");
    }
    // More than max_dits: a periodic interference's row.
    EXPECT_EQ(after_head(read(rule, ear17_like(20).symbols)), std::string(20, 'E'));
    // A row in junk: the letters before it mostly E, I and T.
    Timed junk(0.0645);
    junk.text("E EI E IT TE E I E ET T EEI ");
    for (int k = 0; k < 6; ++k) junk.dit(k == 0 ? 0.0 : 3.0);
    EXPECT_EQ(read(rule, junk.symbols), "E EI E IT TE E I E ET T EEI EEEEEE");
    // Too little before it to know the sender's speed.
    Timed alone(0.0645);
    alone.text("MAR ");
    for (int k = 0; k < 6; ++k) alone.dit(k == 0 ? 0.0 : 3.0);
    EXPECT_EQ(read(rule, alone.symbols), "MAR EEEEEE");
}

TEST(ErrorSign, ARowAtTheEndWaitsUntilSomethingFollowsAndAnEarlierSignIsNotItsContext) {
    const ErrorSignRule rule;
    Timed t = ear17_like(6);
    EXPECT_EQ(after_head(read(rule, t.symbols, false)), "EEEEEE");
    EXPECT_EQ(after_head(read(rule, t.symbols, true)), "<HH>");
    t.space();
    t.text("MARRIED");
    EXPECT_EQ(after_head(read(rule, t.symbols, false)), "<HH> MARRIED");
    // A second sign later: the first one's E's are not read as the second's context (it would count six E's).
    t.space();
    const std::size_t from = t.symbols.size();  // the second row's first E, after a word space
    for (int k = 0; k < 5; ++k) t.dit(k == 0 ? 0.0 : 3.0);
    t.text(" OK");
    EXPECT_EQ(after_head(read(rule, t.symbols, false)), "<HH> MARRIED <HH> OK");
    // Read from the second row on, with the shown symbols before it as its context: the same.
    std::vector<ShownSymbol> head, tail;
    read_error_signs(rule, std::span<const DecodedSymbol>(t.symbols).first(from), 0, {}, false, head);
    read_error_signs(rule, t.symbols, from, head, false, tail);
    EXPECT_EQ(shown_text(head) + shown_text(tail), read(rule, t.symbols, false));
}

TEST(ErrorSign, RefusesARuleThatCannotBe) {
    ErrorSignRule r;
    EXPECT_NO_THROW(validate(r));
    r.min_dits = 0;
    r.max_dits = -3;  // off: the rest is not read
    EXPECT_NO_THROW(validate(r));
    const auto refused = [](auto change) {
        ErrorSignRule bad;
        change(bad);
        EXPECT_THROW(validate(bad), std::invalid_argument);
    };
    refused([](ErrorSignRule& b) { b.min_dits = -1; });
    refused([](ErrorSignRule& b) { b.min_dits = 1; });
    refused([](ErrorSignRule& b) { b.max_dits = 4; });
    refused([](ErrorSignRule& b) { b.gap_ratio_max = 0.9; });
    refused([](ErrorSignRule& b) { b.mark_ratio_max = std::nan(""); });
    refused([](ErrorSignRule& b) { b.gap_min_dots = 5.0; });
    refused([](ErrorSignRule& b) { b.mark_max_dots = 0.1; });
    refused([](ErrorSignRule& b) { b.context_min_letters = 20; });
    refused([](ErrorSignRule& b) { b.context_tiny_max = 0.0; });
}

namespace {

// The decoder's list on a 40 WPM station (30 ms dots at 1 500 samples/s, +20 dB S500 in white noise): text, then six dits of its
// dot three dots apart after a word space, then text. The consumer's list as it applies each update, and the decoder's own.
struct Read {
    std::string list, published;
    int sign_corrections = 0;
    double sign_lag_s = -1.0;  // s: from the sign's last dit's end to the correction that sent it
};

Read decode_slow_dits(int min_dits) {
    constexpr double kRate = 1500.0;
    constexpr int kDot = 45;
    std::vector<int> key(600, 0);
    const auto add = [&](int value, int n) { key.insert(key.end(), static_cast<std::size_t>(n), value); };
    const auto send = [&](const std::string& text) {
        bool first_word = true;
        std::string word;
        const auto send_word = [&](const std::string& w) {
            if (!first_word) add(0, 7 * kDot);
            first_word = false;
            bool first_letter = true;
            for (const auto symbol : morse::symbols(w)) {
                if (!first_letter) add(0, 3 * kDot);
                first_letter = false;
                bool first_mark = true;
                for (const char mark : morse::encode(symbol)) {
                    if (!first_mark) add(0, kDot);
                    first_mark = false;
                    add(1, mark == '-' ? 3 * kDot : kDot);
                }
            }
        };
        for (const char c : text) {
            if (c == ' ') {
                send_word(word);
                word.clear();
            } else {
                word += c;
            }
        }
        send_word(word);
    };
    send("CQ CQ DE W1AW W1AW MAR");
    add(0, 7 * kDot);
    for (int k = 0; k < 6; ++k) {
        if (k > 0) add(0, 3 * kDot);
        add(1, kDot);
    }
    add(0, 7 * kDot);
    send("MARCH K");
    add(0, 3000);
    const double n0_fs2_per_hz = 0.02 * 0.02 / 48000.0;
    const double amplitude = std::sqrt(100.0 * n0_fs2_per_hz * 500.0);  // +20 dB S500
    std::vector<Sample> x(key.size());
    for (std::size_t k = 0; k < key.size(); ++k) x[k] = Sample(static_cast<float>(amplitude * key[k]), 0.0f);
    test::add_portable_noise(x, std::sqrt(n0_fs2_per_hz * kRate / 2.0), 17);
    SegmentalConfig config;
    config.error_sign.min_dits = min_dits;
    auto shared = std::make_shared<const SegmentalShared>(config, ChannelizerConfig{48000, 2048, 64, 150.0});
    SegmentalDecoder decoder(kRate, shared);
    decoder.set_noise_density_fs2_per_hz(n0_fs2_per_hz);
    std::vector<std::string> list;
    Read out;
    const auto take = [&](const DecodeUpdate& update) {
        for (const DecodedSymbol& s : update.chars) list.push_back(s.text);
        for (const TextCorrection& c : update.corrections) {
            out.sign_corrections += c.reason == "error sign";
            for (const DecodedSymbol& s : c.chars)
                if (s.text == "<HH>" && out.sign_lag_s < 0.0) out.sign_lag_s = c.t_s - s.end_s;
            list.resize(std::min(list.size(), c.from_index));
            for (const DecodedSymbol& s : c.chars) list.push_back(s.text);
        }
    };
    for (std::size_t k = 0; k < x.size(); k += 32) {
        const std::size_t n = std::min<std::size_t>(32, x.size() - k);
        take(decoder.process(std::span<const Sample>(x.data() + k, n), static_cast<double>(k) / kRate));
        EXPECT_EQ(list.size(), decoder.published_symbols().size());  // the consumer's list is the decoder's
    }
    take(decoder.flush());
    for (const std::string& s : list) out.list += s;
    for (const std::string& s : decoder.published_symbols()) out.published += s;
    return out;
}

}  // namespace

TEST(ErrorSign, TheDecoderSendsTheSignWithACorrectionAndWithTheRuleOffTheDits) {
    const Read on = decode_slow_dits(5);
    EXPECT_EQ(on.list, "CQ CQ DE W1AW W1AW MAR <HH> MARCH K");
    EXPECT_EQ(on.published, on.list);
    EXPECT_GE(on.sign_corrections, 1);  // the dits went out as E's, then the sign once the row was followed
    // Live: the sign goes out with the first symbol after the row, 0.552 s after its last dit's end here (measured; MSVC): a word
    // space (210 ms) and the letter M (210 ms), its end then evidence and publication.
    EXPECT_GT(on.sign_lag_s, 0.0);
    EXPECT_LT(on.sign_lag_s, 1.0);
    const Read off = decode_slow_dits(0);
    EXPECT_EQ(off.list, "CQ CQ DE W1AW W1AW MAR EEEEEE MARCH K");
    EXPECT_EQ(off.published, off.list);
    EXPECT_EQ(off.sign_corrections, 0);
}

namespace {

// The review's probe of error-sign-1: a keyed carrier (40 WPM, 30 ms dots at 1 500 samples/s) with `dits` dits of its dot `gap_dots`
// dots apart between `before` and `after`, decoded with the rule (min_dits 5) and without it. Checked after every 32-sample block
// and at the end: the consumer's list (every update applied) is the decoder's published_symbols(). And the rule's final list is the
// rule-off run's final list read by read_error_signs, closed: the live reading and the reading after the fact agree. Counts the
// corrections that replaced a shown sign (from_index at or before a <HH> in the list).
struct Probe {
    std::string list, off_read;
    int mismatches = 0, sign_corrections = 0, sign_rewrites = 0;
};

Probe probe(const std::string& before, int dits, double gap_dots, const std::string& after, double snr_db, unsigned seed,
            double rival_margin_nats, double precise_sigma = SegmentalConfig{}.fist_precise_sigma) {
    constexpr double kRate = 1500.0;
    constexpr int kDot = 45;
    std::vector<int> key(600, 0);
    const auto add = [&](int value, int n) { key.insert(key.end(), static_cast<std::size_t>(n), value); };
    const auto send = [&](const std::string& text) {
        bool first_word = true;
        std::string word;
        const auto send_word = [&](const std::string& w) {
            if (w.empty()) return;
            if (!first_word) add(0, 7 * kDot);
            first_word = false;
            bool first_letter = true;
            for (const auto symbol : morse::symbols(w)) {
                if (!first_letter) add(0, 3 * kDot);
                first_letter = false;
                bool first_mark = true;
                for (const char mark : morse::encode(symbol)) {
                    if (!first_mark) add(0, kDot);
                    first_mark = false;
                    add(1, mark == '-' ? 3 * kDot : kDot);
                }
            }
        };
        for (const char c : text) {
            if (c == ' ') {
                send_word(word);
                word.clear();
            } else {
                word += c;
            }
        }
        send_word(word);
    };
    send(before);
    if (!before.empty()) add(0, 7 * kDot);
    for (int k = 0; k < dits; ++k) {
        if (k > 0) add(0, static_cast<int>(gap_dots * kDot));
        add(1, kDot);
    }
    if (!after.empty()) {
        add(0, 7 * kDot);
        send(after);
    }
    add(0, 3000);
    const double n0_fs2_per_hz = 0.02 * 0.02 / 48000.0;
    const double amplitude = std::sqrt(std::pow(10.0, snr_db / 10.0) * n0_fs2_per_hz * 500.0);  // S500, dB SNR in 500 Hz
    std::vector<Sample> x(key.size());
    for (std::size_t k = 0; k < key.size(); ++k) x[k] = Sample(static_cast<float>(amplitude * key[k]), 0.0f);
    test::add_portable_noise(x, std::sqrt(n0_fs2_per_hz * kRate / 2.0), seed);
    Probe out;
    for (const bool rule_on : {true, false}) {
        SegmentalConfig config;
        config.error_sign.min_dits = rule_on ? 5 : 0;
        config.rival_margin_nats = rival_margin_nats;
        config.fist_precise_sigma = precise_sigma;
        if (precise_sigma == 0.0) config.fist_precise_prior = 0.0;
        auto shared = std::make_shared<const SegmentalShared>(config, ChannelizerConfig{48000, 2048, 64, 150.0});
        SegmentalDecoder decoder(kRate, shared);
        decoder.set_noise_density_fs2_per_hz(n0_fs2_per_hz);
        std::vector<DecodedSymbol> list;
        const auto take = [&](const DecodeUpdate& update) {
            for (const DecodedSymbol& s : update.chars) list.push_back(s);
            for (const TextCorrection& c : update.corrections) {
                out.sign_corrections += rule_on && c.reason == "error sign";
                for (std::size_t i = c.from_index; i < list.size(); ++i) {
                    if (list[i].text == "<HH>") {
                        ++out.sign_rewrites;
                        break;
                    }
                }
                list.resize(std::min(list.size(), c.from_index));
                for (const DecodedSymbol& s : c.chars) list.push_back(s);
            }
        };
        const auto same = [&] {
            const auto published = decoder.published_symbols();
            if (published.size() != list.size()) return false;
            for (std::size_t i = 0; i < list.size(); ++i)
                if (published[i] != list[i].text) return false;
            return true;
        };
        for (std::size_t k = 0; k < x.size(); k += 32) {
            const std::size_t n = std::min<std::size_t>(32, x.size() - k);
            take(decoder.process(std::span<const Sample>(x.data() + k, n), static_cast<double>(k) / kRate));
            out.mismatches += same() ? 0 : 1;
        }
        take(decoder.flush());
        out.mismatches += same() ? 0 : 1;
        if (rule_on) {
            for (const DecodedSymbol& s : list) out.list += s.text;
        } else {
            std::vector<ShownSymbol> shown;
            read_error_signs(ErrorSignRule{}, list, 0, {}, true, shown);
            for (const ShownSymbol& s : shown) out.off_read += s.symbol.text;
        }
    }
    return out;
}

}  // namespace

TEST(ErrorSign, TheConsumersListIsTheDecodersAndTheLiveReadingIsTheReadingAfterTheFact) {
    struct Case {
        const char* before;
        int dits;
        double gap_dots;
        const char* after;
    };
    const Case cases[] = {
        {"CQ CQ DE W1AW W1AW MAR", 6, 3.0, "MARCH K"},
        {"CQ CQ DE W1AW W1AW MAR", 6, 3.0, ""},    // the row at the channel's end: decided at flush
        {"", 6, 3.0, "CQ CQ DE W1AW W1AW K"},      // the row first: no context, no sign
        {"CQ CQ DE W1AW W1AW MAR", 5, 3.5, "HE"},  // followed by a word that starts with E's own letters
        // Gaps near the search's element-letter boundary: the story changes its mind about the row after a sign went out (at
        // 2.2 dots, +20 dB S500, seed 3; at 2.5 dots with the margins, seed 17), and the sign is rewritten. Found with the loose fist
        // alone (before weak-fist-1); the precise fist, whose boundary lies lower (1.44 dots against 1.73), reads these rows at once,
        // so the cases run with both.
        {"CQ CQ DE W1AW W1AW MAR", 7, 2.2, "MARCH K"},
        {"CQ CQ DE W1AW W1AW MAR", 7, 2.5, "MARCH K"},
    };
    int mismatches = 0, signs = 0, rewrites = 0;
    for (const Case& c : cases) {
        for (const double snr : {20.0, 10.0}) for (const unsigned seed : {17u, 3u}) for (const double precise : {SegmentalConfig{}.fist_precise_sigma, 0.0}) {
            for (const double rival : {0.0, 16.0}) {  // the margins' variant adds corrections of reason "confidence"
                const Probe p = probe(c.before, c.dits, c.gap_dots, c.after, snr, seed, rival, precise);
                mismatches += p.mismatches;
                signs += p.sign_corrections;
                rewrites += p.sign_rewrites;
                EXPECT_EQ(p.list, p.off_read) << c.before << " | " << c.dits << " dits | " << c.after << ", " << snr << " dB S500, "
                                              << rival << " nats, seed " << seed << ", precise sigma " << precise;
            }
        }
    }
    EXPECT_EQ(mismatches, 0);
    EXPECT_GT(signs, 0);
    EXPECT_GT(rewrites, 0);  // corrections reached back over a shown sign, and the lists still agree
}
