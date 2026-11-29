#include "kz4ap/callsign.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::callsign;

namespace {

bool is_call(const std::string& word) { return parse_call(word).has_value(); }

// A list of symbols for a text at 0.1 s a character, from t_s on; a space is a word space; <XX> is one symbol, a prosign, and
// {XX} is one symbol whose text is XX ({BK}: the decoder's BK, its letters run together, -...-.-). probability: every symbol's (1
// is what a decoder that keeps no margins says).
std::vector<DecodedSymbol> symbols(const std::string& text, double t_s = 0.0, float probability = 1.0f) {
    std::vector<DecodedSymbol> out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        std::string s(1, text[i]);
        if (text[i] == '<') {
            const std::size_t close = text.find('>', i);
            s = text.substr(i, close - i + 1);
            i = close;
        } else if (text[i] == '{') {
            const std::size_t close = text.find('}', i);
            s = text.substr(i + 1, close - i - 1);
            i = close;
        }
        out.push_back({s, probability, t_s, t_s + 0.1});
        t_s += 0.1;
    }
    return out;
}

std::vector<CallReading> readings(const std::string& text) {
    const std::vector<DecodedSymbol> s = symbols(text);
    const std::vector<Word> w = words_of(s);
    return read_calls(w, 0, w.size());
}

bool has(const std::vector<CallReading>& r, const std::string& base, Role role) {
    return std::any_of(r.begin(), r.end(), [&](const CallReading& x) { return x.base == base && x.role == role; });
}
bool has_base(const std::vector<CallReading>& r, const std::string& base) {
    return std::any_of(r.begin(), r.end(), [&](const CallReading& x) { return x.base == base; });
}

// The stage on tracks whose text is given whole, with a clock that runs past the settling.
class Stage {
public:
    explicit Stage(CallSearchConfig config = {}, std::shared_ptr<const KnownCalls> known = nullptr) : search(config, std::move(known)) {}
    void born(std::uint32_t id, double freq_hz) {
        TrackEvent e{};
        e.kind = TrackEvent::Kind::Born;
        e.track.id = id;
        e.track.freq_hz = freq_hz;
        search.apply(e);
    }
    void text(std::uint32_t id, double freq_hz, const std::string& t, double t_s, float probability = 1.0f) {
        DecodedTextEvent e{};
        e.track_id = id;
        e.freq_hz = freq_hz;
        e.chars = symbols(t, t_s, probability);
        search.apply(e);
    }
    void symbols_text(std::uint32_t id, double freq_hz, std::vector<DecodedSymbol> chars) {
        DecodedTextEvent e{};
        e.track_id = id;
        e.freq_hz = freq_hz;
        e.chars = std::move(chars);
        search.apply(e);
    }
    void died(std::uint32_t id) {
        TrackEvent e{};
        e.kind = TrackEvent::Kind::Died;
        e.track.id = id;
        search.apply(e);
    }
    const CallRow* row(const std::string& base) const {
        for (const CallRow& r : search.calls())
            if (r.base == base) return &r;
        return nullptr;
    }
    CallSearch search;
};

}  // namespace

TEST(CallGrammar, RegularCalls) {
    for (const char* call : {"K1ABC", "W1AW", "N5JJ", "WA0QZK", "KX9F", "IK0HBN", "S58W", "E51MWA", "ZL1TM", "9A1A", "3Y0J", "3DA0RU", "2E0ABC", "A61AA", "VK9XX",
                             "T88AA", "W1A", "K1N", "G3Z", "UA2MA", "JA3S", "DJ5NN", "1A0KM", "S01WS", "HB9CV", "PY2A", "V31XX", "4U1UN"})
        EXPECT_TRUE(is_call(call)) << call;
}

TEST(CallGrammar, NotCalls) {
    for (const char* word : {"CQ", "TEST", "5NN", "599", "73", "K", "DE", "QTH", "RST", "K1", "K12", "1ABC", "Q1ABC", "QRP5A", "0A1B", "A1ABC", "E81AB", "H51AB", "U1ABC", "X1ABC", "O1ABC",
                             "K1ABCDE", "IC7300", "FT8", "TS590", "K1ABC1", "YZ1AA", "DE1ABC", ""})
        EXPECT_FALSE(is_call(word)) << word;
}

TEST(CallGrammar, WordsOfCwWithACallsFormAreMarked) {
    // One or two letters glued to 5NN: calls' forms, some of them issued (K5NN, DJ5NN, W5NN), so marked for their own bar, not
    // refused.
    for (const char* word : {"R5NN", "UR5NN", "TU5NN", "K5NN", "N5NN", "DJ5NN", "FN5NN", "NN5NN", "W5NN", "E5NN"}) {
        const auto p = parse_call(word);
        ASSERT_TRUE(p.has_value()) << word;
        EXPECT_TRUE(p->cw_word) << word;
        EXPECT_TRUE(is_cw_word(word)) << word;
    }
    // The 5NN form only. A longer suffix, another digit or three letters before it are calls; and since the owner's ruling
    // (2026-11-22, the review of calls-form-3) so are the rigs', antennas' and loggers' names once listed (G5RV, N1MM, K9AY).
    for (const char* call : {"DJ5NNA", "DJ5NA", "K5NA", "W5NNX", "KC5NNA", "K1ABC", "G5RV", "K3S", "N1MM", "K9AY", "K1EL", "W2DU",
                             "W8JK", "W3DZZ", "HF6V", "TH7DX", "FT8DX"}) {
        const auto p = parse_call(call);
        ASSERT_TRUE(p.has_value()) << call;
        EXPECT_FALSE(p->cw_word) << call;
    }
    EXPECT_FALSE(is_cw_word("5NN"));
    EXPECT_FALSE(is_cw_word("ABC5NN"));
    EXPECT_FALSE(is_cw_word("K15NN"));
}

TEST(CallGrammar, APrefixsDigitCanBeTheCallsDigit) {
    // A letter and a digit outside the whole-letter series, then letters only: the prefix's digit is the call's (MASTER.SCP holds
    // C6AGU, E7DX, J6M, P3X, D4C, T8TT, V3A, Z3A; the RBN spots C8K, E6DX, T2DE, A6BB). Four letters are unusual, as after any digit.
    for (const char* call : {"C6AGU", "E7DX", "J6M", "P3X", "D4C", "T8TT", "V3A", "Z3A", "A2NEW", "E2QRP", "S0S", "C8K", "E6DX", "T2DE",
                             "A6BB", "E7DXAB"}) {
        const auto p = parse_call(call);
        ASSERT_TRUE(p.has_value()) << call;
        EXPECT_TRUE(p->prefix_digit) << call;
        EXPECT_FALSE(p->special) << call;
        EXPECT_EQ(p->unusual, std::string_view(call).size() == 6) << call;
        EXPECT_EQ(p->base, call);
    }
    // A digit after the prefix, a whole-letter series or a digit-letter prefix: as before, no mark.
    for (const char* call : {"E73A", "V31XX", "T88AA", "C6AGU1A", "3B8CF", "9H1A", "K4A", "G3Z", "S58W", "A61AA"}) {
        const auto p = parse_call(call);
        if (std::string_view(call) == "C6AGU1A") {
            EXPECT_FALSE(p.has_value());
            continue;
        }
        ASSERT_TRUE(p.has_value()) << call;
        EXPECT_FALSE(p->prefix_digit) << call;
    }
    // Unallocated pairs, a digit-letter prefix with no digit after it, five letters: no call.
    for (const char* word : {"O8FN", "U1BD", "H5AB", "E8AB", "9HABC", "3BABC", "E7ABCDE", "C6"})
        EXPECT_FALSE(is_call(word)) << word;
}

TEST(CallGrammar, EitherSideOfASlashCanBeTheBaseCall) {
    // A prefix with a call's form (VP2V, VK9X) before the call: the call is the base (callsign.cpp's parse_form once took the
    // left side whenever it parsed, and then refused VP2V/K1ABC).
    EXPECT_EQ(parse_call("VP2V/K1ABC")->base, "K1ABC");
    EXPECT_EQ(parse_call("VP2V/K1ABC")->full, "VP2V/K1ABC");
    EXPECT_EQ(parse_call("VP2E/DL1ABC")->base, "DL1ABC");
    EXPECT_EQ(parse_call("K1ABC/VP2V")->base, "K1ABC");
    // Both sides can be the base: the one that is not a location form (two characters, a digit, one letter, not a US series),
    // when exactly one is; else the left, as before (a 1x1 signed with its operator's call, N4A/K4SV, is N4A).
    for (const auto& [word, base, other] : std::vector<std::tuple<std::string, std::string, std::string>>{
             {"W1AW/VP2V", "W1AW", "VP2V"}, {"VP2V/W1AW", "W1AW", "VP2V"}, {"VK9X/W1AW", "W1AW", "VK9X"}, {"W1AW/VK9X", "W1AW", "VK9X"},
             {"K1AB/VP2E", "K1AB", "VP2E"}, {"W1AW/3D2R", "W1AW", "3D2R"}, {"CE0Y/K1A", "K1A", "CE0Y"}, {"K1A/W1AW", "K1A", "W1AW"},
             {"N4A/K4SV", "N4A", "K4SV"}, {"KH6A/W1AW", "KH6A", "W1AW"}, {"VP2V/VK9X", "VP2V", "VK9X"},
             {"DL1A/W1AW", "W1AW", "DL1A"}}) {  // the last a limitation: a call of the location form is taken for one
        const auto p = parse_call(word);
        ASSERT_TRUE(p.has_value()) << word;
        EXPECT_EQ(p->base, base) << word;
        EXPECT_EQ(p->other_base, other) << word;
    }
    EXPECT_TRUE(parse_call("VP2V/K1ABC")->other_base.empty());
    // As before.
    for (const auto& [word, base] : std::vector<std::pair<std::string, std::string>>{
             {"DL/K1ABC", "K1ABC"}, {"K1ABC/P", "K1ABC"}, {"K1ABC/4", "K1ABC"}, {"W1/DL1ABC", "DL1ABC"}, {"VE3/K1ABC", "K1ABC"},
             {"KH6/K1ABC", "K1ABC"}, {"K1ABC/KH6", "K1ABC"}, {"DL1ABC/P", "DL1ABC"}, {"K1ABC/MM", "K1ABC"}, {"K1ABC/QRP", "K1ABC"},
             {"4U1ITU/HB9", "4U1ITU"}}) {
        const auto p = parse_call(word);
        ASSERT_TRUE(p.has_value()) << word;
        EXPECT_EQ(p->base, base) << word;
    }
    EXPECT_FALSE(is_call("K1ABC/VE3XYZ"));  // two calls: neither side is a prefix
    EXPECT_FALSE(is_call("VP2V/K1ABC/P"));
    EXPECT_FALSE(is_call("VP2V/K9STPL"));
}

TEST(CallSearch, ACallOnBothSidesOfASlashIsTheListedOne) {
    // N4A/K4SV: N4A by the grammar; with K4SV listed and N4A not, K4SV; with both or neither listed, N4A.
    const auto run = [](std::vector<std::string> listed) {
        std::shared_ptr<KnownCalls> known;
        if (!listed.empty()) {
            known = std::make_shared<KnownCalls>();
            for (const std::string& c : listed) known->add(c);
        }
        Stage s(CallSearchConfig{}, known);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "CQ DE N4A/K4SV N4A/K4SV K ", 0.0);
        s.search.advance(30.0);
        std::vector<std::string> out;
        for (const CallRow& r : s.search.calls()) out.push_back(r.base);
        return out;
    };
    EXPECT_EQ(run({}), std::vector<std::string>{"N4A"});
    EXPECT_EQ(run({"K4SV"}), std::vector<std::string>{"K4SV"});
    EXPECT_EQ(run({"N4A"}), std::vector<std::string>{"N4A"});
    EXPECT_EQ(run({"N4A", "K4SV"}), std::vector<std::string>{"N4A"});
    EXPECT_EQ(run({"W1AW"}), std::vector<std::string>{"N4A"});
}

TEST(CallGrammar, SpecialFormsAreMarked) {
    const auto p = parse_call("TM100TF");
    ASSERT_TRUE(p.has_value());
    EXPECT_TRUE(p->special);
    EXPECT_FALSE(parse_call("K1ABC")->special);
}

TEST(CallGrammar, Portable) {
    EXPECT_EQ(parse_call("K1ABC/P")->base, "K1ABC");
    EXPECT_EQ(parse_call("K1ABC/MM")->base, "K1ABC");
    EXPECT_EQ(parse_call("K1ABC/QRP")->base, "K1ABC");
    EXPECT_EQ(parse_call("K1ABC/4")->base, "K1ABC");
    EXPECT_EQ(parse_call("DL/K1ABC")->base, "K1ABC");
    EXPECT_EQ(parse_call("K1ABC/VE3")->base, "K1ABC");
    EXPECT_EQ(parse_call("K1ABC/P")->full, "K1ABC/P");
    EXPECT_FALSE(is_call("K1ABC/"));
    EXPECT_FALSE(is_call("/P"));
    EXPECT_FALSE(is_call("K1ABC/P/M"));
}

TEST(CallGrammar, ThreeCharactersBeforeTheDigitOnlyInAHalfSeries) {
    // RR 19.68.1: three characters before the digit only where Appendix 42 splits the first two between nations (3DA-3DM
    // Eswatini, 3DN-3DZ Fiji), and then three characters at most after it; and Guinea's 3XY, which its DXpeditions sign. Signal
    // reports run together (5NN5NN) and a short word repeated (5RE5RE) had a call's form as 5NN or 5RE, 5, then letters.
    for (const char* word : {"5NN5NN", "5NN5NNK", "5NN5NNCT", "5NN5NNNJ", "5RE5RE", "8RN8RN", "4XZ4XZ", "3XA1D", "3DA0ABCD", "3XY1ABCD"})
        EXPECT_FALSE(is_call(word)) << word;
    for (const char* call : {"3DA0RU", "3DA0GY", "3D2AB", "3D2ABC", "3XY1D", "3XY7C", "3X2ZS", "5N7M", "5N0OCH", "5N2AB", "5N5N", "9A1A",
                             "4U1ITU", "3B8CF", "6Y5WJ"})
        EXPECT_TRUE(is_call(call)) << call;
}

TEST(CallGrammar, TheUnitedStatesSeriesHaveTheFccsForms) {
    // K, N, W and AA to AL: one to three letters after the digit; AA to AL and NA to NZ two at most (the FEMA stations AF#EMA and
    // NF#EMA excepted); a 1x1 is a special-event call, never ending in X.
    for (const char* word : {"K9STPL", "AB9CAEE", "AB9CAE", "W0RAUW", "KE4COHK", "NA1ABC", "AL7ABC", "K1X", "W7X", "WA1ABCD"})
        EXPECT_FALSE(is_call(word)) << word;
    for (const char* call : {"K1ABC", "W1AW", "N2ASD", "KP4AA", "KP4ABC", "NP4A", "WP4ABC", "KH6ABC", "AH6AB", "NH6A", "KL7ABC",
                             "AL7AB", "WL7A", "KH0AA", "KG4AB", "AA1A", "KA1A", "NA1A", "WA1A", "AB9CA", "NN5NN", "AF1EMA", "NF0EMA",
                             "K1A", "W7Q", "N5V", "K4U", "W0Z", "WA0QZK", "KC4AAA"})
        EXPECT_TRUE(is_call(call)) << call;
    // Elsewhere four letters stay a call's form (RR 19.68), marked unusual; a US call's special form (W100AW) is as before.
    for (const char* call : {"VK3FABC", "8N3ACAF", "EE4EEEE", "TE7TTTD", "GA5NNON", "OM3MSTR"}) {
        const auto p = parse_call(call);
        ASSERT_TRUE(p.has_value()) << call;
        EXPECT_TRUE(p->unusual) << call;
        EXPECT_FALSE(p->special) << call;
    }
    EXPECT_FALSE(parse_call("K1ABC")->unusual);
    EXPECT_FALSE(parse_call("SH5SHI")->unusual);  // a call's form: SH is Sweden's (SH9YOTA), and only the tiny rule reads it (A.12)
    const auto w100aw = parse_call("W100AW");
    ASSERT_TRUE(w100aw.has_value());
    EXPECT_TRUE(w100aw->special);
    EXPECT_FALSE(w100aw->unusual);
    // Portable forms keep the base call's rules.
    EXPECT_EQ(parse_call("DL/K1ABC")->base, "K1ABC");
    EXPECT_EQ(parse_call("K1ABC/P")->base, "K1ABC");
    EXPECT_EQ(parse_call("W1/DL1ABC")->base, "DL1ABC");
    EXPECT_EQ(parse_call("KH6/K1ABC")->base, "K1ABC");
    EXPECT_FALSE(is_call("DL/K9STPL"));
    EXPECT_FALSE(is_call("K9STPL/P"));
}

TEST(CallGrammar, EditDistance) {
    EXPECT_EQ(edit_distance("IK0HBN", "IK0HBN", 2), 0);
    EXPECT_EQ(edit_distance("IK0HBN", "IK0HBT", 2), 1);
    EXPECT_EQ(edit_distance("IK0HBN", "K0HBN", 2), 1);
    EXPECT_EQ(edit_distance("KB4EGG", "KB4PG", 2), 2);
    EXPECT_EQ(edit_distance("K1ABC", "W9XYZ", 2), 3);  // limit + 1: it stopped counting
}

TEST(Words, SpacesProsignsAndPunctuation) {
    const auto s = symbols("CQ DE K1ABC<BT>R,TU");
    const auto w = words_of(s);
    ASSERT_EQ(w.size(), 6u);
    EXPECT_EQ(w[2].text, "K1ABC");
    EXPECT_EQ(w[3].text, "<BT>");
    EXPECT_EQ(w[4].text, "R");
    EXPECT_EQ(w[5].text, "TU");
    EXPECT_DOUBLE_EQ(w[0].start_s, 0.0);
    EXPECT_NEAR(w[0].end_s, 0.2, 1e-9);
}

TEST(Readings, RolesFromTheWordsAround) {
    EXPECT_TRUE(has(readings("CQ CQ DE K1ABC K1ABC K"), "K1ABC", Role::Sender));
    EXPECT_TRUE(has(readings("CQ TEST K1ABC"), "K1ABC", Role::Sender));
    EXPECT_TRUE(has(readings("TU W5L TEST"), "W5L", Role::Sender));
    const auto qso = readings("W2XYZ DE K1ABC GM");
    EXPECT_TRUE(has(qso, "W2XYZ", Role::Named));
    EXPECT_TRUE(has(qso, "K1ABC", Role::Sender));
    EXPECT_TRUE(has(readings("K1ABC 5NN 14"), "K1ABC", Role::Named));
    EXPECT_TRUE(has(readings("E K1ABC T"), "K1ABC", Role::Unknown));
}

TEST(Readings, RolesSkipStrayLetters) { EXPECT_TRUE(has(readings("DE E K1ABC"), "K1ABC", Role::Sender)); }

TEST(Readings, GluedWords) {
    EXPECT_TRUE(has(readings("DEK1ABC"), "K1ABC", Role::Sender));
    const auto qso = readings("N5JJDEWA0QZK");
    EXPECT_TRUE(has(qso, "N5JJ", Role::Named));
    EXPECT_TRUE(has(qso, "WA0QZK", Role::Sender));
    EXPECT_TRUE(has_base(readings("WA0QZKWA0QZK"), "WA0QZK"));
    EXPECT_TRUE(has(readings("N5JJDEWA0QZKWA0QZKK ER I E"), "WA0QZK", Role::Sender));
    EXPECT_TRUE(has_base(readings("K1ABC5NN"), "K1ABC"));
    const auto cq = readings("N3XUCQ TEST");
    EXPECT_TRUE(has_base(cq, "N3XU"));
    EXPECT_FALSE(has_base(cq, "N3XUCQ"));
}

TEST(Readings, ACallEndingInDeStaysWholeUnlessACallFollows) {
    EXPECT_TRUE(has_base(readings("CQ K7IDE K7IDE"), "K7IDE"));
    EXPECT_FALSE(has_base(readings("CQ K7IDE K7IDE"), "K7I"));
    EXPECT_TRUE(has_base(readings("K7IDE W2XY"), "K7I"));
}

TEST(Readings, StrayLetters) {
    EXPECT_TRUE(has_base(readings("EIK0HBN"), "IK0HBN"));
    const auto both = readings("EK0HBN");  // both sides of the question
    EXPECT_TRUE(has_base(both, "EK0HBN"));
    EXPECT_TRUE(has_base(both, "K0HBN"));
    EXPECT_TRUE(has_base(readings("N5JJK"), "N5JJ"));
}

TEST(Readings, ShortWordsJoined) {
    const auto r = readings("DE K X 9 F K");
    EXPECT_TRUE(has(r, "KX9F", Role::Sender));
    EXPECT_TRUE(has_base(readings("N 5 JJ"), "N5JJ"));
    EXPECT_TRUE(has_base(readings("WA 0 QZK"), "WA0QZK"));
    EXPECT_TRUE(has_base(readings("S 58W"), "S58W"));
    for (const CallReading& x : readings("WA 0 QZK"))
        if (x.base == "WA0QZK") EXPECT_EQ(x.reading, Reading::Joined);
}

TEST(Readings, TinyPiecesAreReadOnlyAsAWholeWord) {
    EXPECT_TRUE(only_tiny_pieces("I5E"));
    EXPECT_FALSE(only_tiny_pieces("K1ABC"));
    EXPECT_TRUE(has_base(readings("CQ N5AU K"), "N5AU"));
    EXPECT_FALSE(has_base(readings("I 5 E H E"), "I5EHE"));  // joined
    EXPECT_FALSE(has_base(readings("EE5E"), "E5E"));         // stripped
    EXPECT_FALSE(has_base(readings("DEN5AU"), "N5AU"));      // glued
}

TEST(KnownCallList, ReadsScpFormat) {
    std::istringstream in("# a comment\n; another\n\nk1abc\nW2XY  anything\nK1ABC/P\nnot-a-call\n");
    const KnownCalls known = KnownCalls::read(in);
    EXPECT_TRUE(known.contains("K1ABC"));
    EXPECT_TRUE(known.contains("W2XY"));
    EXPECT_FALSE(known.contains("N5JJ"));
    EXPECT_EQ(known.size(), 3u);
    EXPECT_THROW(KnownCalls::read_file("no such file.scp"), std::runtime_error);
    // MASTER.SCP's header, as on 2026-11-18: the directive and the comments are not calls.
    std::istringstream scp("!!Order,1,1\n#\n# Super Check Partial\n# Release 2026.11.18\nK1ABC\nW2XY\n");
    EXPECT_EQ(KnownCalls::read(scp).size(), 2u);
}

TEST(KnownCallList, RefusesABinaryFileAndOneWithNoCall) {
    // Review 10: MASTER.DTA given as the list matched nothing, and with named_listed_only refused every call named once, silently.
    std::istringstream binary(std::string("h\x15\0\0K1ABC\0W2XY\0", 16));
    EXPECT_THROW(KnownCalls::read(binary), std::runtime_error);
    std::istringstream no_call("# only comments\nhello world\n12345\n");
    EXPECT_THROW(KnownCalls::read(no_call), std::runtime_error);
    std::istringstream empty("");
    EXPECT_THROW(KnownCalls::read(empty), std::runtime_error);
    std::istringstream one("not-a-call\nK1ABC\n");
    EXPECT_EQ(KnownCalls::read(one).size(), 2u);  // a list with one call reads, the junk line counted as it was before
}

TEST(CallSearch, OnceIsNotEnoughTwiceFramedIs) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "CQ DE K1ABC ", 0.0);
    s.search.advance(30.0);
    EXPECT_TRUE(s.search.calls().empty());
    s.text(1, 1000.0, "CQ DE K1ABC ", 40.0);
    s.search.advance(70.0);
    const CallRow* r = s.row("K1ABC");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->count, 2u);
    EXPECT_TRUE(r->framed);
    EXPECT_TRUE(r->heard);
    EXPECT_DOUBLE_EQ(r->freq_hz, 1000.0);
    EXPECT_EQ(s.search.calls().size(), 1u);  // reported once
    s.text(1, 1000.0, "DE K1ABC ", 80.0);
    s.search.advance(110.0);
    EXPECT_EQ(s.search.calls().size(), 1u);
    EXPECT_EQ(s.row("K1ABC")->count, 3u);
}

TEST(CallSearch, BareNeedsTwoAndAFarPlaceAddsOnlyWhenPooled) {
    // pool_places: one call is one station; read once at 1 kHz and once at 9 kHz, it has two independent readings. Off (call-1 to rob-1),
    // points add only within same_place_hz.
    const auto run = [](double pool) {
        CallSearchConfig config;
        config.pool_places = pool;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 9000.0);
        s->text(1, 1000.0, "E K1ABC T ", 0.0);
        s->search.advance(40.0);
        EXPECT_EQ(s->row("K1ABC"), nullptr);
        s->text(2, 9000.0, "E K1ABC T ", 80.0);
        s->search.advance(120.0);
        return s;
    };
    EXPECT_NE(run(1.0)->row("K1ABC"), nullptr);
    const auto local = run(0.0);
    EXPECT_EQ(local->row("K1ABC"), nullptr);
    local->text(1, 1000.0, "E K1ABC T ", 130.0);
    local->search.advance(170.0);
    EXPECT_NE(local->row("K1ABC"), nullptr);
}

TEST(CallSearch, PooledReadingsOfOneTransmissionCountOnce) {
    // Two tracks 2 kHz apart reading the same moment (a strong station's copy) are one transmission, wherever they lie.
    Stage s;
    s.born(1, 1000.0);
    s.born(2, 3000.0);
    s.text(1, 1000.0, "E K1ABC T ", 0.0);
    s.text(2, 3000.0, "E K1ABC T ", 0.05);
    s.search.advance(40.0);
    EXPECT_EQ(s.row("K1ABC"), nullptr);
}

TEST(CallSearch, OneTransmissionIsOneGroupOfOverlapsWhateverTheTrackOrder) {
    // Review 15: readings at three far places at [0.2, 0.7], [0.6, 1.1] and [1.0, 1.5] s are one chain of overlaps, so one transmission;
    // compared only with each group's first member, the first and last fell into different groups for one order of the tracks.
    const double times[3] = {0.2, 0.6, 1.0};
    const int orders[2][3] = {{0, 1, 2}, {1, 0, 2}};
    for (const auto& order : orders) {
        Stage s;
        for (int k = 0; k < 3; ++k) s.born(static_cast<std::uint32_t>(k + 1), 1000.0 + 4000.0 * k);
        for (int k = 0; k < 3; ++k) s.text(static_cast<std::uint32_t>(k + 1), 1000.0 + 4000.0 * k, "K1ABC ", times[order[k]]);
        s.search.advance(40.0);
        EXPECT_EQ(s.row("K1ABC"), nullptr) << "order " << order[0] << order[1] << order[2];
        s.text(1, 1000.0, "K1ABC ", 50.0);  // a second transmission
        s.search.advance(80.0);
        EXPECT_NE(s.row("K1ABC"), nullptr) << "order " << order[0] << order[1] << order[2];
    }
}

TEST(CallSearch, APooledRowDoesNotComeAndGo) {
    // Review 15: W9XYZ read three times at 1350 Hz; W9XYY once at 1250 Hz, where W9XYZ holds it, and once at 1000 Hz. Its local points at
    // 1000 Hz (2, the held reading within 300 Hz among them) reported it, its pooled points (1) withdrew it at W9XYZ's next reading, and
    // its next reading at 1000 Hz listed it again. Reported on the pooled points, it waits for a second free reading and then stays.
    Stage s;
    s.born(1, 1350.0);
    s.born(2, 1250.0);
    s.born(3, 1000.0);
    s.text(1, 1350.0, "E W9XYZ T E W9XYZ T E W9XYZ T ", 0.0);
    s.text(2, 1250.0, "E W9XYY T ", 40.0);
    s.text(3, 1000.0, "E W9XYY T ", 55.0);
    s.search.advance(70.0);
    EXPECT_NE(s.row("W9XYZ"), nullptr);
    EXPECT_EQ(s.row("W9XYY"), nullptr);
    s.text(1, 1350.0, "E W9XYZ T ", 90.0);
    s.search.advance(110.0);
    EXPECT_EQ(s.row("W9XYY"), nullptr);
    s.text(3, 1000.0, "E W9XYY T ", 130.0);
    s.search.advance(150.0);
    ASSERT_NE(s.row("W9XYY"), nullptr);
    s.text(1, 1350.0, "E W9XYZ T ", 160.0);
    s.search.advance(180.0);
    EXPECT_NE(s.row("W9XYY"), nullptr);
    EXPECT_EQ(s.search.withdrawn(), 0u);
}

TEST(CallSearch, APooledReadingWhereABetterVariantHoldsItDoesNotCount) {
    // W9XYY read once at 1 kHz beside W9XYZ read three times there: that reading is W9XYZ's misreading, and with one bare reading of its
    // own at 5 kHz it does not pass. A second reading at 5 kHz passes it.
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "E W9XYZ T E W9XYZ T E W9XYZ T E W9XYY T ", 0.0);
    s.born(2, 5000.0);
    s.text(2, 5000.0, "E W9XYY T ", 30.0);
    s.search.advance(60.0);
    EXPECT_NE(s.row("W9XYZ"), nullptr);
    EXPECT_EQ(s.row("W9XYY"), nullptr);
    s.text(2, 5000.0, "E W9XYY T ", 70.0);
    s.search.advance(100.0);
    EXPECT_NE(s.row("W9XYY"), nullptr);
}

TEST(CallSearch, APooledCallBeatenAtOnePlaceStaysIfItPassesElsewhere) {
    // KC2LRC-2's N5ZC: named once on N5ZO's track (one edit away, read 25 times there), signing three times 5 kHz away. Before rob-1
    // the local defeat withdrew it, N5ZO's best being above its own; pooled, its readings away from N5ZO keep it.
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "CQ N5ZO N5ZO K CQ N5ZO N5ZO K ", 0.0);
    s.born(2, 6000.0);
    s.text(2, 6000.0, "CQ N5ZC K CQ N5ZC K ", 20.0);
    s.search.advance(50.0);
    ASSERT_NE(s.row("N5ZC"), nullptr);
    s.text(1, 1000.0, "N5ZC 5NN CQ N5ZO N5ZO K CQ N5ZO N5ZO K ", 60.0);
    s.search.advance(100.0);
    EXPECT_NE(s.row("N5ZO"), nullptr);
    EXPECT_NE(s.row("N5ZC"), nullptr);
    CallSearchConfig local;
    local.pool_places = 0.0;
    Stage old(local);
    old.born(1, 1000.0);
    old.text(1, 1000.0, "CQ N5ZO N5ZO K CQ N5ZO N5ZO K ", 0.0);
    old.born(2, 6000.0);
    old.text(2, 6000.0, "CQ N5ZC K CQ N5ZC K ", 20.0);
    old.search.advance(50.0);
    ASSERT_NE(old.row("N5ZC"), nullptr);
    old.text(1, 1000.0, "N5ZC 5NN CQ N5ZO N5ZO K CQ N5ZO N5ZO K ", 60.0);
    old.search.advance(100.0);
    EXPECT_EQ(old.row("N5ZC"), nullptr);
}

TEST(CallSearch, ACallSentTwiceWithNoSpaceIsTwoReadings) {
    // glued_pieces_timed: K9BGLK9BGL is the call twice, as K9BGL K9BGL is; at 0 the two pieces share the word's times and are one.
    const auto run = [](double timed) {
        CallSearchConfig config;
        config.glued_pieces_timed = timed;
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "CQCQTESTDEK9BGLK9BGLK ", 0.0);
        s.search.advance(40.0);
        return s.row("K9BGL") != nullptr;
    };
    EXPECT_TRUE(run(1.0));
    EXPECT_FALSE(run(0.0));
}

TEST(CallSearch, ReadingsTooFarApartInTimeDoNotAdd) {
    CallSearchConfig config;
    config.window_s = 100.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "CQ K1ABC K ", 0.0);
    s.text(1, 1000.0, "CQ K1ABC K ", 500.0);
    s.search.advance(600.0);
    EXPECT_EQ(s.row("K1ABC"), nullptr);
}

TEST(CallSearch, TwoTracksOnOneTransmissionAreOneReading) {
    Stage s;
    s.born(1, 1000.0);
    s.born(2, 1030.0);
    s.text(1, 1000.0, "DE K1ABC ", 0.0);
    s.text(2, 1030.0, "DE K1ABC ", 0.05);
    s.search.advance(30.0);
    EXPECT_EQ(s.row("K1ABC"), nullptr);
}

TEST(CallSearch, TheBetterCopyOfOneTransmissionSetsThePlace) {
    Stage s;
    s.born(1, 1000.0);
    s.born(2, 1200.0);
    s.text(1, 1000.0, "E K1ABC T ", 0.0);  // a neighbor's track hears him bare
    s.text(2, 1200.0, "DE K1ABC ", -0.2);  // his own, at the same moment, has him signing
    s.search.finish();
    const auto all = s.search.candidates();
    ASSERT_EQ(all.size(), 1u);
    EXPECT_EQ(all[0].count, 1u);
    EXPECT_DOUBLE_EQ(all[0].freq_hz, 1200.0);
    EXPECT_TRUE(all[0].framed);
}

TEST(CallSearch, TheSameStationOnANearbyFrequencyIsOneRow) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABC ", 0.0);
    s.died(1);
    s.born(2, 1040.0);
    s.text(2, 1040.0, "DE K1ABC ", 40.0);
    s.search.advance(70.0);
    ASSERT_EQ(s.search.calls().size(), 1u);
    EXPECT_DOUBLE_EQ(s.search.calls()[0].freq_hz, 1040.0);
}

TEST(CallSearch, HeardSIsTheLatestOwnReadingAtTheRowsPlace) {
    // K1ABC signs at 1 000 Hz at 0 s and 40 s; at 80 s W2XYZ names him 2 kHz away. last_s moves to the naming, freq_hz and heard_s do
    // not: the app draws the call at 1 000 Hz by when he was last heard there.
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABC K ", 0.0);
    s.text(1, 1000.0, "DE K1ABC K ", 40.0);
    s.search.advance(70.0);
    const CallRow* row = s.row("K1ABC");
    ASSERT_NE(row, nullptr);
    const double heard_s = row->heard_s;
    EXPECT_GE(heard_s, 40.0);
    EXPECT_LT(heard_s, 80.0);
    s.born(2, 3000.0);
    s.text(2, 3000.0, "K1ABC DE W2XYZ K ", 80.0);
    s.search.advance(110.0);
    row = s.row("K1ABC");
    ASSERT_NE(row, nullptr);
    EXPECT_GE(row->last_s, 80.0);
    EXPECT_DOUBLE_EQ(row->freq_hz, 1000.0);
    EXPECT_DOUBLE_EQ(row->heard_s, heard_s);
}

TEST(CallSearch, APartnersCallIsNotGivenTheSendersTrack) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "W2XYZ DE K1ABC K ", 0.0);
    s.text(1, 1000.0, "W2XYZ DE K1ABC K ", 40.0);
    s.search.advance(70.0);
    const CallRow* named = s.row("W2XYZ");
    ASSERT_NE(named, nullptr);
    EXPECT_FALSE(named->heard);  // shown as named by another
    EXPECT_FALSE(named->framed);
    const CallRow* sender = s.row("K1ABC");
    ASSERT_NE(sender, nullptr);
    EXPECT_TRUE(sender->heard);
    // He signs at his own place, 200 Hz away: the row goes there, and stays when he is named again.
    s.born(2, 1200.0);
    s.text(2, 1200.0, "K1ABC DE W2XYZ K ", 80.0);
    s.search.advance(110.0);
    EXPECT_TRUE(s.row("W2XYZ")->heard);
    EXPECT_DOUBLE_EQ(s.row("W2XYZ")->freq_hz, 1200.0);
    s.text(1, 1000.0, "W2XYZ DE K1ABC K ", 120.0);
    s.search.advance(150.0);
    EXPECT_DOUBLE_EQ(s.row("W2XYZ")->freq_hz, 1200.0);
    EXPECT_DOUBLE_EQ(s.row("K1ABC")->freq_hz, 1000.0);
}

TEST(CallSearch, AMisreadingLosesToItsBetterRival) {
    Stage s;
    s.born(1, 1000.0);
    for (int i = 0; i < 2; ++i) s.text(1, 1000.0, "DE IK0HBT ", 10.0 * i);
    s.search.advance(40.0);
    ASSERT_NE(s.row("IK0HBT"), nullptr);  // on what is known so far
    for (int i = 0; i < 5; ++i) s.text(1, 1000.0, "DE IK0HBN ", 50.0 + 10.0 * i);
    s.search.advance(120.0);
    EXPECT_NE(s.row("IK0HBN"), nullptr);
    EXPECT_EQ(s.row("IK0HBT"), nullptr);  // taken back
    EXPECT_EQ(s.search.withdrawn(), 1u);
    EXPECT_EQ(s.search.calls().size(), 1u);
}

// The 2026-11-17 80 m recording's WK0B: reported on its signed readings, then nothing of it for over 30 min, then a rival at its place
// that would have beaten what was left of it in the window. It stays; a rival within 30 min of its readings still takes it off (above).
TEST(CallSearch, AReportedCallDoesNotLeaveWhenItsReadingsAgeOutBeforeARivalComes) {
    Stage s;
    s.born(1, 1000.0);
    for (int i = 0; i < 4; ++i) s.text(1, 1000.0, "DE WK0B ", 10.0 * i);
    s.text(1, 1000.0, "DE WK0B ", 1000.0);
    s.search.advance(1030.0);
    ASSERT_NE(s.row("WK0B"), nullptr);
    for (int i = 0; i < 3; ++i) s.text(1, 1000.0, "DE WK0V ", 2500.0 + 10.0 * i);  // one edit from it, at its place
    s.search.advance(2560.0);
    EXPECT_NE(s.row("WK0B"), nullptr);
    EXPECT_NE(s.row("WK0V"), nullptr);  // and the rival's own row: two calls far apart in time
    EXPECT_EQ(s.search.withdrawn(), 0u);
}

// A rival whose readings come within window_s (1 800 s) of the loser's last reading withdraws it; past that, it does not.
TEST(CallSearch, ARivalWithdrawsAReportedCallOnlyWithinTheWindowOfItsLastReading) {
    for (const double after : {1700.0, 1900.0}) {
        Stage s;
        s.born(1, 1000.0);
        for (int i = 0; i < 4; ++i) s.text(1, 1000.0, "DE WK0B ", 10.0 * i);
        s.search.advance(60.0);
        ASSERT_NE(s.row("WK0B"), nullptr);
        for (int i = 0; i < 6; ++i) s.text(1, 1000.0, "DE WK0V ", 30.0 + after + 10.0 * i);
        s.search.advance(30.0 + after + 100.0);
        if (after < 1800.0) {
            EXPECT_EQ(s.row("WK0B"), nullptr) << after;
            EXPECT_EQ(s.search.withdrawn(), 1u) << after;
        } else {
            EXPECT_NE(s.row("WK0B"), nullptr) << after;
            EXPECT_EQ(s.search.withdrawn(), 0u) << after;
        }
        EXPECT_NE(s.row("WK0V"), nullptr) << after;
    }
}

// The list does not depend on how often the stage is advanced: a rival that can count for a withdrawal judged at a loser's last
// reading (within window_s of it, which may be variant_s before now) is not pruned first (review of stage-aging; its scenario).
TEST(CallSearch, TheListDoesNotDependOnWhenUnreportedCallsArePruned) {
    std::istringstream list("WK0V\n");
    const auto known = std::make_shared<const KnownCalls>(KnownCalls::read(list));
    std::vector<std::vector<std::string>> lists;
    std::vector<std::size_t> withdrawn;
    for (const bool extra : {false, true}) {
        Stage s({}, known);
        s.born(1, 1000.0);
        s.born(2, 3000.0);
        s.text(1, 1000.0, "DE WK0B ", 0.0);
        s.text(1, 1000.0, "DE WK0B ", 10.0);
        s.text(1, 1000.0, "WK0V ", 500.0);  // listed, once, bare: not reported, but it beats WK0B at 1 000 Hz
        s.text(2, 3000.0, "DE WK0B ", 1000.0);
        if (extra) s.search.advance(2400.0);
        s.text(2, 3000.0, "DE WK0X ", 2450.0);
        s.text(2, 3000.0, "DE WK0X ", 2460.0);
        s.search.advance(2500.0);
        std::vector<std::string> calls;
        for (const CallRow& r : s.search.calls()) calls.push_back(r.base);
        std::sort(calls.begin(), calls.end());
        lists.push_back(calls);
        withdrawn.push_back(s.search.withdrawn());
    }
    EXPECT_EQ(lists[0], lists[1]);
    EXPECT_EQ(withdrawn[0], withdrawn[1]);
}

TEST(CallSearch, TwoNearCallsFarApartAreTwoStations) {
    Stage s;
    s.born(1, 1000.0);
    s.born(2, 1500.0);
    for (int i = 0; i < 3; ++i) s.text(1, 1000.0, "DE ZL3V ", 10.0 * i);
    for (int i = 0; i < 6; ++i) s.text(2, 1500.0, "DE ZL3YV ", 40.0 + 10.0 * i);
    s.search.advance(130.0);
    EXPECT_NE(s.row("ZL3V"), nullptr);
    EXPECT_NE(s.row("ZL3YV"), nullptr);
}

// Words with a call's form in conversation (G5RV, K3S, N1MM) are calls of their own shapes since the owner's ruling (2026-11-22:
// "No on keeping the list of calls for now"): read twice, G5RV and N1MM (1x2 calls' shapes) are reported at the bar of any
// call, K3S (a 1x1) at three readings: the ruling's cost, with the setting of the 5NN words (cw_word_form) whatever it is. With
// the cheap bar (cheap_bare_nats 16, a variant) N1MM (13.26 nats as noise text, unframed) needs three readings too, G5RV (16.04)
// not. The report glued to a keyword (TU5NN) is never reported without a signed reading, and from a list only (1) never.
TEST(CallSearch, CommonWordsAreNoCalls) {
    const auto rows = [](double form, int times, double evidence = 1.0, double cheap = 0.0) {
        CallSearchConfig config;
        config.cw_word_form = form;
        config.cw_word_evidence = evidence;
        config.cheap_bare_nats = cheap;
        Stage s(config);
        s.born(1, 1000.0);
        for (int i = 0; i < times; ++i) s.text(1, 1000.0, "UR 5NN ANT G5RV RIG K3S LOG N1MM TU5NN ", 10.0 * i);
        s.search.advance(10.0 * times + 40.0);
        std::vector<std::string> out;
        for (const CallRow& r : s.search.calls()) out.push_back(r.base);
        std::sort(out.begin(), out.end());
        return out;
    };
    for (const double form : {1.0, 2.0}) {
        for (const double evidence : {1.0, 0.0}) {
            EXPECT_TRUE(rows(form, 1, evidence).empty()) << form << evidence;
            EXPECT_EQ(rows(form, 2, evidence), (std::vector<std::string>{"G5RV", "N1MM"})) << form << evidence;
            EXPECT_EQ(rows(form, 3, evidence), (std::vector<std::string>{"G5RV", "K3S", "N1MM"})) << form << evidence;
            EXPECT_EQ(rows(form, 8, evidence), (std::vector<std::string>{"G5RV", "K3S", "N1MM"})) << form << evidence;
            EXPECT_EQ(rows(form, 2, evidence, 16.0), (std::vector<std::string>{"G5RV"})) << form << evidence;
            EXPECT_EQ(rows(form, 3, evidence, 16.0), (std::vector<std::string>{"G5RV", "K3S", "N1MM"})) << form << evidence;
        }
    }
}

TEST(CallSearch, ACorrectionIsReadAsItStands) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABD ", 0.0);
    DecodedTextEvent fix{};
    fix.track_id = 1;
    fix.freq_hz = 1000.0;
    TextCorrection k;
    k.from_index = 3;
    k.chars = symbols("K1ABC ", 0.3);
    fix.corrections.push_back(k);
    s.search.apply(fix);
    s.text(1, 1000.0, "DE K1ABC ", 40.0);
    s.search.advance(70.0);
    ASSERT_NE(s.row("K1ABC"), nullptr);
    EXPECT_EQ(s.row("K1ABC")->count, 2u);
    bool any_abd = false;
    for (const CallRow& r : s.search.candidates()) any_abd = any_abd || r.base == "K1ABD";
    EXPECT_FALSE(any_abd);
}

// A correction reaching back past what has been read, as when the decoder's other stream takes over.
DecodedTextEvent correction(std::uint32_t id, double freq_hz, std::size_t from_index, const std::string& text, double t_s) {
    DecodedTextEvent fix{};
    fix.track_id = id;
    fix.freq_hz = freq_hz;
    TextCorrection k;
    k.from_index = from_index;
    k.chars = symbols(text, t_s);
    fix.corrections.push_back(k);
    return fix;
}

TEST(CallSearch, ACorrectionOfTextAlreadyReadIsReadAgain) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "OL1TM OL1TM TU ", 100.0);
    s.search.advance(130.0);
    ASSERT_NE(s.row("OL1TM"), nullptr);
    // 50 s after it was read: the same word, one letter different, and the same time.
    s.search.apply(correction(1, 1000.0, 0, "ZL1TM ZL1TM TU ", 100.0));
    s.search.advance(180.0);
    EXPECT_NE(s.row("ZL1TM"), nullptr);
    EXPECT_EQ(s.row("OL1TM"), nullptr);
    EXPECT_EQ(s.search.withdrawn(), 1u);
}

TEST(CallSearch, WhatTheOldTextGaveStaysUnlessANearCallTookItsPlace) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABC K1ABC TU ", 100.0);
    s.search.advance(130.0);
    ASSERT_NE(s.row("K1ABC"), nullptr);
    s.search.apply(correction(1, 1000.0, 0, "DE KXTO T TU ", 100.0));
    s.search.advance(180.0);
    EXPECT_NE(s.row("K1ABC"), nullptr);
}

TEST(CallSearch, ACorrectionThatChangesNothingCountsNothing) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABC ", 100.0);
    s.search.advance(130.0);
    s.search.apply(correction(1, 1000.0, 0, "DE K1ABC ", 100.0));
    s.search.advance(180.0);
    s.search.finish();
    EXPECT_EQ(s.row("K1ABC"), nullptr);  // one reading, however often it is read
    for (const CallRow& r : s.search.candidates()) {
        if (r.base == "K1ABC") EXPECT_EQ(r.count, 1u);
    }
}

TEST(CallSearch, ACorrectionInTheLastWordReadReadsTheWholeWord) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABD ", 100.0);
    s.search.advance(130.0);
    s.search.apply(correction(1, 1000.0, 7, "C ", 100.7));
    s.search.advance(140.0);
    bool found = false;
    for (const CallRow& r : s.search.candidates()) found = found || r.base == "K1ABC";
    EXPECT_TRUE(found);
}

TEST(CallSearch, TextOlderThanTheHistoryIsNotReadAgain) {
    CallSearchConfig c;
    c.history_s = 20.0;
    Stage s(c);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "K1ABD K1ABD ", 100.0);
    for (double t = 110.0; t <= 500.0; t += 10.0) {
        s.text(1, 1000.0, "ABCD ABCD ABCD ", t);
        s.search.advance(t + 15.0);
    }
    s.search.apply(correction(1, 1000.0, 0, "K2XYZ K2XYZ ", 100.0));
    s.search.advance(520.0);
    EXPECT_EQ(s.row("K2XYZ"), nullptr);
}

TEST(CallSearch, TheReReadCanBeTurnedOff) {
    CallSearchConfig c;
    c.reread_corrected = 0.0;
    Stage s(c);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "OL1TM OL1TM TU ", 100.0);
    s.search.advance(130.0);
    s.search.apply(correction(1, 1000.0, 0, "ZL1TM ZL1TM TU ", 100.0));
    s.search.advance(180.0);
    EXPECT_NE(s.row("OL1TM"), nullptr);
    EXPECT_EQ(s.row("ZL1TM"), nullptr);
}

TEST(CallSearch, AFirstReadingFoundLaterMovesTheFirstTimeBack) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABD ", 100.0);
    s.text(1, 1000.0, "DE K1ABC ", 200.0);
    s.search.advance(230.0);
    s.search.apply(correction(1, 1000.0, 0, "DE K1ABC ", 100.0));
    s.search.finish();
    bool found = false;
    for (const CallRow& r : s.search.candidates()) {
        if (r.base == "K1ABC") {
            found = true;
            EXPECT_NEAR(r.first_s, 100.3, 1e-6);
        }
    }
    EXPECT_TRUE(found);
}

TEST(CallSearch, HowOftenTheClockIsGivenDoesNotChangeWhatIsRead) {
    const auto list = [](double step_s) {
        Stage s;
        s.born(1, 1000.0);
        s.text(1, 1000.0, "DE K1ABC K ", 100.0);
        s.text(1, 1000.0, "DE K1ABC K ", 120.0);
        std::vector<double> first;
        for (double t = 100.0; t < 140.0; t += step_s) {
            s.search.advance(t);
            if (!s.search.calls().empty() && first.empty()) first.push_back(std::floor(t));
        }
        return first;
    };
    EXPECT_EQ(list(0.5), list(0.0213));
}

TEST(CallSearch, TheTextIsReadOnlyOnceItHasSettled) {
    CallSearchConfig config;
    config.settle_s = 10.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABC ", 0.0);
    s.text(1, 1000.0, "DE K1ABC ", 5.0);
    s.search.advance(9.0);
    EXPECT_TRUE(s.search.candidates().empty());
    s.search.advance(20.0);
    EXPECT_FALSE(s.search.calls().empty());
}

TEST(CallSearch, ATrackThatEndsIsReadAtOnceAndFinishReadsTheRest) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABC DE K1ABC ", 0.0);
    s.died(1);
    EXPECT_NE(s.row("K1ABC"), nullptr);
    s.born(2, 2000.0);
    s.text(2, 2000.0, "DE W2XY DE W2XY ", 0.0);
    s.search.finish();
    EXPECT_NE(s.row("W2XY"), nullptr);
}

TEST(CallSearch, AKnownCallNeedsOneFramedReadingOrTwoBareAndSpecialFormsNeedTheList) {
    // With special_form 1, the rule before calls-list-1: a special form from a list only.
    auto known = std::make_shared<KnownCalls>();
    known->add("K1ABC");
    known->add("TM100TF");
    CallSearchConfig config;
    config.special_form = 1.0;
    Stage s(config, known);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "E K1ABC T ", 0.0);
    s.search.advance(15.0);
    EXPECT_EQ(s.row("K1ABC"), nullptr);
    s.text(1, 1000.0, "E K1ABC T ", 15.0);
    s.text(1, 1000.0, "DE TM100TF ", 20.0);
    s.text(1, 1000.0, "DE OL50HQ DE OL50HQ ", 40.0);
    s.search.advance(70.0);
    ASSERT_NE(s.row("K1ABC"), nullptr);
    EXPECT_TRUE(s.row("K1ABC")->known);
    EXPECT_NE(s.row("TM100TF"), nullptr);
    EXPECT_EQ(s.row("OL50HQ"), nullptr);
}

TEST(CallSearch, AListedCallReadOnceBarePassesOnlyIfTheDecoderWasSureOfIt) {
    // known_margin_nats, a variant (off by default), here at 8 nats: a probability of 0.9999 is a margin of ln(0.9999 / 0.0001) = 9.2 nats,
    // 0.99 one of 4.6 nats; a probability of 1 says nothing (a decoder that keeps no margins), an unlisted call is not helped, and a stripped
    // reading (half a point) is never sure.
    auto known = std::make_shared<KnownCalls>();
    known->add("K1ABC");
    CallSearchConfig on;
    on.known_margin_nats = 8.0;
    const auto once = [&](float probability, const std::string& text, const std::string& call, std::shared_ptr<KnownCalls> list,
                          CallSearchConfig config) {
        Stage s(config, list);
        s.born(1, 1000.0);
        s.text(1, 1000.0, text, 0.0, probability);
        s.search.advance(15.0);
        return s.row(call) != nullptr;
    };
    EXPECT_TRUE(once(0.9999f, "E K1ABC T ", "K1ABC", known, on));
    EXPECT_FALSE(once(0.99f, "E K1ABC T ", "K1ABC", known, on));
    EXPECT_FALSE(once(1.0f, "E K1ABC T ", "K1ABC", known, on));
    EXPECT_FALSE(once(0.9999f, "E W1XYZ T ", "W1XYZ", known, on));
    EXPECT_FALSE(once(0.9999f, "E K1ABC T ", "K1ABC", nullptr, on));
    EXPECT_FALSE(once(0.9999f, "E EK1ABC T QRL QRL E EK1ABC T ", "K1ABC", known, on));  // stripped twice: 1 point, never sure
    EXPECT_FALSE(once(0.9999f, "E K1ABC T ", "K1ABC", known, CallSearchConfig{}));  // the default: off
}

TEST(CallSearch, WithAListAWordNamedOncePassesOnlyListed) {
    // named_listed_only: CW Skimmer repeats once for its lists only. With points_named at 1 (not the default since rob-1), without a list
    // the named word passes alone; with the default, a listed call named once passes as framed (points_known), an unlisted one does not.
    auto known = std::make_shared<KnownCalls>();
    known->add("K1ABC");
    CallSearchConfig one;
    one.points_named = 1.0;
    const auto named = [&](const std::string& call, std::shared_ptr<KnownCalls> list, CallSearchConfig config) {
        Stage s(config, list);
        s.born(1, 1000.0);
        s.text(1, 1000.0, call + " 5NN TU ", 0.0);
        s.search.advance(15.0);
        return s.row(call) != nullptr;
    };
    EXPECT_TRUE(named("K1ABC", known, one));
    EXPECT_FALSE(named("W1XYZ", known, one));
    EXPECT_TRUE(named("W1XYZ", nullptr, one));
    CallSearchConfig off = one;
    off.named_listed_only = 0.0;
    EXPECT_TRUE(named("W1XYZ", known, off));
    EXPECT_TRUE(named("K1ABC", known, CallSearchConfig{}));
    EXPECT_FALSE(named("W1XYZ", known, CallSearchConfig{}));
    EXPECT_FALSE(named("W1XYZ", nullptr, CallSearchConfig{}));
}

TEST(CallSearch, AOneLetterSuffixIsHeldByAMuchBetterCallTwoEditsAwayWithItsPrefixAndDigit) {
    // short_variant_ratio, 2: K1T beside K1BX at one place, read three times against seven. Off, K1T stands (two edits, a call of
    // three characters: no pair under the rule of edit distance 1). Another prefix and digit, or a weaker rival, holds nothing back.
    // K1T's elements are also a run of K1BX's (T, B's first dash): for the pair, a variant, the element rule asks the short pair's
    // ratio too, so the measured guard stands with the rule on (the default); where the pair is no variant, it alone decides.
    const auto run = [](CallSearchConfig config, const std::string& rival, int rival_times) {
        Stage s(config);
        s.born(1, 1000.0);
        double t = 0.0;
        for (int i = 0; i < 3; ++i, t += 5.0) s.text(1, 1000.0, "DE K1T K ", t);
        for (int i = 0; i < rival_times; ++i, t += 5.0) s.text(1, 1000.0, "DE " + rival + " K ", t);
        s.search.advance(t + 20.0);
        return s.row("K1T") != nullptr;
    };
    EXPECT_FALSE(run(CallSearchConfig{}, "K1BX", 7));
    CallSearchConfig off;
    off.short_variant_ratio = 0.0;
    off.element_ratio = 0.0;  // with the element rule, no longer a variant, the pair is the rule's: K1BX's 7 hold K1T's 3
    EXPECT_TRUE(run(off, "K1BX", 7));
    off.element_ratio = 1.0;
    EXPECT_FALSE(run(off, "K1BX", 7));
    EXPECT_TRUE(run(CallSearchConfig{}, "K2BX", 7));
    EXPECT_TRUE(run(CallSearchConfig{}, "K1BX", 5));
    // The pair's own ratio, not far_variant_ratio: at 3 the rival's 7 points do not reach 3 x 3, at 2 they pass 2 x 3.
    CallSearchConfig three;
    three.short_variant_ratio = 3.0;
    three.far_variant_ratio = 2.0;
    EXPECT_TRUE(run(three, "K1BX", 7));
    CallSearchConfig two;
    two.short_variant_ratio = 2.0;
    two.far_variant_ratio = 3.0;
    EXPECT_FALSE(run(two, "K1BX", 7));
    // More than two edits apart (K1T and K1BXY, three) is no pair. (K1BXYZ, four, has no US form since call-form-1.) The element rule
    // alone holds K1T there (an 11-element cut), at 1:1; with element_short_ratio 2, a call of 3 characters needs twice the points.
    CallSearchConfig no_elements;
    no_elements.element_ratio = 0.0;
    EXPECT_TRUE(run(no_elements, "K1BXY", 7));
    EXPECT_FALSE(run(CallSearchConfig{}, "K1BXY", 3));
    CallSearchConfig short_ratio;
    short_ratio.element_short_ratio = 2.0;
    EXPECT_TRUE(run(short_ratio, "K1BXY", 5));
    EXPECT_FALSE(run(short_ratio, "K1BXY", 6));
    // With element_max_lost 5, K1BXY's 11 elements beyond K1T's hold nothing.
    CallSearchConfig max_lost;
    max_lost.element_max_lost = 5.0;
    EXPECT_TRUE(run(max_lost, "K1BXY", 7));
}

TEST(Readings, AMaidenheadLocatorGivesNoCall) {
    // EL96UD would read as the special form EL96UD and, its E stripped, as L96UD; FN31PR as a special form. Neither is read.
    EXPECT_TRUE(is_locator("EL96UD"));
    EXPECT_TRUE(is_locator("FN31PR"));
    EXPECT_FALSE(is_locator("K1ABCD"));
    EXPECT_FALSE(is_locator("ZZ12AB"));  // Z is past R
    EXPECT_FALSE(is_locator("SA12AB"));  // a field's letters stop at R; the subsquare's go to X
    EXPECT_FALSE(is_locator("AS12AB"));
    EXPECT_TRUE(is_locator("AR12XX"));
    EXPECT_FALSE(is_locator("AR12XY"));
    EXPECT_FALSE(is_locator("AR1XAB"));
    EXPECT_FALSE(is_locator("FN31"));
    const std::vector<CallReading> r = readings("K8BAT 5NN EL96UD TU ");
    EXPECT_TRUE(has_base(r, "K8BAT"));
    EXPECT_FALSE(has_base(r, "L96UD"));
    EXPECT_FALSE(has_base(r, "EL96UD"));
    EXPECT_FALSE(has_base(readings("CQ FN31PR K "), "FN31PR"));
}

TEST(CallSearch, ACallOfTinyPiecesNeedsTwoWholeWordsListedOrNot) {
    // Review 5: a comment said a known-call list rescues these. It did not, and a call read this way now needs the same with a list or without.
    auto known = std::make_shared<KnownCalls>();
    known->add("N5AU");
    for (const auto& list : {std::shared_ptr<KnownCalls>{}, known}) {
        Stage s(CallSearchConfig{}, list);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "DE N5AU ", 0.0);
        s.search.advance(15.0);
        EXPECT_EQ(s.row("N5AU"), nullptr);  // framed, once: not enough, on the list or off it
        s.text(1, 1000.0, "DE N5AU K ", 20.0);
        s.search.advance(40.0);
        EXPECT_NE(s.row("N5AU"), nullptr);
    }
    CallSearchConfig off;
    off.tiny_points = 0.0;
    Stage s(off);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE N5AU DE N5AU ", 0.0);
    s.search.advance(30.0);
    EXPECT_EQ(s.row("N5AU"), nullptr);
}

TEST(CallSearch, ACallWhoseOnlyDigitIsItsPrefixsIsReportedFromAListOnlyAtOne) {
    // D4C, E7DX, C6AGU (call-form-2), each signed and sent three times: with prefix_digit_form 1 reported only when listed; 0 as
    // any call; 2, the default, on its bar (signed: prefix_digit_points_signed, 3).
    const auto run = [](CallSearchConfig config, std::shared_ptr<const KnownCalls> known) {
        Stage s(config, std::move(known));
        s.born(1, 1000.0);
        s.text(1, 1000.0, "DE D4C D4C D4C K DE E7DX E7DX E7DX K DE C6AGU C6AGU C6AGU K ", 0.0);
        s.search.advance(30.0);
        std::vector<std::string> out;
        for (const CallRow& r : s.search.calls()) out.push_back(r.base);
        std::sort(out.begin(), out.end());
        return out;
    };
    EXPECT_EQ(CallSearchConfig{}.prefix_digit_form, 2.0);
    CallSearchConfig listed_only;
    listed_only.prefix_digit_form = 1.0;
    EXPECT_TRUE(run(listed_only, nullptr).empty());
    auto known = std::make_shared<KnownCalls>();
    for (const char* call : {"D4C", "E7DX"}) known->add(call);
    EXPECT_EQ(run(listed_only, known), (std::vector<std::string>{"D4C", "E7DX"}));
    CallSearchConfig any;
    any.prefix_digit_form = 0.0;
    EXPECT_EQ(run(any, nullptr), (std::vector<std::string>{"C6AGU", "D4C", "E7DX"}));
    EXPECT_EQ(run(CallSearchConfig{}, nullptr), (std::vector<std::string>{"C6AGU", "D4C", "E7DX"}));
    // The readings carry the mark.
    const auto r = readings("DE C6AGU K");
    const auto it = std::find_if(r.begin(), r.end(), [](const CallReading& x) { return x.base == "C6AGU"; });
    ASSERT_NE(it, r.end());
    EXPECT_TRUE(it->prefix_digit);
}

TEST(CallSearch, AWordOfCwWithACallsFormIsReportedFromAListOnlyAtOne) {
    // DJ5NN (listed): with cw_word_form 1 (always, before calls-list-1) from a list only. FN5NN, a prefix glued to 5NN that no list
    // holds, is never reported, and with no list neither is DJ5NN. On the bar, the default, each sent three times and signed is
    // reported, FN5NN too (TU FN5NN K signs it). K9AY and N1MM (MASTER.SCP holds both; the FCC's file has them active), words of CW
    // until the owner's ruling of 2026-11-22, are calls of their own shapes, reported as any call whatever the setting.
    const auto run = [](std::shared_ptr<const KnownCalls> known, double form = 1.0) {
        CallSearchConfig config;
        config.cw_word_form = form;
        Stage s(config, std::move(known));
        s.born(1, 1000.0);
        s.text(1, 1000.0, "DE K9AY K9AY K9AY K DE N1MM N1MM N1MM K DE DJ5NN DJ5NN DJ5NN K TU FN5NN FN5NN FN5NN K ", 0.0);
        s.search.advance(30.0);
        std::vector<std::string> out;
        for (const CallRow& r : s.search.calls()) out.push_back(r.base);
        std::sort(out.begin(), out.end());
        return out;
    };
    EXPECT_EQ(run(nullptr), (std::vector<std::string>{"K9AY", "N1MM"}));
    auto known = std::make_shared<KnownCalls>();
    for (const char* call : {"K9AY", "N1MM", "DJ5NN"}) known->add(call);
    EXPECT_EQ(run(known), (std::vector<std::string>{"DJ5NN", "K9AY", "N1MM"}));
    EXPECT_EQ(run(nullptr, 2.0), (std::vector<std::string>{"DJ5NN", "FN5NN", "K9AY", "N1MM"}));
    const auto r = readings("DE DJ5NN K");
    const auto it = std::find_if(r.begin(), r.end(), [](const CallReading& x) { return x.base == "DJ5NN"; });
    ASSERT_NE(it, r.end());
    EXPECT_TRUE(it->cw_word);
}

TEST(CallSearch, AFullCallAfterAPrefixOfACallsFormIsReportedAsTheBase) {
    // VP2V/K1ABC: once refused, now K1ABC's reading, shown with its slash once seen twice.
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "CQ DE VP2V/K1ABC VP2V/K1ABC K ", 0.0);
    s.search.advance(30.0);
    const CallRow* r = s.row("K1ABC");
    ASSERT_NE(r, nullptr);
    EXPECT_EQ(r->call, "VP2V/K1ABC");
    EXPECT_EQ(s.row("VP2V"), nullptr);
}

TEST(CallSearch, AWordNamedOnceIsNotEnoughByDefault) {
    // rob-1: points_named 2, no exception for a named word without a list (CW Skimmer's practice); a second reading anywhere passes it.
    Stage once;
    once.born(1, 1000.0);
    once.text(1, 1000.0, "NQ6B 5NN TU ", 0.0);
    once.search.advance(15.0);
    EXPECT_EQ(once.row("NQ6B"), nullptr);
    once.born(2, 5000.0);  // the caller's own signal, elsewhere
    once.text(2, 5000.0, "DE NQ6B K ", 30.0);
    once.search.advance(50.0);
    EXPECT_NE(once.row("NQ6B"), nullptr);
}

TEST(CallSearch, AWholeWordNamedOnceIsEnoughAtOnePoint) {
    CallSearchConfig one;
    one.points_named = 1.0;
    Stage s(one);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "NQ6B 5NN TU ", 0.0);
    s.search.advance(15.0);
    ASSERT_NE(s.row("NQ6B"), nullptr);
    EXPECT_FALSE(s.row("NQ6B")->heard);  // named only: the row says so, and its frequency is the namer's
    Stage bare(one);
    bare.born(1, 1000.0);
    bare.text(1, 1000.0, "E K1ABC T ", 0.0);
    bare.search.advance(15.0);
    EXPECT_EQ(bare.row("K1ABC"), nullptr);
    Stage stripped(one);  // a stripped word's half a point does not pass as named
    stripped.born(1, 1000.0);
    stripped.text(1, 1000.0, "EK1ABC 5NN ", 0.0);
    stripped.search.advance(15.0);
    EXPECT_EQ(stripped.row("K1ABC"), nullptr);
    CallSearchConfig off;
    off.points_named = 1e9;
    Stage refused(off);
    refused.born(1, 1000.0);
    refused.text(1, 1000.0, "NQ6B 5NN TU ", 0.0);
    refused.search.advance(15.0);
    EXPECT_EQ(refused.row("NQ6B"), nullptr);
}

TEST(CallSearch, LettersJoinedAcrossSpacesPassOnTheThirdReading) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "K1 ABC ", 0.0);
    s.text(1, 1000.0, "K1 ABC ", 5.0);
    s.search.advance(20.0);
    EXPECT_EQ(s.row("K1ABC"), nullptr);  // 1.5 points
    s.text(1, 1000.0, "K1 ABC ", 20.0);
    s.search.advance(40.0);
    EXPECT_NE(s.row("K1ABC"), nullptr);  // 2.25 points
}

TEST(CallSearch, ACallThatStartsAnotherIsHeldAsAVariant) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE KX9F DE KX9F DE KX9F K ", 0.0);
    s.text(1, 1000.0, "DE KX9FKX DE KX9FKX ", 20.0);  // edit distance 2 from KX9F, at 2 points against 3 and 2 letters from it
    s.search.advance(40.0);
    EXPECT_NE(s.row("KX9F"), nullptr);
    EXPECT_EQ(s.row("KX9FKX"), nullptr);
    CallSearchConfig off;
    off.prefix_held = 0.0;
    Stage free(off);
    free.born(1, 1000.0);
    free.text(1, 1000.0, "DE KX9F DE KX9F DE KX9F K ", 0.0);
    free.text(1, 1000.0, "DE KX9FKX DE KX9FKX ", 20.0);
    free.search.advance(40.0);
    EXPECT_NE(free.row("KX9FKX"), nullptr);
}

TEST(CallSearch, ALocalDefeatDoesNotWithdrawACallThatStandsElsewhere) {
    // Review 5: a call doubled and signed at 1 kHz left the list for a misreading at 2 kHz, 60 s later.
    // withdraw_own_place is read with pool_places 0 only; pooled, the call stays as well (APooledCallBeatenAtOnePlaceStaysIfItPassesElsewhere).
    const auto run = [](double own_place, double pool = 0.0) {
        CallSearchConfig config;
        config.withdraw_own_place = own_place;
        config.pool_places = pool;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "CQ TEST W9XYZ W9XYZ K ", 0.0);
        s->search.advance(15.0);
        EXPECT_NE(s->row("W9XYZ"), nullptr);
        s->born(2, 2000.0);
        s->text(2, 2000.0, "W9XYZ W9XYY W9XYY K ", 60.0);
        s->search.advance(90.0);
        return s;
    };
    const auto kept = run(1.0);
    EXPECT_NE(kept->row("W9XYZ"), nullptr);
    EXPECT_NE(kept->row("W9XYY"), nullptr);
    const auto as_merged = run(0.0);
    EXPECT_EQ(as_merged->row("W9XYZ"), nullptr);
    EXPECT_NE(as_merged->row("W9XYY"), nullptr);
    const auto pooled = run(0.0, 1.0);
    EXPECT_NE(pooled->row("W9XYZ"), nullptr);
    EXPECT_NE(pooled->row("W9XYY"), nullptr);
}

TEST(CallSearch, ALocalDefeatStillWithdrawsAMisreadingThatStandsNowhereElse) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE W9XYY DE W9XYY K ", 0.0);
    s.search.advance(15.0);
    ASSERT_NE(s.row("W9XYY"), nullptr);
    s.text(1, 1000.0, "DE W9XYZ DE W9XYZ DE W9XYZ K ", 20.0);
    s.search.advance(40.0);
    EXPECT_NE(s.row("W9XYZ"), nullptr);
    EXPECT_EQ(s.row("W9XYY"), nullptr);
}

TEST(CallSearch, TracksAreReadInTheOrderOfTheirIds) {
    // Review 5: the same events gave 1 call on one platform and 2 on another, by the hash table's order. A tie at distance 1 on one word
    // goes to the later candidate, so here the track read last wins: the highest id, on every platform.
    Stage s;
    for (std::uint32_t id = 1; id <= 9; ++id) s.born(id, 1000.0 + 10.0 * id);
    for (std::uint32_t id = 1; id <= 9; ++id) s.text(id, 1000.0 + 10.0 * id, id == 9 ? "DE W9XYZ W9XYZ K " : "DE W9XYY W9XYY K ", 0.0);
    s.search.advance(20.0);
    EXPECT_NE(s.row("W9XYZ"), nullptr);
    EXPECT_EQ(s.search.calls().size(), 1u);
}

TEST(CallSearch, ItWorksWithoutAList) {
    // A special form signed and read three times: from a list only (special_form 1) nothing; on its bar (the default) it is reported.
    CallSearchConfig listed_only;
    listed_only.special_form = 1.0;
    for (const bool bar : {false, true}) {
        Stage s(bar ? CallSearchConfig{} : listed_only);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "DE TM100TF DE TM100TF DE TM100TF ", 0.0);
        s.search.advance(30.0);
        EXPECT_EQ(s.search.calls().empty(), !bar);
    }
}

TEST(CallSearch, ABetterRivalOutweighsAKnownCallOnlyByFar) {
    auto known = std::make_shared<KnownCalls>();
    known->add("K1ABD");
    Stage s(CallSearchConfig{}, known);
    s.born(1, 1000.0);
    for (int i = 0; i < 2; ++i) s.text(1, 1000.0, "DE K1ABC ", 10.0 * i);
    s.text(1, 1000.0, "DE K1ABD ", 30.0);
    s.search.advance(60.0);
    EXPECT_NE(s.row("K1ABD"), nullptr);  // on the list, with 1 point against 2
    for (int i = 0; i < 4; ++i) s.text(1, 1000.0, "DE K1ABC ", 70.0 + 10.0 * i);
    s.search.advance(130.0);
    EXPECT_EQ(s.row("K1ABD"), nullptr);
    EXPECT_NE(s.row("K1ABC"), nullptr);
}

TEST(CallSearch, ThePortableFormShowsOnceSeenTwice) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABC/P ", 0.0);
    s.text(1, 1000.0, "DE K1ABC ", 20.0);
    s.search.advance(50.0);
    ASSERT_NE(s.row("K1ABC"), nullptr);
    EXPECT_EQ(s.row("K1ABC")->call, "K1ABC");
    s.text(1, 1000.0, "DE K1ABC/P ", 60.0);
    s.search.advance(90.0);
    EXPECT_EQ(s.row("K1ABC")->call, "K1ABC/P");
    EXPECT_EQ(s.search.calls().size(), 1u);
}

TEST(CallSearch, CandidatesThatAgeOutLeave) {
    CallSearchConfig config;
    config.window_s = 100.0;
    config.variant_s = 100.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE K1ABC ", 0.0);
    s.search.advance(30.0);
    EXPECT_EQ(s.search.candidates().size(), 1u);
    s.search.advance(500.0);
    EXPECT_TRUE(s.search.candidates().empty());
}

TEST(CallsCsv, ColumnsAndValues) {
    CallRow r;
    r.call = "K1ABC/P";
    r.base = "K1ABC";
    r.freq_hz = -1500.25;
    r.count = 3;
    r.points = 2.5;
    r.heard = true;
    const std::string csv = calls_csv({r});
    EXPECT_NE(csv.find("call,base,freq_hz,freq_khz,"), std::string::npos);
    EXPECT_NE(csv.find("K1ABC/P,K1ABC,-1500.2"), std::string::npos);
    const std::string absolute = calls_csv({r}, 7031500.0);
    EXPECT_NE(absolute.find("7029.9"), std::string::npos);
    EXPECT_NE(csv.find(",framed,first_utc,last_utc,cq,de\n"), std::string::npos);
    EXPECT_NE(csv.find(",0,1,0,,,0,0\n"), std::string::npos);  // known, heard, framed; no times without a start; cq, de
}

TEST(CallsCsv, TimesInUtcWhenTheStreamsStartIsKnown) {
    CallRow r;
    r.call = r.base = "K1ABC";
    r.first_s = 12.25;
    r.last_s = 3600.0;
    const std::string csv = calls_csv({r}, std::nullopt, 1503338400093);  // 2017-08-21 18:00:00.093 UTC
    EXPECT_NE(csv.find(",2017-08-21T18:00:12.343Z,2017-08-21T19:00:00.093Z,0,0\n"), std::string::npos);
}

TEST(Words, ANeighborsSymbolsEndAWordAndBelongToNone) {
    // KQ2RP's track: his call, then his runner's TU W1AW heard through the skirt, glued on (DecodedSymbol::heard_from).
    std::vector<DecodedSymbol> s = symbols("KQ2RPTUW1AW CQ");
    for (std::size_t i = 5; i < 11; ++i) s[i].heard_from = 9;
    const auto all = words_of(s);
    ASSERT_EQ(all.size(), 2u);
    EXPECT_EQ(all[0].text, "KQ2RPTUW1AW");
    const auto own = words_of(s, true);
    ASSERT_EQ(own.size(), 2u);
    EXPECT_EQ(own[0].text, "KQ2RP");
    EXPECT_EQ(own[0].last, 5u);
    EXPECT_EQ(own[1].text, "CQ");
    EXPECT_EQ(own[1].first, 12u);
}

TEST(CallSearch, ANeighborsTextOnATrackIsReadOnlyOnTheNeighborsTrack) {
    // The runner's call heard on his caller's track, 45 Hz away: not read there where the runner's own track holds the same symbols at
    // the same times; read with skip_neighbors_text 0, and read where the runner's track holds something else then (a second reading).
    for (const int mode : {0, 1, 2}) {  // 0: skip, the runner holds it; 1: skip, the runner holds other text; 2: no skip
        CallSearchConfig c;
        c.skip_neighbors_text = mode == 2 ? 0.0 : 1.0;
        Stage stage(c);
        std::vector<std::pair<std::string, double>> read;
        stage.search.set_reading_log([&](const CallReading& r, double f) { read.emplace_back(r.base, f); });
        stage.born(1, 2000.0);
        stage.born(2, 2045.0);
        DecodedTextEvent e{};
        e.track_id = 2;
        e.freq_hz = 2045.0;
        e.chars = symbols("KQ2RP TU W1AW W1AW", 1.0);
        for (std::size_t i = 6; i < e.chars.size(); ++i)
            if (e.chars[i].text != " ") e.chars[i].heard_from = 1;
        // The runner's own track: the same symbols at the same times, or another reading of them.
        stage.text(1, 2000.0, mode == 1 ? "       TU W1AX W1AX" : "       TU W1AW W1AW", 0.9);
        stage.search.apply(e);
        stage.died(2);
        stage.died(1);
        stage.search.finish();
        const bool own = std::any_of(read.begin(), read.end(), [](const auto& r) { return r.first == "KQ2RP"; });
        const bool there = std::any_of(read.begin(), read.end(), [](const auto& r) { return r.first == "W1AW" && r.second == 2045.0; });
        EXPECT_TRUE(own) << mode;
        EXPECT_EQ(there, mode != 0) << mode;
    }
}
TEST(CallSearch, AFrameWordPartlyHeardFromANeighborIsReadWholeAndKeepsTheRole) {
    // Review 18's case (KC2LRC-2): W7QDM's own track reads "TEST W7QDM", but its "TES" is given to a track 27 Hz away that heard the
    // keying more strongly and holds the same three letters. The stage never acts on part of a word: TEST stays whole, so the call is
    // still the sender's. (The variant skip_neighbors_text 1; off by default.)
    CallSearchConfig on;
    on.skip_neighbors_text = 1.0;
    Stage stage(on);
    std::vector<std::pair<CallReading, double>> read;
    stage.search.set_reading_log([&](const CallReading& r, double f) { read.emplace_back(r, f); });
    stage.born(1, 1973.0);
    stage.born(2, 2000.0);
    stage.text(1, 1973.0, "TES", 1.0);
    DecodedTextEvent e{};
    e.track_id = 2;
    e.freq_hz = 2000.0;
    e.chars = symbols("TEST W7QDM", 1.0);
    for (std::size_t i = 0; i < 3; ++i) e.chars[i].heard_from = 1;
    stage.search.apply(e);
    stage.died(2);
    stage.died(1);
    stage.search.finish();
    const auto it = std::find_if(read.begin(), read.end(), [](const auto& r) { return r.first.base == "W7QDM"; });
    ASSERT_NE(it, read.end());
    EXPECT_EQ(it->first.role, Role::Sender);
}

TEST(CallSearch, AWholeWordHeardFromANeighborIsSkippedEvenBesideTheTracksOwn) {
    // The same, its whole word "TEST" given to the neighbor, which holds it: skipped, so W7QDM is bare on this track (the neighbor's
    // track reads the frame). The variant skip_neighbors_text 1.
    CallSearchConfig on;
    on.skip_neighbors_text = 1.0;
    Stage stage(on);
    std::vector<std::pair<CallReading, double>> read;
    stage.search.set_reading_log([&](const CallReading& r, double f) { read.emplace_back(r, f); });
    stage.born(1, 1973.0);
    stage.born(2, 2000.0);
    stage.text(1, 1973.0, "TEST", 1.0);
    DecodedTextEvent e{};
    e.track_id = 2;
    e.freq_hz = 2000.0;
    e.chars = symbols("TEST W7QDM", 1.0);
    for (std::size_t i = 0; i < 4; ++i) e.chars[i].heard_from = 1;
    stage.search.apply(e);
    stage.died(2);
    stage.died(1);
    stage.search.finish();
    const auto it = std::find_if(read.begin(), read.end(), [](const auto& r) { return r.first.base == "W7QDM" && r.second == 2000.0; });
    ASSERT_NE(it, read.end());
    EXPECT_EQ(it->first.role, Role::Unknown);
}
TEST(CallSearch, ANeighborsTextIsReadByDefault) {
    // skip_neighbors_text is off by default (review 18): every symbol is read, as before copy-2, whatever heard_from says.
    EXPECT_EQ(CallSearchConfig{}.skip_neighbors_text, 0.0);
    Stage stage;
    std::vector<std::pair<std::string, double>> read;
    stage.search.set_reading_log([&](const CallReading& r, double f) { read.emplace_back(r.base, f); });
    stage.born(1, 2000.0);
    stage.born(2, 2045.0);
    stage.text(1, 2000.0, "       TU W1AW W1AW", 0.9);
    DecodedTextEvent e{};
    e.track_id = 2;
    e.freq_hz = 2045.0;
    e.chars = symbols("KQ2RP TU W1AW W1AW", 1.0);
    for (std::size_t i = 6; i < e.chars.size(); ++i)
        if (e.chars[i].text != " ") e.chars[i].heard_from = 1;
    stage.search.apply(e);
    stage.died(2);
    stage.died(1);
    stage.search.finish();
    EXPECT_TRUE(std::any_of(read.begin(), read.end(), [](const auto& r) { return r.first == "W1AW" && r.second == 2045.0; }));
}

TEST(CallSearch, SignedIsASendersReadingOnly) {
    // The list's option "signed calls only" (the owner's ruling, 2026-11-18) shows the rows with a reading in the role Sender; a call
    // sent twice is framed for the report test but has not signed, nor has a call only named by another.
    Stage s;
    s.born(1, 1000.0);
    s.born(2, 3000.0);
    s.born(3, 5000.0);
    s.born(4, 7000.0);
    for (const double t : {0.0, 40.0}) {
        s.text(1, 1000.0, "CQ DE K1ABC ", t);
        s.text(2, 3000.0, "W2XY ", t);
        s.text(3, 5000.0, "N5JJ N5JJ ", t);
        s.text(4, 7000.0, "VE3ABC 5NN ", t);
    }
    s.search.advance(70.0);
    ASSERT_NE(s.row("K1ABC"), nullptr);
    ASSERT_NE(s.row("W2XY"), nullptr);
    ASSERT_NE(s.row("N5JJ"), nullptr);
    ASSERT_NE(s.row("VE3ABC"), nullptr);
    EXPECT_TRUE(is_signed(*s.row("K1ABC")));
    EXPECT_FALSE(is_signed(*s.row("W2XY")));    // bare
    EXPECT_FALSE(is_signed(*s.row("N5JJ")));    // sent twice: framed for the report test, not signed
    EXPECT_FALSE(is_signed(*s.row("VE3ABC")));  // named only
    EXPECT_FALSE(s.row("VE3ABC")->heard);
    EXPECT_EQ(std::count_if(s.search.calls().begin(), s.search.calls().end(), is_signed), 1);
    // One signed reading among bare ones is enough, and it stays.
    s.text(2, 3000.0, "TEST W2XY ", 80.0);
    s.text(2, 3000.0, "W2XY ", 120.0);
    s.search.advance(150.0);
    EXPECT_TRUE(is_signed(*s.row("W2XY")));
}

TEST(CallSearch, ANewKnownCallListMarksTheCallsHeld) {
    CallSearchConfig config;
    config.points_framed = 3.0;  // so that a listed call (points_known 1) passes where an unlisted one does not
    auto list = std::make_shared<KnownCalls>();
    list->add("W2XY");
    list->add("K1ABC");
    const auto run = [&](bool give_list) {
        Stage s(config);
        s.born(1, 1000.0);
        s.born(2, 5000.0);
        s.text(1, 1000.0, "CQ DE W2XY ", 0.0);
        s.text(2, 5000.0, "CQ DE K1ABC CQ DE K1ABC CQ DE K1ABC ", 0.0);
        s.search.advance(30.0);
        EXPECT_EQ(s.row("W2XY"), nullptr);
        EXPECT_NE(s.row("K1ABC"), nullptr);
        if (give_list) {
            s.search.set_known(list);
            EXPECT_EQ(s.search.known(), list);
            const std::vector<CallRow> held = s.search.candidates();
            const auto w = std::find_if(held.begin(), held.end(), [](const CallRow& r) { return r.base == "W2XY"; });
            EXPECT_TRUE(w != held.end() && w->known);  // marked now, judged at its next reading
            EXPECT_EQ(s.row("W2XY"), nullptr);
            EXPECT_TRUE(s.row("K1ABC")->known);  // a reported row too
        }
        s.text(1, 1000.0, "DE W2XY ", 40.0);
        s.search.advance(70.0);
        return s.row("W2XY") != nullptr;
    };
    EXPECT_FALSE(run(false));
    EXPECT_TRUE(run(true));
    Stage s(config, list);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "CQ DE K1ABC ", 0.0);
    s.search.advance(30.0);
    ASSERT_NE(s.row("K1ABC"), nullptr);
    EXPECT_TRUE(s.row("K1ABC")->known);
    s.search.set_known(nullptr);
    EXPECT_FALSE(s.row("K1ABC")->known);  // the list taken away: the row stays, unlisted
}

// ---- Joined words: segment_word and the segment_joined variant (branch joined-words-1)

namespace {

std::vector<CallReading> readings_with(const std::string& text, int mode, int alternatives = 0) {
    const std::vector<DecodedSymbol> s = symbols(text);
    const std::vector<Word> w = words_of(s);
    ReadOptions options;
    options.segment_joined = mode;
    options.segment_alternatives = alternatives;
    return read_calls(w, 0, w.size(), s, options);
}

const CallReading* reading_of(const std::vector<CallReading>& r, const std::string& base) {
    for (const CallReading& x : r)
        if (x.base == base) return &x;
    return nullptr;
}

// The segments' texts, a believed call marked with *.
std::string cut(const std::string& word) {
    std::string out;
    for (const Segment& s : segment_word(word)) {
        if (!out.empty()) out += ' ';
        out += s.text;
        if (s.kind == Segment::Kind::Call && s.believed) out += '*';
    }
    return out;
}

std::size_t count_of(const std::vector<CallReading>& r, const std::string& base) {
    return static_cast<std::size_t>(std::count_if(r.begin(), r.end(), [&](const CallReading& x) { return x.base == base; }));
}

}  // namespace

TEST(JoinedWords, EK8DXsTextsAreCutIntoKeywordsAndTheCall) {
    // The defaults' text of EK8DX on 80 m (2026-11-17): word gaps from 3.5 dots, so the decoder joined every word.
    EXPECT_EQ(cut("CQCQCQDXCQDXCQDXDEK8DXK8DXK8DXK"), "CQ CQ CQ DX CQ DX CQ DX DE K8DX* K8DX* K8DX* K");
    EXPECT_EQ(cut("CQCQDXCQDXCQDXCQDXDEK8DXK8DX"), "CQ CQ DX CQ DX CQ DX CQ DX DE K8DX* K8DX*");
    EXPECT_EQ(cut("DEK8DXK8DXK8DXK"), "DE K8DX* K8DX* K8DX* K");
    // A garbled last copy: the believed call is read, the other is not.
    EXPECT_EQ(cut("CQCQDXCQDXCQDXDEK8DXK8DK"), "CQ CQ DX CQ DX CQ DX DE K8DX* K8DK");
    const std::string text = "CQCQCQDXCQDXCQDXDEK8DXK8DXK8DXK CQCQDXCQDXCQDXCQDXDEK8DXK8DX KQDX K";
    EXPECT_FALSE(has_base(readings(text), "K8DX"));  // split_glued alone cannot read it
    for (int mode : {1, 2}) {
        const auto r = readings_with(text, mode);
        EXPECT_EQ(count_of(r, "K8DX"), 5u) << mode;
        for (const CallReading& x : r) {
            if (x.base != "K8DX") continue;
            EXPECT_EQ(x.role, Role::Sender);
            EXPECT_EQ(x.reading, Reading::Glued);
            EXPECT_TRUE(x.doubled);
        }
    }
    // Each copy has its own characters' times (0.1 s a character): the first K8DX is characters 18 to 21.
    const auto r = readings_with(text, 1);
    ASSERT_FALSE(r.empty());
    EXPECT_NEAR(r.front().start_s, 1.8, 1e-9);
    EXPECT_NEAR(r.front().end_s, 2.2, 1e-9);
}

TEST(JoinedWords, ACallDeACall) {
    // A K after a call is likelier than a call ending in K (the lengths' shares and the K's bigram); a DE after a call (1.0 nats) is
    // not enough alone, a DE before one (2.77) is.
    EXPECT_EQ(cut("N5JJDEWA0QZK"), "N5JJ DE WA0QZ* K");
    const auto r = readings_with("N5JJDEWA0QZK", 2);
    EXPECT_FALSE(has_base(r, "N5JJ"));
    EXPECT_TRUE(has(r, "WA0QZ", Role::Sender));
    EXPECT_EQ(cut("N5JJDEWA0QZKK"), "N5JJ DE WA0QZK* K");
    // A string that is a shorter one repeated is no call: periodic garbage would be its own repeat.
    EXPECT_EQ(cut("ATTM3J3J3J3JIGS").find('*'), std::string::npos);
    EXPECT_FALSE(has_base(readings_with("ATTM3J3J3J3JIGS", 1), "3J3J"));
    // As 1, split_glued reads it first, as by default.
    const auto first = readings_with("N5JJDEWA0QZK", 1);
    EXPECT_TRUE(has(first, "N5JJ", Role::Named));
    EXPECT_TRUE(has(first, "WA0QZK", Role::Sender));
    EXPECT_EQ(cut("CQCQPOTADENA9M"), "CQ CQ POTA DE NA9M*");
    EXPECT_EQ(cut("CQPOKDEKG5VNQ"), "CQ PO K DE KG5VNQ*");
}

TEST(JoinedWords, ACallThatIsThePrefixOfAnotherIsCutWhereTheRepeatsSay) {
    EXPECT_EQ(cut("DEK1ABCK1ABC"), "DE K1ABC* K1ABC*");  // K1AB is a call too
    EXPECT_EQ(cut("W1AWW1AWK"), "W1AW* W1AW* K");        // and W1AWW
    EXPECT_EQ(cut("DEW4PMK"), "DE W4PM* K");
}

TEST(JoinedWords, PlainWordsReadAsByDefault) {
    for (const std::string text : {"CQ CQ DE K1ABC K1ABC K", "W2XYZ DE K1ABC GM", "DEK1ABC", "N5JJDEWA0QZK", "CQCQTESTDEK9BGLK9BGLK",
                                   "K1ABC5NN", "TNX FER CALL UR RST 599 599", "EIK0HBN", "DE K X 9 F K"}) {
        const auto a = readings_with(text, 0), b = readings_with(text, 1);
        ASSERT_EQ(a.size(), b.size()) << text;
        for (std::size_t k = 0; k < a.size(); ++k) {
            EXPECT_EQ(a[k].full, b[k].full) << text;
            EXPECT_EQ(a[k].role, b[k].role) << text;
            EXPECT_EQ(a[k].reading, b[k].reading) << text;
        }
    }
    // Words of CW that are no call stay none.
    for (const std::string text : {"TNXFERCALL", "CQCQCQDXCQDX", "GMOMTNXFB", "5NNTU73", "RRRTU73"}) {
        if (std::getenv("JW_DEBUG")) std::printf("%s -> %s\n", text.c_str(), cut(text).c_str());
        EXPECT_TRUE(readings_with(text, 2).empty()) << text;
    }
}

TEST(JoinedWords, GarbledTextGivesNoCall) {
    // A call's form alone, among strays, is not enough: no repeat, no DE beside it.
    EXPECT_TRUE(readings_with("EITTEAK1ABCNIEMTS", 2).empty());
    EXPECT_TRUE(readings_with("TEEHK3ZZTIMNAE", 2).empty());
    // A sign-off alone is not enough either (0.39 + 1.5 nats).
    EXPECT_TRUE(readings_with("ETTAK1ABCK", 1).empty());
    // Noise text: characters drawn with weight 2^-(their count of dots and dashes), as a decoder reading noise favors short ones
    // (E, T, I, A, N, M, ...), 12 to 40 characters a word. The rate of words with a believed call is printed and bounded.
    std::uint64_t state = 12345;
    const auto next = [&] {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<double>(state >> 11) / 9007199254740992.0;
    };
    const std::string alphabet = "ETIANMSURWDKGOHVFLPJBXCYZQ0123456789";
    const int elements[] = {1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5};
    std::vector<double> cdf;
    double sum = 0.0;
    for (int e : elements) cdf.push_back(sum += std::pow(2.0, -e));
    int believed = 0;
    const int words = 2000;
    for (int k = 0; k < words; ++k) {
        const int length = 12 + static_cast<int>(next() * 29.0);
        std::string w;
        for (int c = 0; c < length; ++c) {
            const double u = next() * sum;
            const auto at = static_cast<std::size_t>(std::lower_bound(cdf.begin(), cdf.end(), u) - cdf.begin());
            w += alphabet[std::min(at, alphabet.size() - 1)];
        }
        for (const Segment& s : segment_word(w)) {
            if (s.kind == Segment::Kind::Call && s.believed) {
                ++believed;
                if (std::getenv("JW_DEBUG")) std::printf("%s -> %s\n", w.c_str(), cut(w).c_str());
                break;
            }
        }
    }
    std::printf("noise words with a believed call: %d of %d\n", believed, words);
    // Measured: 0 of 2 000 (the generator is seeded, so the count is exact for this code). The margin of 2 lets a change of costs
    // move a word or two without failing; 3 or more (0.15%, the 95% upper bound "rule of three" gives for 0 in 2 000) fails.
    EXPECT_LE(believed, 2);
}

TEST(JoinedWords, FormGains) {
    // call_form_nats is the grammar's: -ln of the share of random strings of letters and digits that parse_call takes (its table was
    // made with 2 000 000 strings a length; 200 000 here, within 0.1 nats: about 4 standard errors at 9 characters, share 1%).
    std::uint64_t state = 99;
    const auto next = [&] {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<std::size_t>((state >> 33) % 36);
    };
    const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    // With FORM_TABLE set, 2 000 000 strings a length and the gains printed: how the table is made.
    const bool table = std::getenv("FORM_TABLE") != nullptr;
    for (std::size_t n = 3; n <= 9; ++n) {
        int hits = 0;
        const int draws = table ? 2000000 : 200000;
        for (int k = 0; k < draws; ++k) {
            std::string w;
            for (std::size_t c = 0; c < n; ++c) w += alphabet[next()];
            if (parse_call(w)) ++hits;
        }
        if (table) std::printf("call_form_nats(%zu) = %.2f nats (%d of %d)\n", n, -std::log(hits / static_cast<double>(draws)), hits, draws);
        EXPECT_NEAR(call_form_nats(n), -std::log(hits / static_cast<double>(draws)), 0.1) << n;
    }
    // The shares of call lengths sum to 1 (3 to 12 characters).
    double sum = 0.0;
    for (std::size_t n = 3; n <= 12; ++n) sum += std::exp(call_length_nats(n));
    EXPECT_NEAR(sum, 1.0, 0.01);
}

TEST(JoinedWords, TheStageReportsEK8DXByDefaultAndNotWithTheSegmentationOff) {
    const auto run = [](CallSearchConfig config) {
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "CQCQCQDXCQDXCQDXDEK8DXK8DXK8DXK ", 0.0);
        s.search.advance(60.0);
        const CallRow* r = s.row("K8DX");
        return r != nullptr && is_signed(*r) && r->count == 3;
    };
    EXPECT_EQ(CallSearchConfig{}.segment_joined, 1.0);
    EXPECT_EQ(CallSearchConfig{}.segment_alternatives, 1.0);
    EXPECT_TRUE(run(CallSearchConfig{}));
    for (double mode : {0.0, 1.0, 2.0}) {
        CallSearchConfig config;
        config.segment_joined = mode;
        EXPECT_EQ(run(config), mode != 0.0) << mode;
    }
}

TEST(JoinedWords, ALastLetterTheSegmentationCannotPlaceGivesBothReadingsStripped) {
    // A stray I behind a call after DE (73DEWN4ATI): WN4AT and WN4ATI, each stripped, the segmentation's choice (WN4ATI) last.
    const auto off = readings_with("73DEWN4ATI", 1);
    ASSERT_NE(reading_of(off, "WN4ATI"), nullptr);
    EXPECT_EQ(reading_of(off, "WN4ATI")->reading, Reading::Glued);
    EXPECT_EQ(reading_of(off, "WN4AT"), nullptr);
    const auto on = readings_with("73DEWN4ATI", 1, 1);
    ASSERT_EQ(on.size(), 2u);
    EXPECT_EQ(on[0].base, "WN4AT");
    EXPECT_EQ(on[1].base, "WN4ATI");
    for (const CallReading& x : on) {
        EXPECT_EQ(x.reading, Reading::Stripped);
        EXPECT_EQ(x.role, Role::Sender);
        EXPECT_NEAR(x.start_s, 0.4, 1e-9);
    }
    EXPECT_NEAR(on[0].end_s, 0.9, 1e-9);
    EXPECT_NEAR(on[1].end_s, 1.0, 1e-9);
    // A K after a call that is a call with it (K5NUDEAK4JK73): AK4JK and AK4J.
    const auto k = readings_with("K5NUDEAK4JK73", 1, 1);
    ASSERT_NE(reading_of(k, "AK4JK"), nullptr);
    ASSERT_NE(reading_of(k, "AK4J"), nullptr);
    EXPECT_EQ(reading_of(k, "AK4JK")->reading, Reading::Stripped);
    // EK8DX: only the copy before the K has an alternative; the others stay glued.
    const auto ek = readings_with("CQCQCQDXCQDXCQDXDEK8DXK8DXK8DXK", 1, 1);
    EXPECT_EQ(count_of(ek, "K8DX"), 3u);
    EXPECT_EQ(count_of(ek, "K8DXK"), 1u);
    EXPECT_EQ(std::count_if(ek.begin(), ek.end(), [](const CallReading& x) { return x.reading == Reading::Glued; }), 2);
    // A word with no such letter reads as without the option.
    EXPECT_EQ(readings_with("CQCQPOTADENA9M", 1, 1).size(), readings_with("CQCQPOTADENA9M", 1).size());
}

TEST(JoinedWords, TheStageChoosesBetweenTheTwoReadingsByItsEvidence) {
    const auto run = [](double alternatives) {
        CallSearchConfig config;
        config.segment_joined = 1.0;
        config.segment_alternatives = alternatives;
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "73DEWN4ATI 73DEWN4ATI DE WN4AT K ", 0.0);
        s.search.advance(60.0);
        return std::make_pair(s.row("WN4AT") != nullptr, s.row("WN4ATI") != nullptr);
    };
    EXPECT_EQ(run(0.0), std::make_pair(false, true));  // the segmentation's choice, 2 points, holds WN4AT's 1
    EXPECT_EQ(run(1.0), std::make_pair(true, false));  // WN4AT 0.5 + 0.5 + 1 against WN4ATI 0.5 + 0.5
}

TEST(JoinedWords, AnAlternativeEmitRefusesLeavesTheCallGlued) {
    // N5AK less its K is N5A, of tiny pieces only, which no glued or stripped reading takes: N5AK stays one glued reading of 1
    // point, not a stripped one alone. Likewise AA5UK (AA5U).
    for (const auto& [text, call] : std::vector<std::pair<std::string, std::string>>{{"CQPOTADEN5AK", "N5AK"}, {"CQPOTADEAA5UK", "AA5UK"}}) {
        const auto r = readings_with(text, 1, 1);
        ASSERT_EQ(r.size(), 1u) << text;
        EXPECT_EQ(r[0].base, call) << text;
        EXPECT_EQ(r[0].reading, Reading::Glued) << text;
        EXPECT_EQ(r[0].role, Role::Sender) << text;
    }
}

TEST(JoinedWords, CopiesThatAreAPhaseOfPeriodicTextAreNoRepeat) {
    // A grid square sent three times (EL98EL98EL98) cuts as E L98E L98E L98; L98E twice is a phase of the period, not a call
    // repeated: widened by a character on each side the run still repeats every 4 characters. Likewise FN20FN20FN20 (N20F).
    EXPECT_EQ(cut("EL98EL98EL98").find('*'), std::string::npos);
    EXPECT_TRUE(readings_with("EL98EL98EL98", 1, 1).empty());
    EXPECT_EQ(cut("FN20FN20FN20").find('*'), std::string::npos);
    // A call that fills its word, or whose copies stand between other characters, is still a repeat.
    EXPECT_EQ(cut("AB4CDAB4CDAB4CD"), "AB4CD* AB4CD* AB4CD*");
    EXPECT_EQ(cut("DEK8DXK8DXK8DXK"), "DE K8DX* K8DX* K8DX* K");
    // A run that ends its word is not tested: KE2EH on 40 m (2026-11-17), the H before it a garbled copy's tail.
    EXPECT_NE(cut("GEHKE2EHKE2EH").find("KE2EH*"), std::string::npos);
    // The cost of that: a shifted phase that starts its word is still a call repeated (a known limitation, A.12).
    EXPECT_NE(cut("L98EL98EL98").find("L98E*"), std::string::npos);
}

TEST(JoinedWords, AGarbledMiddleCopyIsReadAsTheShorterCallRepeated) {
    // K1ABC with its middle copy garbled (K1ABCK1ABK1ABC) cuts as K1ABC K1AB K1AB C: the last copy's first four characters repeat the
    // garbled K1AB before them, so K1AB is twice side by side and K1ABC once, unframed. A known limitation (no repeat within one
    // edit): the stage reports K1AB, not K1ABC.
    EXPECT_EQ(cut("K1ABCK1ABK1ABC"), "K1ABC K1AB* K1AB* C");
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "K1ABCK1ABK1ABC ", 0.0);
    s.search.advance(60.0);
    EXPECT_NE(s.row("K1AB"), nullptr);
    EXPECT_EQ(s.row("K1ABC"), nullptr);
}

// ---- Call forms (branch call-form-1)

TEST(CallForms, AnUnusualFormIsReportedFromAListOnlyAtOne) {
    // Four letters after the digit (EE4EEEE, TE7TTTD, VK3FABC): CW Skimmer's unusual pattern, with unusual_form 1 (the default
    // before calls-list-1) from a list only; with 0 it is any call; on its bar (2, the default), signed, as any call too.
    const auto run = [](CallSearchConfig config, std::shared_ptr<const KnownCalls> known, const std::string& call) {
        Stage s(config, std::move(known));
        s.born(1, 1000.0);
        s.text(1, 1000.0, "CQ DE " + call + " " + call + " K ", 0.0);
        s.text(1, 1000.0, "CQ DE " + call + " " + call + " K ", 10.0);
        s.search.advance(60.0);
        return s.row(call) != nullptr;
    };
    EXPECT_EQ(CallSearchConfig{}.unusual_form, 2.0);
    CallSearchConfig listed_only;
    listed_only.unusual_form = 1.0;
    EXPECT_FALSE(run(listed_only, nullptr, "VK3FABC"));
    EXPECT_FALSE(run(listed_only, nullptr, "TE7TTTD"));
    EXPECT_TRUE(run(listed_only, nullptr, "VK3FAB"));
    auto known = std::make_shared<KnownCalls>();
    known->add("VK3FABC");
    EXPECT_TRUE(run(listed_only, known, "VK3FABC"));
    CallSearchConfig off;
    off.unusual_form = 0.0;
    EXPECT_TRUE(run(off, nullptr, "VK3FABC"));
    EXPECT_TRUE(run(CallSearchConfig{}, nullptr, "VK3FABC"));
    // The readings carry the mark.
    const auto r = readings("DE VK3FABC K");
    const auto it = std::find_if(r.begin(), r.end(), [](const CallReading& x) { return x.base == "VK3FABC"; });
    ASSERT_NE(it, r.end());
    EXPECT_TRUE(it->unusual);
}

TEST(CallForms, JoinedWordsOfPeriodicTextGiveNoCall) {
    // L 9 6LL 9 6LL (20 m, 2026-11-17): joined, L96LL; its characters go on repeating every 4 (96LL), shorter than the call, over
    // more than two periods. A call sent twice keeps its own period and stays.
    const auto joined = [](const std::string& text, int periodic) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.joined_periodic = periodic;
        return read_calls(w, 0, w.size(), s, options);
    };
    EXPECT_TRUE(has_base(joined("L 9 6LL 9 6LL 9 6LL", 0), "L96LL"));
    EXPECT_FALSE(has_base(joined("L 9 6LL 9 6LL 9 6LL", 1), "L96LL"));
    for (const auto& [text, call] : std::vector<std::pair<std::string, std::string>>{
             {"N 5 JJ N 5 JJ K", "N5JJ"}, {"DE K X 9 F K X 9 F K", "KX9F"}, {"WA 0 QZK", "WA0QZK"}, {"N 5 JJ DE K 1 ABC", "K1ABC"}}) {
        EXPECT_EQ(count_of(joined(text, 0), call), count_of(joined(text, 1), call)) << text;
        EXPECT_GE(count_of(joined(text, 1), call), 1u) << text;
    }
    // A phase of the call sent twice is periodic text: N5JJN (N 5 JJ N, then 5 JJ) goes, the call stays. (KX9FK from the last copy
    // and the K after it is not periodic text: the K is the ambiguous sign-off, for the evidence to decide.)
    EXPECT_TRUE(has_base(joined("N 5 JJ N 5 JJ K", 0), "N5JJN"));
    EXPECT_FALSE(has_base(joined("N 5 JJ N 5 JJ K", 1), "N5JJN"));
    EXPECT_EQ(CallSearchConfig{}.joined_periodic, 1.0);
}

TEST(CallForms, ARepeatAfterAKeywordThatMakesItALongerCallIsNoEvidence) {
    // TTW7QKW7Q (20 m, 2026-11-18, the CWT): W7Q K W7Q, or W7Q KW7Q with KW7Q's first K garbled to TT. KW7Q was the station (the
    // RBN spotted it); W7Q was never issued. Its second copy's repeat is no evidence, so W7Q is not believed; with
    // ambiguous_repeat 1 it is, as before.
    EXPECT_EQ(cut("TTW7QKW7Q").find('*'), std::string::npos);
    SegmentationCosts as_before;
    as_before.ambiguous_repeat = 1.0;
    bool believed = false;
    for (const Segment& s : segment_word("TTW7QKW7Q", as_before))
        believed = believed || (s.kind == Segment::Kind::Call && s.text == "W7Q" && s.believed);
    EXPECT_TRUE(believed);
    // A repeat with no keyword before it, or after one that makes no call with it, still counts.
    EXPECT_EQ(cut("DEK8DXK8DXK8DXK"), "DE K8DX* K8DX* K8DX* K");
    EXPECT_EQ(cut("W1AWW1AWK"), "W1AW* W1AW* K");
}

// ---- Arbitration (call-arb-1)

namespace {

std::vector<CallReading> readings_x(const std::string& text, int x_as_tu) {
    const std::vector<DecodedSymbol> s = symbols(text);
    const std::vector<Word> w = words_of(s);
    ReadOptions options;
    options.x_as_tu = x_as_tu;
    return read_calls(w, 0, w.size(), s, options);
}

}  // namespace

TEST(Arbitration, AnXInFrontIsAlsoReadAsTuRunOntoTheCall) {
    // T (-) and U (..-) with their letter space lost are X (-..-): TU W3RJ read as XW3RJ.
    const auto r = readings_x("XW3RJ CQ", 1);
    const CallReading* w3rj = reading_of(r, "W3RJ");
    ASSERT_NE(w3rj, nullptr);
    EXPECT_EQ(w3rj->reading, Reading::Stripped);
    EXPECT_EQ(w3rj->role, Role::Sender);
    EXPECT_TRUE(has_base(r, "XW3RJ"));  // both sides of the question stay
    EXPECT_FALSE(has_base(readings_x("XW3RJ CQ", 0), "W3RJ"));
    EXPECT_TRUE(has_base(readings_x("EXW3RJ", 1), "W3RJ"));  // a stray E, then the X
    // A real call that starts with X keeps its whole word's point against the stripped half point (XE2ABC: E2ABC at 0.5).
    const std::vector<CallReading> x = readings_x("XE2ABC", 1);
    const CallReading* e2abc = reading_of(x, "E2ABC");
    ASSERT_NE(e2abc, nullptr);
    EXPECT_EQ(e2abc->reading, Reading::Stripped);
}

// The 2026-11-18 20 m CWT recording's W3RJ (spotted by 116 RBN skimmers): reported at 17.7 s on CQ CWT W3RJ, then withdrawn at
// 2 150.4 s when its runs of QSOs, each ended TU W3RJ and decoded XW3RJ, gave the misreading more points in the window at its
// place (52.5 against 46.0); XW3RJ was listed instead. Read as TU and the call, each XW3RJ gives W3RJ half a point too.
TEST(Arbitration, ACallSignedAfterTuRunTogetherIsNotLostToTheMisreading) {
    const auto run = [](double x_as_tu) {
        CallSearchConfig config;
        config.x_as_tu = x_as_tu;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < 4; ++i) s->text(1, 1000.0, "CQ CWT W3RJ ", 10.0 * i);
        s->search.advance(60.0);
        EXPECT_NE(s->row("W3RJ"), nullptr);
        for (int i = 0; i < 5; ++i) s->text(1, 1000.0, "5NN XW3RJ CQ ", 100.0 + 10.0 * i);
        s->search.advance(200.0);
        return s;
    };
    const auto before = run(0.0);
    EXPECT_EQ(before->row("W3RJ"), nullptr);  // 4 points against 5
    EXPECT_NE(before->row("XW3RJ"), nullptr);
    const auto after = run(1.0);
    EXPECT_NE(after->row("W3RJ"), nullptr);  // 4 + 5 x 0.5 = 6.5 against 5
    EXPECT_EQ(after->row("XW3RJ"), nullptr);
    EXPECT_EQ(CallSearchConfig{}.x_as_tu, 1.0);  // the default since call-arb-1
}

TEST(Arbitration, AJoinedReadingCoversTheWholeWordItStartsWith) {
    const auto covers = [](const std::string& text, const std::string& base) {
        const std::vector<CallReading> r = readings(text);
        const CallReading* x = reading_of(r, base);
        return x ? x->covers : std::string("(no reading)");
    };
    EXPECT_EQ(covers("DE K4VR T", "K4VRT"), "K4VR");
    EXPECT_EQ(covers("DE K4VR T", "K4VR"), "");    // the whole word covers nothing
    EXPECT_EQ(covers("DE K 4VR T", "K4VRT"), "");  // its first word is no call
    EXPECT_EQ(covers("DE W4PM K", "W4PMK"), "");   // a sign-off
    EXPECT_EQ(covers("DE W4PM R", "W4PMR"), "");   // a roger
    EXPECT_EQ(covers("X W3RJ", "XW3RJ"), "");      // a letter before: the fragment must start the reading
}

// The 2026-11-17 40 m recording's K4VRT (RBN-confirmed), who sends DE K4VR T with a word space before the T: each such transmission
// gave K4VR a whole word's point and K4VRT a joined reading's 0.75, so the fragment beat the call it is part of.
TEST(Arbitration, ATransmissionAJoinedReadingCoversCountsForTheLongerCallWhenItHasPointsOfItsOwn) {
    const auto run = [](double covers) {
        CallSearchConfig config;
        config.joined_covers = covers;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < 5; ++i) s->text(1, 1000.0, "DE K4VR T K ", 10.0 * i);
        s->text(1, 1000.0, "DE K4VRT K ", 60.0);
        s->text(1, 1000.0, "TU K4VRT ", 70.0);
        s->search.advance(100.0);
        return s;
    };
    const auto before = run(0.0);  // K4VR 5 + 2 x 0.5 (K4VRT stripped) = 6 against K4VRT 5 x 0.75 + 2 = 5.75
    EXPECT_NE(before->row("K4VR"), nullptr);
    EXPECT_EQ(before->row("K4VRT"), nullptr);
    const auto after = run(3.0);  // K4VR's five covered transmissions left out: 1 against 5.75, and K4VRT has 2 of its own
    EXPECT_NE(after->row("K4VRT"), nullptr);
    EXPECT_EQ(after->row("K4VR"), nullptr);
    EXPECT_NE(run(1.0)->row("K4VRT"), nullptr);
    EXPECT_EQ(CallSearchConfig{}.joined_covers, 3.0);  // the default since call-arb-1
}

// KC2LRC-2's W6SX (RBN-confirmed), read W6SX E twice: the E is a stray, and W6SXE, read only so, has no points of its own.
TEST(Arbitration, ALongerCallReadOnlyAsTheFragmentAndALetterTakesNothing) {
    const auto run = [](double covers) {
        CallSearchConfig config;
        config.joined_covers = covers;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "QRZ W6SX E ", 0.0);
        s->text(1, 1000.0, "QRZ W6SX E ", 10.0);
        s->search.advance(60.0);
        return s;
    };
    EXPECT_NE(run(0.0)->row("W6SX"), nullptr);
    EXPECT_NE(run(3.0)->row("W6SX"), nullptr);
    EXPECT_EQ(run(3.0)->row("W6SXE"), nullptr);
    EXPECT_NE(run(2.0)->row("W6SX"), nullptr);  // for neither: neither has any points then, so both count as before
}

// Review of call-arb-1: a real call that starts with X, with only its stripped twin on the list. The twin's half points would count
// three times as a listed call's (4 x 0.5 x 3 = 12 against 8) and take XF4ABC's row; a reading stripped of an X counts flat.
TEST(Arbitration, AListedTwinStrippedOfAnXDoesNotBeatTheRealXCall) {
    const auto run = [](double flat) {
        CallSearchConfig config;
        config.flat_stripped = flat;
        auto known = std::make_shared<KnownCalls>();
        known->add("F4ABC");
        auto s = std::make_unique<Stage>(config, known);
        s->born(1, 1000.0);
        for (int i = 0; i < 4; ++i) s->text(1, 1000.0, "CQ XF4ABC XF4ABC K ", 10.0 * i);
        s->search.advance(80.0);
        return s;
    };
    const auto fixed = run(1.0);
    EXPECT_NE(fixed->row("XF4ABC"), nullptr);
    EXPECT_EQ(fixed->row("F4ABC"), nullptr);
    const auto before = run(0.0);
    EXPECT_EQ(before->row("XF4ABC"), nullptr);
    EXPECT_NE(before->row("F4ABC"), nullptr);
    EXPECT_EQ(CallSearchConfig{}.flat_stripped, 1.0);
}

// Review of call-arb-1, the reviewer's probe: W1AW sends CQ DE W1AW T K three times and CQ DE W1AW K once; a track 50 Hz away reads
// QRZ W1AWT once. That one reading of W1AWT must not take W1AW's three covered transmissions.
TEST(Arbitration, OneReadingOfTheLongerCallElsewhereDoesNotTakeTheFragmentsTransmissions) {
    const auto run = [](double own) {
        CallSearchConfig config;
        config.covers_own_points = own;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 1050.0);
        for (int i = 0; i < 3; ++i) s->text(1, 1000.0, "CQ DE W1AW T K ", 10.0 * i);
        s->text(1, 1000.0, "CQ DE W1AW K ", 30.0);
        s->text(2, 1050.0, "QRZ W1AWT ", 40.0);
        s->search.advance(90.0);
        return s;
    };
    const auto fixed = run(CallSearchConfig{}.covers_own_points);
    EXPECT_NE(fixed->row("W1AW"), nullptr);
    EXPECT_EQ(fixed->row("W1AWT"), nullptr);
    // W1AWT's one whole word is 1 point of its own: at 1.0 it still takes W1AW's three transmissions (1 + 0.5 against 3.25).
    EXPECT_EQ(run(1.0)->row("W1AW"), nullptr);
    EXPECT_EQ(CallSearchConfig{}.covers_own_points, 1.5);
}

TEST(Arbitration, ARunOfSignOffsOrRogersCoversNothing) {
    const auto covers = [](const std::string& text, const std::string& base) {
        const std::vector<CallReading> r = readings(text);
        const CallReading* x = reading_of(r, base);
        return x ? x->covers : std::string("(no reading)");
    };
    EXPECT_EQ(covers("DE N4A K K", "N4AKK"), "");
    EXPECT_EQ(covers("DE N4A R R", "N4ARR"), "");
    EXPECT_EQ(covers("DE N4A K R", "N4AKR"), "");
    EXPECT_EQ(covers("DE N4A T K", "N4ATK"), "N4A");  // a letter that is no sign-off still covers
}

// call-short-1: a call of three characters (a 1x1) and a cut number's shape need more evidence than other calls.
TEST(CallGrammar, ShortCallsAndCutNumberShapes) {
    for (const char* c : {"N4A", "W9W", "K1A", "W6S", "G2M"}) EXPECT_TRUE(is_short_call(c)) << c;
    for (const char* c : {"N4AA", "K1ABC", "4U1UN", "9A2CT", "W1"}) EXPECT_FALSE(is_short_call(c)) << c;
    // A digit, then A, N or T, then a digit: the CWT's members' numbers sent in cut digits (A 1, N 9, T 0).
    for (const char* c : {"2T7A", "3N4D", "5A3BOB", "5T7R", "2N7N", "4A7A"}) EXPECT_TRUE(is_cut_number_form(c)) << c;
    // Croatia's 9A and Japan's 7N and 8N are most real calls of that shape; other series, other shapes.
    for (const char* c : {"9A2CT", "7N3ORC", "8N3AZ", "4U1UN", "4X6TT", "1A0KM", "2E0ABC", "K1ABC", "3DA0RU"})
        EXPECT_FALSE(is_cut_number_form(c)) << c;
}

// A real 1x1 (a special-event call: N4A, W9W, K1A; the FCC's file holds none) that signs is reported as any call is: on two
// readings without a list, on one framed reading with a list that holds it.
TEST(CallSearch, ASignedOneByOneIsReportedOnTwoReadings) {
    auto known = std::make_shared<KnownCalls>();
    known->add("N4A");
    for (const auto& list : {std::shared_ptr<KnownCalls>{}, known}) {
        Stage s(CallSearchConfig{}, list);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "CQ DE N4A K ", 0.0);
        s.search.advance(30.0);
        EXPECT_EQ(s.row("N4A") != nullptr, list != nullptr);
        s.text(1, 1000.0, "CQ DE N4A K ", 40.0);
        s.search.advance(70.0);
        const CallRow* r = s.row("N4A");
        ASSERT_NE(r, nullptr);
        EXPECT_TRUE(r->framed);
        EXPECT_EQ(r->count, 2u);
    }
}

// Unsigned, an unlisted 1x1 needs short_points (3) points: two bare readings are not enough, three are. A listed one needs what any
// listed call needs, and with the bar at 0 (off) two are enough, as for any call.
TEST(CallSearch, AnUnsignedOneByOneNeedsThreePoints) {
    auto known = std::make_shared<KnownCalls>();
    known->add("K1B");
    const auto reported = [&](double short_points, int times, bool listed) {
        CallSearchConfig config;
        config.short_points = short_points;
        Stage s(config, listed ? known : nullptr);
        s.born(1, 1000.0);
        for (int i = 0; i < times; ++i) s.text(1, 1000.0, "K1B ", 20.0 * i);
        s.search.advance(20.0 * times + 30.0);
        return s.row("K1B") != nullptr;
    };
    const double bar = CallSearchConfig{}.short_points;
    EXPECT_FALSE(reported(bar, 2, false));
    EXPECT_TRUE(reported(bar, 3, false));
    EXPECT_TRUE(reported(bar, 2, true));
    EXPECT_TRUE(reported(0.0, 2, false));
    // A longer call is not affected.
    Stage s;
    s.born(1, 1000.0);
    for (int i = 0; i < 2; ++i) s.text(1, 1000.0, "K1BC ", 20.0 * i);
    s.search.advance(70.0);
    EXPECT_NE(s.row("K1BC"), nullptr);
}

// One signed reading lets a 1x1 pass at short_points_signed (2): a CQ and a bare repeat.
TEST(CallSearch, OneSignedReadingIsEnoughForAOneByOneAtTwoPoints) {
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "CQ W9W ", 0.0);
    s.text(1, 1000.0, "W9W ", 20.0);
    s.search.advance(60.0);
    EXPECT_NE(s.row("W9W"), nullptr);
}

// The CWT's exchange, a name and a member's number in cut digits (DREW 2T7A, 2071), is never signed, so unlisted it needs
// cut_number_points: one reading fewer is not enough, that many are. A real call of that shape that signs needs
// cut_number_points_signed (4A7A, Mexico, a signed reading and a bare one), and Croatia's 9A is outside the shape.
TEST(CallSearch, ACutNumbersShapeNeedsItsBar) {
    const CallSearchConfig defaults;
    const int bar = static_cast<int>(defaults.cut_number_points);
    ASSERT_GT(bar, 2);
    ASSERT_EQ(defaults.cut_number_points_signed, 2.0);
    const auto run = [](double form, int times) {
        CallSearchConfig config;
        config.cut_number_form = form;
        config.cheap_bare_nats = 0.0;  // 2T7A and 4T4T (14.65, 13.96 nats) are cheap: the plain bar of 2 is the one compared here
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 3000.0);
        s->born(3, 5000.0);
        s->born(4, 7000.0);
        for (int i = 0; i < times; ++i) s->text(1, 1000.0, "DREW 2T7A TU ", 20.0 * i);
        s->text(2, 3000.0, "CQ DE 4A7A K ", 0.0);
        s->text(2, 3000.0, "4A7A ", 20.0);
        for (int i = 0; i < 2; ++i) s->text(3, 5000.0, "9A2CT ", 20.0 * i);
        for (int i = 0; i < 2; ++i) s->text(4, 7000.0, "4T4T ", 20.0 * i);  // two bare readings: any other call would pass
        s->search.advance(20.0 * times + 60.0);
        return s;
    };
    const auto short_of = run(defaults.cut_number_form, bar - 1);
    EXPECT_EQ(short_of->row("2T7A"), nullptr);
    EXPECT_EQ(short_of->row("4T4T"), nullptr);
    EXPECT_NE(short_of->row("4A7A"), nullptr);
    EXPECT_NE(short_of->row("9A2CT"), nullptr);
    EXPECT_NE(run(defaults.cut_number_form, bar)->row("2T7A"), nullptr);
    // As any call (0): two bare readings are enough.
    const auto off = run(0.0, 2);
    EXPECT_NE(off->row("2T7A"), nullptr);
    EXPECT_NE(off->row("4T4T"), nullptr);
    // From a list only (1): the signed 4A7A is lost without one, and the number however often it is read.
    const auto listed_only = run(1.0, bar + 2);
    EXPECT_EQ(listed_only->row("2T7A"), nullptr);
    EXPECT_EQ(listed_only->row("4A7A"), nullptr);
    EXPECT_NE(listed_only->row("9A2CT"), nullptr);
}

// The review's case: a DX station running the CWT (CQ CWT 8T2BH, then TU 8T2BH TU). With cq_event_signed 0 (call-short-1's rule)
// CWT is no keyword, so it reads bare, and heard cut_number_points times bare it is reported; since calls-list-1's review the CQ
// and the event word sign it, so its CQ and one more reading are enough. A listed one needs what any listed call needs.
TEST(CallSearch, ADxStationRunningTheCwtIsReportedOnItsBar) {
    auto known = std::make_shared<KnownCalls>();
    known->add("8T2BH");
    const auto reported = [&](int times, bool listed, double event) {
        CallSearchConfig config;
        config.cq_event_signed = event;
        Stage s(config, listed ? known : nullptr);
        s.born(1, 1000.0);
        for (int i = 0; i < times; ++i) s.text(1, 1000.0, i == 0 ? "CQ CWT 8T2BH " : "TU 8T2BH ", 20.0 * i);
        s.search.advance(20.0 * times + 30.0);
        return s.row("8T2BH") != nullptr;
    };
    const int bar = static_cast<int>(CallSearchConfig{}.cut_number_points);
    EXPECT_FALSE(reported(bar - 1, false, 0.0));
    EXPECT_TRUE(reported(bar, false, 0.0));
    EXPECT_TRUE(reported(2, true, 0.0));
    EXPECT_FALSE(reported(1, false, 1.0));
    EXPECT_TRUE(reported(2, false, 1.0));
}

// A 1x1 named by another is held to the same bar: named twice it is not reported, three times it is.
TEST(CallSearch, AOneByOneNamedTwiceIsNotReportedButThreeTimesIs) {
    const auto reported = [](int times) {
        Stage s;
        s.born(1, 1000.0);
        for (int i = 0; i < times; ++i) s.text(1, 1000.0, "N4A DE K1ABC ", 20.0 * i);
        s.search.advance(20.0 * times + 30.0);
        return s.row("N4A") != nullptr;
    };
    EXPECT_FALSE(reported(2));
    EXPECT_TRUE(reported(3));
}

// Signed, for the bar, means a counted occurrence signed: inside the pooled window and not held by a variant at its place. A signed
// DE N4A K where N4AB, read four times, holds N4A does not lower the bar, so two bare readings elsewhere are not enough; a signed
// reading where nothing holds it does, with one bare reading. The List's Signed (CallRow::framed) counts every reading, held or not.
TEST(CallSearch, ASignedReadingHeldByAVariantDoesNotSignAOneByOne) {
    const auto run = [](double short_points, bool held) {
        CallSearchConfig config;
        config.short_points = short_points;
        config.pool_min_nats = 0.0;  // N4A (10.47 nats) pooled, the rule this tests (pool_min_nats: judged at one place by default)
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 5000.0);
        if (held) {
            for (int i = 0; i < 4; ++i) s->text(1, 1000.0, "DE N4AB K ", 20.0 * i);
            s->text(1, 1000.0, "DE N4A K ", 80.0);
            for (int i = 0; i < 2; ++i) s->text(2, 5000.0, "N4A ", 100.0 + 20.0 * i);
        } else {
            s->text(1, 1000.0, "DE N4A K ", 80.0);
            s->text(2, 5000.0, "N4A ", 100.0);
        }
        s->search.advance(200.0);
        return s;
    };
    const double bar = CallSearchConfig{}.short_points;
    EXPECT_EQ(run(bar, true)->row("N4A"), nullptr);
    EXPECT_NE(run(bar, true)->row("N4AB"), nullptr);
    const auto counted = run(bar, false);
    ASSERT_NE(counted->row("N4A"), nullptr);
    EXPECT_TRUE(counted->row("N4A")->framed);
    // With the bar at the signed value the held case passes on its two counted points, and its row shows Signed from the held reading.
    const auto lowered = run(CallSearchConfig{}.short_points_signed, true);
    ASSERT_NE(lowered->row("N4A"), nullptr);
    EXPECT_TRUE(lowered->row("N4A")->framed);
}

// The bar is the test that withdraws too (pooled): a 1x1 reported on three bare readings, one of them at a place where a variant then
// holds it, leaves the list with two left; with the bar off (0) two are enough and it stays.
TEST(CallSearch, TheOneByOnesBarAppliesOnWithdrawal) {
    for (const double short_points : {CallSearchConfig{}.short_points, 0.0}) {
        CallSearchConfig config;
        config.short_points = short_points;
        config.pool_min_nats = 0.0;  // N4A pooled, the rule this tests
        Stage s(config);
        s.born(1, 1000.0);
        s.born(2, 5000.0);
        for (int i = 0; i < 2; ++i) s.text(1, 1000.0, "N4A ", 20.0 * i);
        s.text(2, 5000.0, "N4A ", 40.0);
        s.search.advance(70.0);
        ASSERT_NE(s.row("N4A"), nullptr) << short_points;
        for (int i = 0; i < 4; ++i) s.text(2, 5000.0, "N4AB ", 100.0 + 20.0 * i);
        s.search.advance(200.0);
        EXPECT_NE(s.row("N4AB"), nullptr) << short_points;
        if (short_points > 0.0) {
            EXPECT_EQ(s.row("N4A"), nullptr);
            EXPECT_EQ(s.search.withdrawn(), 1u);
        } else {
            EXPECT_NE(s.row("N4A"), nullptr);
            EXPECT_EQ(s.search.withdrawn(), 0u);
        }
    }
}

// ---- The bars of the forms once from a list only (branch calls-list-1)

namespace {

// One form's bar: the call read bare `bare` times (20 s apart, one place), after a CQ that signs it when `signed_first`.
bool form_reported(const CallSearchConfig& config, std::shared_ptr<const KnownCalls> known, const std::string& call, int bare,
                   bool signed_first) {
    Stage s(config, std::move(known));
    s.born(1, 1000.0);
    double t = 0.0;
    if (signed_first) {
        s.text(1, 1000.0, "CQ " + call + " ", t);
        t += 20.0;
    }
    for (int i = 0; i < bare; ++i, t += 20.0) s.text(1, 1000.0, call + " ", t);
    s.search.advance(t + 30.0);
    return s.row(call) != nullptr;
}

struct FormCase {
    const char* call;
    double CallSearchConfig::*form;
    double CallSearchConfig::*points;
    double CallSearchConfig::*points_signed;
    double CallSearchConfig::*evidence;  // the form's evidence rule (calls-form-3), at 0 in the tests of calls-list-1's bars; or none
};

const FormCase kFormCases[] = {
    {"VK3FABC", &CallSearchConfig::unusual_form, &CallSearchConfig::unusual_points, &CallSearchConfig::unusual_points_signed, nullptr},
    {"C6AGU", &CallSearchConfig::prefix_digit_form, &CallSearchConfig::prefix_digit_points, &CallSearchConfig::prefix_digit_points_signed,
     &CallSearchConfig::truncation_evidence},
    {"DJ5NN", &CallSearchConfig::cw_word_form, &CallSearchConfig::cw_word_points, &CallSearchConfig::cw_word_points_signed,
     &CallSearchConfig::cw_word_evidence},
    {"TM100TF", &CallSearchConfig::special_form, &CallSearchConfig::special_points, &CallSearchConfig::special_points_signed, nullptr},
};

// The defaults with the form's evidence rule at 0: every occurrence counts, against the bars of calls-list-1.
CallSearchConfig every_occurrence(const FormCase& f) {
    CallSearchConfig c;
    if (f.evidence) c.*f.evidence = 0.0;
    return c;
}

}  // namespace

// Unlisted and bare, each form needs its *_points: one reading fewer is not enough, that many are (the owner's ruling, 2026-11-21:
// several repeats, no signature required). Every occurrence counted (the form's evidence rule at 0; the rules' own tests below).
TEST(FormBars, UnsignedBelowTheBarIsNotReportedAtTheBarItIs) {
    for (const FormCase& f : kFormCases) {
        const CallSearchConfig defaults = every_occurrence(f);
        ASSERT_EQ(defaults.*f.form, 2.0) << f.call;
        const int bar = static_cast<int>(defaults.*f.points);
        ASSERT_GT(bar, 2) << f.call;
        EXPECT_FALSE(form_reported(defaults, nullptr, f.call, bar - 1, false)) << f.call;
        EXPECT_TRUE(form_reported(defaults, nullptr, f.call, bar, false)) << f.call;
    }
}

// One counted signed reading lowers the bar to *_points_signed (3): a CQ and two bare repeats are enough, a CQ and one are not; and
// the bar is the setting: at 2, a CQ and one repeat are enough. Every occurrence counted, as above.
TEST(FormBars, ASignedReadingLowersTheBar) {
    for (const FormCase& f : kFormCases) {
        const CallSearchConfig defaults = every_occurrence(f);
        const int signed_bar = static_cast<int>(defaults.*f.points_signed);
        ASSERT_EQ(signed_bar, 3) << f.call;
        ASSERT_LT(signed_bar, static_cast<int>(defaults.*f.points)) << f.call;
        EXPECT_FALSE(form_reported(defaults, nullptr, f.call, signed_bar - 2, true)) << f.call;
        EXPECT_TRUE(form_reported(defaults, nullptr, f.call, signed_bar - 1, true)) << f.call;
        CallSearchConfig lower = every_occurrence(f);
        lower.*f.points_signed = 2.0;
        EXPECT_FALSE(form_reported(lower, nullptr, f.call, 0, true)) << f.call;
        EXPECT_TRUE(form_reported(lower, nullptr, f.call, 1, true)) << f.call;
    }
}

// Listed, a form needs only what any listed call needs (points_known_bare, 2, bare); from a list only (1) it is never reported
// unlisted however often it is read; as any call (0), two bare readings are enough.
TEST(FormBars, TheListsLowerBarListOnlyAndAnyCall) {
    for (const FormCase& f : kFormCases) {
        const CallSearchConfig defaults;
        const int bar = static_cast<int>(defaults.*f.points);
        auto known = std::make_shared<KnownCalls>();
        known->add(f.call);
        EXPECT_TRUE(form_reported(defaults, known, f.call, 2, false)) << f.call;
        CallSearchConfig listed_only;
        listed_only.*f.form = 1.0;
        EXPECT_FALSE(form_reported(listed_only, nullptr, f.call, bar + 2, true)) << f.call;
        EXPECT_TRUE(form_reported(listed_only, known, f.call, 2, false)) << f.call;
        CallSearchConfig any;
        any.*f.form = 0.0;
        EXPECT_TRUE(form_reported(any, nullptr, f.call, 2, false)) << f.call;
    }
}

// A form set to a list only and held from before the list was taken away is not reported unlisted.
TEST(FormBars, AListOnlyFormHeldWhenTheListGoesIsNotReported) {
    auto known = std::make_shared<KnownCalls>();
    known->add("C6AGU");
    CallSearchConfig config;
    config.prefix_digit_form = 1.0;
    Stage s(config, known);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "C6AGU ", 0.0);
    s.search.advance(30.0);
    s.search.set_known(nullptr);
    s.text(1, 1000.0, "C6AGU ", 40.0);
    s.search.advance(80.0);
    EXPECT_EQ(s.row("C6AGU"), nullptr);
}

// Unlisted, such a form counts only whole and glued words (form_whole_words 1): a special form read joined (TM1 00TF, as the joined
// pieces of grid squares and serial numbers make them) is never a candidate however often; whole, the same call passes its bar.
// Listed, or with form_whole_words 0, joined readings count.
TEST(FormBars, JoinedReadingsOfAFormWithItsOwnBarDoNotCountUnlisted) {
    const auto reported = [](CallSearchConfig config, std::shared_ptr<const KnownCalls> known, const std::string& text, int times) {
        Stage s(config, std::move(known));
        s.born(1, 1000.0);
        for (int i = 0; i < times; ++i) s.text(1, 1000.0, text + " ", 20.0 * i);
        s.search.advance(20.0 * times + 30.0);
        return s.row("TM100TF") != nullptr;
    };
    const CallSearchConfig defaults;
    ASSERT_EQ(defaults.form_whole_words, 1.0);
    const int many = static_cast<int>(defaults.special_points) + 3;
    EXPECT_FALSE(reported(defaults, nullptr, "TM1 00TF", many));
    EXPECT_TRUE(reported(defaults, nullptr, "TM100TF", static_cast<int>(defaults.special_points)));
    CallSearchConfig every;
    every.form_whole_words = 0.0;
    EXPECT_TRUE(reported(every, nullptr, "TM1 00TF", many));
    auto known = std::make_shared<KnownCalls>();
    known->add("TM100TF");
    EXPECT_TRUE(reported(defaults, known, "TM1 00TF", 3));
}

// A keyword run onto 5NN (UR5NN, TU5NN), unlisted, needs a counted signed reading (keyword_report_signed): a runner's UR 5NN read
// as one word in every exchange is not reported however often; signed (DE UR5NN K) it passes the CW word's signed bar. Another word
// of CW (DJ5NN) is not affected, and with the setting at 0 the bar alone decides.
TEST(FormBars, AKeywordRunOntoTheReportNeedsASignedReading) {
    const auto reported = [](CallSearchConfig config, const std::string& call, int bare, bool signed_first) {
        return form_reported(config, nullptr, call, bare, signed_first);
    };
    const CallSearchConfig defaults;
    ASSERT_EQ(defaults.keyword_report_signed, 1.0);
    const int bar = static_cast<int>(defaults.cw_word_points);
    for (const char* call : {"UR5NN", "TU5NN"}) {
        EXPECT_FALSE(reported(defaults, call, bar + 5, false)) << call;
        EXPECT_TRUE(reported(defaults, call, static_cast<int>(defaults.cw_word_points_signed) - 1, true)) << call;
    }
    EXPECT_TRUE(reported(defaults, "DJ5NN", bar, false));
    CallSearchConfig off;
    off.keyword_report_signed = 0.0;
    EXPECT_TRUE(reported(off, "UR5NN", bar, false));
}

// An unlisted call of such a form holds a rival back only once reported (form_rival_reported 1): E7R (a prefix-digit form) read one
// time short of its bar, never reported, does not hold EE7R, read three times at the same place, and EE7R is reported; at 0 E7R holds
// it and, short of its own bar, is not reported either: the 2026-11-18 CWT's case of E5EB and G5EB.
TEST(FormBars, AFormBelowItsBarHoldsNothingBack) {
    const int below = static_cast<int>(CallSearchConfig{}.prefix_digit_points) - 1;
    const auto run = [below](double rule) {
        CallSearchConfig config;
        config.form_rival_reported = rule;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < below; ++i) s->text(1, 1000.0, "E7R ", 20.0 * i);
        for (int i = 0; i < 3; ++i) s->text(1, 1000.0, "EE7R ", 20.0 * below + 10.0 + 20.0 * i);
        s->search.advance(20.0 * below + 100.0);
        return s;
    };
    ASSERT_EQ(CallSearchConfig{}.form_rival_reported, 1.0);
    const auto rule = run(1.0);
    EXPECT_NE(rule->row("EE7R"), nullptr);
    EXPECT_EQ(rule->row("E7R"), nullptr);
    const auto off = run(0.0);
    EXPECT_EQ(off->row("EE7R"), nullptr);
    EXPECT_EQ(off->row("E7R"), nullptr);
}

// ---- Regression tests from the review of calls-list-1: a form call's evidence is not weighed down

namespace {

// `strong` read `n_strong` times bare, `weak` read `n_weak` times bare, interleaved at one place; optionally `strong` signed once
// first (CQ). Returns {strong reported, weak reported}.
std::pair<bool, bool> probe_pair(const CallSearchConfig& config, const std::string& strong, int n_strong, const std::string& weak,
                                 int n_weak, bool strong_signed = false) {
    Stage s(config);
    s.born(1, 1000.0);
    double t = 0.0;
    if (strong_signed) {
        s.text(1, 1000.0, "CQ " + strong + " ", t);
        t += 20.0;
        --n_strong;
    }
    for (int i = 0; i < std::max(n_strong, n_weak); ++i) {
        if (i < n_strong) {
            s.text(1, 1000.0, strong + " ", t);
            t += 20.0;
        }
        if (i < n_weak) {
            s.text(1, 1000.0, weak + " ", t);
            t += 20.0;
        }
    }
    s.search.advance(t + 30.0);
    return {s.row(strong) != nullptr, s.row(weak) != nullptr};
}

}  // namespace

// The owner's N1MM, read 10 times, beside a fragment N1M read 3 times: N1MM is reported and N1M, a 1x1 at its bar of 3, is held.
// (With the review's weight of 2 / 8, N1MM lost and N1M was reported.)
TEST(FormBarsReview, N1mmReadTenTimesBeatsN1mReadThree) {
    const auto r = probe_pair(CallSearchConfig{}, "N1MM", 10, "N1M", 3);
    EXPECT_TRUE(r.first);
    EXPECT_FALSE(r.second);
}

// VK3FABC signed once and read 12 times in all, beside VK3FAB (a fragment) read 4 times bare: VK3FABC is reported.
TEST(FormBarsReview, AnUnusualCallReadTwelveTimesBeatsItsFragmentReadFour) {
    const auto r = probe_pair(CallSearchConfig{}, "VK3FABC", 12, "VK3FAB", 4, true);
    EXPECT_TRUE(r.first);
    EXPECT_FALSE(r.second);
}

// E7DX (prefix-digit) read 8, 20 and 40 times beside E77DX (an ordinary form) read 3, 6 and 11 times: E7DX is reported every time.
TEST(FormBarsReview, MoreEvidenceWins) {
    for (const int n : {8, 20, 40}) {
        const int weak = n / 4 + 1;
        const auto r = probe_pair(CallSearchConfig{}, "E7DX", n, "E77DX", weak);
        EXPECT_TRUE(r.first) << n;
        EXPECT_FALSE(r.second) << n;
    }
}

// Withdrawal: N1MM reported on 10 readings, then N1M read 3 times: N1MM stays, N1M is not reported.
TEST(FormBarsReview, AReportedFormCallIsNotWithdrawnByAWeakerFragment) {
    Stage s;
    s.born(1, 1000.0);
    double t = 0.0;
    for (int i = 0; i < 10; ++i, t += 20.0) s.text(1, 1000.0, "N1MM ", t);
    s.search.advance(t + 15.0);
    ASSERT_NE(s.row("N1MM"), nullptr);
    for (int i = 0; i < 3; ++i, t += 20.0) s.text(1, 1000.0, "N1M ", t + 20.0);
    s.search.advance(t + 60.0);
    EXPECT_NE(s.row("N1MM"), nullptr);
    EXPECT_EQ(s.row("N1M"), nullptr);
}

// A call of two forms takes the higher bar: E7R (1x1 and prefix-digit), 5N55N (a cut number's shape and a special form), E5NN (a
// prefix-digit form and a word of CW); signed, the higher signed bar too: one signed reading and two bare are enough for each, and
// E5NN's one and one not. K3S, once a word of CW too, is a 1x1 only since the owner's ruling of 2026-11-22: three bare.
// Every occurrence counted (the evidence rules at 0).
TEST(FormBarsReview, TwoFormsTakeTheHigherBar) {
    const auto reported = [](const std::string& call, int bare, bool signed_first) {
        CallSearchConfig config;
        config.truncation_evidence = 0.0;
        config.cw_word_evidence = 0.0;
        Stage s(config);
        s.born(1, 1000.0);
        double t = 0.0;
        if (signed_first) {
            s.text(1, 1000.0, "CQ " + call + " ", t);
            t += 20.0;
        }
        for (int i = 0; i < bare; ++i, t += 20.0) s.text(1, 1000.0, call + " ", t);
        s.search.advance(t + 30.0);
        return s.row(call) != nullptr;
    };
    const CallSearchConfig d;
    const int prefix_digit = static_cast<int>(std::max(d.prefix_digit_points, d.short_points));
    const int special = static_cast<int>(std::max(d.special_points, d.cut_number_points));
    const int cw_word = static_cast<int>(std::max(d.cw_word_points, d.prefix_digit_points));
    EXPECT_FALSE(reported("E7R", prefix_digit - 1, false));
    EXPECT_TRUE(reported("E7R", prefix_digit, false));
    EXPECT_TRUE(reported("E7R", 2, true));
    EXPECT_FALSE(reported("5N55N", special - 1, false));
    EXPECT_TRUE(reported("5N55N", special, false));
    EXPECT_TRUE(reported("5N55N", 2, true));
    EXPECT_FALSE(reported("E5NN", cw_word - 1, false));
    EXPECT_TRUE(reported("E5NN", cw_word, false));
    EXPECT_TRUE(reported("E5NN", 2, true));
    EXPECT_FALSE(reported("E5NN", 1, true));
    EXPECT_FALSE(reported("K3S", static_cast<int>(d.short_points) - 1, false));
    EXPECT_TRUE(reported("K3S", static_cast<int>(d.short_points), false));
}

// A keyword before 5NN (K5NN, an issued US call; GM5NN, ES5NN, OM5NN, UR5NN, calls' forms of Scotland, Estonia, Slovakia, Ukraine)
// running the CWT (CQ CWT call): with cq_event_signed 1 the CQ and the event word sign it, so it is reported; at 0 it reads bare and
// keyword_report_signed keeps it off the list however often. CQ and the call twice more is enough either way.
TEST(FormBarsReview, AKeywordBefore5nnRunningTheCwtIsReportedWhenTheEventWordSigns) {
    for (const char* call : {"K5NN", "GM5NN", "ES5NN", "OM5NN", "UR5NN"}) {
        for (const double event : {1.0, 0.0}) {
            CallSearchConfig config;
            config.cq_event_signed = event;
            Stage s(config);
            s.born(1, 1000.0);
            for (int i = 0; i < 20; ++i) s.text(1, 1000.0, std::string("CQ CWT ") + call + " 73 ", 20.0 * i);
            s.search.advance(20.0 * 20 + 30.0);
            EXPECT_EQ(s.row(call) != nullptr, event != 0.0) << call << " " << event;
        }
        Stage t;
        t.born(1, 1000.0);
        t.text(1, 1000.0, std::string("CQ ") + call + " ", 0.0);
        t.text(1, 1000.0, std::string(call) + " ", 20.0);
        t.text(1, 1000.0, std::string(call) + " ", 40.0);
        t.search.advance(80.0);
        EXPECT_NE(t.row(call), nullptr) << call;
    }
}

// CQ and one event word sign the call after it (CQ CWT 8T2BH: the review of call-short-1's DX station running the CWT), whole,
// glued after a stray, or past a stray E; not two words back (CQ CWT JOHN K1ABC), not another word (CQ JOHN K1ABC), and with
// cq_event 0 not at all.
TEST(FormBarsReview, CqAndAnEventWordSignTheCall) {
    const auto role = [](const std::string& text, const std::string& call, int event) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.cq_event = event;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.base == call) return r.role;
        return Role::Named;  // not read: no test below expects it
    };
    EXPECT_EQ(role("CQ CWT 8T2BH", "8T2BH", 1), Role::Sender);
    EXPECT_EQ(role("CQ SST W1AW", "W1AW", 1), Role::Sender);
    EXPECT_EQ(role("CQ CWT E K5NN", "K5NN", 1), Role::Sender);
    EXPECT_EQ(role("CQ SKCC N1MM N1MM", "N1MM", 1), Role::Sender);
    EXPECT_EQ(role("CQ CWT 8T2BH", "8T2BH", 0), Role::Unknown);
    EXPECT_EQ(role("CQ JOHN K1ABC", "K1ABC", 1), Role::Unknown);
    EXPECT_EQ(role("CQ CWT JOHN K1ABC", "K1ABC", 1), Role::Unknown);
    EXPECT_EQ(role("TU CWT K1ABC", "K1ABC", 1), Role::Unknown);
    // A word named stays named: CQ CWT K1ABC DE W1AW.
    EXPECT_EQ(role("CQ CWT K1ABC DE W1AW", "K1ABC", 1), Role::Named);
    EXPECT_TRUE(is_cq_event_word("CWT"));
    EXPECT_FALSE(is_cq_event_word("JOHN"));
}

// BK run together ({BK}, one symbol) in every placement: glued before and after a call, at the text's start and end, beside DE and K; and as a keyword it reads
// every call as <BT> in its place did, so the change is the word's only.
TEST(FormBarsReview, BkEveryPlacement) {
    const auto texts = [](const std::string& text) {
        std::string out;
        for (const Word& w : words_of(symbols(text))) out += "[" + w.text + "]";
        return out;
    };
    const auto same = [](const std::string& a, const std::string& b) {
        const auto x = readings(a), y = readings(b);
        if (x.size() != y.size()) return false;
        for (std::size_t i = 0; i < x.size(); ++i)
            if (x[i].base != y[i].base || x[i].role != y[i].role || x[i].reading != y[i].reading) return false;
        return true;
    };
    EXPECT_EQ(texts("W1AW{BK}"), "[W1AW][BK]");
    EXPECT_EQ(texts("{BK}W1AW"), "[BK][W1AW]");
    EXPECT_EQ(texts("{BK} DE W1AW K"), "[BK][DE][W1AW][K]");
    EXPECT_EQ(texts("DE{BK}W1AW"), "[DE][BK][W1AW]");
    EXPECT_EQ(texts("K{BK}"), "[K][BK]");
    EXPECT_EQ(texts("{BK}{BK}"), "[BK][BK]");
    EXPECT_TRUE(same("W1AW{BK}", "W1AW BK"));
    EXPECT_TRUE(same("{BK}W1AW K", "BK W1AW K"));
    EXPECT_TRUE(same("DE W1AW{BK}", "DE W1AW BK"));
    EXPECT_TRUE(same("K1ABC{BK}DE W1AW K", "K1ABC BK DE W1AW K"));
    EXPECT_TRUE(same("W1AW K{BK}", "W1AW K BK"));
    EXPECT_TRUE(same("W 1 AW {BK} X", "W 1 AW <BT> X"));
    EXPECT_TRUE(same("DE W1AW {BK}", "DE W1AW <BT>"));
    EXPECT_TRUE(same("N1MM {BK}", "N1MM <BT>"));
}

TEST(FormBars, TheDefaults) {
    const CallSearchConfig d;
    for (const FormCase& f : kFormCases) {
        EXPECT_EQ(d.*f.form, 2.0) << f.call;
        EXPECT_EQ(d.*f.points_signed, 3.0) << f.call;
    }
    EXPECT_EQ(d.unusual_points, 4.0);
    EXPECT_EQ(d.prefix_digit_points, 4.0);
    EXPECT_EQ(d.cw_word_points, 4.0);
    EXPECT_EQ(d.special_points, 4.0);
    EXPECT_EQ(d.form_whole_words, 1.0);
    EXPECT_EQ(d.keyword_report_signed, 1.0);
    EXPECT_EQ(d.form_rival_reported, 1.0);
    EXPECT_EQ(d.cq_event_signed, 1.0);
    EXPECT_EQ(d.cq_max_gap_spaces, 10.0);
    EXPECT_EQ(d.cq_exchange_rule, 0.0);
    // frames-1: the loose frames on, the buffer off, the cheap bar off (the coordinator's ruling on frames-1's review).
    EXPECT_EQ(d.frame_near_keyword, 1.0);
    EXPECT_EQ(d.frame_gap, 1.0);
    EXPECT_EQ(d.frame_fragment, 1.0);
    EXPECT_EQ(d.frame_pair, 1.0);
    EXPECT_EQ(d.frame_exchange, 1.0);
    EXPECT_EQ(d.frame_sign_off, 1.0);
    EXPECT_EQ(d.frame_buffer_chars, 0.0);
    EXPECT_EQ(d.loose_frames, 1.0);
    EXPECT_EQ(d.cheap_bare_nats, 0.0);
}

// ---- BK run together, the abbreviation BK as one symbol (branches calls-list-1, bk-text-1)

// The decoder's BK run together ({BK}) is the word BK: words_of gives BK, and a call beside it reads as beside BK, with the same role.
TEST(BkAsAKeyword, BkRunTogetherIsTheWordBk) {
    const std::vector<DecodedSymbol> s = symbols("DE N1MM {BK} <AR>");
    const std::vector<Word> w = words_of(s);
    ASSERT_EQ(w.size(), 4u);
    EXPECT_EQ(w[2].text, "BK");
    EXPECT_EQ(w[3].text, "<AR>");  // a prosign stays a prosign
    const auto same = [](const std::string& a, const std::string& b) {
        const auto x = readings(a), y = readings(b);
        if (x.size() != y.size()) return false;
        for (std::size_t i = 0; i < x.size(); ++i)
            if (x[i].base != y[i].base || x[i].role != y[i].role || x[i].reading != y[i].reading) return false;
        return true;
    };
    EXPECT_TRUE(same("DE N1MM {BK}", "DE N1MM BK"));
    EXPECT_TRUE(same("N1MM {BK}", "N1MM BK"));
    EXPECT_TRUE(same("K1ABC DE W1AW {BK}", "K1ABC DE W1AW BK"));
    EXPECT_TRUE(has(readings("DE N1MM {BK}"), "N1MM", Role::Sender));
    EXPECT_TRUE(has(readings("N1MM {BK}"), "N1MM", Role::Unknown));
}

// The stage: N1MM signed and sent with BK run together three times is reported exactly as with BK (any call's bar; a word of CW's, signed 3
// points, before the owner's ruling of 2026-11-22).
TEST(BkAsAKeyword, TheStageReadsBkRunTogetherAndApartAlike) {
    const auto rows = [](const std::string& bk) {
        Stage s;
        s.born(1, 1000.0);
        s.text(1, 1000.0, "DE N1MM " + bk + " ", 0.0);
        s.text(1, 1000.0, "N1MM " + bk + " ", 20.0);
        s.text(1, 1000.0, "N1MM " + bk + " ", 40.0);
        s.search.advance(80.0);
        std::vector<std::tuple<std::string, std::uint32_t, double, bool>> out;
        for (const CallRow& r : s.search.calls()) out.emplace_back(r.base, r.count, r.points, r.framed);
        return out;
    };
    const auto together = rows("{BK}");
    ASSERT_EQ(together.size(), 1u);
    EXPECT_EQ(std::get<0>(together[0]), "N1MM");
    EXPECT_EQ(together, rows("BK"));
    EXPECT_EQ(together, rows("<BK>"));  // the symbol "<BK>" of an event log written before bk-text-1 reads the same
}

TEST(CallSearch, TheShortCallDefaults) {
    EXPECT_EQ(CallSearchConfig{}.short_points, 3.0);
    EXPECT_EQ(CallSearchConfig{}.short_points_signed, 2.0);
    EXPECT_EQ(CallSearchConfig{}.cut_number_form, 2.0);
    EXPECT_EQ(CallSearchConfig{}.cut_number_points, 5.0);
    EXPECT_EQ(CallSearchConfig{}.cut_number_points_signed, 2.0);
}

// ---- The evidence each form's bar weighs (branch calls-form-3): evidence adjusts a bar, and no reading is excluded outright

namespace {

// Symbols with Morse-like gaps, from t_s on: each character 0.08 s, a letter gap 0.06 s, a space a word space (a " " symbol over a
// gap of 0.14 s), and a '|' a gap of 0.12 s between two characters with no word space: a word space the decoder read as a letter gap.
std::vector<DecodedSymbol> spaced(const std::string& text, double t_s) {
    std::vector<DecodedSymbol> out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == ' ') {
            out.push_back({" ", 1.0f, t_s, t_s + 0.14});
            t_s += 0.14;
            continue;
        }
        if (text[i] == '|') {
            t_s += 0.06;  // with the letter gap below, 0.12 s
            continue;
        }
        if (!out.empty() && out.back().text != " ") t_s += 0.06;
        out.push_back({std::string(1, text[i]), 1.0f, t_s, t_s + 0.08});
        t_s += 0.08;
    }
    return out;
}

}  // namespace

// The owner's DL3I-like case: a station signing DL3I, read five times, and read sometimes without its D as L3I (signed once, read
// four times in all) on the same carrier. DL3I is reported; L3I's readings there, inside a reported call that contains it (within
// truncation_hz and truncation_s), count at contained_weight (0.5) and do not lower the bar as signed, so four of them are not
// enough, while eight are: a fragment is weighed down, never excluded. A real L3I elsewhere in the band, read four times, is
// reported beside DL3I's fragments. Read six times there, L3I weighs 3 and is not reported; counting every occurrence in full
// (truncation_evidence 0), its six readings pass and, more than DL3I's five, take DL3I's place.
TEST(FormEvidence, AFragmentOfAReportedCallOnItsCarrierIsWeighedDown) {
    const auto run = [](double evidence, int fragments, int elsewhere) {
        CallSearchConfig config;
        config.truncation_evidence = evidence;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 5000.0);
        s->text(1, 1000.0, "CQ DE DL3I DL3I K ", 0.0);
        for (int i = 0; i < fragments; ++i) s->text(1, 1000.0, i == 1 ? "DE L3I K " : "TU L3I ", 10.0 + 10.0 * i);
        for (int i = 0; i < 3; ++i) s->text(1, 1000.0, "TU DL3I ", 10.0 + 10.0 * (fragments + i));
        for (int i = 0; i < elsewhere; ++i) s->text(2, 5000.0, "TU L3I ", 15.0 + 10.0 * i);
        s->search.advance(200.0);
        return std::make_pair(s->row("DL3I") != nullptr, s->row("L3I") != nullptr);
    };
    const CallSearchConfig d;
    ASSERT_EQ(d.truncation_evidence, 1.0);
    ASSERT_EQ(d.contained_weight, 0.5);
    EXPECT_EQ(run(1.0, 4, 0), std::make_pair(true, false));
    EXPECT_TRUE(run(1.0, 8, 0).second);
    EXPECT_EQ(run(1.0, 4, 4), std::make_pair(true, true));
    EXPECT_FALSE(run(1.0, 6, 0).second);
    EXPECT_TRUE(run(0.0, 6, 0).second);
}

// A 1x1 fragment reported before its longer call (KN4KX read as N4K four times bare) leaves when the longer call is reported on
// its carrier within truncation_s, its four readings then weighing 2 points against its bar of 3: the containment alone makes it
// fail. Another N4K, 4 kHz away, read as often, stays.
TEST(FormEvidence, AFragmentReportedFirstLeavesWhenItsLongerCallIsReported) {
    const auto run = [](double evidence, double fragment_hz) {
        CallSearchConfig config;
        config.truncation_evidence = evidence;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, fragment_hz);
        for (int i = 0; i < 4; ++i) s->text(2, fragment_hz, "TU N4K ", 20.0 * i);
        s->search.advance(100.0);
        EXPECT_NE(s->row("N4K"), nullptr) << evidence << " " << fragment_hz;
        s->text(1, 1000.0, "CQ DE KN4KX KN4KX K ", 110.0);
        s->search.advance(160.0);
        EXPECT_NE(s->row("KN4KX"), nullptr) << evidence << " " << fragment_hz;
        return s->row("N4K") != nullptr;
    };
    EXPECT_FALSE(run(1.0, 1000.0));
    EXPECT_TRUE(run(1.0, 5000.0));
    EXPECT_TRUE(run(0.0, 1000.0));
}

// A C6AGU-like caller (prefix-digit) with no call containing it: every reading counts in full against the bar of calls-list-1 (4,
// 3 with a signed reading), which a lower bar would have changed for the worse (calls-form-3: a generated false call, measured):
// heard twice, bare or once signed, it is not reported; four times bare, or three with one signed, it is.
TEST(FormEvidence, ACallerWithNoContainingCallNeedsItsBar) {
    const auto run = [](int bare, bool signed_first) {
        Stage s;
        s.born(1, 1000.0);
        double t = 0.0;
        if (signed_first) {
            s.text(1, 1000.0, "DE C6AGU K ", t);
            t += 20.0;
        }
        for (int i = 0; i < bare; ++i, t += 20.0) s.text(1, 1000.0, "TU C6AGU 5NN ", t);
        s.search.advance(t + 30.0);
        return s.row("C6AGU") != nullptr;
    };
    EXPECT_FALSE(run(2, false));
    EXPECT_FALSE(run(1, true));
    EXPECT_FALSE(run(3, false));
    EXPECT_TRUE(run(4, false));
    EXPECT_TRUE(run(2, true));
}

// K1ABC followed by K never gives K1ABCK: a US call has at most three letters after its digit (no call's form). The join form has no
// rule of its own (calls-form-3 measured one, weighing a reading with a long gap before a last K, R, E, I or T, and dropped it:
// it changed no call on any replay or generated set): a real call ending in K whose gap before the K the decoder stretched (the
// review's VK3FAB|K) is reported on its bar, four bare readings or a signed one and two more, as any call of the form.
TEST(FormEvidence, ACallEndingInKWithALongGapNeedsOnlyItsBar) {
    EXPECT_FALSE(is_call("K1ABCK"));
    const auto first_reported = [](bool signed_first) {
        for (int n = 1; n <= 10; ++n) {
            Stage s;
            s.born(1, 1000.0);
            double t = 0.0;
            if (signed_first) {
                s.symbols_text(1, 1000.0, spaced("CQ DE VK3FAB|K ", t));
                t += 20.0;
            }
            for (int i = 0; i < n; ++i, t += 20.0) s.symbols_text(1, 1000.0, spaced("TU VK3FAB|K 5NN ", t));
            s.search.advance(t + 30.0);
            if (s.row("VK3FABK")) return n;
        }
        return 0;
    };
    EXPECT_EQ(first_reported(false), static_cast<int>(CallSearchConfig{}.unusual_points));
    EXPECT_EQ(first_reported(true), static_cast<int>(CallSearchConfig{}.unusual_points_signed) - 1);
    Stage s;
    s.born(1, 1000.0);
    for (int i = 0; i < 4; ++i) s.symbols_text(1, 1000.0, spaced("CQ DE K1ABC|K ", 20.0 * i));
    s.search.advance(120.0);
    EXPECT_EQ(s.row("K1ABCK"), nullptr);
    EXPECT_NE(s.row("K1ABC"), nullptr);
}

// Running text that names a logger and an antenna with a call's form: since the owner's ruling (2026-11-22, "No on keeping the list
// of calls for now") they are calls of their own shapes, so read twice (any call's bar) they are reported, once not, with the frame
// rule or without: the ruling's cost, which the false-call checks on casual-QSO recordings measure. With the cheap bar
// (cheap_bare_nats 16, a variant) K9AY (15.34 nats as noise text) and N1MM (13.26), read bare, need three readings.
TEST(FormEvidence, RunningTextCountsAsBefore) {
    const auto run = [](double evidence, int times, double cheap = 0.0) {
        CallSearchConfig config;
        config.cw_word_evidence = evidence;
        config.cheap_bare_nats = cheap;
        Stage s(config);
        s.born(1, 1000.0);
        for (int i = 0; i < times; ++i) s.text(1, 1000.0, "RIG HR IS K3 ES ANT IS K9AY LOOP ES LOG IS N1MM LOGGER HW ", 20.0 * i);
        s.search.advance(20.0 * times + 40.0);
        std::vector<std::string> out;
        for (const CallRow& r : s.search.calls()) out.push_back(r.base);
        std::sort(out.begin(), out.end());
        return out;
    };
    for (const double evidence : {1.0, 0.0}) {
        EXPECT_TRUE(run(evidence, 1).empty()) << evidence;
        EXPECT_EQ(run(evidence, 2), (std::vector<std::string>{"K9AY", "N1MM"})) << evidence;
        EXPECT_TRUE(run(evidence, 2, 16.0).empty()) << evidence;
        EXPECT_EQ(run(evidence, 3, 16.0), (std::vector<std::string>{"K9AY", "N1MM"})) << evidence;
    }
}

// A 5NN word that is a call (DJ5NN, a German call's shape and in MASTER.SCP), in the frames of an ordinary QSO
// (CallReading::qso_frame: DE before or after, or sent twice): framed occurrences from two overs (cw_word_frame_overs) are enough,
// W1AW DE DJ5NN K and then DJ5NN DE W1AW on W1AW's carrier; one over is not, however framed (K1ABC DE DJ5NN DJ5NN K). Calling CQ it
// passes on the signed bar (3): one CQ CQ DE DJ5NN DJ5NN K is 2 signed points, two are 4. Named with a report (DJ5NN 5NN) it needs
// the bar of every reading: four, not two. Without the rule (cw_word_evidence 0) the two overs are not enough.
TEST(FormEvidence, A5nnCallInTwoOversOfAQsoIsReportedSooner) {
    const auto run = [](double evidence, const std::vector<std::pair<double, std::string>>& texts) {
        CallSearchConfig config;
        config.cw_word_evidence = evidence;
        Stage s(config);
        s.born(1, 1000.0);
        s.born(2, 1100.0);
        double end = 0.0;
        for (const auto& [hz, text] : texts) {
            s.text(hz == 1000.0 ? 1 : 2, hz, text, end);
            end += 20.0;
        }
        s.search.advance(end + 40.0);
        return s.row("DJ5NN") != nullptr;
    };
    const CallSearchConfig d;
    ASSERT_EQ(d.cw_word_frame_overs, 2.0);
    ASSERT_EQ(d.over_gap_s, 10.0);
    EXPECT_TRUE(run(1.0, {{1000.0, "W1AW DE DJ5NN K "}, {1100.0, "DJ5NN DE W1AW R TNX "}}));
    EXPECT_FALSE(run(0.0, {{1000.0, "W1AW DE DJ5NN K "}, {1100.0, "DJ5NN DE W1AW R TNX "}}));
    EXPECT_FALSE(run(1.0, {{1000.0, "K1ABC DE DJ5NN DJ5NN K "}}));
    EXPECT_FALSE(run(1.0, {{1000.0, "CQ CQ DE DJ5NN DJ5NN K "}}));
    EXPECT_TRUE(run(1.0, {{1000.0, "CQ CQ DE DJ5NN DJ5NN K "}, {1000.0, "CQ CQ DE DJ5NN DJ5NN K "}}));
    EXPECT_FALSE(run(1.0, {{1000.0, "DJ5NN 5NN 5 "}, {1000.0, "DJ5NN 5NN 5 "}}));
    EXPECT_TRUE(run(1.0, {{1000.0, "DJ5NN 5NN 5 "}, {1000.0, "DJ5NN 5NN 5 "}, {1000.0, "DJ5NN 5NN 5 "}, {1000.0, "DJ5NN 5NN 5 "}}));
    // The frames, reading by reading: DE either side, or sent twice; a sign-off after the word alone is none.
    const auto frame = [](const std::string& text) {
        for (const CallReading& r : readings(text))
            if (r.base == "DJ5NN") return r.qso_frame;
        return false;
    };
    EXPECT_TRUE(frame("DE DJ5NN"));
    EXPECT_TRUE(frame("DJ5NN DE K1ABC"));
    EXPECT_TRUE(frame("DJ5NN DJ5NN"));
    EXPECT_FALSE(frame("DJ5NN BK"));
    EXPECT_FALSE(frame("DJ5NN K"));
    EXPECT_FALSE(frame("DJ5NN <SK>"));
    EXPECT_FALSE(frame("IS DJ5NN LOGGER"));
    EXPECT_FALSE(frame("DJ5NN 5NN"));
}

// The review's conversation probes (calls-form-3). The 5NN words, sent twice in one over or before a sign-off, are not reported,
// with the frame rule or without: a word sent twice in one over is one over, a sign-off after it no frame. The rigs', antennas'
// and loggers' names are calls of their own shapes since the owner's ruling (2026-11-22), so these are measurements, the ruling's
// cost: sent twice in one over (G5RV G5RV, N1MM N1MM, W2DU W2DU: two readings, framed by the repeat), each is reported at any
// call's bar of 2, and G5RV, K9AY and HF6V (a Polish call's shape) read once in each of two overs too; once only (ANT HR IS G5RV K,
// DE N1MM) none is.
TEST(FormEvidence, TheReviewsConversationProbes) {
    const std::vector<std::tuple<std::string, std::vector<std::string>, bool>> cases = {
        {"NN5NN", {"UR NN5NN NN5NN "}, false},
        {"RR5NN", {"RR5NN K ", "RR5NN K "}, false},
        {"E5NN", {"UR E5NN E5NN "}, false},
        {"G5RV", {"UR RST 579 579 ES ANT G5RV G5RV HW "}, true},
        {"G5RV", {"ANT HR IS G5RV K "}, false},
        {"G5RV", {"ANT HR IS G5RV K ", "ANT HR ALSO G5RV BK "}, true},
        {"K9AY", {"RX ANT K9AY BK ", "TNX FER INFO ON K9AY KN "}, true},
        {"N1MM", {"LOG IS N1MM N1MM "}, true},
        {"N1MM", {"QSL VIA LOTW DE N1MM "}, false},
        {"HF6V", {"ANT IS HF6V AR ", "ANT HF6V SK "}, true},
        {"W2DU", {"BALUN IS W2DU W2DU "}, true},
    };
    for (const double evidence : {1.0, 0.0}) {
        for (const auto& [call, overs, reported] : cases) {
            CallSearchConfig config;
            config.cw_word_evidence = evidence;
            Stage s(config);
            double t = 0.0;
            std::uint32_t id = 1;
            for (const std::string& over : overs) {
                s.born(id, 1000.0 + 700.0 * id);
                s.text(id, 1000.0 + 700.0 * id, over, t);
                ++id;
                t += 60.0;
            }
            s.search.advance(t + 30.0);
            EXPECT_EQ(s.row(call) != nullptr, reported) << call << " " << overs.front() << " " << evidence;
        }
    }
}

// The review's pileup probes: a 1x1 running a pileup (N4A, K4N) whose caller's call contains it (KN4ABC 60 Hz away, K4NXX 80 Hz
// away) stays reported through the QSO and the ones after: a caller's carrier is no fragment's (truncation_hz, 10 Hz); and a 1x1
// beside such a caller needs as many readings as without the rule.
TEST(FormEvidence, APileupsCallerContainingTheRunnerDoesNotWeighItDown) {
    for (const double evidence : {1.0, 0.0}) {
        CallSearchConfig config;
        config.truncation_evidence = evidence;
        Stage s(config);
        s.born(1, 1000.0);
        s.born(2, 1060.0);
        s.born(3, 950.0);
        s.text(1, 1000.0, "CQ N4A N4A K ", 0.0);
        s.search.advance(14.0);
        ASSERT_NE(s.row("N4A"), nullptr) << evidence;
        s.text(2, 1060.0, "KN4ABC KN4ABC ", 8.0);
        s.text(1, 1000.0, "KN4ABC 5NN ", 14.0);
        s.text(2, 1060.0, "TU 5NN ", 20.0);
        s.text(1, 1000.0, "TU N4A ", 26.0);
        double t = 30.0;
        for (int q = 0; q < 6; ++q) {
            s.text(3, 950.0, "W1AB W1AB ", t);
            s.text(1, 1000.0, "W1AB 5NN ", t + 6);
            s.text(1, 1000.0, "TU N4A ", t + 18);
            t += 25.0;
            s.search.advance(t + 12.0);
            EXPECT_NE(s.row("N4A"), nullptr) << evidence << " " << q;
        }
        EXPECT_EQ(s.search.withdrawn(), 0u) << evidence;
    }
    const auto needed = [](double evidence) {
        for (int n = 1; n <= 8; ++n) {
            CallSearchConfig config;
            config.truncation_evidence = evidence;
            Stage s(config);
            s.born(1, 1000.0);
            s.born(2, 1080.0);
            s.text(2, 1080.0, "DE K4NXX K4NXX K ", 0.0);
            for (int i = 0; i < n; ++i) s.text(1, 1000.0, "TU K4N ", 10.0 + 12.0 * i);
            s.search.advance(200.0);
            if (s.row("K4N")) return n;
        }
        return 0;
    };
    EXPECT_EQ(needed(1.0), needed(0.0));
    EXPECT_EQ(needed(1.0), static_cast<int>(CallSearchConfig{}.short_points));
}

// The review's probe of a container withdrawn later: K4N read four times beside AK4NB (reported) on its carrier weighs 2 and is not
// reported; when AK4MB, read more, takes AK4NB's place and AK4NB leaves, K4N is judged again and reported. Without the rule it is
// reported on its own readings.
TEST(FormEvidence, AFragmentIsJudgedAgainWhenItsContainerLeaves) {
    for (const double evidence : {1.0, 0.0}) {
        CallSearchConfig config;
        config.truncation_evidence = evidence;
        Stage s(config);
        s.born(1, 1000.0);
        s.born(2, 1005.0);
        s.born(3, 1005.0);
        s.text(2, 1005.0, "DE AK4NB AK4NB K ", 0.0);
        for (int i = 0; i < 4; ++i) s.text(1, 1000.0, "TU K4N ", 10.0 + 15.0 * i);
        s.search.advance(90.0);
        EXPECT_NE(s.row("AK4NB"), nullptr) << evidence;
        EXPECT_EQ(s.row("K4N") != nullptr, evidence == 0.0);
        for (int i = 0; i < 4; ++i) s.text(3, 1005.0, "DE AK4MB AK4MB K ", 100.0 + 15.0 * i);
        s.search.advance(200.0);
        EXPECT_NE(s.row("AK4MB"), nullptr) << evidence;
        EXPECT_EQ(s.row("AK4NB"), nullptr) << evidence;
        EXPECT_NE(s.row("K4N"), nullptr) << evidence;
    }
}

TEST(FormEvidence, TheDefaults) {
    const CallSearchConfig d;
    EXPECT_EQ(d.truncation_evidence, 1.0);
    EXPECT_EQ(d.truncation_hz, 10.0);
    EXPECT_EQ(d.truncation_s, 120.0);
    EXPECT_EQ(d.contained_weight, 0.5);
    EXPECT_EQ(d.cw_word_evidence, 1.0);
    EXPECT_EQ(d.cw_word_frame_overs, 2.0);
    EXPECT_EQ(d.over_gap_s, 10.0);
}

// The review's probe of a real 1x1 whose sign-off K is sometimes glued to it (CQ DE K4N K4NK): K4N is reported, with the rule or
// without.
TEST(FormEvidence, AOneByOneWithItsSignOffGluedIsReported) {
    for (const double evidence : {1.0, 0.0}) {
        CallSearchConfig config;
        config.truncation_evidence = evidence;
        Stage s(config);
        s.born(1, 1000.0);
        double t = 0.0;
        for (int i = 0; i < 4; ++i, t += 30.0) s.text(1, 1000.0, "CQ DE K4N K4NK ", t);
        s.text(1, 1000.0, "TU K4N ", t);
        s.search.advance(t + 30.0);
        EXPECT_NE(s.row("K4N"), nullptr) << evidence;
    }
}

// The re-review's probe of a runner and a zero-beat caller: N4A, reported on its signed CQ, works KN4ABC 5 Hz off (a caller tuned to
// zero beat, whose call contains it) and then other callers. Reported on a signed reading, N4A is not weighed by containment again
// while it stays reported (Candidate::reported_signed), so it stays on the list throughout, as on `main`.
TEST(FormEvidence, ASignedRunnerIsNotWithdrawnByAZeroBeatCaller) {
    for (const double evidence : {1.0, 0.0}) {
        CallSearchConfig config;
        config.truncation_evidence = evidence;
        Stage s(config);
        s.born(1, 1000.0);
        s.born(2, 1005.0);
        s.born(3, 950.0);
        s.text(1, 1000.0, "CQ N4A N4A K ", 0.0);
        s.search.advance(14.0);
        ASSERT_NE(s.row("N4A"), nullptr) << evidence;
        s.text(2, 1005.0, "KN4ABC KN4ABC ", 8.0);
        s.text(1, 1000.0, "KN4ABC 5NN ", 14.0);
        s.text(2, 1005.0, "TU 5NN ", 20.0);
        s.text(1, 1000.0, "TU N4A ", 26.0);
        s.search.advance(40.0);
        EXPECT_NE(s.row("N4A"), nullptr) << evidence;
        double t = 30.0;
        for (int q = 0; q < 6; ++q) {
            s.text(3, 950.0, "W1AB W1AB ", t);
            s.text(1, 1000.0, "W1AB 5NN ", t + 6);
            s.text(1, 1000.0, "TU N4A ", t + 18);
            t += 25.0;
            s.search.advance(t + 12.0);
            EXPECT_NE(s.row("N4A"), nullptr) << evidence << " " << q;
        }
        EXPECT_EQ(s.search.withdrawn(), 0u) << evidence;
    }
}

// The re-review's flicker probe: K4N reported on its signed CQ; AK4NB, containing it, reported on its carrier 3 Hz off; then AK4MB,
// read more, takes AK4NB's place. K4N stays reported throughout, whatever the tracks' ids; only AK4NB leaves.
TEST(FormEvidence, ASignedOneByOneStaysThroughAContainersRiseAndFall) {
    for (const bool swap : {false, true}) {
        Stage s;
        const std::uint32_t a = swap ? 3 : 1, b = 2, m = swap ? 1 : 3;
        s.born(a, 1000.0);
        s.born(b, 1003.0);
        s.born(m, 1003.0);
        s.text(a, 1000.0, "CQ K4N K4N K ", 0.0);
        s.search.advance(14.0);
        ASSERT_NE(s.row("K4N"), nullptr) << swap;
        s.text(b, 1003.0, "DE AK4NB AK4NB K ", 20.0);
        s.search.advance(35.0);
        EXPECT_NE(s.row("K4N"), nullptr) << swap;
        EXPECT_NE(s.row("AK4NB"), nullptr) << swap;
        for (int i = 0; i < 4; ++i) s.text(m, 1003.0, "DE AK4MB AK4MB K ", 40.0 + 15.0 * i);
        s.search.advance(120.0);
        EXPECT_NE(s.row("K4N"), nullptr) << swap;
        EXPECT_EQ(s.row("AK4NB"), nullptr) << swap;
        EXPECT_NE(s.row("AK4MB"), nullptr) << swap;
        EXPECT_EQ(s.search.withdrawn(), 1u) << swap;
    }
}

// The re-review's over probes. Two framed DJ5NN readings 15 s apart on two tracks are two overs in either track order. One long over
// with DE DJ5NN at both ends counts as two overs when its two readings lie more than over_gap_s (10 s) apart, here 10.5 s at the
// test's 0.1 s a character, and is reported (a limitation: the overs are told by the pause, not by the sign-off); the same over with
// its readings 7 s apart is one over and not reported.
TEST(FormEvidence, OversAreToldByTheirPauseInEitherTrackOrder) {
    for (const bool swap : {false, true}) {
        Stage s;
        const std::uint32_t a = swap ? 2 : 1, b = swap ? 1 : 2;
        s.born(a, 1000.0);
        s.born(b, 1100.0);
        s.text(a, 1000.0, "W1AW DE DJ5NN K ", 15.0);
        s.text(b, 1100.0, "DJ5NN DE W1AW ", 0.0);
        s.search.advance(60.0);
        EXPECT_NE(s.row("DJ5NN"), nullptr) << swap;
    }
    const auto one_over = [](const std::string& text) {
        Stage s;
        s.born(1, 1000.0);
        s.text(1, 1000.0, text, 0.0);
        s.search.advance(60.0);
        return s.row("DJ5NN") != nullptr;
    };
    EXPECT_TRUE(one_over("DE DJ5NN UR RST 599 599 NAME HANS HANS QTH BONN BONN RIG IC7300 ES ANT DIPOLE UP 10M WX CLOUDY TEMP 5C HW CPY DE DJ5NN K "));
    EXPECT_FALSE(one_over("DE DJ5NN UR RST 599 599 NAME HANS QTH BONN RIG IC7300 ES ANT DIPOLE HW CPY DE DJ5NN K "));
}

// ---- short-busts-1

TEST(ShortBusts, NoiseTextCostAndMorseNearness) {
    // E 2.10 nats, a digit 4.88, a letter of three elements 3.49, of four 4.18 (noise_char_nats).
    EXPECT_NEAR(noise_text_nats("E5E"), 9.08, 0.01);
    EXPECT_NEAR(noise_text_nats("K1A"), 11.16, 0.01);
    EXPECT_NEAR(noise_text_nats("KR8L"), 16.04, 0.01);
    EXPECT_TRUE(morse_near("MA2SON", "WA2SON"));   // W (.--) for M (--): the leading dit lost
    EXPECT_TRUE(morse_near("UA3KSF", "VA3KSF"));   // V (...-) for U (..-)
    EXPECT_FALSE(morse_near("K1ABC", "K1NBC"));    // A (.-) for N (-.): two elements differ
    EXPECT_FALSE(morse_near("K1ABC", "K1XBC"));    // A for X: far apart
    EXPECT_TRUE(morse_near("WB4HR", "WB4HRL"));    // a letter dropped at the end
    EXPECT_TRUE(morse_near("K0FUX", "IK0FUX"));    // at the start
    EXPECT_FALSE(morse_near("N0AC", "N0C"));       // inside
    EXPECT_TRUE(morse_near("K1ABS", "K1ABH"));     // S (...) for H (....)
    EXPECT_TRUE(morse_near("K1ABR", "K1ABW"));     // R (.-.) for W (.--): one element flipped
    EXPECT_FALSE(morse_near("K1ABR", "K1ABK"));    // R (.-.) for K (-.-): all three differ
}

TEST(ShortBusts, ACallChanceTextMakesOftenIsJudgedAtOnePlace) {
    // W8T (10.47 nats) read bare once at each of four places far apart: pooled, a 1x1's three points; with pool_min_nats 12 it is
    // judged at one place at a time and needs its three there. K1ABC (19.5 nats) pools as before.
    const auto run = [](double min_nats, const std::string& call, int places) {
        CallSearchConfig config;
        config.pool_min_nats = min_nats;
        Stage s(config);
        for (int k = 0; k < places; ++k) {
            const double f = 1000.0 + 5000.0 * k;
            s.born(static_cast<std::uint32_t>(k + 1), f);
            s.text(static_cast<std::uint32_t>(k + 1), f, call + " ", 60.0 * k);
        }
        s.search.advance(60.0 * places + 30.0);
        return s.row(call) != nullptr;
    };
    EXPECT_TRUE(run(0.0, "W8T", 4));
    EXPECT_FALSE(run(12.0, "W8T", 4));
    EXPECT_TRUE(run(12.0, "K1ABC", 2));
    const auto at_one_place = [](int readings) {
        CallSearchConfig config;
        config.pool_min_nats = 12.0;
        Stage s(config);
        s.born(1, 1000.0);
        for (int k = 0; k < readings; ++k) s.text(1, 1000.0, "W8T ", 20.0 * k);
        s.search.advance(20.0 * readings + 30.0);
        return s.row("W8T") != nullptr;
    };
    EXPECT_FALSE(at_one_place(2));
    EXPECT_TRUE(at_one_place(3));
}

TEST(ShortBusts, ALocalCallLeavesWhenNoOnePlacePasses) {
    // Reported at one place on three readings, then read once at each of three far places; a better variant takes the first place.
    // Pooled, the three far readings keep it; judged at one place at a time, no place passes and it leaves.
    const auto run = [](double min_nats) {
        CallSearchConfig config;
        config.pool_min_nats = min_nats;
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "W8T W8T W8T ", 0.0);
        s.search.advance(30.0);
        EXPECT_NE(s.row("W8T"), nullptr);
        for (int k = 0; k < 3; ++k) {
            const double f = 5000.0 + 4000.0 * k;
            s.born(static_cast<std::uint32_t>(k + 2), f);
            s.text(static_cast<std::uint32_t>(k + 2), f, "W8T ", 40.0 + 10.0 * k);
        }
        s.text(1, 1000.0, "DE W8TA DE W8TA DE W8TA DE W8TA DE W8TA ", 80.0);
        s.search.advance(140.0);
        EXPECT_NE(s.row("W8TA"), nullptr);
        return s.row("W8T") != nullptr;
    };
    EXPECT_TRUE(run(0.0));
    EXPECT_FALSE(run(12.0));
}

TEST(ShortBusts, AnEstablishedRivalHeardHereHoldsAGarbleReadMoreOftenHere) {
    // W1ABC signs six times at 1 kHz; at 5 kHz it is read once, and M1ABC (its W's leading dit lost) twice. Locally M1ABC wins, 2
    // against 1; an established rival (6 >= 2 x 2, heard within 30 Hz) holds it. A far edit (W1XBC) is held only with any kind.
    const auto run = [](double ratio, double kinds, const std::string& garble) {
        CallSearchConfig config;
        config.established_ratio = ratio;
        config.established_kinds = kinds;
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "DE W1ABC DE W1ABC DE W1ABC DE W1ABC DE W1ABC DE W1ABC ", 0.0);
        s.search.advance(30.0);
        EXPECT_NE(s.row("W1ABC"), nullptr);
        s.born(2, 5000.0);
        s.text(2, 5000.0, "W1ABC ", 40.0);
        s.text(2, 5010.0, garble + " ", 60.0);
        s.text(2, 5010.0, garble + " ", 80.0);
        s.search.advance(120.0);
        return s.row(garble) != nullptr;
    };
    EXPECT_TRUE(run(0.0, 1.0, "M1ABC"));
    EXPECT_FALSE(run(2.0, 1.0, "M1ABC"));
    EXPECT_TRUE(run(4.0, 1.0, "M1ABC"));   // 6 < 4 x 2
    EXPECT_TRUE(run(2.0, 1.0, "W1XBC"));
    EXPECT_FALSE(run(2.0, 0.0, "W1XBC"));
}

TEST(ShortBusts, AnEstablishedRivalNotHeardHereHoldsNothing) {
    CallSearchConfig config;
    config.established_ratio = 2.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE W1ABC DE W1ABC DE W1ABC DE W1ABC DE W1ABC DE W1ABC ", 0.0);
    s.born(2, 5000.0);
    s.text(2, 5000.0, "M1ABC M1ABC ", 40.0);
    s.search.advance(120.0);
    EXPECT_NE(s.row("M1ABC"), nullptr);
}

TEST(ShortBusts, ATruncationOfAnyFormWeighsHalfBesideItsReportedLongerCall) {
    // WB4HRL signs three times at 5 kHz; at 1 kHz it is read once, and WB4HR (its L lost) twice within 120 s: 2 points, a call's bar.
    // With truncation_all those two count half (contained_weight) and WB4HR is not reported; read twice far from WB4HRL, it is.
    const auto run = [](double all, double place_hz) {
        CallSearchConfig config;
        config.truncation_all = all;
        Stage s(config);
        s.born(1, 5000.0);
        s.text(1, 5000.0, "DE WB4HRL DE WB4HRL DE WB4HRL ", 0.0);
        s.born(2, place_hz);
        if (place_hz < 2000.0) s.text(2, place_hz, "TU WB4HRL ", 40.0);
        s.text(2, place_hz, "WB4HR ", 60.0);
        s.text(2, place_hz, "WB4HR ", 80.0);
        s.search.advance(140.0);
        EXPECT_NE(s.row("WB4HRL"), nullptr);
        return s.row("WB4HR") != nullptr;
    };
    EXPECT_TRUE(run(0.0, 1000.0));
    EXPECT_FALSE(run(1.0, 1000.0));
    EXPECT_TRUE(run(1.0, 20000.0));
}

TEST(ShortBusts, ADitRunNeedsItsFormsBarAtOnePlace) {
    EXPECT_TRUE(is_dit_run("E5E"));
    EXPECT_TRUE(is_dit_run("S55S"));
    EXPECT_FALSE(is_dit_run("E5T"));
    EXPECT_FALSE(is_dit_run("EA5E"));
    // E5E read once at each of five places: as a 1x1 of tiny pieces, pooled, five points; as a dit run, judged at one place.
    const auto scattered = [](double form) {
        CallSearchConfig config;
        config.dit_run_form = form;
        config.pool_min_nats = 0.0;  // E5E (9.08 nats) pools only when every call does
        Stage s(config);
        for (int k = 0; k < 5; ++k) {
            const double f = 1000.0 + 5000.0 * k;
            s.born(static_cast<std::uint32_t>(k + 1), f);
            s.text(static_cast<std::uint32_t>(k + 1), f, "E5E ", 50.0 * k);
        }
        s.search.advance(300.0);
        return s.row("E5E") != nullptr;
    };
    EXPECT_TRUE(scattered(0.0));
    EXPECT_FALSE(scattered(2.0));
    // At one place: four bare readings, or three with one signed.
    const auto one_place = [](const std::string& text) {
        CallSearchConfig config;
        config.dit_run_form = 2.0;
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, text, 0.0);
        s.search.advance(200.0);
        return s.row("S55S") != nullptr;
    };
    EXPECT_FALSE(one_place("S55S OK S55S OK S55S "));
    EXPECT_TRUE(one_place("S55S OK S55S OK S55S OK S55S "));
    EXPECT_TRUE(one_place("TEST S55S OK S55S OK S55S "));
}

// ---- short-busts-1, the review's cases

TEST(ShortBusts, AtTheDefaultsACheapCallScatteredIsNotReportedAndADearOneIs) {
    // The defaults (pool_min_nats 12.5): K1A (11.16 nats) read once at each of four far places is judged at one place and fails its
    // three points; B5Q (13.24 nats) pools and passes. Listed, K1A pools too.
    const auto scattered = [](const std::string& call, bool listed) {
        std::shared_ptr<const KnownCalls> known;
        if (listed) {
            auto k = std::make_shared<KnownCalls>();
            k->add(call);
            known = k;
        }
        Stage s(CallSearchConfig{}, known);
        for (int k = 0; k < 4; ++k) {
            const double f = 1000.0 + 5000.0 * k;
            s.born(static_cast<std::uint32_t>(k + 1), f);
            s.text(static_cast<std::uint32_t>(k + 1), f, call + " ", 60.0 * k);
        }
        s.search.advance(300.0);
        return s.row(call) != nullptr;
    };
    EXPECT_FALSE(scattered("K1A", false));
    EXPECT_TRUE(scattered("B5Q", false));
    EXPECT_TRUE(scattered("K1A", true));
}

TEST(ShortBusts, AnUnreportedDitRunHoldsNoRival) {
    // EE5E read three times at one place (under its bar of 4) and EE5T twice beside it: EE5E, not reported, holds nothing, so EE5T
    // passes on its two readings.
    Stage s;
    s.born(1, 1000.0);
    for (int k = 0; k < 3; ++k) s.text(1, 1000.0, "EE5E ", 20.0 * k);
    for (int k = 0; k < 2; ++k) s.text(1, 1000.0, "EE5T ", 70.0 + 20.0 * k);
    s.search.advance(200.0);
    EXPECT_EQ(s.row("EE5E"), nullptr);
    EXPECT_NE(s.row("EE5T"), nullptr);
}

TEST(ShortBusts, ALocalCallThatIsNoFragmentLeavesWhenItsPlaceIsTaken) {
    // N4EE (11.88 nats) reported on two readings at 1 kHz, then read once at 5 and once at 9 kHz; N4EA (one edit, no call containing
    // N4EE) then takes 1 kHz. Judged at one place N4EE leaves; pooled, its two far readings would have kept it.
    const auto run = [](double min_nats) {
        CallSearchConfig config;
        config.pool_min_nats = min_nats;
        config.cheap_bare_nats = 0.0;  // N4EE is cheap too: the bar of 2 is the one this tests
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "N4EE ", 0.0);
        s.text(1, 1000.0, "N4EE ", 20.0);
        s.search.advance(40.0);
        EXPECT_NE(s.row("N4EE"), nullptr);
        s.born(2, 5000.0);
        s.text(2, 5000.0, "N4EE ", 50.0);
        s.born(3, 9000.0);
        s.text(3, 9000.0, "N4EE ", 60.0);
        s.search.advance(75.0);  // the far readings read before N4EA's, so that the withdrawal, not the report, is judged
        for (int k = 0; k < 4; ++k) s.text(1, 1000.0, "DE N4EA ", 80.0 + 15.0 * k);
        s.search.advance(200.0);
        EXPECT_NE(s.row("N4EA"), nullptr);
        return s.row("N4EE") != nullptr;
    };
    EXPECT_TRUE(run(0.0));
    EXPECT_FALSE(run(12.5));
}

TEST(ShortBusts, AContainedLocalFragmentIsWithdrawnWhenItsContainerReadsBesideIt) {
    // W8T reported on three readings at 1 kHz, then read once at each of three far places. W8TA, reported at 20 kHz, is read once at
    // 1 kHz: W8T's readings there now count half (1.5 points), no single place passes, and it is withdrawn, though pooled (1.5 + 3)
    // it would pass. W8TA, with one reading at 1 kHz, does not hold W8T there.
    Stage s;
    s.born(1, 1000.0);
    for (int k = 0; k < 3; ++k) s.text(1, 1000.0, "W8T ", 10.0 * k);
    s.search.advance(40.0);
    ASSERT_NE(s.row("W8T"), nullptr);
    for (int k = 0; k < 3; ++k) {
        const double f = 5000.0 + 4000.0 * k;
        s.born(static_cast<std::uint32_t>(k + 2), f);
        s.text(static_cast<std::uint32_t>(k + 2), f, "W8T ", 40.0 + 5.0 * k);
    }
    s.born(9, 20000.0);
    for (int k = 0; k < 3; ++k) s.text(9, 20000.0, "DE W8TA ", 60.0 + 10.0 * k);
    s.search.advance(100.0);
    ASSERT_NE(s.row("W8TA"), nullptr);
    ASSERT_NE(s.row("W8T"), nullptr);
    s.text(1, 1000.0, "W8TA ", 100.0);
    s.search.advance(140.0);
    EXPECT_EQ(s.row("W8T"), nullptr);
    EXPECT_NE(s.row("W8TA"), nullptr);
}

TEST(ShortBusts, AFragmentOfAnyFormIsJudgedAgainWhenItsContainerLeaves) {
    // WB4HRL reported at 5 kHz and read once at 1 kHz; WB4HR, read twice at 1 kHz, counts half there and is not reported. WB4ARL then
    // takes 5 kHz and WB4HRL leaves the list: WB4HR is judged again with nothing containing it, and reported without a new reading.
    Stage s;
    s.born(1, 5000.0);
    s.text(1, 5000.0, "DE WB4HRL ", 0.0);
    s.text(1, 5000.0, "DE WB4HRL ", 10.0);
    s.born(2, 1000.0);
    s.text(2, 1000.0, "WB4HRL ", 30.0);
    s.text(2, 1000.0, "WB4HR ", 40.0);
    s.text(2, 1000.0, "WB4HR ", 50.0);
    s.search.advance(70.0);
    ASSERT_NE(s.row("WB4HRL"), nullptr);
    ASSERT_EQ(s.row("WB4HR"), nullptr);
    for (int k = 0; k < 5; ++k) s.text(1, 5000.0, "DE WB4ARL ", 80.0 + 10.0 * k);
    s.search.advance(160.0);
    EXPECT_NE(s.row("WB4ARL"), nullptr);
    EXPECT_EQ(s.row("WB4HRL"), nullptr);
    EXPECT_NE(s.row("WB4HR"), nullptr);
}

TEST(ShortBusts, AnEstablishedRivalHeardBeyondItsRadiusButWithinTheVariantsHoldsNothing) {
    // W1ABC heard 90 Hz from M1ABC's place: within variant_hz (150 Hz), beyond established_hz (30 Hz). The local comparison decides.
    CallSearchConfig config;
    config.established_ratio = 2.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE W1ABC DE W1ABC DE W1ABC DE W1ABC DE W1ABC DE W1ABC ", 0.0);
    s.born(2, 5100.0);
    s.text(2, 5100.0, "W1ABC ", 40.0);
    s.born(3, 5010.0);
    s.text(3, 5010.0, "M1ABC ", 60.0);
    s.text(3, 5010.0, "M1ABC ", 80.0);
    s.search.advance(120.0);
    EXPECT_NE(s.row("M1ABC"), nullptr);
}

TEST(ShortBusts, TruncationOfAnyFormIsAStartOrAnEndNotAnInnerPiece) {
    // B4HR lies inside WB4HRL, neither its start nor its end: read twice at 1 kHz beside WB4HRL's own reading, it counts in full.
    Stage s;
    s.born(1, 5000.0);
    s.text(1, 5000.0, "DE WB4HRL DE WB4HRL DE WB4HRL ", 0.0);
    s.born(2, 1000.0);
    s.text(2, 1000.0, "WB4HRL ", 40.0);
    s.text(2, 1000.0, "B4HR ", 60.0);
    s.text(2, 1000.0, "B4HR ", 80.0);
    s.search.advance(140.0);
    EXPECT_NE(s.row("B4HR"), nullptr);
}

TEST(ShortBusts, ADitRunAtOneIsFromAListOnly) {
    const auto run = [](bool listed) {
        CallSearchConfig config;
        config.dit_run_form = 1.0;
        std::shared_ptr<const KnownCalls> known;
        if (listed) {
            auto k = std::make_shared<KnownCalls>();
            k->add("S55S");
            known = k;
        }
        Stage s(config, known);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "TEST S55S OK S55S OK S55S OK S55S OK S55S ", 0.0);
        s.search.advance(200.0);
        return s.row("S55S") != nullptr;
    };
    EXPECT_FALSE(run(false));
    EXPECT_TRUE(run(true));
}

// ---- short-busts-2

TEST(ShortBusts2, RepeatsMustComeWithinTheSpan) {
    // K1ABC (pooled) and W8T (at one place) read bare, the second reading gap_s after the first. Without a span, 2 points anywhere
    // in the window pass K1ABC; with repeat_span_s 120 its two readings must start within 120 s. W8T needs its three there likewise.
    const auto run = [](double span_s, const std::string& call, int readings, double gap_s, bool far) {
        CallSearchConfig config;
        config.repeat_span_s = span_s;
        Stage s(config);
        for (int k = 0; k < readings; ++k) {
            const double f = far ? 1000.0 + 5000.0 * k : 1000.0;
            s.born(static_cast<std::uint32_t>(k + 1), f);
            s.text(static_cast<std::uint32_t>(k + 1), f, call + " ", gap_s * k);
        }
        s.search.advance(gap_s * readings + 30.0);
        return s.row(call) != nullptr;
    };
    EXPECT_TRUE(run(0.0, "K1ABC", 2, 600.0, false));
    EXPECT_FALSE(run(120.0, "K1ABC", 2, 600.0, false));
    EXPECT_TRUE(run(120.0, "K1ABC", 2, 60.0, false));
    EXPECT_TRUE(run(120.0, "K1ABC", 2, 60.0, true));    // pooled: two places, within the span
    EXPECT_FALSE(run(120.0, "K1ABC", 2, 130.0, true));
    EXPECT_TRUE(run(0.0, "W8T", 3, 200.0, false));
    EXPECT_FALSE(run(120.0, "W8T", 3, 200.0, false));
    EXPECT_TRUE(run(120.0, "W8T", 3, 50.0, false));
}

TEST(ShortBusts2, ASpannedCallIsNotWithdrawnByItsOwnAge) {
    // Reported on two readings 60 s apart; read once more 900 s later. With repeat_span_s 120 the early pair still passes within the
    // window, so the row stays.
    CallSearchConfig config;
    config.repeat_span_s = 120.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "K1ABC ", 0.0);
    s.text(1, 1000.0, "K1ABC ", 60.0);
    s.search.advance(100.0);
    ASSERT_NE(s.row("K1ABC"), nullptr);
    s.text(1, 1000.0, "K1ABC ", 960.0);
    s.search.advance(1000.0);
    EXPECT_NE(s.row("K1ABC"), nullptr);
}

TEST(ShortBusts2, AnUnprovenTrackTakesBackItsReadings) {
    // K1ABC read twice on track 1, which then dies: proven, the row stays; unproven, with unproven_takes_back, it leaves, unless
    // another track read the same transmission (track 2 at 1 010 Hz, the second reading), when that occurrence stays and one
    // reading elsewhere (track 3) brings it back to its two points.
    const auto run = [](double take_back, bool proven, bool shared) {
        CallSearchConfig config;
        config.unproven_takes_back = take_back;
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "K1ABC ", 0.0);
        s.text(1, 1000.0, "K1ABC ", 20.0);
        if (shared) {
            s.born(2, 1010.0);
            s.text(2, 1010.0, "K1ABC ", 20.0);
        }
        s.search.advance(45.0);
        EXPECT_NE(s.row("K1ABC"), nullptr);
        TrackEvent e{};
        e.kind = TrackEvent::Kind::Died;
        e.track.id = 1;
        e.proven = proven;
        s.search.apply(e);
        s.search.advance(46.0);
        if (shared) {
            s.born(3, 1000.0);
            s.text(3, 1000.0, "K1ABC ", 60.0);
            s.search.advance(90.0);
        }
        return s.row("K1ABC") != nullptr;
    };
    EXPECT_TRUE(run(0.0, false, false));
    EXPECT_TRUE(run(1.0, true, false));
    EXPECT_FALSE(run(1.0, false, false));
    EXPECT_TRUE(run(1.0, false, true));
}

TEST(ShortBusts2, ACheapCallReadBareNeedsMore) {
    // K5IU costs 14.65 nats as noise text, K1ABC 19.52. With cheap_bare_nats 16 K5IU read bare twice (an unrelated word after it,
    // so not sent twice) is not reported, three times it is, and signed twice it is (the framed bar); K1ABC read bare twice still is.
    // The pair frame is off here: K5IU OK K5IU OK is the call and the next word resent, a loose frame (frames-1), below.
    EXPECT_NEAR(noise_text_nats("K5IU"), 14.65, 0.01);
    const auto run = [](double nats, const std::string& text, const std::string& call, int times, double pair = 0.0) {
        CallSearchConfig config;
        config.cheap_bare_nats = nats;
        config.frame_pair = pair;
        Stage s(config);
        s.born(1, 1000.0);
        for (int k = 0; k < times; ++k) s.text(1, 1000.0, text, 20.0 * k);
        s.search.advance(20.0 * times + 30.0);
        return s.row(call) != nullptr;
    };
    EXPECT_TRUE(run(0.0, "K5IU OK ", "K5IU", 2));
    EXPECT_FALSE(run(16.0, "K5IU OK ", "K5IU", 2));
    EXPECT_TRUE(run(16.0, "K5IU OK ", "K5IU", 3));
    EXPECT_TRUE(run(16.0, "DE K5IU ", "K5IU", 2));
    EXPECT_TRUE(run(16.0, "K1ABC OK ", "K1ABC", 2));
    EXPECT_TRUE(run(16.0, "K5IU OK ", "K5IU", 2, 1.0));  // the default: loosely framed by the pair
}

TEST(ShortBusts2, TheIndexFindsFarVariantsAndPrefixes) {
    // The arbitration's rivals come from an index, not a scan. K5N beside K5NXY is two deletions from it, so the deletion keys find
    // it, and it holds as a prefix (prefix_held) or as a short pair (short_variant_ratio); a call two edits away (DL1AXY beside
    // DL1ABC, far_variant_ratio) is found the same way. A prefix three characters shorter (DL1A in DL1AXYZ, below) is beyond the keys:
    // only the scan of the ordered bases finds it, each way round.
    const auto prefix = [](double held, double short_ratio) {
        CallSearchConfig config;
        config.prefix_held = held;
        config.short_variant_ratio = short_ratio;
        config.truncation_evidence = 0.0;  // else K5NXY weighs K5N down by containment, whatever the rivals
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "DE K5NXY DE K5NXY DE K5NXY DE K5NXY DE K5NXY DE K5NXY DE K5NXY ", 0.0);  // 7 > 2 x 3
        s.text(1, 1000.0, "K5N OK K5N OK K5N OK ", 70.0);
        s.search.advance(120.0);
        EXPECT_NE(s.row("K5NXY"), nullptr);
        return s.row("K5N") != nullptr;
    };
    EXPECT_TRUE(prefix(0.0, 0.0));
    EXPECT_FALSE(prefix(1.0, 0.0));
    EXPECT_FALSE(prefix(0.0, 2.0));
    const auto far = [](int strong) {
        Stage s;
        s.born(1, 1000.0);
        for (int k = 0; k < strong; ++k) s.text(1, 1000.0, "DE DL1ABC ", 10.0 * k);
        s.text(1, 1000.0, "DL1AXY OK DL1AXY OK ", 10.0 * strong);
        s.search.advance(10.0 * strong + 60.0);
        return s.row("DL1AXY") != nullptr;
    };
    EXPECT_TRUE(far(4));    // 4 against 2: not more than twice
    EXPECT_FALSE(far(5));   // 5 against 2
}

TEST(ShortBusts2, TheOrderedBasesFindAPrefixThreeCharactersShorter) {
    // DL1A and DL1AXYZ (a four-letter suffix, the unusual form; a US call cannot have one) are three edits apart, past the deletion
    // keys' depth of two, so only the scans of the ordered bases find the pair. Weaker DL1A beside a reported DL1AXYZ: held as its
    // prefix (the scan for calls starting with DL1A); weaker DL1AXYZ beside a reported DL1A: held likewise (the scan of DL1AXYZ's
    // prefixes). prefix_held 0: neither.
    const auto run = [](double held, bool short_weaker) {
        CallSearchConfig config;
        config.prefix_held = held;
        config.truncation_evidence = 0.0;  // else the reported longer call weighs DL1A down by containment, whatever the rivals
        Stage s(config);
        s.born(1, 1000.0);
        const std::string strong = short_weaker ? "DL1AXYZ" : "DL1A", weak = short_weaker ? "DL1A" : "DL1AXYZ";
        std::string text;
        for (int k = 0; k < 7; ++k) text += "DE " + strong + " ";
        s.text(1, 1000.0, text, 0.0);
        s.search.advance(80.0);
        EXPECT_NE(s.row(strong), nullptr);
        s.text(1, 1000.0, "DE " + weak + " OK DE " + weak + " OK DE " + weak + " OK ", 90.0);
        s.search.advance(160.0);
        return s.row(weak) != nullptr;
    };
    EXPECT_TRUE(run(0.0, true));
    EXPECT_FALSE(run(1.0, true));
    EXPECT_TRUE(run(0.0, false));
    EXPECT_FALSE(run(1.0, false));
}

TEST(ShortBusts2, PruningEmptiesTheIndex) {
    // Candidates never reported are pruned window_s + variant_s (3 600 s) after their last reading, and leave the index with them,
    // so that a long live run's index does not grow without bound.
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "K1ABC OK W2XYZ OK ", 0.0);
    s.search.advance(30.0);
    EXPECT_GT(s.search.index_entries(), 0u);
    EXPECT_EQ(s.search.calls().size(), 0u);
    s.search.advance(3700.0);
    EXPECT_EQ(s.search.candidates().size(), 0u);
    EXPECT_EQ(s.search.index_entries(), 0u);
}

TEST(ShortBusts2, ACheapCallIsOneStrictlyBelowTheThreshold) {
    // A call whose cost equals cheap_bare_nats is not cheap: K5IU read bare twice with the threshold at K5IU's own cost is reported.
    CallSearchConfig config;
    config.cheap_bare_nats = noise_text_nats("K5IU");
    Stage s(config);
    s.born(1, 1000.0);
    s.text(1, 1000.0, "K5IU OK ", 0.0);
    s.text(1, 1000.0, "K5IU OK ", 20.0);
    s.search.advance(70.0);
    EXPECT_NE(s.row("K5IU"), nullptr);
}

// ---- Frames tolerant of one garbled word (frames-1)

namespace {

// The loose frame's bits of the first reading of `base` in `text`, with each kind's option as given (frame_pair: its level); -1
// when there is no reading of it.
int loose_bits(const std::string& text, const std::string& base, int keyword, int gap, int fragment, int pair, int exchange, int sign_off) {
    const std::vector<DecodedSymbol> s = symbols(text);
    const std::vector<Word> w = words_of(s);
    ReadOptions options;
    options.frame_near_keyword = keyword;
    options.frame_gap = gap;
    options.frame_fragment = fragment;
    options.frame_pair = pair;
    options.frame_exchange = exchange;
    options.frame_sign_off = sign_off;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
        if (r.base == base) return r.loose_frame;
    return -1;
}
int all_loose(const std::string& text, const std::string& base) { return loose_bits(text, base, 1, 1, 1, 1, 1, 1); }

// A stage's settings with every loose frame off but the garbled keyword's, at `keyword`.
CallSearchConfig keyword_frame_only(double keyword) {
    CallSearchConfig config;
    config.frame_near_keyword = keyword;
    config.frame_gap = config.frame_fragment = config.frame_pair = config.frame_exchange = config.frame_sign_off = 0.0;
    config.frame_buffer_chars = 0.0;
    return config;
}

}  // namespace

TEST(Frames1, WordsOneEditFromAKeyword) {
    // CQ one edit off with a Q in it, or Morse-near (C -.-. read K -.-, or the C lost); DE Morse-near or run together (B -...);
    // TEST one edit off. The keywords themselves, other keywords, tiny words and common words a letter away (CW, CU, OK) are none.
    for (const char* w : {"NQ", "Q", "CQQ", "ECQ", "KQ", "CK"}) EXPECT_TRUE(near_cq(w)) << w;
    for (const char* w : {"CQ", "CW", "CU", "C", "QRZ", "TEST", "E"}) EXPECT_FALSE(near_cq(w)) << w;
    for (const char* w : {"B", "D", "NE", "SE", "DI", "DEK", "IDE"}) EXPECT_TRUE(near_de(w)) << w;
    for (const char* w : {"DE", "GE", "E", "OK", "ME", "TU", "DX"}) EXPECT_FALSE(near_de(w)) << w;
    for (const char* w : {"TES", "EST", "TETT", "TESTT"}) EXPECT_TRUE(near_test(w)) << w;
    for (const char* w : {"TEST", "TE", "BEST5", "QRZ"}) EXPECT_FALSE(near_test(w)) << w;
}

TEST(Frames1, AGarbledKeywordBeforeTheCall) {
    EXPECT_EQ(loose_bits("NQ NQ W1AW OK ", "W1AW", 1, 0, 0, 0, 0, 0), kLooseKeyword);
    EXPECT_EQ(loose_bits("B W1AW OK ", "W1AW", 1, 0, 0, 0, 0, 0), kLooseKeyword);
    EXPECT_EQ(loose_bits("TES W1AW OK ", "W1AW", 1, 0, 0, 0, 0, 0), kLooseKeyword);
    EXPECT_EQ(loose_bits("NQ NQ W1AW OK ", "W1AW", 0, 1, 1, 1, 1, 1), 0);  // its option off
    // CQ garbled before an event word (K0EJ on the 2026-11-18 CWT: E Q CWT K0EJ), past the stray E.
    EXPECT_EQ(loose_bits("E Q CWT K0EJ NU1D ", "K0EJ", 1, 0, 0, 0, 0, 0), kLooseKeyword);
    EXPECT_EQ(loose_bits("OK CWT K0EJ NU1D ", "K0EJ", 1, 0, 0, 0, 0, 0), 0);
    EXPECT_EQ(all_loose("OK W1AW OK ", "W1AW"), 0);
}

TEST(Frames1, AKeywordOneWordBeforeTheCall) {
    EXPECT_EQ(loose_bits("CQ OK W1AW TU ", "W1AW", 0, 1, 0, 0, 0, 0), kLooseGap);
    EXPECT_EQ(loose_bits("DE N1A N1AO T N TEST ", "N1AO", 0, 1, 0, 0, 0, 0), kLooseGap);
    EXPECT_EQ(loose_bits("TU OK W1AW TU ", "W1AW", 0, 1, 0, 0, 0, 0), 0);
    EXPECT_EQ(loose_bits("CQ TU W1AW TU ", "W1AW", 0, 1, 0, 0, 0, 0), 0);  // a keyword between: its own frame or none
}

TEST(Frames1, AFragmentOfTheCallBesideIt) {
    // N1AO on 20 m 2026-11-24: NQ NQ DE N1A N1AO T N TEST, and Q T N1AO N1A M TEST. The fragment is not framed by the call.
    EXPECT_EQ(loose_bits("NQ NQ DE N1A N1AO T N TEST ", "N1AO", 0, 0, 1, 0, 0, 0), kLooseFragment);
    EXPECT_EQ(loose_bits("Q T N1AO N1A M TEST ", "N1AO", 0, 0, 1, 0, 0, 0), kLooseFragment);
    EXPECT_EQ(loose_bits("Q T N1AO N1A M TEST ", "N1A", 0, 0, 1, 0, 0, 0), 0);
    EXPECT_EQ(loose_bits("OK 1AO N1AO OK ", "N1AO", 0, 0, 1, 0, 0, 0), kLooseFragment);  // its end
    EXPECT_EQ(loose_bits("OK N1 N1AO OK ", "N1AO", 0, 0, 1, 0, 0, 0), 0);                // two characters are no fragment
}

TEST(Frames1, TheCallAndAnotherWordSentAgain) {
    // K3WW on KC2LRC 2017-08-21: K3WW EN34NW K3WW EN34NW (a call and its grid square), each copy.
    const std::string text = "K3WW EN34NW K3WW EN34NW ";
    const std::vector<DecodedSymbol> s = symbols(text);
    const std::vector<Word> w = words_of(s);
    ReadOptions options;
    options.frame_pair = 1;
    int copies = 0;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, options)) {
        EXPECT_EQ(r.base, "K3WW");
        EXPECT_EQ(r.loose_frame, kLoosePair);
        ++copies;
    }
    EXPECT_EQ(copies, 2);
    EXPECT_EQ(loose_bits("K3WW EN34NW K3WW OK ", "K3WW", 0, 0, 0, 1, 0, 0), 0);           // the other word not sent again
    EXPECT_EQ(loose_bits("K3WW EN34NW K3WW OK ", "K3WW", 0, 0, 0, 2, 0, 0), kLoosePair);  // at 2 the call again is enough
    EXPECT_EQ(loose_bits("K3WW OK W1AW OK ", "K3WW", 0, 0, 0, 2, 0, 0), 0);
}

TEST(Frames1, TheCwtExchangeAfterTheCall) {
    // A runner's reply to K0EJ in the CWT, a name and a number: K0EJ JIM 1.
    EXPECT_EQ(loose_bits("K0EJ JIM 1 TU ", "K0EJ", 0, 0, 0, 0, 1, 0), kLooseExchange);
    EXPECT_EQ(loose_bits("K0EJ JIM 2345 ", "K0EJ", 0, 0, 0, 0, 1, 0), kLooseExchange);
    EXPECT_EQ(loose_bits("K0EJ JIM OK ", "K0EJ", 0, 0, 0, 0, 1, 0), 0);      // no number
    EXPECT_EQ(loose_bits("K0EJ UR 599 ", "K0EJ", 0, 0, 0, 0, 1, 0), 0);      // a keyword is no name (UR names it already)
    EXPECT_TRUE(is_call("3B8CF"));
    EXPECT_EQ(loose_bits("K0EJ JIM 3B8CF ", "K0EJ", 0, 0, 0, 0, 1, 0), 0);  // a call is no number
}

TEST(Frames1, SignOffsRunTogetherAfterTheCall) {
    // EA7TG on 40 m 2026-11-23: G EA7TG ARK.
    EXPECT_EQ(loose_bits("G EA7TG ARK ", "EA7TG", 0, 0, 0, 0, 0, 1), kLooseSignOff);
    EXPECT_EQ(loose_bits("G EA7TG KK ", "EA7TG", 0, 0, 0, 0, 0, 1), kLooseSignOff);
    EXPECT_EQ(loose_bits("G EA7TG AR ", "EA7TG", 0, 0, 0, 0, 0, 1), 0);  // one sign-off: an exact frame, not a loose one
    EXPECT_EQ(loose_bits("G EA7TG ARX ", "EA7TG", 0, 0, 0, 0, 0, 1), 0);
}

TEST(Frames1, CqOrTestWithinTheBuffer) {
    // The RBN's documented rule in kind: CQ or TEST anywhere within CW Skimmer's buffer (frame_buffer_chars), not only beside the
    // call, before it or after it; a word space counts one character.
    const auto bits = [](const std::string& text, std::size_t chars) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.frame_buffer_chars = chars;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.base == "W1AW") return r.loose_frame;
        return -1;
    };
    EXPECT_EQ(bits("CQ AB CD EF W1AW OK ", 12), kLooseBuffer);  // CQ 12 characters back: EF_ CD_ AB_ CQ_
    EXPECT_EQ(bits("CQ AB CD EF W1AW OK ", 11), 0);
    EXPECT_EQ(bits("OK W1AW AB TEST ", 8), kLooseBuffer);       // after it: AB_ TEST_
    EXPECT_EQ(bits("OK W1AW AB TEST ", 0), 0);
    EXPECT_EQ(bits("DE AB W1AW OK ", 256), 0);                  // DE is no CQ keyword
}

TEST(Frames1, ALooseFrameMeetsTheCheapBarAsAFrame) {
    // K5IU (14.65 nats) read twice with a garbled CQ before it: with cheap_bare_nats 16 it needs 3 points bare, 2 framed. A loose
    // frame counts as framed (loose_frames 1), not with loose_frames 0 or with the kind's option off.
    const auto run = [](double keyword, double loose) {
        CallSearchConfig config = keyword_frame_only(keyword);
        config.cheap_bare_nats = 16.0;
        config.loose_frames = loose;
        Stage s(config);
        s.born(1, 1000.0);
        s.text(1, 1000.0, "NQ K5IU OK ", 0.0);
        s.text(1, 1000.0, "NQ K5IU OK ", 20.0);
        s.search.advance(70.0);
        return s.row("K5IU") != nullptr;
    };
    EXPECT_TRUE(run(1.0, 1.0));
    EXPECT_FALSE(run(0.0, 1.0));
    EXPECT_FALSE(run(1.0, 0.0));
}

TEST(Frames1, ALooseFrameSurvivesAMergedReading) {
    // One transmission read by two tracks 10 Hz apart is one occurrence: the first track's reading makes it, unframed, and the
    // second's merges into it. Only the second is loosely framed (NQ before K5IU); the occurrence keeps the frame, so K5IU (14.65
    // nats, cheap at 16) read so twice passes at the framed bar of 2.
    const auto run = [](const std::string& second_lead) {
        CallSearchConfig config = keyword_frame_only(1.0);
        config.cheap_bare_nats = 16.0;
        Stage s(config);
        s.born(1, 1000.0);
        s.born(2, 1010.0);
        for (int k = 0; k < 2; ++k) {
            s.text(1, 1000.0, "OK K5IU OK ", 20.0 * k);
            s.text(2, 1010.0, second_lead + " K5IU OK ", 20.0 * k);
        }
        s.search.advance(80.0);
        return s.row("K5IU") != nullptr;
    };
    EXPECT_TRUE(run("NQ"));
    EXPECT_FALSE(run("OK"));
}

TEST(Frames1, ALooseFrameSignsNothing) {
    // A 1x1 needs 3 points bare, 2 signed: a garbled CQ before W6S twice leaves it at the bare bar, and the List's Signed unset.
    const auto run = [](const std::string& lead, int times) {
        const CallSearchConfig config = keyword_frame_only(1.0);
        Stage s(config);
        s.born(1, 1000.0);
        for (int k = 0; k < times; ++k) s.text(1, 1000.0, lead + " W6S TU ", 20.0 * k);  // TU: no joined W6SOK
        s.search.advance(20.0 * times + 50.0);
        const CallRow* row = s.row("W6S");
        return row == nullptr ? -1 : (row->framed ? 1 : 0);
    };
    EXPECT_EQ(run("NQ", 2), -1);
    EXPECT_EQ(run("NQ", 3), 0);
    EXPECT_EQ(run("CQ", 2), 1);
}

TEST(Frames1, ALooseFrameDoesNotLowerAListedCallsBar) {
    // A listed call framed needs 1 point (points_known), bare 2 (points_known_bare): a loose frame leaves it at 2.
    const auto run = [](const std::string& lead) {
        const CallSearchConfig config = keyword_frame_only(1.0);
        auto known = std::make_shared<KnownCalls>();
        known->add("K5IU");
        Stage s(config, known);
        s.born(1, 1000.0);
        s.text(1, 1000.0, lead + " K5IU OK ", 0.0);
        s.search.advance(50.0);
        return s.row("K5IU") != nullptr;
    };
    EXPECT_FALSE(run("NQ"));
    EXPECT_TRUE(run("CQ"));
}

// ---- The CQ flag (cq-flag-1)

namespace {

// Whether some reading of `base` in `text` is read as the station calling CQ: 1 or 0, -1 when there is no reading of it.
int cq_flag(const std::string& text, const std::string& base, int garbled = 0) {
    const std::vector<DecodedSymbol> s = symbols(text);
    const std::vector<Word> w = words_of(s);
    ReadOptions options;
    options.segment_joined = 1;
    options.cq_garbled = garbled;
    int found = -1;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
        if (r.base == base) found = std::max(found, r.cq ? 1 : 0);
    return found;
}

}  // namespace

TEST(CqFlag1, TheStationCallingCq) {
    // CQ or TEST before the call, past its repeats and stray letters; DX, POTA, SOTA or an event word after CQ; any of them then DE;
    // CQ, a word that is no call, then DE.
    for (const char* text : {"CQ CQ DE W1AW W1AW K ", "CQ W1AW ", "CQ W1AW W1AW ", "CQ E W1AW ", "TEST W1AW ", "CQ TEST W1AW ",
                             "CQ TEST DE W1AW ", "CQ DX W1AW ", "CQ DX DE W1AW ", "CQ POTA W1AW ", "CQ SOTA DE W1AW ", "CQ CWT W1AW ",
                             "CQ SST DE W1AW ", "CQ EU DE W1AW ", "CQCQ DE W1AW ", "TESTTEST W1AW "})
        EXPECT_EQ(cq_flag(text, "W1AW"), 1) << text;
}

TEST(CqFlag1, NotACq) {
    // Signed, but no CQ: the call after DE in a QSO, before K, after QRZ, after TU; an event word or DX without CQ; DE without CQ.
    for (const char* text : {"K1ABC DE W1AW K ", "DE W1AW K ", "W1AW K ", "QRZ DE W1AW ", "QRZ W1AW ", "TU W1AW ", "CWT W1AW ",
                             "DX W1AW ", "OK DE W1AW ", "CQ OK W1AW ", "W1AW CQ ", "UR 5NN W1AW "})
        EXPECT_EQ(cq_flag(text, "W1AW"), 0) << text;
    // A call between CQ and DE is the one calling CQ; the call after DE answers it.
    EXPECT_EQ(cq_flag("CQ W1AW DE K1ABC K ", "K1ABC"), 0);
    EXPECT_EQ(cq_flag("CQ W1AW DE K1ABC K ", "W1AW"), 1);
    // CQ further back than one word between it and DE.
    EXPECT_EQ(cq_flag("CQ EU OK DE W1AW ", "W1AW"), 0);
}

TEST(CqFlag1, GluedJoinedStrippedAndSegmentedReadings) {
    EXPECT_EQ(cq_flag("CQW1AW ", "W1AW"), 1);              // glued to CQ
    EXPECT_EQ(cq_flag("CQ DEW1AW ", "W1AW"), 1);           // glued to DE, CQ the word before
    EXPECT_EQ(cq_flag("W1AWDEK1ABC ", "K1ABC"), 0);        // glued to DE after another call
    EXPECT_EQ(cq_flag("CQ DE W 1AW ", "W1AW"), 1);         // joined
    EXPECT_EQ(cq_flag("CQ DE EW1AW ", "W1AW"), 1);         // a stray E stripped off the front
    EXPECT_EQ(cq_flag("CQ DE W1AWT ", "W1AW"), 1);         // a stray T stripped off the end
    EXPECT_EQ(cq_flag("CQDXCQDXDEK8DXK8DXK ", "K8DX"), 1);  // segmented: CQ DX CQ DX DE K8DX K8DX K
    EXPECT_EQ(cq_flag("TUDEK8DXK8DXK ", "K8DX"), 0);
}

TEST(CqFlag1, AGarbledCqOnlyAsTheVariant) {
    for (const char* text : {"NQ W1AW ", "NQ DE W1AW ", "TES W1AW ", "Q CWT W1AW "}) {
        EXPECT_EQ(cq_flag(text, "W1AW"), 0) << text;
        EXPECT_EQ(cq_flag(text, "W1AW", 1), 1) << text;
    }
    EXPECT_EQ(cq_flag("OK W1AW ", "W1AW", 1), 0);
}

TEST(CqFlag1, TheRowsFlagsAndTheCsvColumns) {
    // A call read once calling CQ keeps the flag through readings that are not; a call only answering never gets it; a call read
    // after DE is flagged DE, calling CQ or not; one read only bare is neither. The flags change no call: the same rows, points and
    // signing with the garbled CQ's variant on or off.
    const auto run = [](double garbled) {
        CallSearchConfig config;
        config.cq_garbled = garbled;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "CQ CQ DE K1ABC K1ABC K ", 0.0);
        s->text(1, 1000.0, "K1ABC DE W1AW K ", 20.0);
        s->text(1, 1000.0, "W1AW DE K1ABC K ", 40.0);
        s->text(1, 1000.0, "NQ DE K2XYZ K2XYZ K ", 60.0);
        s->text(1, 1000.0, "NQ DE K2XYZ K ", 80.0);
        s->text(1, 1000.0, "TU K3LR ", 100.0);
        s->text(1, 1000.0, "TU K3LR ", 120.0);
        s->search.advance(300.0);
        return s;
    };
    const auto off = run(0.0), on = run(1.0);
    ASSERT_NE(off->row("K1ABC"), nullptr);
    ASSERT_NE(off->row("W1AW"), nullptr);
    ASSERT_NE(off->row("K2XYZ"), nullptr);
    ASSERT_NE(off->row("K3LR"), nullptr);
    EXPECT_TRUE(off->row("K1ABC")->cq);
    EXPECT_TRUE(off->row("K1ABC")->de);
    EXPECT_TRUE(off->row("W1AW")->de);
    EXPECT_TRUE(off->row("K2XYZ")->de);
    EXPECT_FALSE(off->row("K3LR")->cq);
    EXPECT_FALSE(off->row("K3LR")->de);
    EXPECT_FALSE(off->row("W1AW")->cq);
    EXPECT_TRUE(off->row("W1AW")->framed);
    EXPECT_FALSE(off->row("K2XYZ")->cq);
    EXPECT_TRUE(on->row("K2XYZ")->cq);
    ASSERT_EQ(off->search.calls().size(), on->search.calls().size());
    for (const CallRow& r : off->search.calls()) {
        const CallRow* other = on->row(r.base);
        ASSERT_NE(other, nullptr) << r.base;
        EXPECT_EQ(r.points, other->points) << r.base;
        EXPECT_EQ(r.framed, other->framed) << r.base;
        EXPECT_EQ(r.de, other->de) << r.base;
        EXPECT_EQ(r.freq_hz, other->freq_hz) << r.base;
    }
    std::vector<CallRow> rows = off->search.calls();
    std::sort(rows.begin(), rows.end(), [](const CallRow& a, const CallRow& b) { return a.base < b.base; });
    const std::string csv = calls_csv(rows);
    EXPECT_NE(csv.find(",first_utc,last_utc,cq,de\n"), std::string::npos);
    EXPECT_NE(csv.find("\nK1ABC,K1ABC,"), std::string::npos);
    EXPECT_NE(csv.find(",,,1,1\nK2XYZ,K2XYZ,"), std::string::npos);  // K1ABC's row ends in cq 1, de 1 (no times without a start)
    EXPECT_NE(csv.find(",,,0,1\nK3LR,K3LR,"), std::string::npos);    // K2XYZ's in 0, 1
    EXPECT_NE(csv.find(",,,0,0\nW1AW,W1AW,"), std::string::npos);    // K3LR's in 0, 0
    EXPECT_EQ(csv.substr(csv.size() - 6), ",,0,1\n");                 // and W1AW's in 0, 1
    for (const CallRow& r : off->search.candidates())
        if (r.base == "K1ABC") EXPECT_TRUE(r.cq && r.de);
}

TEST(CqFlag1, TheSenderAfterDe) {
    // DE right before the call, past its repeats and stray letters, in any reading; a garbled DE, DE after the call, or none is not.
    const auto de = [](const std::string& text, const std::string& base) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.segment_joined = 1;
        int found = -1;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.base == base) found = std::max(found, r.de ? 1 : 0);
        return found;
    };
    for (const char* text : {"K1ABC DE W1AW K ", "DE W1AW ", "CQ CQ DE W1AW W1AW K ", "DE E W1AW ", "DEW1AW ", "DE W 1AW ", "DE EW1AW ",
                             "K1ABCDEW1AW "})
        EXPECT_EQ(de(text, "W1AW"), 1) << text;
    for (const char* text : {"CQ W1AW ", "W1AW DE K1ABC ", "B W1AW ", "NE W1AW ", "TU W1AW ", "W1AW K "})
        EXPECT_EQ(de(text, "W1AW"), 0) << text;
}

TEST(CqFlag1, TheTurnVariants) {
    // The review's case: a runner's TEST, then after the caller's turn the caller's call and a report. Off by default, so read as a CQ;
    // with cq_exchange_rule a call followed by a report or an exchange is not the CQ's sender, and with cq_max_gap_spaces a frame
    // with a gap longer than that many word spaces is none (7 dits a space, the dit from the call's own word).
    const auto flag = [](const std::string& text, const std::string& base, int exchange, double gap) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.segment_joined = 1;
        options.cq_exchange_rule = exchange;
        options.cq_max_gap_spaces = gap;
        int found = -1;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.base == base) found = std::max(found, r.cq ? 1 : 0);
        return found;
    };
    EXPECT_EQ(flag("TEST W3ABC 5NN ", "W3ABC", 0, 0.0), 1);
    for (const char* text : {"TEST W3ABC 5NN ", "TEST W3ABC W3ABC 599 ", "CQ W3ABC ENN ", "TEST W3ABC R5NN ", "TEST W3ABC JIM 12 ",
                             "TESTW3ABC5NN "})
        EXPECT_EQ(flag(text, "W3ABC", 1, 0.0), 0) << text;
    for (const char* text : {"CQ TEST W3ABC W3ABC TEST ", "CQ W3ABC K ", "CQ DE W3ABC W3ABC ", "TEST W3ABC "})
        EXPECT_EQ(flag(text, "W3ABC", 1, 0.0), 1) << text;
    const std::string pause(30, ' ');  // 30 symbols of 0.1 s: 3 s, about 51 of W3ABC's word spaces (0.059 s at 0.5 s for 59 dits)
    EXPECT_EQ(flag("TEST" + pause + "W3ABC K ", "W3ABC", 0, 0.0), 1);
    EXPECT_EQ(flag("TEST" + pause + "W3ABC K ", "W3ABC", 0, 3.0), 0);
    EXPECT_EQ(flag("TEST W3ABC K ", "W3ABC", 0, 3.0), 1);                 // one space: 0.1 s, 1.7 word spaces
    EXPECT_EQ(flag("CQ" + pause + "DE W3ABC K ", "W3ABC", 0, 3.0), 0);    // a gap anywhere in the frame
    EXPECT_EQ(flag("CQ" + pause + "DE W3ABC K ", "W3ABC", 0, 60.0), 1);
    EXPECT_EQ(flag("CQ" + pause + "CQW3ABC K ", "W3ABC", 0, 3.0), 1);      // the glued CQ is the frame, no gap inside a word
}

TEST(CqFlag1, TheStageTakesNoCqAcrossATurnByDefault) {
    // The review's case on a runner's track: the runner's TEST, a pause for the caller's turn, the caller's call. At the stage's default
    // (cq_max_gap_spaces 10) the caller is not flagged CQ; at 0 (the rule before) it is. The call lists are the same either way.
    const std::string pause(30, ' ');
    const auto run = [&](double gap) {
        CallSearchConfig config;
        config.cq_max_gap_spaces = gap;
        config.cq_after_call = 0.0;  // the gap rule alone: K1ABC before TEST would unflag W3ABC by itself (calls-trunc-1)
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "TU K1ABC TEST" + pause + "W3ABC 5NN ", 0.0);
        s->text(1, 1000.0, "TU K1ABC TEST" + pause + "W3ABC 5NN ", 30.0);
        s->text(1, 1000.0, "CQ TEST K1ABC K1ABC TEST ", 60.0);
        s->search.advance(300.0);
        return s;
    };
    const auto dflt = run(CallSearchConfig{}.cq_max_gap_spaces), off = run(0.0);
    ASSERT_NE(dflt->row("W3ABC"), nullptr);
    ASSERT_NE(dflt->row("K1ABC"), nullptr);
    EXPECT_FALSE(dflt->row("W3ABC")->cq);
    EXPECT_TRUE(off->row("W3ABC")->cq);
    EXPECT_TRUE(dflt->row("K1ABC")->cq);
    ASSERT_EQ(dflt->search.calls().size(), off->search.calls().size());
    for (const CallRow& r : dflt->search.calls()) {
        ASSERT_NE(off->row(r.base), nullptr) << r.base;
        EXPECT_EQ(r.points, off->row(r.base)->points) << r.base;
    }
}

namespace {

// Symbols for TEST, a pause of pause_s, then the call's words, each character char_s long and the words char_s apart; with untimed,
// the call's characters all at one instant (no duration).
std::vector<DecodedSymbol> paced(const std::vector<std::string>& after, double char_s, double pause_s, bool untimed = false) {
    std::vector<DecodedSymbol> out;
    double t = 0.0;
    const auto word = [&](const std::string& w, bool still) {
        for (const char c : w) {
            DecodedSymbol s;
            s.text = std::string(1, c);
            s.start_s = t;
            s.end_s = still ? t : t + char_s;
            if (!still) t += char_s;
            out.push_back(s);
        }
    };
    const auto space = [&](double gap_s) {
        DecodedSymbol s;
        s.text = " ";
        s.start_s = t;
        s.end_s = t + gap_s;
        t += gap_s;
        out.push_back(s);
    };
    word("TEST", false);
    space(pause_s);
    for (const std::string& w : after) {
        word(w, untimed);
        space(char_s);
    }
    return out;
}

int paced_cq(const std::vector<DecodedSymbol>& s, const std::string& base, double gap_spaces) {
    const std::vector<Word> w = words_of(s);
    ReadOptions options;
    options.cq_max_gap_spaces = gap_spaces;
    int found = -1;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
        if (r.base == base) found = std::max(found, r.cq ? 1 : 0);
    return found;
}

}  // namespace

TEST(CqFlag1, TheGapRuleScalesWithTheSendersSpeed) {
    // A 3 s pause after TEST: at 0.1 s a character W3ABC's word space is 7 x 0.5 s / 59 dits = 0.059 s, so 3 s is 51 of them and the
    // frame is none at 10; at 1 s a character the space is 0.59 s and 3 s is 5.1 of them, inside 10.
    EXPECT_EQ(paced_cq(paced({"W3ABC", "K"}, 0.1, 3.0), "W3ABC", 10.0), 0);
    EXPECT_EQ(paced_cq(paced({"W3ABC", "K"}, 1.0, 3.0), "W3ABC", 10.0), 1);
    EXPECT_EQ(paced_cq(paced({"W3ABC", "K"}, 0.1, 3.0), "W3ABC", 0.0), 1);  // no limit
}

TEST(CqFlag1, AnUntimedCallKeepsItsFrame) {
    // The call's word of no duration gives no word space to measure by: the gap is not tested, whatever the earlier words' times.
    EXPECT_EQ(paced_cq(paced({"W3ABC", "K"}, 0.1, 3.0, true), "W3ABC", 10.0), 1);
    std::vector<DecodedSymbol> none = paced({"W3ABC", "K"}, 0.1, 3.0);
    for (DecodedSymbol& s : none) s.start_s = s.end_s = 0.0;
    EXPECT_EQ(paced_cq(none, "W3ABC", 10.0), 1);
}

TEST(CqFlag1, APauseBetweenTheCallsRepeats) {
    // The frame is measured from the call's first copy past its repeats: TEST W3ABC, a pause, W3ABC again, flags both copies; a pause
    // before the first copy does not.
    std::vector<DecodedSymbol> s = paced({"W3ABC"}, 0.1, 0.1);
    std::vector<DecodedSymbol> again = paced({"W3ABC"}, 0.1, 0.1);  // to append: the call after a 3 s pause
    const double shift = s.back().end_s + 3.0;
    for (std::size_t i = 4; i < again.size(); ++i) {  // past TEST: the pause symbol, then W3ABC and its space
        DecodedSymbol x = again[i];
        x.start_s += shift;
        x.end_s += shift;
        if (i == 4) x.text = " ";
        s.push_back(x);
    }
    const std::vector<Word> w = words_of(s);
    ASSERT_EQ(w.size(), 3u);  // TEST W3ABC W3ABC
    ReadOptions options;
    options.cq_max_gap_spaces = 10.0;
    int flagged = 0, readings = 0;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, options)) {
        if (r.base != "W3ABC" || r.reading != Reading::Whole) continue;
        ++readings;
        flagged += r.cq ? 1 : 0;
    }
    EXPECT_EQ(readings, 2);
    EXPECT_EQ(flagged, 2);
    EXPECT_EQ(paced_cq(paced({"W3ABC", "W3ABC"}, 0.1, 3.0), "W3ABC", 10.0), 0);
}

// ---- Prefix busts, merged symbols, answerers' CQ flags (calls-trunc-1)

namespace {

bool has_candidate(const Stage& s, const std::string& base) {
    const std::vector<CallRow> c = s.search.candidates();
    return std::any_of(c.begin(), c.end(), [&](const CallRow& r) { return r.base == base; });
}

double candidate_points(const Stage& s, const std::string& base) {
    for (const CallRow& r : s.search.candidates())
        if (r.base == base) return r.points;
    return -1.0;
}

}  // namespace

TEST(CallsTrunc1, AJoinIsReadAgainWhenItsLastLetterArrives) {
    // A041's mechanism: a letter-spaced call whose first letter settles before its last is decoded. Read once, the join sees K B 8 B G
    // and gives KB8BG; with join_reread, the U read later joins the words before it, and KB8BGU is read too.
    const auto run = [](double reread) {
        CallSearchConfig config;
        config.join_reread = reread;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "CQ DE K B 8 B G ", 0.0);
        s->search.advance(12.0);  // settled to 2 s: every word so far
        s->text(1, 1000.0, "U K ", 1.7);
        s->search.advance(30.0);
        return s;
    };
    const auto off = run(0.0), on = run(1.0);
    EXPECT_TRUE(has_candidate(*off, "KB8BG"));
    EXPECT_FALSE(has_candidate(*off, "KB8BGU"));
    EXPECT_TRUE(has_candidate(*on, "KB8BG"));
    EXPECT_TRUE(has_candidate(*on, "KB8BGU"));
    // The words read before give nothing again: KB8BG's one transmission is one occurrence, 0.75 points.
    EXPECT_DOUBLE_EQ(candidate_points(*on, "KB8BG"), 0.75);
    EXPECT_DOUBLE_EQ(candidate_points(*on, "KB8BGU"), 0.75);
}

TEST(CallsTrunc1, OnlyTheLongestJoinUnlessItAddsOnlySignOffs) {
    const auto joined = [](const std::string& text, int longest) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.join_longest = longest;
        std::vector<std::string> out;  // the joins from the word after DE
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.reading == Reading::Joined && r.first_word == 1) out.push_back(r.base);
        return out;
    };
    using V = std::vector<std::string>;
    EXPECT_EQ(joined("DE K B 8 B G U ", 0), (V{"KB8B", "KB8BG", "KB8BGU"}));
    EXPECT_EQ(joined("DE K B 8 B G U ", 1), (V{"KB8BGU"}));
    // A K or R after it is a sign-off or a roger: the call before it is read as well.
    EXPECT_EQ(joined("DE W 4 PM K ", 1), (V{"W4PM", "W4PMK"}));
    EXPECT_EQ(joined("DE W 4 PM R ", 1), (V{"W4PM", "W4PMR"}));
}

TEST(CallsTrunc1, ACallExtendingItsPrefixOnItsCarrierHoldsIt) {
    // A043's mechanism in kind: two transmissions read W B 0 O D W (joins WB0O, WB0OD and WB0ODW, 0.75 each), one with the last W
    // lost (WB0OD whole, 1 point). WB0OD has 2.5 points to WB0ODW's 1.5, so by points alone it holds WB0ODW and is reported. With
    // extension_ratio 1, WB0OD's own points outside the transmissions WB0ODW was read in are 1, WB0ODW's 1.5 reach them and
    // covers_own_points: WB0ODW holds WB0OD (and WB0O) on its carrier, and is reported once it passes its own bar.
    const auto run = [](double ratio, int joined_sendings, int whole_sendings) {
        CallSearchConfig config;
        config.extension_ratio = ratio;
        config.join_longest = 0.0;  // every join read, the shorter ones too
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        double t = 0.0;
        for (int i = 0; i < joined_sendings; ++i, t += 30.0) s->text(1, 1000.0, "DE W B 0 O D W K ", t);
        for (int i = 0; i < whole_sendings; ++i, t += 30.0) s->text(1, 1000.0, "DE WB0OD K ", t);
        s->search.advance(t + 60.0);
        return s;
    };
    EXPECT_NE(run(0.0, 2, 1)->row("WB0OD"), nullptr);
    EXPECT_EQ(run(0.0, 2, 1)->row("WB0ODW"), nullptr);
    EXPECT_EQ(run(1.0, 2, 1)->row("WB0OD"), nullptr);
    EXPECT_EQ(run(1.0, 2, 1)->row("WB0ODW"), nullptr);  // 1.5 points: below its bar of 2
    EXPECT_EQ(run(1.0, 2, 1)->row("WB0O"), nullptr);
    EXPECT_NE(run(1.0, 3, 1)->row("WB0ODW"), nullptr);  // 2.25
    EXPECT_EQ(run(1.0, 3, 1)->row("WB0OD"), nullptr);
    // The shorter call read alone more often than the longer at all stays: 3 of its own against 1.5.
    EXPECT_NE(run(1.0, 2, 3)->row("WB0OD"), nullptr);
    EXPECT_EQ(run(1.0, 2, 3)->row("WB0ODW"), nullptr);
    // One transmission of the longer is no hold (covers_own_points 1.5): HC5A M.
    EXPECT_NE(run(1.0, 1, 2)->row("WB0OD"), nullptr);
}

TEST(CallsTrunc1, NoExtensionHoldBySignOffsStraysOrAnotherCarrier) {
    const auto run = [](const std::string& text, int sendings) {
        CallSearchConfig config;
        config.extension_ratio = 1.0;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < sendings; ++i) s->text(1, 1000.0, text, 30.0 * i);
        s->search.advance(30.0 * sendings + 60.0);
        return s;
    };
    EXPECT_NE(run("DE W4PM K ", 3)->row("W4PM"), nullptr);   // W4PMK: a sign-off
    EXPECT_NE(run("QRZ W6SX E ", 2)->row("W6SX"), nullptr);  // W6SXE: a stray E (KC2LRC-2's W6SX, RBN-confirmed)
    EXPECT_NE(run("DE N2ZQ T K ", 3)->row("N2ZQ"), nullptr); // N2ZQT: a stray T
    // G4AOK: the whole word G4A and the next word, a join that covers it (joined_covers): no hold without readings of its own.
    EXPECT_NE(run("DE G4A OK ", 3)->row("G4A"), nullptr);
    // The longer call on a carrier 50 Hz away is another station: each is reported at its own place.
    CallSearchConfig config;
    config.extension_ratio = 1.0;
    config.join_longest = 0.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.born(2, 1050.0);
    s.text(1, 1000.0, "DE WB0OD K ", 0.0);
    s.text(1, 1000.0, "DE WB0OD K ", 30.0);
    for (int i = 0; i < 4; ++i) s.text(2, 1050.0, "DE W B 0 O D W K ", 60.0 + 30.0 * i);
    s.search.advance(300.0);
    EXPECT_NE(s.row("WB0OD"), nullptr);
    EXPECT_NE(s.row("WB0ODW"), nullptr);
}

TEST(CallsTrunc1, APrefixTieGoesToTheLongerCall) {
    // A020: WB3F read twice, then WB3FNJ twice at the same place, 2 points each. By default the tie goes to the earlier, WB3F; with
    // prefix_tie_longer to the longer, which takes the row.
    const auto run = [](double longer) {
        CallSearchConfig config;
        config.prefix_tie_longer = longer;
        config.extension_ratio = 0.0;  // the tie alone: the extension rule would give WB3FNJ the place too
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "DE WB3F K ", 0.0);
        s->text(1, 1000.0, "DE WB3F K ", 30.0);
        s->text(1, 1000.0, "DE WB3FNJ K ", 60.0);
        s->text(1, 1000.0, "DE WB3FNJ K ", 90.0);
        s->search.advance(200.0);
        return s;
    };
    EXPECT_NE(run(0.0)->row("WB3F"), nullptr);
    EXPECT_EQ(run(0.0)->row("WB3FNJ"), nullptr);
    EXPECT_EQ(run(1.0)->row("WB3F"), nullptr);
    EXPECT_NE(run(1.0)->row("WB3FNJ"), nullptr);
    // Not for a stray letter added: W6SX against W6SXI (an I, which no stripping takes off the end) stays the earlier's. Since
    // cq-false-1 an I read inside the word is a tail for the extension rule (extension_tiny_tail), but at extension_tiny_ratio 1.5 two
    // words of W6SXI against W6SX's two of its own hold nothing: W6SX keeps the place either way.
    const auto stray = [](double tiny) {
        CallSearchConfig config;
        config.prefix_tie_longer = 1.0;
        config.extension_tiny_tail = tiny;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "DE W6SX K ", 0.0);
        s->text(1, 1000.0, "DE W6SX K ", 30.0);
        s->text(1, 1000.0, "DE W6SXI K ", 60.0);
        s->text(1, 1000.0, "DE W6SXI K ", 90.0);
        s->search.advance(200.0);
        return s;
    };
    EXPECT_NE(stray(0.0)->row("W6SX"), nullptr);
    EXPECT_EQ(stray(0.0)->row("W6SXI"), nullptr);
    EXPECT_NE(stray(1.0)->row("W6SX"), nullptr);
    EXPECT_EQ(stray(1.0)->row("W6SXI"), nullptr);
}

TEST(CallsTrunc1, ADollarIsAlsoReadAsVAndU) {
    // A030: KC1YVU's V and U run together are $ (...-..-), which ends the word: KC1Y$ reads KC1Y. With merged_split 1 the word is also
    // read with V U, a stripped reading (0.5 point); at 2 also with S X.
    const auto run = [](double split, double ratio, int sendings) {
        CallSearchConfig config;
        config.merged_split = split;
        config.extension_ratio = ratio;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < sendings; ++i) {  // each transmission read before the next, as on a stream
            s->text(1, 1000.0, "DE KC1Y$ K ", 30.0 * i);
            s->search.advance(30.0 * i + 15.0);
        }
        s->search.advance(30.0 * sendings + 60.0);
        return s;
    };
    EXPECT_TRUE(has_candidate(*run(0.0, 0.0, 3), "KC1Y"));
    EXPECT_FALSE(has_candidate(*run(0.0, 0.0, 3), "KC1YVU"));
    EXPECT_DOUBLE_EQ(candidate_points(*run(1.0, 0.0, 3), "KC1YVU"), 1.5);
    EXPECT_FALSE(has_candidate(*run(1.0, 0.0, 3), "KC1YSX"));
    EXPECT_DOUBLE_EQ(candidate_points(*run(2.0, 0.0, 3), "KC1YSX"), 1.5);
    EXPECT_DOUBLE_EQ(candidate_points(*run(1.0, 0.0, 3), "KC1Y"), 3.0);  // the word without the $ as before
    EXPECT_NE(run(1.0, 0.0, 3)->row("KC1Y"), nullptr);
    // With the extension rule, once the split readings reach covers_own_points (the third transmission) they hold the fragment
    // at its next reading, which then leaves; and the longer call is reported on its own bar (4 x 0.5).
    EXPECT_NE(run(1.0, 1.0, 3)->row("KC1Y"), nullptr);  // reported at its second transmission, before any hold
    EXPECT_EQ(run(1.0, 1.0, 4)->row("KC1Y"), nullptr);
    EXPECT_NE(run(1.0, 1.0, 4)->row("KC1YVU"), nullptr);
    // The split letters take the $'s time: the reading is within the transmission.
    CallSearchConfig config;
    config.merged_split = 1.0;
    Stage s(config);
    std::vector<std::pair<std::string, Reading>> seen;
    s.search.set_reading_log([&](const CallReading& r, double) {
        if (r.base == "KC1YVU") {
            seen.emplace_back(r.base, r.reading);
            EXPECT_NEAR(r.start_s, 10.3, 1e-9);  // "DE " then K at 10.3 s
            EXPECT_NEAR(r.end_s, 10.8, 1e-9);    // the $ from 10.7 to 10.8 s: its U ends with it
        }
    });
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE KC1Y$ K ", 10.0);
    s.search.advance(40.0);
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0].second, Reading::Stripped);
}

TEST(CallsTrunc1, ACqAfterAnotherCallFlagsNoAnswer) {
    const auto flag = [](const std::string& text, const std::string& base, int after_call) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.segment_joined = 1;
        options.cq_after_call = after_call;
        int found = -1;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.base == base) found = std::max(found, r.cq ? 1 : 0);
        return found;
    };
    // The answerers of set A: the runner's call and TEST (or CQ) end his over; the call after it answers.
    for (const auto& [text, call] : std::vector<std::pair<std::string, std::string>>{
             {"TU K0AD TEST W8TDA ", "W8TDA"}, {"K0AD TEST WA1FCN ", "WA1FCN"}, {"TU W6S TEST NG2H NG2H TU ", "NG2H"},
             {"CQ CWT W8CAR CQ K1RIF DAN 1220 ", "K1RIF"}, {"TU KT T2M TEST N4JED ", "N4JED"}, {"K2WT TEST K7 D SE ", "K7DSE"},
             {"K0AD E TEST W8TDA ", "W8TDA"}, {"K0AD TEST DE W8TDA ", "W8TDA"}, {"W8CAR CQ CWT K1RIF ", "K1RIF"}}) {
        EXPECT_EQ(flag(text, call, 0), 1) << text;
        EXPECT_EQ(flag(text, call, 1), 0) << text;
    }
    // The runner's own call before the keyword, or a copy of it with a stray letter, is his CQ; CQ with no call before it too.
    for (const char* text : {"W1AW TEST W1AW ", "EW1AW TEST W1AW ", "CQ TEST W1AW ", "CQ CQ DE W1AW ", "TU TEST W1AW ", "CQ CWT W1AW ",
                             "QRZ TEST W1AW "})
        EXPECT_EQ(flag(text, "W1AW", 1), 1) << text;
    // The fourth word: CQ, a word that is no call, DE, with another call before the CQ (N3QE's CQ EU, K4GM answering).
    EXPECT_EQ(flag("N3QE CQ EU DE K4GM ", "K4GM", 0), 1);
    EXPECT_EQ(flag("N3QE CQ EU DE K4GM ", "K4GM", 1), 0);
    // A report run onto a word before the keyword is no station's call (the review of calls-trunc-1).
    for (const char* text : {"TU5NN TEST W1AW ", "R5NN TEST W1AW ", "EE5NN TEST W1AW "})
        EXPECT_EQ(flag(text, "W1AW", 1), 1) << text;
    // A copy of it one edit off, as the decoder garbles a runner's call (the 2026-11-19 80 m CWT's N3AD, VE3KIU).
    EXPECT_EQ(flag("R N3SD TEST N3AD ", "N3AD", 1), 1);
    EXPECT_EQ(flag("TU UE3KIU CQ CWT VE3KIU ", "VE3KIU", 1), 1);
    // Glued to the keyword: the pieces before it in its word, then the words before.
    EXPECT_EQ(flag("K0AD TESTW8TDA ", "W8TDA", 0), 1);
    EXPECT_EQ(flag("K0AD TESTW8TDA ", "W8TDA", 1), 0);
}

TEST(CallsTrunc1, ARowsFlagsAndFirstTimeComeFromItsSupport) {
    // A049: one reading flagged CQ at 0 s, then two bare readings 4 kHz away an hour later report the call. By default the row takes
    // the CQ flag and the first time from every reading; with row_flags_supported only from the occurrences that reported it.
    const auto run = [](double supported) {
        CallSearchConfig config;
        config.row_flags_supported = supported;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 5000.0);
        s->text(1, 1000.0, "CQ K1ABC ", 0.0);
        s->text(2, 5000.0, "K1ABC ", 3600.0);
        s->text(2, 5000.0, "K1ABC ", 3630.0);
        s->text(2, 5000.0, "CQ K1ABC ", 3700.0);  // after the report, a CQ reading where nothing holds it
        s->search.advance(3800.0);
        return s;
    };
    const auto before = run(0.0), after = run(1.0);
    ASSERT_NE(before->row("K1ABC"), nullptr);
    ASSERT_NE(after->row("K1ABC"), nullptr);
    EXPECT_TRUE(before->row("K1ABC")->cq);
    EXPECT_NEAR(before->row("K1ABC")->first_s, 0.3, 1e-9);
    EXPECT_NEAR(after->row("K1ABC")->first_s, 3600.0, 1e-9);
    EXPECT_TRUE(after->row("K1ABC")->cq);  // from the reading at 3 700 s
    // Without that last reading, no CQ flag.
    CallSearchConfig config;
    config.row_flags_supported = 1.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.born(2, 5000.0);
    s.text(1, 1000.0, "CQ K1ABC ", 0.0);
    s.text(2, 5000.0, "K1ABC ", 3600.0);
    s.text(2, 5000.0, "K1ABC ", 3630.0);
    s.search.advance(3700.0);
    ASSERT_NE(s.row("K1ABC"), nullptr);
    EXPECT_FALSE(s.row("K1ABC")->cq);
    EXPECT_FALSE(s.row("K1ABC")->de);
}

TEST(CallsTrunc1, TheDefaults) {
    // On by the measurement of calls-trunc-1 (A.12): the longest join, the extension rule at ratio 1, the $ split into V U, no CQ
    // flag after another call's CQ or TEST; variants off: the prefix tie to the longer, joins read again, a row's flags from its window.
    const CallSearchConfig c;
    EXPECT_EQ(c.join_longest, 1.0);
    EXPECT_EQ(c.extension_ratio, 1.0);
    EXPECT_EQ(c.prefix_tie_longer, 0.0);  // a variant since the review of calls-trunc-1
    EXPECT_EQ(c.merged_split, 1.0);
    EXPECT_EQ(c.cq_after_call, 1.0);
    EXPECT_EQ(c.join_reread, 0.0);
    EXPECT_EQ(c.row_flags_supported, 0.0);
    const ReadOptions o;  // read_calls's own defaults: the rules before
    EXPECT_EQ(o.join_longest, 0);
    EXPECT_EQ(o.cq_after_call, 0);
    EXPECT_EQ(o.join_reread_from, 0u);
    // At the stage's defaults an answerer after the runner's call and TEST is listed and not flagged CQ; the runner is.
    Stage s;
    s.born(1, 1000.0);
    for (int i = 0; i < 2; ++i) s.text(1, 1000.0, "TU K0AD TEST W8TDA 5NN TU K0AD TEST ", 30.0 * i);
    s.text(1, 1000.0, "CQ TEST K0AD K0AD TEST ", 60.0);
    s.search.advance(200.0);
    ASSERT_NE(s.row("W8TDA"), nullptr);
    ASSERT_NE(s.row("K0AD"), nullptr);
    EXPECT_FALSE(s.row("W8TDA")->cq);
    EXPECT_TRUE(s.row("K0AD")->cq);
}

TEST(CallsTrunc1, ARowsFlagsFromItsWindowOrOnlyFromItsCountedSupport) {
    // K1ABC read once after CQ at 1 000 Hz, where K1ABD, one edit away, is read four times and holds it; then twice bare at 5 000 Hz
    // within the window, which reports it. At 1 the window's every occurrence gives the row its flags, held or not; at 2 only those
    // the report counted, so the CQ reading K1ABD held gives none.
    const auto run = [](double mode) {
        CallSearchConfig config;
        config.row_flags_supported = mode;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 5000.0);
        for (int i = 0; i < 4; ++i) s->text(1, 1000.0, "DE K1ABD K ", 20.0 * i);
        s->text(1, 1000.0, "CQ K1ABC ", 100.0);
        s->text(2, 5000.0, "K1ABC ", 300.0);
        s->text(2, 5000.0, "K1ABC ", 330.0);
        s->search.advance(400.0);
        return s;
    };
    const auto window = run(1.0), counted = run(2.0), before = run(0.0);
    ASSERT_NE(window->row("K1ABC"), nullptr);
    ASSERT_NE(counted->row("K1ABC"), nullptr);
    EXPECT_TRUE(before->row("K1ABC")->cq);
    EXPECT_TRUE(window->row("K1ABC")->cq);
    EXPECT_NEAR(window->row("K1ABC")->first_s, 100.3, 1e-9);
    EXPECT_FALSE(counted->row("K1ABC")->cq);
    EXPECT_NEAR(counted->row("K1ABC")->first_s, 300.0, 1e-9);
}

TEST(CallsTrunc1, TheStagePassesJoinLongestToTheReader) {
    // read_track hands CallSearchConfig::join_longest to read_calls: at the default the shorter joins are not read at all.
    const auto run = [](double longest) {
        CallSearchConfig config;
        config.join_longest = longest;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "DE K B 8 B G U K ", 0.0);
        s->search.advance(60.0);
        return s;
    };
    EXPECT_FALSE(has_candidate(*run(1.0), "KB8BG"));
    EXPECT_TRUE(has_candidate(*run(1.0), "KB8BGU"));
    EXPECT_TRUE(has_candidate(*run(0.0), "KB8BG"));
}

TEST(CallsTrunc1, TheFragmentsOwnPointsCountOverTheBand) {
    // WB0OD signs four times on its own carrier (1 000 Hz); at 2 000 Hz W B 0 O D W is read three times (WB0ODW and WB0OD joined,
    // 0.75 each, every transmission both). On the 2 000 Hz carrier alone WB0OD has no points of its own and WB0ODW would hold it and
    // be reported; over the band WB0OD's four whole words outweigh WB0ODW's 2.25, so no hold, and WB0OD keeps the place by points.
    CallSearchConfig config;
    config.join_longest = 0.0;  // the shorter joins read, as on main
    Stage s(config);
    s.born(1, 1000.0);
    s.born(2, 2000.0);
    for (int i = 0; i < 4; ++i) s.text(1, 1000.0, "DE WB0OD K ", 20.0 * i);
    for (int i = 0; i < 3; ++i) s.text(2, 2000.0, "W B 0 O D W ", 100.0 + 20.0 * i);
    s.search.advance(300.0);
    EXPECT_NE(s.row("WB0OD"), nullptr);
    EXPECT_EQ(s.row("WB0ODW"), nullptr);
}

TEST(CallsTrunc1, AStrayLetterAddedIsNoTail) {
    // W B 0 O D I read three times (no whole word of WB0OD, so no cover) and WB0OD signed twice: WB0ODI has 2.25 points on the
    // carrier against WB0OD's 2 of its own, but its added I is a tiny word, a stray, so the extension rule does not hold WB0OD,
    // which keeps the place by points (4.25 against 2.25).
    CallSearchConfig config;
    config.join_longest = 0.0;
    Stage s(config);
    s.born(1, 1000.0);
    for (int i = 0; i < 3; ++i) s.text(1, 1000.0, "DE W B 0 O D I K ", 20.0 * i);
    for (int i = 0; i < 2; ++i) s.text(1, 1000.0, "DE WB0OD K ", 60.0 + 20.0 * i);
    s.search.advance(300.0);
    EXPECT_NE(s.row("WB0OD"), nullptr);
    EXPECT_EQ(s.row("WB0ODI"), nullptr);
}

TEST(CallsElem1, TheDefaults) {
    // On by the measurement of calls-elem-1 (A.12): the element rule at ratio 1; variants off: one element added, single readings
    // not pooled.
    const CallSearchConfig c;
    EXPECT_EQ(c.element_ratio, 1.0);
    EXPECT_EQ(c.element_added, 0.0);
    EXPECT_EQ(c.pool_min_place, 0.0);
    EXPECT_EQ(c.element_max_lost, 0.0);
    EXPECT_EQ(c.element_short_ratio, 0.0);
}

TEST(CallsElem1, ElementStringsAndRuns) {
    EXPECT_EQ(element_string("W5E"), ".--|.....|.");
    EXPECT_EQ(element_string("W5#"), "");  // a character with no code: none
    // Set A's busts: elements lost at the edges of the transmission, the run starting or ending inside a letter.
    EXPECT_TRUE(element_cut("W5E", "W5WMQ"));     // A001: the W's dashes lost
    EXPECT_TRUE(element_cut("N7V", "KC7V"));      // A002: K and the C's first dash and dot lost
    EXPECT_TRUE(element_cut("B0T", "E70T"));      // A029: the E and the 7's first dash
    EXPECT_TRUE(element_cut("EA3U", "EA3FZT"));   // A036: U is the start of F
    EXPECT_TRUE(element_cut("HA8A", "HA8JV"));    // A038
    EXPECT_TRUE(element_cut("W6SN", "W6SX"));     // A042
    EXPECT_TRUE(element_cut("OE5T", "OE5CSP"));   // A064
    EXPECT_TRUE(element_cut("M6PU", "W6PU"));     // A066: the W's first dot
    // A run of characters belongs to the character rules (extension, truncation), and a join of whole words gives only those.
    EXPECT_FALSE(element_cut("K1ABC", "EK1ABC"));
    EXPECT_FALSE(element_cut("WB0OD", "WB0ODW"));
    EXPECT_FALSE(element_cut("W5E", "W5E"));
    EXPECT_FALSE(element_cut("W5WMQ", "W5E"));
    EXPECT_FALSE(element_cut("K1ABC", "W1AW"));
    // One element added (A046: a dot in NE's letter gap reads B): only with added.
    EXPECT_FALSE(element_cut("B5A", "NE5A"));
    EXPECT_TRUE(element_cut("B5A", "NE5A", true));
    EXPECT_TRUE(element_cut("EA3U", "EA3FZT", true));
}

namespace {
// EA3FZT calls CQ `longs` times on one carrier, then EA3U signs `shorts` times (A036's bust in kind: the F's last dot lost), at
// short_hz; fragment_first puts EA3U's readings first.
std::unique_ptr<Stage> elem_run(double ratio, int longs, int shorts, double short_hz = 1000.0, bool fragment_first = false) {
    CallSearchConfig config;
    config.element_ratio = ratio;
    auto s = std::make_unique<Stage>(config);
    s->born(1, 1000.0);
    if (short_hz != 1000.0) s->born(2, short_hz);
    const std::uint32_t short_track = short_hz != 1000.0 ? 2 : 1;
    double t = 0.0;
    const auto read_longer = [&] {
        for (int i = 0; i < longs; ++i, t += 20.0) {
            s->text(1, 1000.0, "CQ EA3FZT ", t);
            s->search.advance(t + 15.0);
        }
    };
    const auto read_shorter = [&] {
        for (int i = 0; i < shorts; ++i, t += 20.0) {
            s->text(short_track, short_hz, "DE EA3U K ", t);
            s->search.advance(t + 15.0);
        }
    };
    if (fragment_first) {
        read_shorter();
        read_longer();
    } else {
        read_longer();
        read_shorter();
    }
    s->search.advance(t + 60.0);
    return s;
}
}  // namespace

TEST(CallsElem1, ACallHoldingAnothersElementsOnItsCarrierHoldsIt) {
    // Three character edits apart (U for F, Z and T dropped), so no variant of EA3FZT by edit distance: by default EA3U's two signed
    // readings report it. With element_ratio 1, EA3FZT's 4 points on the carrier reach EA3U's 2 of its own: held there, not reported.
    EXPECT_NE(elem_run(0.0, 4, 2)->row("EA3U"), nullptr);
    EXPECT_EQ(elem_run(1.0, 4, 2)->row("EA3U"), nullptr);
    EXPECT_NE(elem_run(1.0, 4, 2)->row("EA3FZT"), nullptr);
    // The fragment read more often than the longer call on the carrier stays, and holds nothing back: EA3FZT is no run of EA3U's.
    EXPECT_NE(elem_run(1.0, 2, 3)->row("EA3U"), nullptr);
    EXPECT_NE(elem_run(1.0, 2, 3)->row("EA3FZT"), nullptr);
    // Another carrier, 50 Hz away: another station.
    EXPECT_NE(elem_run(1.0, 4, 2, 1050.0)->row("EA3U"), nullptr);
    // Reported first, the fragment is withdrawn once the longer call holds it on the carrier.
    EXPECT_NE(elem_run(0.0, 4, 2, 1000.0, true)->row("EA3U"), nullptr);
    EXPECT_EQ(elem_run(1.0, 4, 2, 1000.0, true)->row("EA3U"), nullptr);
}

namespace {
// W5WMQ calls CQ four times on track 1 at 1 000 Hz, then W5E signs twice on track 2 at short_hz (A001's bust in kind): no other rule
// relates them (three edits, a 1x1 against five characters), so only the carrier path can hold W5E.
std::unique_ptr<Stage> w5_run(double ratio, double short_hz, int longs = 4) {
    CallSearchConfig config;
    config.element_ratio = ratio;
    auto s = std::make_unique<Stage>(config);
    s->born(1, 1000.0);
    s->born(2, short_hz);
    double t = 0.0;
    for (int i = 0; i < longs; ++i, t += 20.0) {
        s->text(1, 1000.0, "CQ W5WMQ ", t);
        s->search.advance(t + 15.0);
    }
    for (int i = 0; i < 2; ++i, t += 20.0) {
        s->text(2, short_hz, "DE W5E K ", t);
        s->search.advance(t + 15.0);
    }
    s->search.advance(t + 60.0);
    return s;
}
}  // namespace

TEST(CallsElem1, TheCarrierIsTruncationHzEitherSideAcrossBuckets) {
    // truncation_hz 10: held within 10 Hz either side, also across a bucket's edge (990.1 Hz lies in the bucket below 1 000 Hz's);
    // beyond, not.
    EXPECT_NE(w5_run(0.0, 1000.0)->row("W5E"), nullptr);
    EXPECT_EQ(w5_run(1.0, 1000.0)->row("W5E"), nullptr);
    EXPECT_EQ(w5_run(1.0, 1009.9)->row("W5E"), nullptr);
    EXPECT_EQ(w5_run(1.0, 990.1)->row("W5E"), nullptr);
    EXPECT_NE(w5_run(1.0, 1010.1)->row("W5E"), nullptr);
    EXPECT_NE(w5_run(1.0, 989.9)->row("W5E"), nullptr);
    EXPECT_NE(w5_run(1.0, 1000.0)->row("W5WMQ"), nullptr);
}

TEST(CallsElem1, ATieOnTheCarrierGoesToTheLonger) {
    // Two CQs of W5WMQ against W5E's two signed readings: 2 points each, at ratio 1 the tie holds W5E.
    EXPECT_EQ(w5_run(1.0, 1000.0, 2)->row("W5E"), nullptr);
    EXPECT_NE(w5_run(0.0, 1000.0, 2)->row("W5E"), nullptr);
}

TEST(CallsElem1, AFragmentReadMoreOftenKeepsBoth) {
    // A pair related only by elements is judged by the element rule alone: EA3U read five times is not held, and holds nothing.
    EXPECT_NE(elem_run(1.0, 2, 5)->row("EA3FZT"), nullptr);
    EXPECT_NE(elem_run(1.0, 2, 5)->row("EA3U"), nullptr);
}

TEST(CallsElem1, AListedFragmentIsNotHeld) {
    auto known = std::make_shared<KnownCalls>();
    known->add("EA3U");
    Stage s(CallSearchConfig{}, known);
    s.born(1, 1000.0);
    double t = 0.0;
    for (int i = 0; i < 4; ++i, t += 20.0) {
        s.text(1, 1000.0, "CQ EA3FZT ", t);
        s.search.advance(t + 15.0);
    }
    for (int i = 0; i < 2; ++i, t += 20.0) {
        s.text(1, 1000.0, "DE EA3U K ", t);
        s.search.advance(t + 15.0);
    }
    s.search.advance(t + 60.0);
    EXPECT_NE(s.row("EA3U"), nullptr);
}

TEST(CallsElem1, ElementCutEdgeCases) {
    EXPECT_FALSE(element_cut("W5WMQ", "W5WMQ"));
    EXPECT_FALSE(element_cut("W1AWX", "W1AW"));   // longer than L
    EXPECT_TRUE(element_cut("W1AWX", "W1AW/P"));  // X is the start of the slash's code
    EXPECT_TRUE(element_cut("K1T", "K1BXY"));
    EXPECT_FALSE(element_cut("E", "EE"));         // a run of characters
    EXPECT_TRUE(element_cut("E", "A"));           // one letter inside another
    EXPECT_FALSE(element_cut("", "W1AW"));
    EXPECT_EQ(element_string("W1AW/P"), ".--|.----|.-|.--|-..-.|.--.");
}

TEST(CallsElem1, OneElementAddedOnlyWithTheVariant) {
    // A046: NE5A read B5A, a dot in NE's letter gap. B5A signed twice passes the 1x1's signed bar; NE5A's elements hold B5A's only
    // with one element taken out, so only with element_added.
    const auto run = [](double added) {
        CallSearchConfig config;
        config.element_ratio = 1.0;
        config.element_added = added;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        double t = 0.0;
        for (int i = 0; i < 4; ++i, t += 20.0) {
            s->text(1, 1000.0, "CQ NE5A ", t);
            s->search.advance(t + 15.0);
        }
        for (int i = 0; i < 2; ++i, t += 20.0) {
            s->text(1, 1000.0, "DE B5A K ", t);
            s->search.advance(t + 15.0);
        }
        s->search.advance(t + 60.0);
        return s;
    };
    EXPECT_NE(run(0.0)->row("B5A"), nullptr);
    EXPECT_EQ(run(1.0)->row("B5A"), nullptr);
    EXPECT_NE(run(1.0)->row("NE5A"), nullptr);
}

TEST(CallsElem1, SingleReadingsDoNotPoolWithTheOption) {
    // K1XYZ read bare once at each of three places, kHz apart: pooled over the band, 3 points pass the bare bar of 2. With
    // pool_min_place 2 a place needs two transmissions of it before its readings pool: none here.
    const auto run = [](double min_place, bool twice_at_one) {
        CallSearchConfig config;
        config.pool_min_place = min_place;
        auto s = std::make_unique<Stage>(config);
        const double places[] = {1000.0, 3000.0, 5000.0};
        for (std::uint32_t k = 0; k < 3; ++k) {
            s->born(k + 1, places[k]);
            s->text(k + 1, places[k], "K1XYZ ", 30.0 * k);
        }
        if (twice_at_one) s->text(1, 1000.0, "K1XYZ ", 100.0);
        s->search.advance(200.0);
        return s;
    };
    EXPECT_NE(run(0.0, false)->row("K1XYZ"), nullptr);
    EXPECT_EQ(run(2.0, false)->row("K1XYZ"), nullptr);
    // Two transmissions at 1 000 Hz: those two pool (2 points), the single readings elsewhere do not.
    EXPECT_NE(run(2.0, true)->row("K1XYZ"), nullptr);
}

namespace {
// The CQ flag of a call's readings in a constructed text (the most of them: a row's flag is any reading's), with the lookback
// (ReadOptions::cq_lookback_chars) at `chars`; -1 when the call is not read. The frame's rules as at the stage's defaults.
int lookback_flag(const std::string& text, const std::string& base, std::size_t chars, int after = 0, int repeats = 0) {
    const std::vector<DecodedSymbol> s = symbols(text);
    const std::vector<Word> w = words_of(s);
    ReadOptions options;
    options.segment_joined = 1;
    options.cq_after_call = 1;
    options.cq_max_gap_spaces = 10.0;
    options.cq_lookback_chars = chars;
    options.cq_lookback_after = after;
    options.cq_lookback_repeats = repeats;
    int found = -1;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
        if (r.base == base) found = std::max(found, r.cq ? 1 : 0);
    return found;
}
}  // namespace

TEST(CqRbn1, TheRbnKeywordsAnywhereInTheLookback) {
    // CQ, TEST and QRZ (the RBN's first keywords) and words made of keywords run together, where the frame takes none: QRZ, TEST
    // before an event word, CQDE, CQCWT, a keyword further back than the frame reads (the texts of CW Skimmer's CQ-tagged calls the
    // frame missed on the D1a recordings, in kind).
    for (const auto& [text, call] : std::vector<std::pair<std::string, std::string>>{
             {"QRZ W1AW ", "W1AW"}, {"TEST CWT N2YO ", "N2YO"}, {"CQ CQ CQDE NR1R NR1R K ", "NR1R"}, {"QRL? CQCWT K3QP ", "K3QP"},
             {"CQCQCQ BE T WZ6T WZ6TK ", "WZ6T"}, {"CQ SEQP CQ S KP VE3KP ", "VE3KP"}, {"CQPOTADE KL7NL ", "KL7NL"},
             {"TESTDE AD5A VV ", "AD5A"}, {"CQ AB CD EF GH W1AW ", "W1AW"}}) {
        EXPECT_EQ(lookback_flag(text, call, 0), 0) << text;
        EXPECT_EQ(lookback_flag(text, call, 256), 1) << text;
    }
    // The limit: CQ 12 characters back (EF_ CD_ AB_ CQ_) is within 12, not 11.
    EXPECT_EQ(lookback_flag("CQ AB CD EF W1AW ", "W1AW", 12), 1);
    EXPECT_EQ(lookback_flag("CQ AB CD EF W1AW ", "W1AW", 11), 0);
    // DE, TU, K and the event words alone are no CQ keywords; nor is a word of keywords without CQ, TEST or QRZ (DECWT).
    for (const char* text : {"DE AB W1AW ", "TU W1AW ", "K W1AW OK ", "CWT AB W1AW ", "DECWT W1AW "})
        EXPECT_EQ(lookback_flag(text, "W1AW", 256), 0) << text;
}

TEST(CqRbn1, FdSsNaOnlyRightBeforeTheCallUpOnlyRightAfterIt) {
    for (const auto& [text, call] : std::vector<std::pair<std::string, std::string>>{
             {"SS N6TV N6TV ", "N6TV"}, {"FD W1AW ", "W1AW"}, {"NA K5AB K5AB ", "K5AB"}}) {
        EXPECT_EQ(lookback_flag(text, call, 0), 0) << text;
        EXPECT_EQ(lookback_flag(text, call, 256), 1) << text;
    }
    EXPECT_EQ(lookback_flag("SS OK N6TV ", "N6TV", 256), 0);  // a word of the exchange there, not the keyword
    for (const char* text : {"P5DX P5DX UP ", "P5DX UP5 ", "TU P5DX UP2 "}) {
        EXPECT_EQ(lookback_flag(text, "P5DX", 0), 0) << text;
        EXPECT_EQ(lookback_flag(text, "P5DX", 256), 1) << text;
    }
    EXPECT_EQ(lookback_flag("P5DX OK UP ", "P5DX", 256), 0);
    EXPECT_EQ(lookback_flag("P5DX UPX ", "P5DX", 256), 0);
}

TEST(CqRbn1, TheLookbackKeepsTheAnswerersOut) {
    // Another station's call between the keyword and the call: the keyword is that station's (the runner names his caller).
    EXPECT_EQ(lookback_flag("TEST W1AW AB W3ABC ", "W3ABC", 256), 0);
    EXPECT_EQ(lookback_flag("CQ CWT N5RZ K4IU K4IU GATOR 1221 ", "K4IU", 256), 0);
    // With cq_after_call, another station's call right before the keyword: its over ends there.
    EXPECT_EQ(lookback_flag("TU K0AD TEST OK W8TDA ", "W8TDA", 256), 0);
    EXPECT_EQ(lookback_flag("TU AB TEST OK W8TDA ", "W8TDA", 256), 1);
    // The call itself, a copy with a letter lost or one edit off, is no other station: the runner's own garbled calls between.
    EXPECT_EQ(lookback_flag("QRZ OK N3SD AB N3AD ", "N3AD", 256), 1);
    EXPECT_EQ(lookback_flag("QRZ N3A AB N3AD ", "N3AD", 256), 1);
    EXPECT_EQ(lookback_flag("W1AW TEST OK W1AW ", "W1AW", 256), 1);
    // A sign-off that ends a contact ends the lookback (a QSO turnover on the track).
    for (const char* end : {"SK", "<SK>", "CL", "QRT"})
        EXPECT_EQ(lookback_flag(std::string("QRZ OK ") + end + " W3ABC W3ABC ", "W3ABC", 256), 0) << end;
    EXPECT_EQ(lookback_flag("QRZ OK OK W3ABC W3ABC ", "W3ABC", 256), 1);
    // A call another station names (before 5NN or DE) is not flagged by the lookback.
    EXPECT_EQ(lookback_flag("QRZ OK W3ABC 5NN ", "W3ABC", 256), 0);
    EXPECT_EQ(lookback_flag("QRZ OK W3ABC DE W1AW ", "W3ABC", 256), 0);
}

TEST(CqRbn1, AKeywordAfterTheCallAndTheRepeats) {
    // cq_lookback_after: CQ, TEST or QRZ after the call (a runner's TU W1AW TEST), up to another station's call or an end of contact.
    EXPECT_EQ(lookback_flag("TU W1AW TEST ", "W1AW", 256, 0), 0);
    EXPECT_EQ(lookback_flag("TU W1AW TEST ", "W1AW", 256, 1), 1);
    EXPECT_EQ(lookback_flag("TU W1AW OK CQ ", "W1AW", 256, 1), 1);
    EXPECT_EQ(lookback_flag("W3ABC AB W1AW TEST ", "W3ABC", 256, 1), 0);
    EXPECT_EQ(lookback_flag("W1AW DE K1ABC SK CQ CQ ", "K1ABC", 256, 1), 0);
    EXPECT_EQ(lookback_flag("TU W1AW AB TEST ", "W1AW", 7, 1), 0);  // AB_ TEST_: 8 characters
    EXPECT_EQ(lookback_flag("TU W1AW AB TEST ", "W1AW", 8, 1), 1);
    // cq_lookback_repeats: sent so many times within the characters looked back over, its own run included.
    EXPECT_EQ(lookback_flag("QRZ OK W1AW ", "W1AW", 256, 0, 2), 0);
    EXPECT_EQ(lookback_flag("QRZ OK W1AW ", "W1AW", 256, 0, 0), 1);
    EXPECT_EQ(lookback_flag("QRZ W1AW OK W1AW ", "W1AW", 256, 0, 2), 1);
    EXPECT_EQ(lookback_flag("QRZ OK W1AW W1AW ", "W1AW", 256, 0, 2), 1);
    EXPECT_EQ(lookback_flag("QRZ OK W1AW W1AW ", "W1AW", 256, 0, 3), 0);
}

TEST(CqRbn1, TheRepeatCountTakesAJoinedReadingOnceAndStopsWhereTheScanDoes) {
    // A joined reading is one copy, however many words it takes (review of cq-rbn-1): W1 AW and W 1 AW are W1AW sent once.
    EXPECT_EQ(lookback_flag("QRZ OK W1 AW ", "W1AW", 256, 0, 0), 1);
    EXPECT_EQ(lookback_flag("QRZ OK W1 AW ", "W1AW", 256, 0, 2), 0);
    EXPECT_EQ(lookback_flag("QRZ OK W 1 AW ", "W1AW", 256, 0, 3), 0);
    // The count stops at an end of contact, as the keyword's scan does: the copy before SK is another QSO's.
    EXPECT_EQ(lookback_flag("W1AW SK QRZ OK W1AW ", "W1AW", 256, 0, 2), 0);
    EXPECT_EQ(lookback_flag("W1AW OK QRZ OK W1AW ", "W1AW", 256, 0, 2), 1);
    // And, with the gap on, at a pause: W1AW, 20 s, then QRZ OK W1AW in one transmission.
    const auto paused = [](double gap) {
        std::vector<DecodedSymbol> s = symbols("W1AW ", 0.0);
        const std::vector<DecodedSymbol> rest = symbols("QRZ OK W1AW ", 20.0);
        s.insert(s.end(), rest.begin(), rest.end());
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.cq_after_call = 1;
        options.cq_lookback_chars = 256;
        options.cq_lookback_repeats = 2;
        options.cq_lookback_gap_spaces = gap;
        int found = -1;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.base == "W1AW") found = std::max(found, r.cq ? 1 : 0);
        return found;
    };
    EXPECT_EQ(paused(0.0), 1);
    EXPECT_EQ(paused(10.0), 0);
    // UP counts only as the nearest word after the call, with cq_lookback_after on as well.
    EXPECT_EQ(lookback_flag("P5DX OK UP ", "P5DX", 256, 1), 0);
}

TEST(CqRbn1, APauseLongerThanTheGapEndsTheLookback) {
    // The runner's QRZ, then 20 s later a caller sending his call twice (the runner's call between unread): one transmission each.
    // With cq_lookback_gap_spaces 10 the pause (20 s, against a word space of 7 x 0.5 s / 59 dits = 0.059 s for W3ABC) ends the
    // lookback; within one transmission the keyword still counts.
    const auto flag = [](double gap, bool pause) {
        std::vector<DecodedSymbol> s = symbols("QRZ OK ", 0.0);
        const std::vector<DecodedSymbol> call = symbols("W3ABC W3ABC ", pause ? 20.0 : 0.7);
        s.insert(s.end(), call.begin(), call.end());
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.cq_after_call = 1;
        options.cq_lookback_chars = 256;
        options.cq_lookback_gap_spaces = gap;
        int found = -1;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.base == "W3ABC") found = std::max(found, r.cq ? 1 : 0);
        return found;
    };
    EXPECT_EQ(flag(0.0, true), 1);
    EXPECT_EQ(flag(10.0, true), 0);
    EXPECT_EQ(flag(10.0, false), 1);
    // The word right before the keyword is read across a pause, as in the frame (cq_after_call): K0AD, a pause, TEST W8TDA.
    std::vector<DecodedSymbol> s = symbols("TU K0AD ", 0.0);
    const std::vector<DecodedSymbol> rest = symbols("TEST OK W8TDA ", 20.0);
    s.insert(s.end(), rest.begin(), rest.end());
    const std::vector<Word> w = words_of(s);
    ReadOptions options;
    options.cq_after_call = 1;
    options.cq_lookback_chars = 256;
    options.cq_lookback_gap_spaces = 10.0;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
        if (r.base == "W8TDA") EXPECT_FALSE(r.cq);
    options.cq_after_call = 0;
    bool flagged = false;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
        if (r.base == "W8TDA") flagged = flagged || r.cq;
    EXPECT_TRUE(flagged);
}

TEST(CqRbn1, TheDefaults) {
    // Off, variants, by measurement on the 25 D1a recordings (A.12); read_calls's own defaults off too.
    const CallSearchConfig c;
    EXPECT_EQ(c.cq_lookback_chars, 0.0);
    EXPECT_EQ(c.cq_lookback_after, 0.0);
    EXPECT_EQ(c.cq_lookback_repeats, 0.0);
    EXPECT_EQ(c.cq_lookback_gap_spaces, 0.0);
    const ReadOptions o;
    EXPECT_EQ(o.cq_lookback_chars, 0u);
    EXPECT_EQ(o.cq_lookback_after, 0);
    EXPECT_EQ(o.cq_lookback_repeats, 0);
    EXPECT_EQ(o.cq_lookback_gap_spaces, 0.0);
    // At the stage's defaults QRZ before a call flags none, as on main.
    Stage s;
    s.born(1, 1000.0);
    s.text(1, 1000.0, "QRZ OK W1AW W1AW ", 0.0);
    s.search.advance(60.0);
    ASSERT_NE(s.row("W1AW"), nullptr);
    EXPECT_FALSE(s.row("W1AW")->cq);
}

TEST(CqRbn1, TheStageLooksBackOverTextReadBeforeAndChangesNoCall) {
    // QRZ read at 0 s, the call sent twice 30 s later: read once the first text has settled, the lookback reaches the earlier text
    // the stage keeps (history_s). The row's every field but `cq` is the same with the lookback off.
    const auto run = [](double chars) {
        CallSearchConfig config;
        config.cq_lookback_chars = chars;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "QRZ OK ", 0.0);
        s->search.advance(20.0);
        s->text(1, 1000.0, "W1AW W1AW ", 30.0);
        s->search.advance(60.0);
        return s;
    };
    const auto off = run(0.0), on = run(256.0);
    ASSERT_NE(off->row("W1AW"), nullptr);
    ASSERT_NE(on->row("W1AW"), nullptr);
    EXPECT_FALSE(off->row("W1AW")->cq);
    EXPECT_TRUE(on->row("W1AW")->cq);
    const CallRow &a = *off->row("W1AW"), &b = *on->row("W1AW");
    EXPECT_EQ(a.count, b.count);
    EXPECT_EQ(a.points, b.points);
    EXPECT_EQ(a.first_s, b.first_s);
    EXPECT_EQ(a.freq_hz, b.freq_hz);
    EXPECT_EQ(a.framed, b.framed);
    EXPECT_EQ(a.de, b.de);
    EXPECT_EQ(off->search.calls().size(), on->search.calls().size());
}

// ---- The CQ stratum's busts (cq-false-1). Made-up calls.

TEST(CqFalse1, ATinyTailReadInsideTheWordHoldsTheShorterCall) {
    // The station K3XYE signs twice with its E lost (K3XY, reported), then four times with its E read inside the word. Each K3XYE
    // word also gives K3XY a stripped reading (0.5), so K3XY has 2 + 2 = 4 points to K3XYE's 4, the tie to the earlier K3XY. With
    // extension_tiny_tail, K3XYE's 4 whole words on the carrier reach covers_own_points and extension_tiny_ratio (1.5) times K3XY's 2 of
    // its own: K3XYE holds K3XY and takes the row.
    const auto run = [](double tiny) {
        CallSearchConfig config;
        config.extension_tiny_tail = tiny;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < 2; ++i) s->text(1, 1000.0, "CQ K3XY K ", 30.0 * i);
        for (int i = 0; i < 4; ++i) s->text(1, 1000.0, "CQ K3XYE K ", 60.0 + 30.0 * i);
        s->search.advance(300.0);
        return s;
    };
    EXPECT_NE(run(0.0)->row("K3XY"), nullptr);
    EXPECT_EQ(run(0.0)->row("K3XYE"), nullptr);
    EXPECT_EQ(run(1.0)->row("K3XY"), nullptr);
    EXPECT_NE(run(1.0)->row("K3XYE"), nullptr);
}

TEST(CqFalse1, AStrayGluedOnAsOftenAsTheCallIsReadCleanKeepsTheCall) {
    // The review's cases: K3XY signed clean n times, then with a stray E, T or I glued on n times (K3XYE, a word). At
    // extension_tiny_ratio 1 the junk extension's n words reach K3XY's own n and take the row; above 1 (1.5, the default, or 2) they
    // fall short, and the real call keeps its row. Each a made-up call.
    const auto run = [](double ratio, const std::string& tail, int n) {
        CallSearchConfig config;
        config.extension_tiny_ratio = ratio;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < n; ++i) s->text(1, 1000.0, "DE K3XY K ", 30.0 * i);
        for (int i = 0; i < n; ++i) s->text(1, 1000.0, "DE K3XY" + tail + " K ", 30.0 * (n + i));
        s->search.advance(30.0 * 2 * n + 60.0);
        return s;
    };
    for (const auto& [tail, n] : std::vector<std::pair<std::string, int>>{{"E", 3}, {"T", 2}, {"I", 2}}) {
        for (const double keeps : {CallSearchConfig{}.extension_tiny_ratio, 2.0}) {
            EXPECT_NE(run(keeps, tail, n)->row("K3XY"), nullptr) << tail << ' ' << keeps;
            EXPECT_EQ(run(keeps, tail, n)->row("K3XY" + tail), nullptr) << tail << ' ' << keeps;
        }
        EXPECT_EQ(run(1.0, tail, n)->row("K3XY"), nullptr) << tail;
        EXPECT_NE(run(1.0, tail, n)->row("K3XY" + tail), nullptr) << tail;
    }
}

TEST(CqFalse1, ATinyTailReadOneAndAHalfTimesAsOftenTakesTheRow) {
    // The default extension_tiny_ratio 1.5 (covers_own_points's value): K3XY read clean twice, then K3XYT (its T inside the word)
    // three times. By points K3XY has 2 + 1.5 stripped = 3.5 to K3XYT's 3; the extension rule at 1.5 needs 1.5 x 2 = 3 whole words
    // of K3XYT and gives it the row (N0ZT's case on the 25: 3 against 2); at 2 it needs 4, and K3XY keeps the row.
    const auto run = [](double ratio) {
        CallSearchConfig config;
        config.extension_tiny_ratio = ratio;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < 2; ++i) s->text(1, 1000.0, "DE K3XY K ", 30.0 * i);
        for (int i = 0; i < 3; ++i) s->text(1, 1000.0, "DE K3XYT K ", 60.0 + 30.0 * i);
        s->search.advance(300.0);
        return s;
    };
    EXPECT_EQ(CallSearchConfig{}.extension_tiny_ratio, 1.5);
    EXPECT_EQ(run(1.5)->row("K3XY"), nullptr);
    EXPECT_NE(run(1.5)->row("K3XYT"), nullptr);
    EXPECT_NE(run(2.0)->row("K3XY"), nullptr);
    EXPECT_EQ(run(2.0)->row("K3XYT"), nullptr);
}

TEST(CqFalse1, AStrayWordAfterTheCallIsStillNoTail) {
    // K 3 X Y E letter-spaced three times (joins K3XY and K3XYE, 0.75 each, every transmission both) and K3XY signed twice: by
    // carrier points alone K3XYE's 2.25 would reach K3XY's 2 of its own, but its E is a word of its own, a stray, and with
    // extension_tiny_tail only the longer's whole and glued words weigh: no hold, and K3XY keeps the row by points.
    for (const double tiny : {0.0, 1.0}) {
        CallSearchConfig config;
        config.extension_tiny_tail = tiny;
        config.join_longest = 0.0;  // the shorter joins read too
        Stage s(config);
        s.born(1, 1000.0);
        for (int i = 0; i < 3; ++i) s.text(1, 1000.0, "DE K 3 X Y E K ", 30.0 * i);
        for (int i = 0; i < 2; ++i) s.text(1, 1000.0, "DE K3XY K ", 90.0 + 30.0 * i);
        s.search.advance(300.0);
        EXPECT_NE(s.row("K3XY"), nullptr) << tiny;
        EXPECT_EQ(s.row("K3XYE"), nullptr) << tiny;
    }
}

TEST(CqFalse1, AProsignRunOntoACallIsAlsoReadAsItsLetters) {
    // F5ZAA's last two letters run together are <AA> (.-.-), which ends the word: F5Z<AA> reads F5Z. With prosign_split the word is
    // also read with A A, a stripped reading (0.5 point); letters run on after the prosign (F5Z<AA>K) join the word, and the K comes
    // off the back as a stray. A prosign after a word space splits nothing.
    const auto run = [](double split, const std::string& text) {
        CallSearchConfig config;
        config.prosign_split = split;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < 3; ++i) {
            s->text(1, 1000.0, text, 30.0 * i);
            s->search.advance(30.0 * i + 15.0);
        }
        s->search.advance(200.0);
        return s;
    };
    EXPECT_FALSE(has_candidate(*run(0.0, "DE F5Z<AA> K "), "F5ZAA"));
    EXPECT_DOUBLE_EQ(candidate_points(*run(1.0, "DE F5Z<AA> K "), "F5ZAA"), 1.5);
    EXPECT_DOUBLE_EQ(candidate_points(*run(1.0, "DE F5Z<AA>K "), "F5ZAA"), 1.5);
    EXPECT_DOUBLE_EQ(candidate_points(*run(1.0, "DE F5Z<AA> K "), "F5Z"), 3.0);  // the word without the prosign as before
    EXPECT_FALSE(has_candidate(*run(1.0, "DE F5Z <AA> K "), "F5ZAA"));
    EXPECT_FALSE(has_candidate(*run(1.0, "DE F5Z <AR> "), "F5ZAR"));
    // The letters take the prosign's time (.-.-, 11 dits: A A 5 + 1 + 5), and the reading is a stripped one.
    CallSearchConfig config;
    config.prosign_split = 1.0;
    Stage s(config);
    std::vector<Reading> seen;
    s.search.set_reading_log([&](const CallReading& r, double) {
        if (r.base != "F5ZAA") return;
        seen.push_back(r.reading);
        EXPECT_NEAR(r.start_s, 10.3, 1e-9);  // "DE " then F at 10.3 s
        EXPECT_NEAR(r.end_s, 10.7, 1e-9);    // <AA> from 10.6 to 10.7 s: its second A ends with it
    });
    s.born(1, 1000.0);
    s.text(1, 1000.0, "DE F5Z<AA> K ", 10.0);
    s.search.advance(40.0);
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0], Reading::Stripped);
}

TEST(CqFalse1, ACqWhereAnotherCallsCqFlagsNothing) {
    // K3ABC calls CQ on track 1 (1 000 Hz) at 0, 20 and 40 s; K9XYZ is read after TEST on track 2, 10 Hz away, at 50 and 55 s (an
    // answerer read after a TEST, or the runner's call garbled). With cq_owner_hz 30 the station calling CQ there just before is
    // K3ABC, reported, read so within cq_owner_s more often than K9XYZ: K9XYZ is listed but not flagged. Off, flagged. Its row is
    // otherwise the same.
    const auto run = [](double hz, double other_hz, double later_s) {
        CallSearchConfig config;
        config.cq_owner_hz = hz;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, other_hz);
        for (int i = 0; i < 3; ++i) s->text(1, 1000.0, "CQ TEST K3ABC K3ABC ", 20.0 * i);
        s->search.advance(45.0);
        s->text(2, other_hz, "TEST K9XYZ ", 50.0 + later_s);
        s->text(2, other_hz, "TEST K9XYZ ", 55.0 + later_s);
        s->search.advance(200.0 + later_s);
        return s;
    };
    const auto off = run(0.0, 1010.0, 0.0), on = run(30.0, 1010.0, 0.0);
    ASSERT_NE(off->row("K9XYZ"), nullptr);
    ASSERT_NE(on->row("K9XYZ"), nullptr);
    EXPECT_TRUE(off->row("K9XYZ")->cq);
    EXPECT_FALSE(on->row("K9XYZ")->cq);
    EXPECT_TRUE(on->row("K3ABC")->cq);
    EXPECT_EQ(off->row("K9XYZ")->points, on->row("K9XYZ")->points);
    EXPECT_EQ(off->row("K9XYZ")->framed, on->row("K9XYZ")->framed);
    EXPECT_EQ(off->search.calls().size(), on->search.calls().size());
    // Beyond cq_owner_hz (50 Hz away), or over cq_owner_s after the other's last CQ (from 100 s on), the flag stands.
    EXPECT_TRUE(run(30.0, 1050.0, 0.0)->row("K9XYZ")->cq);
    EXPECT_TRUE(run(30.0, 1010.0, 60.0)->row("K9XYZ")->cq);
}

TEST(CqFalse1, ACallThatCallsCqAsOftenKeepsItsFlag) {
    // Two stations taking turns at one place: K3ABC calls CQ once, his call twice (two CQ occurrences); K9XYZ then calls CQ twice
    // 5 Hz away, his call twice, and once more. The first two are K3ABC's place's (0 and 1 of K9XYZ's own against 2), the third is
    // K9XYZ's own as often as K3ABC's within the minute: it flags him.
    const auto run = [](int k9_sendings) {
        CallSearchConfig config;
        config.cq_owner_hz = 30.0;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 1005.0);
        s->text(1, 1000.0, "CQ K3ABC K3ABC ", 0.0);
        s->search.advance(15.0);
        s->text(2, 1005.0, "CQ K9XYZ K9XYZ ", 20.0);
        s->search.advance(35.0);
        if (k9_sendings > 1) s->text(2, 1005.0, "CQ K9XYZ ", 40.0);
        s->search.advance(200.0);
        return s;
    };
    ASSERT_NE(run(1)->row("K3ABC"), nullptr);
    ASSERT_NE(run(1)->row("K9XYZ"), nullptr);
    EXPECT_FALSE(run(1)->row("K9XYZ")->cq);
    EXPECT_TRUE(run(2)->row("K9XYZ")->cq);
    EXPECT_TRUE(run(2)->row("K3ABC")->cq);
}

TEST(CqFalse1, TheDefaults) {
    // The tiny tail on, the other two off, variants (decision log, cq-false-1); cq_owner_s 60 s, a heuristic, read only when
    // cq_owner_hz is above 0.
    const CallSearchConfig c;
    EXPECT_EQ(c.extension_tiny_tail, 1.0);
    EXPECT_EQ(c.extension_tiny_ratio, 1.5);
    EXPECT_EQ(c.prosign_split, 0.0);
    EXPECT_EQ(c.cq_owner_hz, 0.0);
    EXPECT_EQ(c.cq_owner_s, 60.0);
}

// ---- The CQ stratum's busts, continued (cq-false-2). Made-up calls.

TEST(CqFalse2, AShortCopyBesideALongerOneIsReadAsIt) {
    // K3XYT signs DE K3XY K3XYT K (its call twice, the first copy's T lost), then DE K3XY K once more. Off, K3XY has two whole
    // words and the stripped reading of K3XYT (2.5 points, signed) and is listed; K3XYT, one word, is not. With pair_copies the
    // short copy is also read as K3XYT (0.5, a word for the tiny tail's rule): K3XYT's 1.5 on the carrier reach covers_own_points
    // and extension_tiny_ratio times K3XY's 1 of its own, and hold it. K3XYT, at 1.5 points, is not listed either.
    const auto run = [](double pair, int clean) {
        CallSearchConfig config;
        config.pair_copies = pair;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "DE K3XY K3XYT K ", 0.0);
        for (int i = 0; i < clean; ++i) s->text(1, 1000.0, "DE K3XY K ", 30.0 + 30.0 * i);
        s->search.advance(300.0);
        return s;
    };
    EXPECT_NE(run(0.0, 1)->row("K3XY"), nullptr);
    EXPECT_EQ(run(1.0, 1)->row("K3XY"), nullptr);
    EXPECT_EQ(run(1.0, 1)->row("K3XYT"), nullptr);
    EXPECT_DOUBLE_EQ(candidate_points(*run(1.0, 1), "K3XYT"), 1.5);
    // Read clean in three overs more, K3XY keeps its row: 1.5 is short of 1.5 times its 3.
    EXPECT_NE(run(1.0, 3)->row("K3XY"), nullptr);
}

TEST(CqFalse2, NoPairWithAnotherCallASignOffOrAWordBetween) {
    // The pair reading needs the longer copy right beside the word, past stray E, T, I only, and a tail: another call beside it, a K
    // run on (K3XYK, a sign-off), or a keyword between gives none.
    const auto paired = [](const std::string& text, const std::string& base) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.pair_copies = 2;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.paired && r.base == base) return true;
        return false;
    };
    EXPECT_TRUE(paired("DE K3XY K3XYZ K ", "K3XYZ"));
    EXPECT_TRUE(paired("DE K3XYZ K3XY K ", "K3XYZ"));  // the short copy second
    EXPECT_TRUE(paired("DE K3XY E K3XYZ K ", "K3XYZ"));  // past a stray E
    EXPECT_TRUE(paired("DE K3XY K3XYT K ", "K3XYT"));    // a tiny tail at 2
    EXPECT_FALSE(paired("DE K3XY W1AW K ", "W1AW"));
    EXPECT_FALSE(paired("DE K3XY K3XYK ", "K3XYK"));
    EXPECT_FALSE(paired("K3XY DE K3XYZ K ", "K3XYZ"));
    // Two overs: the copies 20 s apart (the stage's text of one track, read in turn) are no pair; 0 sets no bound.
    {
        std::vector<DecodedSymbol> two = symbols("DE K3XY ", 0.0);
        const std::vector<DecodedSymbol> later = symbols("K3XYZ K ", 20.0);
        two.insert(two.end(), later.begin(), later.end());
        const std::vector<Word> tw = words_of(two);
        ReadOptions bounded;
        bounded.pair_copies = 2;
        bool any = false;
        for (const CallReading& r : read_calls(tw, 0, tw.size(), two, bounded)) any = any || r.paired;
        EXPECT_FALSE(any);
        bounded.pair_max_gap_spaces = 0.0;
        for (const CallReading& r : read_calls(tw, 0, tw.size(), two, bounded)) any = any || r.paired;
        EXPECT_TRUE(any);
    }
    // At 1 a tiny tail is none (the stage's 1 when extension_tiny_tail is 0).
    const std::vector<DecodedSymbol> s = symbols("DE K3XY K3XYT K ");
    const std::vector<Word> w = words_of(s);
    ReadOptions one;
    one.pair_copies = 1;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, one)) EXPECT_FALSE(r.paired);
    // The pair reading takes the short word's times and is a stripped one.
    ReadOptions two;
    two.pair_copies = 2;
    int seen = 0;
    for (const CallReading& r : read_calls(w, 0, w.size(), s, two)) {
        if (!r.paired) continue;
        ++seen;
        EXPECT_EQ(r.reading, Reading::Stripped);
        EXPECT_NEAR(r.start_s, 0.3, 1e-9);
        EXPECT_NEAR(r.end_s, 0.7, 1e-9);
        EXPECT_EQ(r.role, Role::Sender);
    }
    EXPECT_EQ(seen, 1);
}

TEST(CqFalse2, ALongerCopyTakesOnePairedReadingAtMost) {
    // (a) A longer word between two different short copies of it in one over (DL3X DL3XYZ DL3XY, each a call it extends) takes one
    // paired reading, the one before it; (b) with the same short copy on both sides (K3XY K3XYN K3XY) it takes none: the call sent
    // twice around a junk word; (c) a sign-off glued on the longer copy (KA1RXK: KA1RX and K) gives none.
    const auto pairs = [](const std::string& text, const std::string& base) {
        const std::vector<DecodedSymbol> s = symbols(text);
        const std::vector<Word> w = words_of(s);
        ReadOptions options;
        options.pair_copies = 2;
        std::vector<CallReading> out;
        for (const CallReading& r : read_calls(w, 0, w.size(), s, options))
            if (r.paired && r.base == base) out.push_back(r);
        return out;
    };
    const auto a = pairs("DE DL3X DL3XYZ DL3XY K ", "DL3XYZ");
    ASSERT_EQ(a.size(), 1u);
    EXPECT_NEAR(a[0].start_s, 0.3, 1e-9);  // DL3X's times
    EXPECT_TRUE(pairs("DE K3XY K3XYN K3XY K ", "K3XYN").empty());
    EXPECT_TRUE(pairs("DE KA1R KA1RXK ", "KA1RXK").empty());
    EXPECT_TRUE(pairs("DE KA1R KA1RXKN ", "KA1RXKN").empty());
    EXPECT_EQ(pairs("DE KA1R KA1RX ", "KA1RX").size(), 1u);  // without the sign-off, a pair
}

TEST(CqFalse2, AJunkWordBetweenTwoCopiesDoesNotTakeTheRow) {
    // The review's case: DE K3XY K3XYN K3XY K, then DE K3XY K3XY K. Off, K3XY is listed and K3XYN not; with pair_copies, before the
    // guards, K3XYN took two paired readings (1 + 0.5 + 0.5 = 2 points) and the row. Now it takes none.
    const auto run = [](double pair) {
        CallSearchConfig config;
        config.pair_copies = pair;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "DE K3XY K3XYN K3XY K ", 0.0);
        s->text(1, 1000.0, "DE K3XY K3XY K ", 30.0);
        s->search.advance(300.0);
        return s;
    };
    for (const double pair : {0.0, 1.0}) {
        EXPECT_NE(run(pair)->row("K3XY"), nullptr) << pair;
        EXPECT_EQ(run(pair)->row("K3XYN"), nullptr) << pair;
    }
    EXPECT_DOUBLE_EQ(candidate_points(*run(1.0), "K3XYN"), 1.0);
}

TEST(CqFalse2, AShortCopyBesideAJunkWordCostsTheCallItsRow) {
    // The option's known cost (W4AG on the 25, OH5F and JA3MO on D1b): DE K3XY K3XYN K, then DE K3XY K once. Off, K3XY is listed (2
    // points). With pair_copies, K3XYN's 1 + 0.5 on the carrier reach covers_own_points and K3XY's 1 of its own: K3XY is held, and
    // neither is listed. Read clean twice more, K3XY keeps its row.
    const auto run = [](double pair, int clean) {
        CallSearchConfig config;
        config.pair_copies = pair;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "DE K3XY K3XYN K ", 0.0);
        for (int i = 0; i < clean; ++i) s->text(1, 1000.0, "DE K3XY K ", 30.0 + 30.0 * i);
        s->search.advance(300.0);
        return s;
    };
    EXPECT_NE(run(0.0, 1)->row("K3XY"), nullptr);
    EXPECT_EQ(run(1.0, 1)->row("K3XY"), nullptr);
    EXPECT_EQ(run(1.0, 1)->row("K3XYN"), nullptr);
    EXPECT_NE(run(1.0, 3)->row("K3XY"), nullptr);
}

TEST(CqFalse2, TheReviewsSmallerCase) {
    // The review's smaller case: DE K3XY K3XYN K and the clean over DE K3XY K3XY K (K3XY sent twice), in either order. K3XYN has its
    // word and one paired reading (1.5 points) against K3XY's 2 of its own: no hold, and K3XY is listed, never withdrawn, as off.
    // With one clean word only (DE K3XY K), K3XY is held: AShortCopyBesideAJunkWordCostsTheCallItsRow.
    const auto run = [](double pair, bool clean_first) {
        CallSearchConfig config;
        config.pair_copies = pair;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->text(1, 1000.0, "DE K3XY K3XYN K ", clean_first ? 30.0 : 0.0);
        s->text(1, 1000.0, "DE K3XY K3XY K ", clean_first ? 0.0 : 30.0);
        s->search.advance(300.0);
        return s;
    };
    for (const bool first : {false, true}) {
        for (const double pair : {0.0, 1.0}) {
            const auto s = run(pair, first);
            EXPECT_NE(s->row("K3XY"), nullptr) << first << ' ' << pair;
            EXPECT_EQ(s->row("K3XYN"), nullptr) << first << ' ' << pair;
            EXPECT_EQ(s->search.withdrawn(), 0u) << first << ' ' << pair;
        }
        EXPECT_DOUBLE_EQ(candidate_points(*run(1.0, first), "K3XYN"), 1.5);
    }
}

TEST(CqFalse2, OneTailIsTheExtensionRulesNotThePools) {
    // tails_hold needs two tails: one alone is the extension rule's, at its own ratio. K3XYN signs three times on track 1 and K3XY is
    // read in the same transmissions on track 2 (shared, so not its own) and once alone: by points K3XY 4 beats K3XYN 3. With
    // extension_ratio 4 the extension rule holds nothing (3 < 4 x 1); a pool of the one tail would (3 >= 1.5 x 1): K3XY keeps its row.
    CallSearchConfig config;
    config.tail_pool = 1.0;
    config.extension_ratio = 4.0;
    Stage s(config);
    s.born(1, 1000.0);
    s.born(2, 1002.0);
    for (int i = 0; i < 3; ++i) {
        s.text(1, 1000.0, "CQ K3XYN CQ ", 30.0 * i);
        s.text(2, 1002.0, "CQ K3XY CQ ", 30.0 * i);
    }
    s.text(2, 1002.0, "CQ K3XY CQ ", 100.0);
    s.search.advance(400.0);
    EXPECT_NE(s.row("K3XY"), nullptr);
}

TEST(CqFalse2, OneLetterTailsTogetherHoldTheShorterCall) {
    // K3XYT's last letter read three ways, N, M and T, one over each (CQ K3XYN CQ ...), and twice lost (CQ K3XY CQ). Off, K3XY has 2
    // whole words and K3XYT's stripped reading (2.5, signed) and is listed; no single tail reaches covers_own_points. With tail_pool
    // the three tails' 3 whole words on the carrier reach extension_tiny_ratio times K3XY's 2 of its own: K3XY is held.
    const auto run = [](double pool, const std::vector<std::string>& tails, double tail_hz) {
        CallSearchConfig config;
        config.tail_pool = pool;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, tail_hz);
        double t = 0.0;
        for (const std::string& tail : tails) {
            s->text(2, tail_hz, "CQ K3XY" + tail + " CQ ", t);
            t += 30.0;
        }
        for (int i = 0; i < 2; ++i, t += 30.0) s->text(1, 1000.0, "CQ K3XY CQ ", t);
        s->search.advance(t + 300.0);
        return s;
    };
    const std::vector<std::string> three{"N", "M", "T"};
    EXPECT_NE(run(0.0, three, 1000.0)->row("K3XY"), nullptr);
    EXPECT_EQ(run(1.0, three, 1000.0)->row("K3XY"), nullptr);
    for (const std::string& tail : three) EXPECT_EQ(run(1.0, three, 1000.0)->row("K3XY" + tail), nullptr) << tail;
    // Two tails (2 points against 1.5 x 2), tails on another carrier (50 Hz away), or a K and an R among them (sign-offs and
    // rogers, no tail: N alone is left) hold nothing.
    EXPECT_NE(run(1.0, {"N", "M"}, 1000.0)->row("K3XY"), nullptr);
    EXPECT_NE(run(1.0, three, 1050.0)->row("K3XY"), nullptr);
    EXPECT_NE(run(1.0, {"K", "R", "N"}, 1000.0)->row("K3XY"), nullptr);
}

TEST(CqFalse2, AGarbledHeadAtTheStationsPlaceIsHeld) {
    // KD1A runs at 1 000 Hz (CQ KD1A KD1A, four times, reported); N1A is read after TEST twice on a second track 2 Hz away (KD1A's
    // head garbled: a 1x1, signed, two edits from KD1A, so no variant of it). Off, N1A is listed; with head_ratio 2, KD1A's 8 points
    // on the carrier reach twice N1A's 2 of its own: held. Elsewhere (50 Hz away), read more often than half KD1A's points, or with
    // another suffix, it keeps its row.
    const auto run = [](double ratio, const std::string& call, double hz, int times) {
        CallSearchConfig config;
        config.head_ratio = ratio;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, hz);
        for (int i = 0; i < 4; ++i) s->text(1, 1000.0, "CQ KD1A KD1A ", 20.0 * i);
        for (int i = 0; i < times; ++i) s->text(2, hz, "TEST " + call + " K ", 100.0 + 20.0 * i);
        s->search.advance(500.0);
        return s;
    };
    EXPECT_NE(run(0.0, "N1A", 1002.0, 2)->row("KD1A"), nullptr);
    EXPECT_NE(run(0.0, "N1A", 1002.0, 2)->row("N1A"), nullptr);
    EXPECT_EQ(run(2.0, "N1A", 1002.0, 2)->row("N1A"), nullptr);
    EXPECT_NE(run(2.0, "N1A", 1002.0, 2)->row("KD1A"), nullptr);
    EXPECT_NE(run(2.0, "N1A", 1050.0, 2)->row("N1A"), nullptr);
    EXPECT_NE(run(2.0, "N1A", 1002.0, 5)->row("N1A"), nullptr);
    EXPECT_NE(run(2.0, "N1B", 1002.0, 2)->row("N1B"), nullptr);
}

TEST(CqFalse2, AShorterReportedCallHoldsNoLongerOne) {
    // K1A runs (CQ K1A K1A, four times, reported) and WB1A signs twice on its carrier: the same digit and suffix, two edits away (no
    // variant of a 1x1's), but longer than K1A: no garble of its head, so not held (on the first replay, F0UVL held KF0UVL so).
    const auto run = [](double ratio) {
        CallSearchConfig config;
        config.head_ratio = ratio;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        for (int i = 0; i < 4; ++i) s->text(1, 1000.0, "CQ K1A K1A ", 20.0 * i);
        for (int i = 0; i < 2; ++i) s->text(1, 1000.0, "DE WB1A K ", 100.0 + 20.0 * i);
        s->search.advance(500.0);
        return s;
    };
    ASSERT_NE(run(0.0)->row("K1A"), nullptr);
    EXPECT_NE(run(0.0)->row("WB1A"), nullptr);
    EXPECT_NE(run(2.0)->row("WB1A"), nullptr);
}

TEST(CqFalse2, ACqFlagNeedsTheCallsRepeatsAtItsPlace) {
    // K3ABC read once after CQ at 1 000 Hz and once signed at 3 000 Hz: pooled over the band it is listed (2 points, signed), and off
    // the CQ reading flags it. With cq_place_points 2 its place has 1 point: no flag, until a second reading there. Its row is
    // otherwise the same.
    const auto run = [](double points, bool again) {
        CallSearchConfig config;
        config.cq_place_points = points;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 3000.0);
        s->text(1, 1000.0, "CQ K3ABC ", 0.0);
        s->text(2, 3000.0, "K3ABC K ", 30.0);
        if (again) s->text(1, 1000.0, "K3ABC K ", 60.0);
        s->search.advance(200.0);
        return s;
    };
    const auto off = run(0.0, false), on = run(2.0, false);
    ASSERT_NE(off->row("K3ABC"), nullptr);
    ASSERT_NE(on->row("K3ABC"), nullptr);
    EXPECT_TRUE(off->row("K3ABC")->cq);
    EXPECT_FALSE(on->row("K3ABC")->cq);
    EXPECT_EQ(off->row("K3ABC")->points, on->row("K3ABC")->points);
    EXPECT_EQ(off->row("K3ABC")->first_s, on->row("K3ABC")->first_s);
    EXPECT_EQ(off->row("K3ABC")->reported_s, on->row("K3ABC")->reported_s);
    EXPECT_TRUE(run(2.0, true)->row("K3ABC")->cq);
}

TEST(CqFalse2, TheDefaults) {
    // The pair and the tails on, the head rule and the CQ place bars off, variants (decision log, cq-false-2); read_calls's own
    // default off.
    const CallSearchConfig c;
    EXPECT_EQ(c.pair_copies, 1.0);
    EXPECT_EQ(c.tail_pool, 1.0);
    EXPECT_EQ(c.head_ratio, 0.0);
    EXPECT_EQ(c.cq_place_points, 0.0);
    EXPECT_EQ(c.cq_place_repeats, 0.0);
    EXPECT_EQ(c.pair_max_gap_spaces, 10.0);
    EXPECT_EQ(ReadOptions{}.pair_copies, 0);
}

TEST(CqFalse2, ACqFlagByRepeatsCountsJoinsAsAnyReading) {
    // K 3 A B C letter-spaced after CQ twice at 1 000 Hz (two joins, 0.75 each, 1.5 points) and signed once at 3 000 Hz. With
    // cq_place_points 2 the place's 1.5 points flag nothing; with cq_place_repeats 2 its two transmissions flag it. Read once at
    // the CQ place, neither flags it.
    const auto run = [](double points, double repeats, int at_place) {
        CallSearchConfig config;
        config.cq_place_points = points;
        config.cq_place_repeats = repeats;
        auto s = std::make_unique<Stage>(config);
        s->born(1, 1000.0);
        s->born(2, 3000.0);
        for (int i = 0; i < at_place; ++i) s->text(1, 1000.0, "CQ K 3 A B C K ", 30.0 * i);
        s->text(2, 3000.0, "DE K3ABC K ", 100.0);
        s->text(2, 3000.0, "DE K3ABC K ", 130.0);
        s->search.advance(400.0);
        return s;
    };
    ASSERT_NE(run(0.0, 0.0, 2)->row("K3ABC"), nullptr);
    EXPECT_TRUE(run(0.0, 0.0, 2)->row("K3ABC")->cq);
    EXPECT_FALSE(run(2.0, 0.0, 2)->row("K3ABC")->cq);
    EXPECT_TRUE(run(0.0, 2.0, 2)->row("K3ABC")->cq);
    EXPECT_FALSE(run(0.0, 2.0, 1)->row("K3ABC")->cq);
    EXPECT_TRUE(run(0.0, 0.0, 1)->row("K3ABC")->cq);
}