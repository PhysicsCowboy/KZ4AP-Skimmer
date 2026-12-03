// The word-space reader (segmental/word_space.hpp; word-gap-2): its alphabet, the character model's backoff form, the gap fit, the
// decision, and the reader over a list fed in pieces.
#include "kz4ap/segmental/word_space.hpp"

#include "kz4ap/morse.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <random>
#include <string>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::segmental;

namespace {

// A letter at [start, start + its units x dot) s.
DecodedSymbol letter(const std::string& text, double start_s, double dot_s) {
    const std::string_view code = morse::encode(text);
    double units = static_cast<double>(code.size()) - 1.0;
    for (const char e : code) units += e == '-' ? 3.0 : 1.0;
    DecodedSymbol s;
    s.text = text;
    s.probability = 1.0f;
    s.start_s = start_s;
    s.end_s = start_s + units * dot_s;
    return s;
}

// Text sent with the given gaps (in dots) between letters: the letter gap within a word, the word gap between words; the list
// the search would give, with its spaces where `search_spaces` says (or none).
std::vector<DecodedSymbol> keyed(const std::string& text, double dot_s, const std::vector<double>& gaps_dots, bool search_spaces) {
    std::vector<DecodedSymbol> out;
    double t = 0.0;
    std::size_t g = 0;
    bool space = false;
    for (const char c : text) {
        if (c == ' ') {
            space = true;
            continue;
        }
        if (!out.empty()) {
            const double gap = gaps_dots[g++ % gaps_dots.size()] * dot_s;
            if (space && search_spaces) {
                DecodedSymbol s;
                s.text = " ";
                s.probability = 1.0f;
                s.start_s = t;
                s.end_s = t + gap;
                out.push_back(s);
            }
            t += gap;
        }
        out.push_back(letter(std::string(1, c), t, dot_s));
        t = out.back().end_s;
        space = false;
    }
    return out;
}

std::string text_of(const std::vector<DecodedSymbol>& list) {
    std::string s;
    for (const DecodedSymbol& d : list) s += d.text;
    return s;
}

}  // namespace

TEST(WordSpace, AlphabetHoldsEveryMorseSymbolOnce) {
    EXPECT_EQ(lm_index(" "), kLmSpace);
    EXPECT_EQ(lm_byte("A"), 'A');
    EXPECT_EQ(lm_byte("7"), '7');
    EXPECT_EQ(lm_byte("\""), '"');
    EXPECT_EQ(lm_byte("<AR>"), 'r');
    EXPECT_EQ(lm_byte("<BT>"), 'b');
    EXPECT_EQ(lm_byte("BK"), 'k');
    EXPECT_EQ(lm_byte("<SOS>"), 'o');
    EXPECT_EQ(lm_byte("*"), '*');
    EXPECT_EQ(lm_byte("<XX>"), '*');
    EXPECT_EQ(lm_byte("a"), '*');  // lower case stands for prosigns only
    for (const char* s : {"A", "Z", "0", "9", ".", ",", ";", ":", "?", "!", "'", "\"", ")", "/", "-", "$", "@", "_", "<AA>", "<AR>",
                          "<AS>", "BK", "<BT>", "<CL>", "<HH>", "<KA>", "<KN>", "<SK>", "<SN>", "<SOS>"})
        EXPECT_NE(lm_byte(s), '*') << s;
}

TEST(WordSpace, CharLmBacksOffThroughItsContexts) {
    std::vector<std::string> grams;
    std::vector<CharLm::Row> rows;
    for (const char c : kLmAlphabet) grams.emplace_back(1, c);
    for (std::size_t i = 0; i < grams.size(); ++i) rows.push_back({grams[i].c_str(), -4159, i == 'Q' - 'A' + 1 ? std::int16_t(-500) : std::int16_t(0)});
    rows.push_back({"QU", -100, 0});
    const CharLm lm(rows);
    EXPECT_EQ(lm.order(), 2);
    EXPECT_NEAR(lm.log_p("Q", 'U'), -0.100, 1e-6);
    EXPECT_NEAR(lm.log_p("Q", 'A'), -0.500 - 4.159, 1e-6);  // Q's backoff, then A's unigram
    EXPECT_NEAR(lm.log_p("XQ", 'U'), -0.100, 1e-6);          // only the last order - 1 bytes count
    EXPECT_NEAR(lm.log_p("Z", 'U'), -4.159, 1e-6);
    EXPECT_THROW(CharLm(std::vector<CharLm::Row>{{"QU", -100, 0}}), std::invalid_argument);  // no unigrams
}

TEST(WordSpace, CompiledModelIsADistributionInEveryContext) {
    const CharLm& lm = CharLm::compiled();
    ASSERT_GE(lm.order(), 1);
    // contexts in the model's bytes ("b" is <BT>)
    for (const char* context : {"", " ", " CQ CQ ", "TNX FE", " 5NN ", " b ", "ZZZZZ", " K1A"}) {
        double sum = 0.0;
        for (const char w : kLmAlphabet) sum += std::exp(lm.log_p(context, w));
        // the backoff form is exact; the table's values are rounded to a millinat
        EXPECT_NEAR(sum, 1.0, 0.02) << context;
    }
}

TEST(WordSpace, FitFindsASendersOwnClasses) {
    const WordSpaceRule rule;
    std::mt19937 rng(7);
    std::normal_distribution<double> z;
    struct Sender {
        double mu_l, sd_l, mu_w, sd_w;
    };
    // VE3NEA's hand style (letter gaps 4.48 dots, word gaps 7.39 dots), a wide-spacing hand sender (3.4 and 11 dots), machine
    // spacing and Farnsworth spacing at g = 4 (12 and 28 dots).
    for (const Sender s : {Sender{1.5, 0.3, 2.0, 0.2}, Sender{std::log(3.4), 0.25, std::log(11.0), 0.25},
                           Sender{std::log(3.0), 0.02, std::log(7.0), 0.02}, Sender{std::log(12.0), 0.03, std::log(28.0), 0.03}}) {
        std::vector<double> xs;
        for (int i = 0; i < 64; ++i) xs.push_back(i % 4 == 3 ? s.mu_w + s.sd_w * z(rng) : s.mu_l + s.sd_l * z(rng));
        const GapFit fit = fit_gaps(rule, xs);
        EXPECT_NEAR(fit.mu_letter, s.mu_l, 0.15) << s.mu_l;
        EXPECT_NEAR(fit.mu_word - fit.mu_letter, s.mu_w - s.mu_l, 0.25) << s.mu_l;
        EXPECT_LT(fit.word_llr(s.mu_l), 0.0);
        EXPECT_GT(fit.word_llr(s.mu_w), 0.0);
        // The decision is monotone: a longer gap is never less a word space.
        EXPECT_GT(fit.word_llr(s.mu_w + 2.0), fit.word_llr(s.mu_w));
    }
}

TEST(WordSpace, TimingAloneJoinsAWideSpacingSendersLetters) {
    // Letter gaps of 2.5 to 6 dots, word gaps of 9 to 14 (the owner's K3 recording's senders read so): the search's boundary of
    // about 5 dots split words; the sender's own fit does not.
    WordSpaceRule rule;
    rule.lm_weight = 0.0;
    const std::vector<double> gaps = {3.0, 5.5, 2.6, 4.0, 11.0, 3.5, 6.0, 3.2, 9.5, 4.4, 2.8, 13.0, 3.9, 5.8, 3.1, 12.0};
    const std::string text = "THE HAM BUT ENJOY SOUNDING GOOD AND WE ARE HERE NOW WITH THE RIG FB";
    // the search's spaces: every gap over 5 dots
    std::vector<DecodedSymbol> in;
    {
        const std::vector<DecodedSymbol> bare = keyed(text, 0.08, gaps, false);
        for (std::size_t i = 0; i < bare.size(); ++i) {
            if (i > 0 && bare[i].start_s - bare[i - 1].end_s > 5.0 * 0.08) {
                DecodedSymbol s;
                s.text = " ";
                s.probability = 1.0f;
                s.start_s = bare[i - 1].end_s;
                s.end_s = bare[i].start_s;
                in.push_back(s);
            }
            in.push_back(bare[i]);
        }
    }
    WordSpaceReader reader(rule, CharLm::compiled());
    reader.update(in, 0);
    // Which boundaries the sender meant as word spaces: those of 9 dots or more.
    std::string want;
    {
        const std::vector<DecodedSymbol> bare = keyed(text, 0.08, gaps, false);
        for (std::size_t i = 0; i < bare.size(); ++i) {
            if (i > 0 && bare[i].start_s - bare[i - 1].end_s > 8.0 * 0.08) want += ' ';
            want += bare[i].text;
        }
    }
    EXPECT_NE(text_of(in), want);
    EXPECT_EQ(text_of(reader.out()), want);
    EXPECT_GT(reader.fit().mu_word - reader.fit().mu_letter, std::log(2.5));
}

TEST(WordSpace, MachineSpacingIsLeftAsTheSearchHasIt) {
    const WordSpaceRule rule;
    const std::string text = "CQ CQ DE K1ABC K1ABC K TU 5NN 599 TEST QRZ DE W2XYZ W2XYZ BK GL OM 73 ES HPE CUAGN SK";
    const std::vector<DecodedSymbol> in = keyed(text, 0.05, {3.0, 3.0, 3.0}, true);
    // every word gap 7 dots: rebuild with the word gaps
    std::vector<DecodedSymbol> list;
    double t = 0.0;
    for (std::size_t i = 0; i < in.size(); ++i) {
        DecodedSymbol s = in[i];
        if (s.text == " ") continue;
        const bool word = i > 0 && in[i - 1].text == " ";
        if (!list.empty()) {
            const double gap = (word ? 7.0 : 3.0) * 0.05;
            if (word) {
                DecodedSymbol sp;
                sp.text = " ";
                sp.probability = 1.0f;
                sp.start_s = t;
                sp.end_s = t + gap;
                list.push_back(sp);
            }
            t += gap;
        }
        const double length = s.end_s - s.start_s;
        s.start_s = t;
        s.end_s = t + length;
        t = s.end_s;
        list.push_back(s);
    }
    WordSpaceReader reader(rule, CharLm::compiled());
    reader.update(list, 0);
    EXPECT_EQ(text_of(reader.out()), text);
}

TEST(WordSpace, AnOversEndIsAlwaysASpace) {
    WordSpaceRule rule;
    rule.gap_min = 0;
    std::vector<DecodedSymbol> list = keyed("THE", 0.06, {3.0}, false);
    DecodedSymbol end;
    end.text = " ";
    end.probability = 1.0f;
    end.start_s = end.end_s = list.back().end_s + 0.1;  // a birth's zero-length space
    list.push_back(end);
    for (DecodedSymbol s : keyed("N", 0.06, {3.0}, false)) {
        s.start_s += list.back().end_s + 0.05;  // close in time: only the zero-length space says it is a new over
        s.end_s += list.back().end_s + 0.05;
        list.push_back(s);
    }
    WordSpaceReader reader(rule, CharLm::compiled());
    reader.update(list, 0);
    EXPECT_EQ(text_of(reader.out()), "THE N");
}

TEST(WordSpace, TheReaderFedInPiecesReadsAsTheWhole) {
    // With a lookback past the list's start every update reads the whole list again, so the pieces end as the whole; at the default
    // a boundary settled early may stay as it was.
    for (const int lookback : {100000, 12}) {
    WordSpaceRule rule;
    rule.lookback_letters = lookback;
    std::mt19937 rng(3);
    std::lognormal_distribution<double> letter_gap(1.5, 0.3), word_gap(2.0, 0.2);
    const std::string text = "UR RST 579 579 NAME HR BOB BOB QTH BOSTON MA HW CPY K1ABC DE W2XYZ KN RIG HR IC7300 ES PWR 100W ANT DIPOLE "
                             "WX HR SUNNY ES TEMP 70F TNX FER FB QSO ES HPE CUAGN 73 GL OM SK";
    std::vector<double> gaps;
    for (std::size_t i = 1; i < text.size(); ++i) {
        if (text[i] == ' ') continue;
        gaps.push_back(text[i - 1] == ' ' ? word_gap(rng) : letter_gap(rng));
    }
    // the search's spaces at 4.97 dots
    std::vector<DecodedSymbol> whole;
    {
        const std::vector<DecodedSymbol> bare = keyed(text, 0.07, gaps, false);
        for (std::size_t i = 0; i < bare.size(); ++i) {
            if (i > 0 && bare[i].start_s - bare[i - 1].end_s > 4.97 * 0.07) {
                DecodedSymbol s;
                s.text = " ";
                s.probability = 1.0f;
                s.start_s = bare[i - 1].end_s;
                s.end_s = bare[i].start_s;
                whole.push_back(s);
            }
            whole.push_back(bare[i]);
        }
    }
    WordSpaceReader once(rule, CharLm::compiled());
    once.update(whole, 0);
    // In pieces as the decoder publishes: a few symbols at a time, the last few symbols sometimes changed.
    WordSpaceReader pieces(rule, CharLm::compiled());
    std::vector<DecodedSymbol> so_far;
    std::size_t at = 0;
    while (at < whole.size()) {
        const std::size_t n = std::min<std::size_t>(whole.size() - at, 1 + at % 5);
        std::size_t from = so_far.size();
        so_far.insert(so_far.end(), whole.begin() + static_cast<std::ptrdiff_t>(at), whole.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
        const std::vector<DecodedSymbol> before = pieces.out();
        const std::size_t changed = pieces.update(so_far, from);
        // the reader's first changed symbol is no later than the first that differs
        std::size_t d = 0;
        while (d < before.size() && d < pieces.out().size() && before[d].text == pieces.out()[d].text) ++d;
        EXPECT_LE(changed, d == before.size() ? pieces.out().size() : d);
    }
    // The reader decides each boundary again only within lookback_letters of the newest change, so in pieces and whole may differ
    // where a decision was settled early; on this text they read alike within a few boundaries.
    const std::string a = text_of(once.out()), b = text_of(pieces.out());
    std::size_t differ = 0;
    std::string ca, cb;
    for (const char c : a) if (c != ' ') ca += c;
    for (const char c : b) if (c != ' ') cb += c;
    EXPECT_EQ(ca, cb);
    for (std::size_t i = 0, j = 0; i < a.size() && j < b.size(); ++i, ++j) {
        if (a[i] == b[j]) continue;
        ++differ;
        if (a[i] == ' ') --j;
        else --i;
    }
    if (lookback > 1000) EXPECT_EQ(a, b);
    // at most one boundary in 25 settled otherwise (4%; heuristic: VE3NEA's hand style, where the gaps decide least)
    EXPECT_LE(differ, ca.size() / 25) << a << "\n" << b;
    }
}

TEST(WordSpace, RefusesARuleThatCannotBe) {
    WordSpaceRule r;
    EXPECT_NO_THROW(validate(r));
    r.mode = 2;
    EXPECT_THROW(validate(r), std::invalid_argument);
    r = WordSpaceRule{};
    r.lm_weight = -1.0;
    EXPECT_THROW(validate(r), std::invalid_argument);
    r = WordSpaceRule{};
    r.sigma_min = 0.3;
    EXPECT_THROW(validate(r), std::invalid_argument);
    r = WordSpaceRule{};
    r.ratio_min = 1.0;
    EXPECT_THROW(validate(r), std::invalid_argument);
    r = WordSpaceRule{};
    r.mode = 0;
    r.lm_weight = -1.0;
    EXPECT_NO_THROW(validate(r));  // off: nothing else is read
}

TEST(WordSpace, AWordWithACallsFormKeepsTheSearchsSpacing) {
    // The owner (2026-12-02): a call reported but never found in the printed text would confuse. The call stage reads the search's
    // spacing; a word of it with a call's form (K3XY) keeps that spacing in the text shown, though the gap after it is a letter gap
    // (3 dots), which the reader alone would join: K3XYE.
    const double dot = 0.05;
    std::vector<DecodedSymbol> list;
    double t = 0.0;
    const auto add_word = [&](const std::string& w, double gap_before_dots, bool search_space) {
        for (std::size_t i = 0; i < w.size(); ++i) {
            if (!list.empty()) {
                const double gap = (i == 0 ? gap_before_dots : 3.0) * dot;
                if (i == 0 && search_space) {
                    DecodedSymbol s;
                    s.text = " ";
                    s.probability = 1.0f;
                    s.start_s = t;
                    s.end_s = t + gap;
                    list.push_back(s);
                }
                t += gap;
            }
            list.push_back(letter(std::string(1, w[i]), t, dot));
            t = list.back().end_s;
        }
    };
    for (const char* w : {"TEST", "DE", "W1AW", "W1AW", "TU", "5NN", "TEST", "DE"}) add_word(w, 7.0, true);
    add_word("K3XY", 7.0, true);
    add_word("E", 3.0, true);  // the search read a space here; the gap is a letter gap
    for (const char* w : {"TU", "73", "QRZ"}) add_word(w, 7.0, true);
    const auto has_word = [](const std::string& text, const std::string& w) {
        return (" " + text + " ").find(" " + w + " ") != std::string::npos;
    };
    WordSpaceRule off;
    off.call_guard = 0;
    WordSpaceReader without(off, CharLm::compiled());
    without.update(list, 0);
    EXPECT_FALSE(has_word(text_of(without.out()), "K3XY")) << text_of(without.out());  // the guard is what keeps it
    WordSpaceRule on;
    on.call_guard = 1;
    WordSpaceReader with(on, CharLm::compiled());
    with.update(list, 0);
    EXPECT_TRUE(has_word(text_of(with.out()), "K3XY")) << text_of(with.out());
    EXPECT_TRUE(has_word(text_of(with.out()), "W1AW")) << text_of(with.out());
}
