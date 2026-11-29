#include "kz4ap/callsign.hpp"

#include "kz4ap/morse.hpp"

#include "kz4ap/utc_time.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace kz4ap::callsign {

namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_letter(char c) { return c >= 'A' && c <= 'Z'; }

bool any_of_word(std::string_view w, std::initializer_list<std::string_view> list) {
    return std::find(list.begin(), list.end(), w) != list.end();
}

// The United States' series for amateurs: K, N, W and AA to AL (ITU Appendix 42: AAA-ALZ, KAA-KZZ, NAA-NZZ, WAA-WZZ; the FCC issues
// amateur calls in no other).
bool us_prefix(std::string_view prefix) {
    if (prefix.size() == 1) return prefix[0] == 'K' || prefix[0] == 'N' || prefix[0] == 'W';
    if (prefix.size() != 2 || !is_letter(prefix[1])) return false;
    if (prefix[0] == 'K' || prefix[0] == 'N' || prefix[0] == 'W') return true;
    return prefix[0] == 'A' && prefix[1] <= 'L';
}

// Whether a regular call (one digit) of this prefix and suffix is a form the FCC issues (47 CFR 97.3(a)(11), its call sign systems):
// 1 to 3 letters after the digit, 1x2 to 2x3 in the sequential and vanity systems; after a two-letter prefix starting with A or N,
// 1 or 2 letters (Groups A and B: AA-AL and NA-NZ take 2x1 and 2x2 only), the FEMA stations ?F#EMA excepted; a 1x1 (K, N or W, a
// digit, one letter) only in the special event system, whose letter is A to W, Y or Z, never X. Derived; checked against the FCC's
// HD.dat of 2026-11-15: of 1 607 237 calls ever issued, 1 607 236 have 1 to 3 letters (WB4MZ0 the exception), and the 20 of A or N
// with two prefix letters and 3 letters are AF0EMA to AF9EMA and NF0EMA to NF9EMA (1x1 calls are not in it: their coordinators
// keep them).
bool us_form(std::string_view prefix, std::string_view suffix) {
    if (suffix.size() > 3) return false;
    if (prefix.size() == 2 && (prefix[0] == 'A' || prefix[0] == 'N') && suffix.size() == 3) return prefix[1] == 'F' && suffix == "EMA";
    if (prefix.size() == 1 && suffix == "X") return false;
    return true;
}

// Three characters before the digit (RR 19.68.1): a half series of Appendix 42, whose first two characters are allocated to more
// than one Member State, 3DA-3DM Eswatini and 3DN-3DZ Fiji (3DA0RU; derived). Appendix 42's other half series, SSA-SSM Egypt and
// SSN-SSZ Sudan, is not taken: no amateur call uses it (MASTER.SCP holds none; Egypt's amateurs sign SU, Sudan's ST). And Guinea's
// 3XY, outside the rule but issued to its DXpeditions (3XY7C 2002, 3XY1D 2011, 3XY1T 2016, 3XY3D 2017; GDXF and ARRL records).
bool three_character_prefix(std::string_view s) {
    return s.size() >= 3 && s[0] == '3' && (s[1] == 'D' || (s[1] == 'X' && s[2] == 'Y'));
}

// What a base call's form says beyond its being one (ParsedCall).
struct BaseForm {
    bool special = false;
    bool unusual = false;
    bool prefix_digit = false;
};

// A base call, no slash: prefix, one digit (or, a special form, several), one to four letters (RR 19.68); or a letter-digit prefix
// and one to four letters (prefix_digit).
bool parse_base(std::string_view s, BaseForm& form) {
    if (s.size() < 3 || s.size() > 9) return false;
    if (!allocated_pair(s[0], s[1])) return false;
    if (s.substr(0, 2) == "DE") return false;  // the word DE glued to what follows: no amateur series uses it
    // The prefix's lengths to try: one character only if the series is a whole letter's; two; three only in a half series (RR 19.68.1)
    // and Guinea's 3XY.
    const bool whole_letter = is_letter(s[0]) && is_digit(s[1]) && std::string_view("BFGIKMNRW").find(s[0]) != std::string_view::npos;
    // A letter and a digit outside the whole-letter series (C6, E7, J6, P3), then letters only: the prefix's digit is the call's
    // (C6AGU, E7DX, D4C). Not in RR 19.68's words, which put a digit after two characters, but issued (MASTER.SCP of 2026-11-18
    // holds 92 such calls, the RBN spots C8K, E6DX, T2DE; docs/signal-processing.md, A.12). A digit-letter prefix (9H, 3B) has no
    // such form: its calls have a digit after it (9H1, 3B8). Four letters are unusual, as after any digit.
    if (!whole_letter && is_letter(s[0]) && is_digit(s[1]) && s.size() <= 6 &&
        std::all_of(s.begin() + 2, s.end(), [](char c) { return is_letter(c); })) {
        form = BaseForm{};
        form.prefix_digit = true;
        form.unusual = s.size() == 6;
        return true;
    }
    std::array<std::size_t, 3> lengths{};
    std::size_t tries = 0;
    if (whole_letter) lengths[tries++] = 1;
    lengths[tries++] = 2;
    if (three_character_prefix(s)) lengths[tries++] = 3;
    for (std::size_t t = 0; t < tries; ++t) {
        const std::size_t p = lengths[t];
        if (p >= s.size() || !is_digit(s[p])) continue;
        if (p == 2 && is_digit(s[1]) && whole_letter) continue;  // K12A: tried as K, 1, then a digit
        if (p == 3 && !is_letter(s[2])) continue;
        std::size_t d = p;
        while (d < s.size() && is_digit(s[d])) ++d;
        const std::size_t digits = d - p;
        const std::size_t letters = s.size() - d;
        if (digits > 4 || letters < 1 || letters > 4) continue;
        if (p == 3 && letters > 3) continue;  // RR 19.68.1: after three characters and the digit, three at most
        bool all_letters = true;
        for (std::size_t i = d; i < s.size(); ++i) all_letters = all_letters && is_letter(s[i]);
        if (!all_letters) continue;
        if (digits == 1 && us_prefix(s.substr(0, p)) && !us_form(s.substr(0, p), s.substr(d))) continue;
        form = BaseForm{};
        form.special = digits > 1;
        form.unusual = digits == 1 && letters == 4;
        return true;
    }
    return false;
}

// A location written as a call's form beside a call: two characters of an allocated pair, a digit and one letter, outside the
// United States' series (VP2V, VP2E, VK9X, 3D2R, CE0Y, PJ2T). A US call of that length (W1AW, KH6A) and a 1x1 (K1A, N4A) are calls.
bool location_form(std::string_view s) {
    return s.size() == 4 && allocated_pair(s[0], s[1]) && is_digit(s[2]) && is_letter(s[3]) && !us_prefix(s.substr(0, 2));
}

bool is_prefix_like(std::string_view s) {
    // DL, VP9, W1, 3D2: a prefix with or without its digit.
    if (s.empty() || s.size() > 4) return false;
    if (s.size() == 1) return is_letter(s[0]) && std::string_view("BFGIKMNRW").find(s[0]) != std::string_view::npos;
    return allocated_pair(s[0], s[1]);
}

bool is_keyword(std::string_view w) {
    return any_of_word(w, {"CQ", "DE", "TEST", "QRZ", "TU", "K", "KN", "BK", "SK", "AR", "5NN", "ENN", "599", "NR", "UR", "RST", "R", "UP", "DX", "GM", "GA", "GE", "GN", "OM", "ES", "ES", "FB", "TNX", "TKS", "HW", "73", "QSL", "AGN", "SRI", "QRL", "POTA", "SOTA", "NA", "SS", "FD"});
}

bool is_prosign(std::string_view w) { return !w.empty() && w[0] == '<'; }

// A keyword run onto the contest report: R5NN, TU5NN, UR5NN, K5NN (CallSearchConfig::keyword_report_signed).
bool is_keyword_report(std::string_view base) {
    return base.size() > 3 && base.ends_with("5NN") && is_keyword(base.substr(0, base.size() - 3));
}

// A base call up to and with its last digit: K1 of K1ABC, VE3 of VE3XYZ, 3DA0 of 3DA0RU.
std::string_view call_area(std::string_view base) {
    std::size_t d = base.size();
    while (d > 0 && !is_digit(base[d - 1])) --d;
    return base.substr(0, d);
}
// One letter after the last digit: K1T, VE3F.
bool one_letter_suffix(std::string_view base) { return base.size() >= 2 && is_letter(base.back()) && is_digit(base[base.size() - 2]); }

bool sender_after(std::string_view w) { return any_of_word(w, {"DE", "CQ", "TEST", "QRZ", "CQCQ", "TESTTEST", "POTA", "SOTA", "DX", "UP"}); }
bool sender_before(std::string_view w) { return any_of_word(w, {"K", "KN", "<KN>", "<AR>", "<SK>", "AR", "SK", "TEST", "QRZ", "CQ", "UP", "<KA>"}); }
bool named_before(std::string_view w) { return any_of_word(w, {"DE", "5NN", "ENN", "599", "UR", "NR", "RST", "GM", "GA", "GE", "GN", "FB", "TNX", "TKS", "R", "SRI", "AGN"}); }
bool stray_start(char c) { return c == 'E' || c == 'T' || c == 'I'; }
bool stray_end(char c) { return c == 'E' || c == 'T' || c == 'K'; }
// A call's place in an ordinary QSO (CallReading::qso_frame): DE before or after it, or sent twice; a sign-off after it alone is none.
bool qso_frame_from(std::string_view prev, std::string_view next, bool twice) { return twice || prev == "DE" || next == "DE"; }
bool tiny_word(std::string_view w) { return any_of_word(w, {"E", "T", "I", "EE", "TT", "IE", "EI", "ET", "TE"}); }
// Whether `longer` is `shorter` with a tail of the call added: it starts with it, and what it adds is neither only K and R (a sign-off
// or a roger after the call: W4PM K, W4PMK) nor a tiny word (E, T, I, EE, ET...: the strays a decoder scatters, which the stage
// skips wherever it frames a call: W6SX E, W6SXE). CallSearchConfig::extension_ratio, prefix_tie_longer.
bool adds_tail(std::string_view longer, std::string_view shorter) {
    if (longer.size() <= shorter.size() || !longer.starts_with(shorter)) return false;
    const std::string_view added = longer.substr(shorter.size());
    return added.find_first_not_of("KR") != std::string_view::npos && !tiny_word(added);
}
// Whether `longer` is `shorter` with a tiny word added (W8UE, W8U): the tail adds_tail exempts (CallSearchConfig::extension_tiny_tail).
bool adds_tiny_tail(std::string_view longer, std::string_view shorter) {
    return longer.size() > shorter.size() && longer.starts_with(shorter) && tiny_word(longer.substr(shorter.size()));
}
// A call's characters from its last digit on (K1A: 1A; KD1A: 1A); empty for none (CallSearchConfig::head_ratio).
std::string_view digit_suffix(std::string_view base) {
    const std::size_t d = base.find_last_of("0123456789");
    return d == std::string_view::npos ? std::string_view() : base.substr(d);
}

// The piece of a word a keyword is glued to. Returned in order; empty when the word does not split that way.
std::vector<std::string> split_glued(const std::string& w) {
    std::vector<std::string> out;
    const auto good = [](std::string_view s) { return parse_call(s).has_value(); };
    // The call sent twice with no space, perhaps with a stray letter behind.
    for (std::size_t tail = 0; tail <= 1 && w.size() >= 6 + tail; ++tail) {
        const std::size_t n = (w.size() - tail) / 2;
        if ((w.size() - tail) % 2 == 0 && w.compare(0, n, w, n, n) == 0 && good(w.substr(0, n))) {
            out = {w.substr(0, n), w.substr(0, n)};
            return out;
        }
    }
    // A keyword in front.
    for (const std::string_view lead : {"DE", "CQ", "TU", "TEST", "QRZ"}) {
        if (w.size() > lead.size() + 2 && w.compare(0, lead.size(), lead) == 0) {
            std::string rest = w.substr(lead.size());
            if (good(rest)) {
                out = {std::string(lead), rest};
                return out;
            }
            auto inner = split_glued(rest);
            if (!inner.empty()) {
                out = {std::string(lead)};
                out.insert(out.end(), inner.begin(), inner.end());
                return out;
            }
        }
    }
    // DE inside: N5JJDEWA0QZK.
    for (std::size_t p = 3; p + 2 < w.size(); ++p) {
        if (w.compare(p, 2, "DE") == 0) {
            const std::string left = w.substr(0, p), right = w.substr(p + 2);
            if (!good(left)) continue;
            if (good(right)) {
                out = {left, "DE", right};
                return out;
            }
            auto inner = split_glued(right);
            if (!inner.empty()) {
                out = {left, "DE"};
                out.insert(out.end(), inner.begin(), inner.end());
                return out;
            }
        }
    }
    // A keyword behind. DE is here for a word no reader can take whole (a suffix of more than four letters).
    for (const std::string_view trail : {"DE", "5NN", "ENN", "TEST", "TU", "CQ", "QRZ", "KN", "BK"}) {
        if (w.size() > trail.size() + 2 && w.compare(w.size() - trail.size(), trail.size(), trail) == 0) {
            const std::string left = w.substr(0, w.size() - trail.size());
            if (good(left)) {
                out = {left, std::string(trail)};
                return out;
            }
        }
    }
    return out;
}

// The keywords a joined word is cut into (segment_word): is_keyword's list, each once, with its cost in nats, -ln of its share of
// the decoded words (the tiny E, T, I, EE, ... left out): measured, the mean over the spare radio's 2026-11-17 recordings (127 036
// words, general text) and 2026-11-18 recordings (366 101 words, mostly the CWT contest); SOTA, never seen, 11 (heuristic).
struct SegmentKeyword {
    std::string_view text;
    double nats;
};
constexpr std::array<SegmentKeyword, 39> kSegmentKeywords = {{
    {"CQ", 3.9},  {"DE", 5.1},  {"TEST", 6.1}, {"QRZ", 9.0},  {"TU", 4.5},  {"K", 4.2},   {"KN", 8.2},   {"BK", 6.2},  {"SK", 8.6},
    {"AR", 7.8},  {"5NN", 6.6}, {"ENN", 9.5},  {"599", 10.1}, {"NR", 7.9},  {"UR", 6.7},  {"RST", 8.9},  {"R", 4.4},   {"UP", 8.5},
    {"DX", 8.7},  {"GM", 6.9},  {"GA", 7.3},   {"GE", 7.7},   {"GN", 9.1},  {"OM", 8.1},  {"ES", 5.2},   {"FB", 7.5},  {"TNX", 8.0},
    {"TKS", 9.6}, {"HW", 8.7},  {"73", 6.9},   {"QSL", 8.9},  {"AGN", 8.3}, {"SRI", 9.2}, {"QRL", 7.0},  {"POTA", 7.2}, {"SOTA", 11.0},
    {"NA", 7.6},  {"SS", 6.9},  {"FD", 10.0},
}};
bool is_sign_off(std::string_view w) { return any_of_word(w, {"K", "KN"}); }
// Two or more sign-offs run together: ARK, KK, SKK, ARKN (kLooseSignOff).
bool sign_offs_run_together(std::string_view w, int found = 0) {
    if (w.empty()) return found >= 2;
    for (const std::string_view s : {"K", "KN", "AR", "SK", "BK"})
        if (w.starts_with(s) && sign_offs_run_together(w.substr(s.size()), found + 1)) return true;
    return false;
}
// A string that is a shorter one twice or more (3J3J): periodic garbage, which would be its own repeat in a joined word.
bool periodic(std::string_view s) {
    for (std::size_t p = 1; p * 2 <= s.size(); ++p) {
        if (s.size() % p != 0) continue;
        bool same = true;
        for (std::size_t i = p; i < s.size() && same; ++i) same = s[i] == s[i - p];
        if (same) return true;
    }
    return false;
}

// The role a call has from the words outside it and its repeats. The word after says most: W1AW DE, W1AW 5NN.
Role role_from(std::string_view prev, std::string_view next) {
    if (any_of_word(next, {"DE"})) return Role::Named;
    if (any_of_word(prev, {"DE"})) return Role::Sender;
    if (named_before(next)) return Role::Named;
    if (sender_after(prev) || sender_before(next)) return Role::Sender;
    return Role::Unknown;
}

// The strings a base gives with up to two of its characters deleted, itself among them, each once (CallSearch::near_index_).
std::vector<std::string> deletion_keys(const std::string& base) {
    std::vector<std::string> keys{base};
    const std::size_t n = base.size();
    for (std::size_t i = 0; i < n; ++i) {
        std::string one = base;
        one.erase(i, 1);
        keys.push_back(one);
        for (std::size_t j = i; j + 1 < n; ++j) {
            std::string two = one;
            two.erase(j, 1);
            keys.push_back(two);
        }
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

}  // namespace

// nats: a character's cost in noise text, -ln p(c), with p(c) proportional to 2^-e, e its count of dots and dashes: what a decoder
// reads from noise favors short characters (E, T, then I, A, N, M). A model, heuristic; over the 36 letters and digits and the
// slash, the sum of 2^-e is 4.09375 (derived), so E and T cost 2.10 nats, a digit 4.87.
double noise_char_nats(char c) {
    static constexpr std::string_view one = "ET", two = "IANM", three = "SURWDKGO", four = "HVFLPJBXCYZQ";
    int e = 5;  // digits and the slash
    if (one.find(c) != std::string_view::npos) e = 1;
    else if (two.find(c) != std::string_view::npos) e = 2;
    else if (three.find(c) != std::string_view::npos) e = 3;
    else if (four.find(c) != std::string_view::npos) e = 4;
    return static_cast<double>(e) * std::log(2.0) + std::log(4.09375);
}

bool is_dit_run(std::string_view base) {
    return !base.empty() && std::all_of(base.begin(), base.end(), [](char c) { return std::string_view("EISH5").find(c) != std::string_view::npos; });
}

double noise_text_nats(std::string_view base) {
    double nats = 0.0;
    for (const char c : base) nats += noise_char_nats(c);
    return nats;
}

bool morse_near(std::string_view a, std::string_view b) {
    if (a.size() > b.size()) std::swap(a, b);
    if (b.starts_with(a) || b.ends_with(a)) return a.size() + 1 == b.size();  // a letter added or dropped at an end
    if (a.size() != b.size()) return false;  // an inner letter added or dropped
    std::size_t i = 0;
    while (i < a.size() && a[i] == b[i]) ++i;
    if (i == a.size() || a.substr(i + 1) != b.substr(i + 1)) return false;  // not one letter for another
    const std::string_view x = morse::encode(a.substr(i, 1)), y = morse::encode(b.substr(i, 1));
    if (x.empty() || y.empty()) return false;
    if (x.size() == y.size()) {
        int differ = 0;
        for (std::size_t k = 0; k < x.size(); ++k) differ += x[k] != y[k];
        return differ == 1;
    }
    const std::string_view s = x.size() < y.size() ? x : y, l = x.size() < y.size() ? y : x;
    return l.size() == s.size() + 1 && (l.starts_with(s) || l.ends_with(s));
}

std::string element_string(std::string_view base) {
    std::string out;
    for (std::size_t i = 0; i < base.size(); ++i) {
        const std::string_view code = morse::encode(base.substr(i, 1));
        if (code.empty()) return {};
        if (i > 0) out += '|';
        out += code;
    }
    return out;
}

namespace {
// element_cut on element strings already made.
bool element_run(std::string_view shorter, std::string_view longer, const std::string& es, const std::string& el, bool added) {
    if (es.empty() || el.empty() || longer.find(shorter) != std::string_view::npos) return false;  // a run of its characters: not here
    if (es.size() < el.size() && el.find(es) != std::string::npos) return true;
    if (!added) return false;
    // One element added: taken out (the letters around it rejoin as one), or turned back into the letter gap it filled.
    for (std::size_t i = 0; i < es.size(); ++i) {
        if (es[i] == '|') continue;
        std::string out = es;
        out.erase(i, 1);
        if (!out.empty() && out.size() < el.size() && el.find(out) != std::string::npos) return true;
        std::string gap = es;
        gap[i] = '|';
        if (el.find(gap) != std::string::npos) return true;
    }
    return false;
}
}  // namespace

bool element_cut(std::string_view shorter, std::string_view longer, bool added) {
    return element_run(shorter, longer, element_string(shorter), element_string(longer), added);
}

namespace {
// A word that may stand for a keyword a decoder garbled: not the keyword itself, nor any other, nor a tiny word.
bool may_garble(std::string_view w) { return !w.empty() && !is_keyword(w) && !tiny_word(w) && !is_prosign(w); }
}  // namespace

bool near_cq(std::string_view w) {
    if (!may_garble(w) || w == "CQ") return false;
    return (w.find('Q') != std::string_view::npos && edit_distance(w, "CQ", 1) == 1) || (w.size() >= 2 && morse_near("CQ", w));
}

bool near_de(std::string_view w) {
    if (!may_garble(w) || w == "DE") return false;
    return w == "B" || morse_near("DE", w);  // B (-...) is DE (-.. .) with its letter space lost
}

bool near_test(std::string_view w) { return may_garble(w) && w.size() >= 3 && edit_distance(w, "TEST", 1) == 1; }

double call_form_nats(std::size_t n) {
    // -ln of the share of random strings of n letters and digits parse_call takes (2 000 000 a length, JoinedWords.FormGains with
    // FORM_TABLE set); 9 for more. Remade in call-form-1 for its grammar (before: 3.00, 1.63, 1.56, 1.77, 2.17, 3.23, 4.60), and in
    // call-form-2 for the calls whose only digit is the prefix's and the words of CW, both taken now (before: 3.01, 1.63, 1.68, 1.98).
    static constexpr std::array<double, 10> form = {0, 0, 0, 2.29, 1.45, 1.54, 1.85, 2.40, 3.66, 5.05};
    return n >= 3 ? form[std::min(n, form.size() - 1)] : std::numeric_limits<double>::infinity();
}

double call_length_nats(std::size_t n) {
    // ln of the share of calls of n characters: the 4 314 base calls three or more RBN skimmers spotted on 2026-11-17 (measured): 3
    // characters 0.63%, 4 20.0%, 5 41.1%, 6 37.3%, 7 0.65%, 8 and more 0.35%, spread evenly over 8 to 12 (a heuristic).
    static constexpr std::array<double, 8> length = {0, 0, 0, -5.07, -1.61, -0.89, -0.99, -5.04};
    if (n < 3) return -std::numeric_limits<double>::infinity();
    return n < length.size() ? length[n] : -7.26;
}

// ---- The grammar

bool is_cq_event_word(std::string_view w) {
    return any_of_word(w, {"CWT", "SST", "MST", "NS", "NAQP", "SS", "FD", "NA", "QRP", "FOC", "SKCC", "BUG", "ARRL", "WAE", "WWFF",
                           "IOTA", "BOTA", "LOTA", "SEQP", "SPRINT"});
}

bool allocated_pair(char a, char b) {
    if (!(is_letter(a) || is_digit(a)) || !(is_letter(b) || is_digit(b))) return false;
    if (a == 'Q') return false;
    if (is_digit(a)) {
        if (is_digit(b)) return false;
        if (a == '0') return false;
        if (a == '1') return b == 'A';  // the Sovereign Military Order of Malta's 1A, outside the table
        return !(a == '4' && b == 'N');  // the table's 4N: returned
    }
    if (is_letter(b)) return !(a == 'Y' && b == 'Z');  // the table's YZ: returned
    // A letter and a digit.
    const auto in = [&](std::string_view digits) { return digits.find(b) != std::string_view::npos; };
    switch (a) {
        case 'A': return in("23456789");
        case 'C': return in("23456789");
        case 'D': return in("23456789");
        case 'E': return in("234567");
        case 'H': return in("2346789");
        case 'J': return in("2345678");
        case 'L': return in("23456789");
        case 'P': return in("23456789");
        case 'S': return in("02356789");  // S0: Western Sahara's, in amateur use, outside the table
        case 'T': return in("2345678");
        case 'V': return in("2345678");
        case 'Y': return in("23456789");
        case 'Z': return in("2368");  // Z6: Kosovo's, in amateur use, outside the table
        // The series that are a whole letter's: any digit, the digit being the call's and not the prefix's.
        case 'B':
        case 'F':
        case 'G':
        case 'I':
        case 'K':
        case 'M':
        case 'N':
        case 'R':
        case 'W': return true;
        default: return false;
    }
}

bool only_tiny_pieces(std::string_view base) {
    // The elements noise and a wide signal read as, the tiny pieces of track_evidence.cpp and their neighbors.
    return std::all_of(base.begin(), base.end(), [](char c) { return std::string_view("ETISHANMU5").find(c) != std::string_view::npos; });
}

bool is_short_call(std::string_view base) {
    return base.size() == 3 && is_letter(base[0]) && is_digit(base[1]) && is_letter(base[2]);
}

bool is_cut_number_form(std::string_view base) {
    if (base.size() < 4 || !(base[0] >= '2' && base[0] <= '9') || !is_digit(base[2])) return false;
    if (base[1] != 'A' && base[1] != 'N' && base[1] != 'T') return false;
    const std::string_view pair = base.substr(0, 2);
    return pair != "9A" && pair != "7N" && pair != "8N";
}

bool is_cw_word(std::string_view base) {
    // One or two letters glued to 5NN (R5NN, TU5NN, FN5NN): the report run onto a word, or a call of that form (DJ5NN, W5NN).
    if ((base.size() == 4 || base.size() == 5) && base.ends_with("5NN") && is_letter(base[0]) && (base.size() == 4 || is_letter(base[1])))
        return true;
    // No fixed names of rigs, antennas or software (G5RV, N1MM, K9AY and the like, before calls-form-3's review): the owner's ruling,
    // 2026-11-22 ("No on keeping the list of calls for now"); each is a call of its own shape under that shape's bar.
    return false;
}

bool is_locator(std::string_view w) {
    const auto in = [](char c, char lo, char hi) { return c >= lo && c <= hi; };
    return w.size() == 6 && in(w[0], 'A', 'R') && in(w[1], 'A', 'R') && is_digit(w[2]) && is_digit(w[3]) && in(w[4], 'A', 'X') && in(w[5], 'A', 'X');
}

std::optional<ParsedCall> parse_form(std::string_view word) {
    if (word.empty()) return std::nullopt;
    for (char c : word)
        if (!is_letter(c) && !is_digit(c) && c != '/') return std::nullopt;
    const std::size_t slash = word.find('/');
    ParsedCall out;
    out.full = std::string(word);
    const auto take = [&](std::string_view base, const BaseForm& form) {
        out.base = std::string(base);
        out.special = form.special;
        out.unusual = form.unusual;
        out.prefix_digit = form.prefix_digit;
        return out;
    };
    BaseForm form;
    if (slash == std::string_view::npos) {
        if (!parse_base(word, form)) return std::nullopt;
        return take(word, form);
    }
    if (word.find('/', slash + 1) != std::string_view::npos) return std::nullopt;
    const std::string_view left = word.substr(0, slash), right = word.substr(slash + 1);
    if (left.empty() || right.empty()) return std::nullopt;
    // Either side may be the base call: the left one before a modifier or a prefix (K1ABC/P, K1ABC/VE3, K1ABC/VP2V), the right one
    // after a prefix (DL/K1ABC, VP2V/K1ABC). A prefix can itself have a call's form (VP2V, VK9X, 3D2R). When both sides can be the
    // base: the side that is not a location form (location_form: VP2V, VK9X, 3D2R) when exactly one is, else the left (W1AW/VP2V and
    // VK9X/W1AW give W1AW, K1A/W1AW and N4A/K4SV the left); the other side is kept (ParsedCall::other_base) for the stage, which takes
    // it when it alone is on the known-call list. A heuristic (call-form-2's review).
    BaseForm left_form, right_form;
    const bool modifier = any_of_word(right, {"P", "M", "MM", "AM", "QRP", "QRPP", "A"}) || (right.size() == 1 && is_digit(right[0]));
    const bool left_base = parse_base(left, left_form) && (modifier || is_prefix_like(right));
    const bool right_base = !modifier && is_prefix_like(left) && parse_base(right, right_form);
    if (left_base && right_base) {
        const bool right_first = location_form(left) && !location_form(right);
        ParsedCall p = right_first ? take(right, right_form) : take(left, left_form);
        p.other_base = std::string(right_first ? left : right);
        return p;
    }
    if (left_base) return take(left, left_form);
    if (right_base) return take(right, right_form);
    return std::nullopt;
}

std::optional<ParsedCall> parse_call(std::string_view word) {
    auto p = parse_form(word);
    if (p) p->cw_word = is_cw_word(p->base);
    return p;
}

double margin_of(float probability) {
    if (!(probability < 1.0f)) return CallReading::kUnknownMargin;
    if (!(probability > 0.0f)) return 0.0;
    return std::max(0.0, std::log(static_cast<double>(probability) / (1.0 - static_cast<double>(probability))));
}

int edit_distance(std::string_view a, std::string_view b, int limit) {
    const int n = static_cast<int>(a.size()), m = static_cast<int>(b.size());
    if (std::abs(n - m) > limit) return limit + 1;
    std::array<int, 32> row{}, next{};
    if (m >= static_cast<int>(row.size())) return limit + 1;
    for (int j = 0; j <= m; ++j) row[static_cast<std::size_t>(j)] = j;
    for (int i = 1; i <= n; ++i) {
        next[0] = i;
        int best = i;
        for (int j = 1; j <= m; ++j) {
            const int sub = row[static_cast<std::size_t>(j - 1)] + (a[static_cast<std::size_t>(i - 1)] == b[static_cast<std::size_t>(j - 1)] ? 0 : 1);
            const int v = std::min({sub, row[static_cast<std::size_t>(j)] + 1, next[static_cast<std::size_t>(j - 1)] + 1});
            next[static_cast<std::size_t>(j)] = v;
            best = std::min(best, v);
        }
        if (best > limit) return limit + 1;
        row = next;
    }
    return std::min(row[static_cast<std::size_t>(m)], limit + 1);
}

// ---- Joined words

std::vector<Segment> segment_word(std::string_view w, const SegmentationCosts& costs) {
    const std::size_t n = w.size();
    if (n == 0 || n > costs.max_chars) return {};
    const double ln36 = std::log(36.0);  // nats: a character of a call, uniform over letters and digits (derived)
    // nats: what the characters [i, i + m) cost as noise text (noise_char_nats).
    const auto noise = [&](std::size_t i, std::size_t m) {
        double sum = 0.0;
        for (std::size_t k = i; k < i + m; ++k) sum += noise_char_nats(w[k]);
        return sum;
    };
    // The calls that start at each place: (length, id); the ids of the distinct strings.
    struct Piece {
        std::size_t length;
        std::size_t id;
    };
    std::vector<std::vector<Piece>> calls_at(n);
    std::vector<std::string> texts;
    std::vector<std::vector<std::size_t>> starts;  // each distinct call's places
    std::vector<std::vector<std::size_t>> keywords_at(n);  // the keywords (their index) that start at each place
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < kSegmentKeywords.size(); ++k) {
            const std::string_view t = kSegmentKeywords[k].text;
            if (i + t.size() <= n && w.compare(i, t.size(), t) == 0) keywords_at[i].push_back(k);
        }
        bool digit = false;  // every call has a digit: parse_call need not see a string without one
        for (std::size_t m = 3; m <= 12 && i + m <= n; ++m) {
            const std::string_view s = w.substr(i, m);
            digit = digit || std::any_of(s.begin(), s.end(), is_digit);
            if (!digit) continue;
            const auto p = parse_call(s);
            if (!p || only_tiny_pieces(p->base) || periodic(s)) continue;
            std::size_t id = 0;
            while (id < texts.size() && texts[id] != s) ++id;
            if (id == texts.size()) {
                texts.emplace_back(s);
                starts.emplace_back();
            }
            starts[id].push_back(i);
            calls_at[i].push_back({m, id});
        }
    }
    // A cache of one call, the last sent (a cache model, Kuhn and De Mori 1990): only a string found twice without overlap can repeat,
    // so only those get a state of their own; any other call leaves the cache at 0.
    std::vector<std::size_t> cache_of(texts.size(), 0);
    std::size_t caches = 0;
    for (std::size_t id = 0; id < texts.size(); ++id) {
        std::size_t copies = 0, next_free = 0;
        for (std::size_t s : starts[id]) {
            if (s < next_free) continue;
            ++copies;
            next_free = s + texts[id].size();
        }
        if (copies >= 2) cache_of[id] = ++caches;
    }
    // The state after a token: (place, cache, what the token was: 0 other, 1 DE, 2 a call).
    const std::size_t per_place = (caches + 1) * 3;
    const auto at = [&](std::size_t i, std::size_t cache, int last) { return (i * (caches + 1) + cache) * 3 + static_cast<std::size_t>(last); };
    struct Back {
        std::size_t from = 0;
        Segment::Kind kind = Segment::Kind::Stray;
        std::size_t length = 0;
        double gain = 0;          // nats: the token's own, the DE before a call included
        double evidence = 0;      // nats: a call's: a repeat's gain and the DE before it (a new call's own gain is no evidence)
        double to_previous = 0;   // nats: a DE or sign-off's gain for the call before it
    };
    const double none = -std::numeric_limits<double>::infinity();
    std::vector<double> best((n + 1) * per_place, none);
    std::vector<Back> back((n + 1) * per_place);
    best[at(0, 0, 0)] = 0.0;
    const auto relax = [&](std::size_t to, double score, const Back& b) {
        if (score > best[to]) {
            best[to] = score;
            back[to] = b;
        }
    };
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t cache = 0; cache <= caches; ++cache) {
            for (int last = 0; last < 3; ++last) {
                const std::size_t from = at(i, cache, last);
                const double s = best[from];
                if (s == none) continue;
                // A stray character; it ends a run of repeats (the cache empties), so that copies apart in garbled text do not count.
                relax(at(i + 1, 0, 0), s - costs.stray_nats, {from, Segment::Kind::Stray, 1, -costs.stray_nats, 0.0, 0.0});
                // A keyword.
                for (const std::size_t index : keywords_at[i]) {
                    const SegmentKeyword& kw = kSegmentKeywords[index];
                    const std::string_view k = kw.text;
                    const double own = noise(i, k.size()) - kw.nats;
                    double to_previous = 0.0;
                    if (last == 2 && k == "DE") to_previous = costs.de_after_nats;
                    else if (last == 2 && is_sign_off(k)) to_previous = costs.sign_off_nats;
                    relax(at(i + k.size(), cache, k == "DE" ? 1 : 0), s + own + to_previous,
                          {from, Segment::Kind::Keyword, k.size(), own, 0.0, to_previous});
                }
                // A call: the cached one again, or a new one.
                for (const Piece& p : calls_at[i]) {
                    const std::size_t c = cache_of[p.id];
                    // A repeat explains its characters; a new call's are as likely as any call's of their length against noise's.
                    const bool repeat = c != 0 && c == cache;
                    double own = repeat ? noise(i, p.length) - costs.repeat_nats
                                        : noise(i, p.length) - static_cast<double>(p.length) * ln36 + call_form_nats(p.length) + call_length_nats(p.length) - costs.call_nats;
                    double evidence = repeat ? own : 0.0;
                    if (last == 1) {
                        own += costs.de_before_nats;
                        evidence += costs.de_before_nats;
                    }
                    relax(at(i + p.length, c, 2), s + own, {from, Segment::Kind::Call, p.length, own, evidence, 0.0});
                }
            }
        }
    }
    std::size_t end = at(n, 0, 0);
    for (std::size_t k = at(n, 0, 0); k < at(n, 0, 0) + per_place; ++k)
        if (best[k] > best[end]) end = k;
    if (best[end] == none) return {};
    // The word as a whole must be likelier text of the protocol than noise by word_min_nats, or no call on it is believed.
    const bool protocol = best[end] >= costs.word_min_nats;
    std::vector<Back> path;
    for (std::size_t k = end; k != at(0, 0, 0);) {
        path.push_back(back[k]);
        k = back[k].from;
    }
    std::reverse(path.begin(), path.end());
    std::vector<Segment> out;
    std::size_t offset = 0;
    for (const Back& b : path) {
        const std::string text(w.substr(offset, b.length));
        offset += b.length;
        if (b.kind == Segment::Kind::Stray && !out.empty() && out.back().kind == Segment::Kind::Stray) {
            out.back().text += text;  // strays in a row are one segment
            continue;
        }
        double evidence = b.kind == Segment::Kind::Call ? b.evidence : 0.0;
        // A copy right after a keyword with which it is a longer call (W7Q K W7Q, or W7Q KW7Q): its repeat is no evidence
        // (costs.ambiguous_repeat). A keyword other than DE before a call adds nothing else to its evidence, so all of it goes.
        if (b.kind == Segment::Kind::Call && costs.ambiguous_repeat == 0.0 && !out.empty() && out.back().kind == Segment::Kind::Keyword &&
            out.back().text != "DE" && parse_call(out.back().text + text).has_value())
            evidence = 0.0;
        out.push_back({text, b.kind, false, evidence});
        if (b.to_previous != 0.0 && out.size() >= 2) {
            // A K or KN that would also end the call before it as a longer call (AK4J K, AK4JK) is no evidence: which it is, the
            // segmentation's score decides by fractions of a nat (costs.ambiguous_sign_off).
            Segment& call = out[out.size() - 2];
            const bool ambiguous = b.kind == Segment::Kind::Keyword && text != "DE" && costs.ambiguous_sign_off == 0.0 &&
                                   parse_call(call.text + text).has_value();
            if (!ambiguous) call.evidence_nats += b.to_previous;
        }
    }
    // A call's evidence: the gains of all its copies and of what frames them, the same on every copy.
    std::vector<double> total(out.size(), 0.0);
    for (std::size_t a = 0; a < out.size(); ++a) {
        if (out[a].kind != Segment::Kind::Call) continue;
        for (const Segment& o : out)
            if (o.kind == Segment::Kind::Call && o.text == out[a].text) total[a] += o.evidence_nats;
    }
    // A run of copies side by side that is a phase of periodic text is no repeat: widened by one character on each side, it still
    // repeats with the call's length (EL98EL98EL98 cut as E L98E L98E L98: a grid square sent three times, not L98E twice). Only a run
    // with a character of the word on both sides is tested: one that starts or ends its word (W1AWW1AW, GEHKE2EHKE2EH, where the H
    // before is a garbled copy's) is a call sent again, and a shift needs text on both sides; nor is one between other characters
    // (DEK8DXK8DXK) touched.
    std::vector<std::size_t> starts_of(out.size() + 1, 0);
    for (std::size_t a = 0; a < out.size(); ++a) starts_of[a + 1] = starts_of[a] + out[a].text.size();
    std::vector<std::string> periodic_runs;
    for (std::size_t a = 0; a < out.size();) {
        std::size_t b = a + 1;
        if (out[a].kind == Segment::Kind::Call)
            while (b < out.size() && out[b].kind == Segment::Kind::Call && out[b].text == out[a].text) ++b;
        if (b - a >= 2) {
            const std::size_t p = out[a].text.size();
            const std::size_t from = starts_of[a] > 0 ? starts_of[a] - 1 : 0, to = std::min(n, starts_of[b] + 1);
            bool same = from < starts_of[a] && to > starts_of[b];
            for (std::size_t i = from + p; i < to && same; ++i) same = w[i] == w[i - p];
            if (same) periodic_runs.push_back(out[a].text);
        }
        a = b;
    }
    for (std::size_t a = 0; a < out.size(); ++a) {
        if (out[a].kind != Segment::Kind::Call) continue;
        out[a].evidence_nats = total[a];
        const bool in_periodic = std::find(periodic_runs.begin(), periodic_runs.end(), out[a].text) != periodic_runs.end();
        out[a].believed = protocol && !in_periodic && total[a] >= costs.believe_nats;
    }
    return out;
}

// ---- Reading a text

namespace {
// Whether a word is another station's call than `call` (a base): a call's form that is no word of CW (R5NN, TU5NN, EE5NN: a report
// run onto a word), not the call itself, a word containing it or one it contains (a copy with letters added or lost), nor one edit
// from it (N3SD for N3AD: the arbitration's near variant, a garbled copy). With `call` empty, none is.
bool another_station(std::string_view word, std::string_view call) {
    if (word.empty() || call.empty()) return false;
    const auto p = parse_call(word);
    if (!p || p->cw_word || is_keyword_report(p->base)) return false;
    const bool same = p->base.find(call) != std::string::npos || call.find(p->base) != std::string_view::npos ||
                      edit_distance(p->base, call, 1) <= 1;
    return !same;
}

// Whether a call is read as the station calling CQ (CallReading::cq), from the words before it past its repeats and stray E, T, I,
// nearest first (p1, p2, p3; empty for none): CQ or TEST, or DX, POTA, SOTA or an event word after CQ, each perhaps then DE; or CQ,
// any one word that is no call (CQ EU DE: not CQ W1AW DE, where the call after DE answers W1AW) and DE. With `garbled`, a word one
// edit from CQ or TEST is either (ReadOptions::cq_garbled). The number of those words the frame takes, 1 to 3; 0 for none. With
// `after_call` (ReadOptions::cq_after_call), p4 the word before p3 and `call` the call's base: none when the word right before the
// frame's CQ or TEST is another call (another_station: K0AD TEST W8TDA, K0AD's over ends there).
int cq_sender(std::string_view p1, std::string_view p2, std::string_view p3, std::string_view p4, bool garbled, bool after_call,
              std::string_view call) {
    const auto cq = [&](std::string_view w) { return w == "CQ" || w == "CQCQ" || (garbled && near_cq(w)); };
    const auto cq_or_test = [&](std::string_view w) { return cq(w) || w == "TEST" || w == "TESTTEST" || (garbled && near_test(w)); };
    const auto between = [](std::string_view w) { return w == "DX" || w == "POTA" || w == "SOTA" || is_cq_event_word(w); };
    // The word before the keyword: another station's call, whose over the keyword ends.
    const auto closes = [&](std::string_view before, int k) {
        if (!after_call) return k;
        return another_station(before, call) ? 0 : k;
    };
    if (cq_or_test(p1)) return closes(p2, 1);
    if (between(p1) && cq(p2)) return closes(p3, 2);
    if (p1 != "DE") return 0;
    if (cq_or_test(p2)) return closes(p3, 2);
    return !p2.empty() && !parse_call(p2) && cq(p3) ? closes(p4, 3) : 0;
}

// Whether the words right after a call, n1 and n2 (past its repeats and stray E, T, I), are a report or an exchange sent to it
// (ReadOptions::cq_exchange_rule): 5NN, ENN, 599, UR, RST or NR, a word run onto 5NN (R5NN, TU5NN), or a name and a number (JIM 1).
bool exchange_after(std::string_view n1, std::string_view n2) {
    if (any_of_word(n1, {"5NN", "ENN", "599", "UR", "RST", "NR"}) || (n1.size() > 3 && n1.ends_with("5NN"))) return true;
    const bool is_name = n1.size() >= 2 && n1.size() <= 8 && !is_keyword(n1) &&
                         std::all_of(n1.begin(), n1.end(), [](char c) { return is_letter(c); });
    return is_name && !n2.empty() && n2.size() <= 5 && is_digit(n2[0]) && !parse_call(n2);
}

// The RBN's keywords in a CQ role (ReadOptions::cq_lookback_chars; docs/research/2026-11-28-rbn-spot-tagging.md): CQ, TEST and QRZ
// anywhere in the lookback, and a word made wholly of keywords with at least one of those in it, as the decoder runs them together
// (CQCQCQ, CQDE, TESTDE, CQCWT, CQPOTADE): the others DE, DX, POTA, SOTA and the event words (is_cq_event_word).
bool rbn_cq_word(std::string_view w) {
    const std::size_t n = w.size();
    if (n < 2 || n > 32) return false;
    // reach[i]: w[0, i) is keywords; with[i]: and one of them CQ, TEST or QRZ.
    std::array<char, 33> reach{}, with{};
    reach[0] = 1;
    for (std::size_t i = 0; i < n; ++i) {
        if (!reach[i]) continue;
        for (std::size_t len = 2; len <= 6 && i + len <= n; ++len) {
            const std::string_view piece = w.substr(i, len);
            const bool cq = piece == "CQ" || piece == "TEST" || piece == "QRZ";
            if (!cq && piece != "DE" && piece != "DX" && piece != "POTA" && piece != "SOTA" && !is_cq_event_word(piece)) continue;
            reach[i + len] = 1;
            if (cq || with[i]) with[i + len] = 1;
        }
    }
    return with[n] != 0;
}

// FD, SS and NA: keywords only right before the call ("SS N6TV N6TV", the contest's name for CQ; N6TV 2018, slide 22: VE3NEA's
// additions); elsewhere they are words of the exchange.
bool rbn_before_word(std::string_view w) { return w == "FD" || w == "SS" || w == "NA"; }

// UP right after the call ("P5DX P5DX UP": a DX station working split), with the offset run onto it (UP1, UP2; VE3NEA's list).
bool rbn_up_word(std::string_view w) {
    if (!w.starts_with("UP") || w.size() > 4) return false;
    return std::all_of(w.begin() + 2, w.end(), [](char c) { return is_digit(c); });
}

// A sign-off that ends a contact (SK, CL, QRT): the lookback goes no further across it.
bool ends_contact(std::string_view w) { return any_of_word(w, {"SK", "<SK>", "CL", "<CL>", "QRT"}); }

// A word's length in dits at standard spacing: a dot 1, a dash 3, 1 between a character's elements, 3 between characters.
double morse_dits(std::string_view text) {
    double dits = 0.0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const std::string_view code = morse::encode(text.substr(i, 1));
        if (code.empty()) continue;
        if (dits > 0.0) dits += 3.0;
        for (std::size_t k = 0; k < code.size(); ++k) dits += (code[k] == '-' ? 3.0 : 1.0) + (k > 0 ? 1.0 : 0.0);
    }
    return dits;
}
}  // namespace

std::vector<Word> words_of(std::span<const DecodedSymbol> symbols) { return words_of(symbols, std::span<const char>()); }

std::vector<Word> words_of(std::span<const DecodedSymbol> symbols, bool skip_heard) {
    std::vector<char> skip(symbols.size(), 0);
    for (std::size_t i = 0; i < symbols.size(); ++i) skip[i] = skip_heard && symbols[i].heard_from != 0 ? 1 : 0;
    return words_of(symbols, std::span<const char>(skip));
}

std::vector<Word> words_of(std::span<const DecodedSymbol> symbols, std::span<const char> skip) {
    std::vector<Word> out;
    Word current;
    const auto flush = [&] {
        if (!current.text.empty()) out.push_back(std::move(current));
        current = Word{};
    };
    for (std::size_t i = 0; i < symbols.size(); ++i) {
        const DecodedSymbol& s = symbols[i];
        if (i < skip.size() && skip[i]) {
            flush();
            continue;
        }
        const std::string& t = s.text;
        if (t.size() > 1) {  // a prosign, or BK run together: its own word
            flush();
            Word w;
            w.text = t == "<BK>" ? std::string("BK") : t;  // "<BK>": BK run together, as event logs before bk-text-1 wrote it
            w.start_s = s.start_s;
            w.end_s = s.end_s;
            w.first = i;
            w.last = i + 1;
            out.push_back(std::move(w));
            continue;
        }
        const bool keep = t.size() == 1 && (is_letter(t[0]) || is_digit(t[0]) || t[0] == '/');
        if (!keep) {
            flush();
            continue;
        }
        if (current.text.empty()) {
            current.start_s = s.start_s;
            current.first = i;
        }
        current.text += t;
        current.end_s = s.end_s;
        current.last = i + 1;
    }
    flush();
    return out;
}

std::vector<CallReading> read_calls(std::span<const Word> words, std::size_t from, std::size_t to) { return read_calls(words, from, to, {}); }

std::vector<CallReading> read_calls(std::span<const Word> words, std::size_t from, std::size_t to, std::span<const DecodedSymbol> symbols) {
    return read_calls(words, from, to, symbols, ReadOptions{});
}

std::vector<CallReading> read_calls(std::span<const Word> words, std::size_t from, std::size_t to, std::span<const DecodedSymbol> symbols,
                                    const ReadOptions& options) {
    std::vector<CallReading> out;
    to = std::min(to, words.size());
    // The word before index i, skipping the stray E and T a decoder scatters.
    const auto before = [&](std::size_t i) -> std::string_view {
        while (i > 0) {
            --i;
            if (!tiny_word(words[i].text)) return words[i].text;
        }
        return {};
    };
    const auto after = [&](std::size_t i) -> std::string_view {
        for (; i < words.size(); ++i)
            if (!tiny_word(words[i].text)) return words[i].text;
        return {};
    };
    // The index of the word before index i, and of the word at or after it, skipping stray E and T; npos for none.
    constexpr std::size_t none = std::string::npos;
    const auto prev_index = [&](std::size_t i) -> std::size_t {
        while (i > 0 && i != none) {
            --i;
            if (!tiny_word(words[i].text)) return i;
        }
        return none;
    };
    const auto next_index = [&](std::size_t i) -> std::size_t {
        for (; i < words.size(); ++i)
            if (!tiny_word(words[i].text)) return i;
        return none;
    };
    const auto word_at = [&](std::size_t i) -> std::string_view { return i == none ? std::string_view() : std::string_view(words[i].text); };
    // Whether a call whose first word is `first` is read as the station calling CQ (CallReading::cq) and as the sender after DE
    // (CallReading::de), past its repeats.
    const bool cq_garbled = options.cq_garbled != 0;
    struct SenderMarks {
        bool cq = false;
        bool de = false;
        bool lookback = false;  // ReadOptions::cq_lookback_chars: the RBN's keywords in the track's recent text
    };
    // The lookback does not flag a call another station names (Role::Named: before DE, 5NN and the like).
    const auto mark = [](CallReading& r, SenderMarks m) {
        r.cq = m.cq || (m.lookback && r.role != Role::Named);
        r.de = m.de;
    };
    // A word or a piece of one, with its times, s; a piece takes its word's.
    struct Tok {
        std::string_view text;
        double start_s = 0.0;
        double end_s = 0.0;
    };
    const auto word_tok = [&](std::size_t j) { return j == none ? Tok{} : Tok{words[j].text, words[j].start_s, words[j].end_s}; };
    // The marks from the three tokens before the call (nearest first) and the two after it; the call starts at call_start_s in word
    // call_word. The variants (ReadOptions::cq_exchange_rule, cq_max_gap_spaces) take CQ back from a call followed by an exchange, or
    // one whose frame has a gap longer than so many word spaces, 7 dits each, the dit the call's word's length over its dits.
    const auto marks_of = [&](const std::array<Tok, 4>& p, const std::array<Tok, 2>& n, std::size_t call_word, double call_start_s,
                              std::string_view call) {
        SenderMarks m;
        m.de = p[0].text == "DE";
        const auto parsed = parse_call(call);
        const std::string base = parsed ? parsed->base : std::string(call);
        const int k = cq_sender(p[0].text, p[1].text, p[2].text, p[3].text, cq_garbled, options.cq_after_call != 0, base);
        m.cq = k > 0;
        if (m.cq && options.cq_exchange_rule != 0 && exchange_after(n[0].text, n[1].text)) m.cq = false;
        if (m.cq && options.cq_max_gap_spaces > 0.0) {
            const Word& cw = words[call_word];
            const double dits = morse_dits(cw.text);
            const double space_s = dits > 0.0 ? 7.0 * (cw.end_s - cw.start_s) / dits : 0.0;
            double later_s = call_start_s;
            // An untimed call (its word of no duration: no word space to measure by) keeps its frame (the re-review of cq-flag-1).
            for (int t = 0; t < k && m.cq && space_s > 0.0 && std::isfinite(space_s); ++t) {
                if (later_s - p[static_cast<std::size_t>(t)].end_s > options.cq_max_gap_spaces * space_s) m.cq = false;
                later_s = p[static_cast<std::size_t>(t)].start_s;
            }
        }
        return m;
    };
    // The lookback (ReadOptions::cq_lookback_chars): whether the RBN's keywords in the track's recent text flag a call `text` whose
    // run of `run` copies (the reading, once, however many words a joined one takes, and the exact copies beside it) spans words
    // [a, b), or that is a piece of word a (b = a + 1, run 1) with the pieces before it in its word `earlier` and after it `later`,
    // nearest first. A word costs its characters and one for its space, a piece its characters.
    const auto lookback_of = [&](const std::vector<std::string_view>& earlier, const std::vector<std::string_view>& later, int run,
                                 std::size_t a, std::size_t b, std::string_view text) {
        const std::size_t limit = options.cq_lookback_chars;
        if (limit == 0) return false;
        const auto parsed = parse_call(text);
        const std::string base = parsed ? parsed->base : std::string(text);
        const auto copy = [&](std::string_view t) {
            if (t == text) return true;
            const auto p = parse_call(t);
            return p && p->base == base;
        };
        // With cq_lookback_gap_spaces, s: the longest pause between two words the scan crosses, so many word spaces of 7 dits, the dit
        // the call's word's duration over its length in dits (as cq_max_gap_spaces); an untimed word sets none.
        double max_gap_s = std::numeric_limits<double>::infinity();
        if (options.cq_lookback_gap_spaces > 0.0) {
            const Word& cw = words[a];
            const double dits = morse_dits(cw.text);
            const double space_s = dits > 0.0 ? 7.0 * (cw.end_s - cw.start_s) / dits : 0.0;
            if (space_s > 0.0 && std::isfinite(space_s)) max_gap_s = options.cq_lookback_gap_spaces * space_s;
        }
        // The tokens before the call, nearest first, each with its cost, until visit returns false or, while gaps() is true, a pause
        // longer than max_gap_s comes between two words.
        const auto backward = [&](const auto& visit, const auto& gaps) {
            std::size_t chars = 0;
            for (const std::string_view t : earlier)
                if (!visit(t, chars += t.size())) return;
            for (std::size_t k = a; k > 0; --k) {
                if (gaps() && words[k].start_s - words[k - 1].end_s > max_gap_s) return;
                if (!visit(std::string_view(words[k - 1].text), chars += words[k - 1].text.size() + 1)) return;
            }
        };
        const auto forward = [&](const auto& visit) {
            std::size_t chars = 0;
            for (const std::string_view t : later)
                if (!visit(t, chars += t.size())) return;
            for (std::size_t k = b; k < words.size(); ++k) {
                if (words[k].start_s - words[k - 1].end_s > max_gap_s) return;
                if (!visit(std::string_view(words[k].text), chars += words[k].text.size() + 1)) return;
            }
        };
        // Before it: the nearest keyword within the limit, no other station's call, no end of a contact and no pause between; FD, SS
        // or NA only as the nearest word. With cq_after_call, the word right before the keyword is no other station's call, a pause
        // before it or not, as in the frame.
        bool found = false, first = true, check_before = false;
        backward([&](std::string_view t, std::size_t chars) {
            if (check_before) {
                if (tiny_word(t)) return true;
                if (options.cq_after_call != 0 && another_station(t, base)) found = false;
                return false;
            }
            if (chars > limit) return false;
            if (copy(t) || tiny_word(t)) return true;
            if (rbn_cq_word(t) || (first && rbn_before_word(t))) {
                found = check_before = true;
                return true;
            }
            first = false;
            return !ends_contact(t) && !another_station(t, base);
        }, [&] { return !check_before; });
        // After it: UP as the nearest word; with cq_lookback_after, CQ, TEST or QRZ before another station's call or an end of contact.
        if (!found) {
            first = true;
            forward([&](std::string_view t, std::size_t chars) {
                if (chars > limit) return false;
                if (copy(t) || tiny_word(t)) return true;
                if (first && rbn_up_word(t)) {
                    found = true;
                    return false;
                }
                first = false;
                if (options.cq_lookback_after == 0 || ends_contact(t) || another_station(t, base)) return false;
                if (rbn_cq_word(t)) {
                    found = true;
                    return false;
                }
                return true;
            });
        }
        if (!found || options.cq_lookback_repeats <= 1) return found;
        // Its copies: its own run, those before it within the limit and those after it in its word; the scan stops where the keyword's
        // does (another station's call, an end of contact, and with cq_lookback_gap_spaces a pause).
        int copies = run;
        backward([&](std::string_view t, std::size_t chars) {
            if (chars > limit) return false;
            if (copy(t)) {
                ++copies;
                return true;
            }
            return tiny_word(t) || (!ends_contact(t) && !another_station(t, base));
        }, [] { return true; });
        for (const std::string_view t : later) copies += copy(t) ? 1 : 0;
        return copies >= options.cq_lookback_repeats;
    };
    // A call in words [first, last), past its repeats.
    const auto cq_of = [&](const std::string& text, std::size_t first, std::size_t last) {
        std::size_t a = first;
        while (a > 0 && words[a - 1].text == text) --a;
        std::size_t b = last;
        while (b < words.size() && words[b].text == text) ++b;
        const std::size_t p1 = prev_index(a), p2 = prev_index(p1), n1 = next_index(b), n2 = n1 == none ? none : next_index(n1 + 1);
        const std::size_t p3 = prev_index(p2);
        SenderMarks m = marks_of({word_tok(p1), word_tok(p2), word_tok(p3), word_tok(prev_index(p3))}, {word_tok(n1), word_tok(n2)}, first,
                                 words[a].start_s, text);
        m.lookback = !m.cq && lookback_of({}, {}, static_cast<int>((first - a) + (b - last)) + 1, a, b, text);
        return m;
    };
    // The same for a piece of word i, given the tokens before it in the word, nearest first, and after it: those that are no copy of it
    // and no stray E, T, I, then the words before word i (after it).
    const auto cq_in_word = [&](const std::vector<std::string_view>& earlier, const std::vector<std::string_view>& later_pieces,
                                std::string_view call, std::size_t i) {
        std::array<Tok, 4> p{};
        std::size_t n = 0;
        for (const std::string_view t : earlier) {
            if (n == p.size()) break;
            if (t == call || tiny_word(t)) continue;
            p[n++] = Tok{t, words[i].start_s, words[i].end_s};
        }
        for (std::size_t j = prev_index(i); n < p.size() && j != none; j = prev_index(j)) p[n++] = word_tok(j);
        std::array<Tok, 2> q{};
        std::size_t m = 0;
        for (const std::string_view t : later_pieces) {
            if (m == q.size()) break;
            if (t == call || tiny_word(t)) continue;
            q[m++] = Tok{t, words[i].start_s, words[i].end_s};
        }
        for (std::size_t j = next_index(i + 1); m < q.size() && j != none; j = next_index(j + 1)) q[m++] = word_tok(j);
        SenderMarks marks = marks_of(p, q, i, words[i].start_s, call);
        marks.lookback = !marks.cq && lookback_of(earlier, later_pieces, 1, i, i + 1, call);
        return marks;
    };
    // The frames tolerant of one garbled word a call has in words [first, last) (CallReading::loose_frame), past its repeats.
    const auto loose_of = [&](const std::string& text, const std::string& base, std::size_t first, std::size_t last) {
        std::size_t a = first;
        while (a > 0 && words[a - 1].text == text) --a;
        std::size_t b = last;
        while (b < words.size() && words[b].text == text) ++b;
        const std::size_t p1 = prev_index(a), p2 = prev_index(p1), n1 = next_index(b), n2 = n1 == none ? none : next_index(n1 + 1);
        int kinds = 0;
        if (options.frame_near_keyword != 0) {
            const std::string_view w = word_at(p1);
            if (near_cq(w) || near_de(w) || near_test(w) || (is_cq_event_word(w) && near_cq(word_at(p2)))) kinds |= kLooseKeyword;
        }
        if (options.frame_gap != 0 && p1 != none && !is_keyword(word_at(p1)) && !is_prosign(word_at(p1)) &&
            any_of_word(word_at(p2), {"CQ", "DE", "TEST"}))
            kinds |= kLooseGap;
        if (options.frame_fragment != 0) {
            const auto fragment = [&](std::string_view w) {
                return w.size() >= 3 && w.size() < base.size() && (base.starts_with(w) || base.ends_with(w));
            };
            if (fragment(word_at(p1)) || fragment(word_at(n1))) kinds |= kLooseFragment;
        }
        if (options.frame_pair != 0) {
            const std::size_t n = words.size();
            const bool after = b + 2 < n && words[b + 1].text == text && words[b + 2].text == words[b].text;
            const bool before_it = a >= 2 && b < n && words[a - 2].text == text && words[a - 1].text == words[b].text;
            const bool once = options.frame_pair >= 2 && ((b + 1 < n && words[b + 1].text == text) || (a >= 2 && words[a - 2].text == text));
            if (after || before_it || once) kinds |= kLoosePair;
        }
        if (options.frame_exchange != 0 && n2 != none) {
            const std::string_view name = word_at(n1), number = word_at(n2);
            const bool is_name = name.size() >= 2 && name.size() <= 8 && !is_keyword(name) &&
                                 std::all_of(name.begin(), name.end(), [](char c) { return is_letter(c); });
            const bool is_number = !number.empty() && number.size() <= 5 && is_digit(number[0]) && !parse_call(number);
            if (is_name && is_number) kinds |= kLooseExchange;
        }
        if (options.frame_sign_off != 0 && sign_offs_run_together(word_at(n1))) kinds |= kLooseSignOff;
        if (options.frame_buffer_chars > 0) {
            // CQ or TEST within so many characters of the call, before or after it, a word space counting one (CW Skimmer's buffer).
            const auto keyword = [](std::string_view w) { return w == "CQ" || w == "TEST"; };
            std::size_t chars = 0;
            for (std::size_t k = a; k > 0 && !(kinds & kLooseBuffer); --k) {
                chars += words[k - 1].text.size() + 1;
                if (chars > options.frame_buffer_chars) break;
                if (keyword(words[k - 1].text)) kinds |= kLooseBuffer;
            }
            chars = 0;
            for (std::size_t k = b; k < words.size() && !(kinds & kLooseBuffer); ++k) {
                chars += words[k].text.size() + 1;
                if (chars > options.frame_buffer_chars) break;
                if (keyword(words[k].text)) kinds |= kLooseBuffer;
            }
        }
        return kinds;
    };
    const auto emit = [&](const std::string& text, Reading how, std::size_t first, std::size_t last, Role role, bool doubled = false) {
        const auto p = parse_call(text);
        // A tiny call only as a word by itself: glued, stripped or joined, such letters are what a decoder scatters.
        if (!p || (only_tiny_pieces(p->base) && how != Reading::Whole)) return;
        CallReading r;
        r.unusual = p->unusual;
        r.prefix_digit = p->prefix_digit;
        r.cw_word = p->cw_word;
        r.other_base = p->other_base;
        r.base = p->base;
        r.full = p->full;
        r.special = p->special;
        r.reading = how;
        r.role = role;
        r.doubled = doubled;
        r.first_word = first;
        r.last_word = last;
        r.start_s = words[first].start_s;
        r.end_s = words[last - 1].end_s;
        r.loose_frame = loose_of(text, r.base, first, last);
        out.push_back(std::move(r));
    };
    // The role of a call in words [first, last): past its repeats on either side.
    // Whether the words before index i are CQ and one contest or event word (ReadOptions::cq_event), past stray E and T.
    const auto cq_event_before = [&](std::size_t i) {
        if (options.cq_event == 0) return false;
        while (i > 0 && tiny_word(words[i - 1].text)) --i;
        if (i == 0 || !is_cq_event_word(words[i - 1].text)) return false;
        return before(i - 1) == "CQ";
    };
    // The role from the words around; with nothing before it but CQ and an event word, signed (prev_outside: prev is the word
    // before index i, not a piece of the same word).
    const auto role_with = [&](std::string_view prev, std::string_view next, bool prev_outside, std::size_t i) {
        const Role role = role_from(prev, next);
        return role == Role::Unknown && prev_outside && cq_event_before(i) ? Role::Sender : role;
    };
    const auto role_of = [&](const std::string& text, std::size_t first, std::size_t last) {
        std::size_t a = first;
        while (a > 0 && words[a - 1].text == text) --a;
        std::size_t b = last;
        while (b < words.size() && words[b].text == text) ++b;
        const std::string_view prev = before(a), next = after(b);
        return role_with(prev, next, true, a);
    };
    // Whether words [first, last) are in a QSO's frame (CallReading::qso_frame), past their repeats, which are a frame themselves.
    const auto frame_of = [&](const std::string& text, std::size_t first, std::size_t last) {
        std::size_t a = first;
        while (a > 0 && words[a - 1].text == text) --a;
        std::size_t b = last;
        while (b < words.size() && words[b].text == text) ++b;
        return qso_frame_from(before(a), after(b), a < first || b > last);
    };

    for (std::size_t i = from; i < to; ++i) {
        const std::string& w = words[i].text;
        if (is_prosign(w) || is_locator(w)) continue;
        // K and R begin calls as well as end overs: K X 9 F. Only the joining below may start from them.
        if (is_keyword(w) && w != "K" && w != "R") continue;
        const bool lone_keyword = is_keyword(w);
        bool direct = lone_keyword;
        // A call's form that ends in CQ, or in DE before another call, is that word glued on: N3XUCQ, K7I DE only with a call behind it.
        const bool ends_in_cq = w.size() >= 5 && w.ends_with("CQ") && parse_call(w.substr(0, w.size() - 2));
        const bool ends_in_de = w.size() >= 5 && w.ends_with("DE") && parse_call(w.substr(0, w.size() - 2)) && i + 1 < words.size() && words[i + 1].text != w && parse_call(words[i + 1].text);
        const bool ends_in_word = ends_in_cq || ends_in_de;
        // A word already read gives only the joins that reach the words now read (ReadOptions::join_reread_from).
        const bool joins_only = i < options.join_reread_from;
        if (joins_only) {
            direct = direct || (!ends_in_word && parse_call(w).has_value());
        } else if (!ends_in_word && parse_call(w)) {
            const bool twice = (i > 0 && words[i - 1].text == w) || (i + 1 < words.size() && words[i + 1].text == w);
            const std::size_t before_emit = out.size();
            emit(w, Reading::Whole, i, i + 1, role_of(w, i, i + 1), twice);
            if (out.size() > before_emit) {
                out.back().qso_frame = frame_of(w, i, i + 1);
                mark(out.back(), cq_of(w, i, i + 1));
            }
            direct = true;
            // A longer copy of it right beside it, past stray E, T, I (ReadOptions::pair_copies): one call sent twice, this copy short.
            // The word is also read as that call at its own times, a stripped reading; its role and marks those of the two copies' run.
            if (options.pair_copies != 0 && out.size() > before_emit) {
                // Whether the whole word f and the word l are a short copy and a longer one in one over: l a call that starts with f's
                // and adds a tail, no sign-off glued on (KA1RXK: the K or KN off, a call; is_sign_off, the strip of a last K), the pause
                // between them at most pair_max_gap_spaces word spaces (7 dits each, the dit f's duration over its length in dits; an
                // untimed word sets no bound).
                const auto pairable = [&](std::size_t f, std::size_t l) {
                    if (f == none || l == none) return false;
                    const auto short_copy = parse_call(words[f].text);
                    const auto long_copy = parse_call(words[l].text);
                    if (!short_copy || !long_copy || long_copy->base == short_copy->base) return false;
                    const std::string& lt = words[l].text;
                    for (std::size_t n = 1; n <= 2 && n < lt.size(); ++n)
                        if (is_sign_off(std::string_view(lt).substr(lt.size() - n)) && parse_call(lt.substr(0, lt.size() - n))) return false;
                    if (!adds_tail(long_copy->base, short_copy->base) &&
                        !(options.pair_copies >= 2 && adds_tiny_tail(long_copy->base, short_copy->base)))
                        return false;
                    const double dits = morse_dits(words[f].text);
                    const double space_s = dits > 0.0 ? 7.0 * (words[f].end_s - words[f].start_s) / dits : 0.0;
                    if (!(space_s > 0.0) || !std::isfinite(space_s) || options.pair_max_gap_spaces <= 0.0) return true;
                    const double gap_s = f < l ? words[l].start_s - words[f].end_s : words[f].start_s - words[l].end_s;
                    return gap_s <= options.pair_max_gap_spaces * space_s;
                };
                // The longer copy's one partner: the short copy before it, else the one after it; none when the same short copy stands
                // on both sides of it (K3XY K3XYN K3XY: the longer is the junk). A longer word takes one paired reading at most.
                const auto partner = [&](std::size_t l) {
                    const std::size_t before_l = prev_index(l), after_l = next_index(l + 1);
                    const bool pb = pairable(before_l, l), pa = pairable(after_l, l);
                    if (pb && pa && words[before_l].text == words[after_l].text) return none;
                    return pb ? before_l : (pa ? after_l : none);
                };
                for (const std::size_t j : {prev_index(i), next_index(i + 1)}) {
                    if (j == none || partner(j) != i) continue;
                    const std::size_t lo = std::min(i, j), hi = std::max(i, j) + 1;
                    const std::size_t at = out.size();
                    emit(words[j].text, Reading::Stripped, i, i + 1, role_with(before(lo), after(hi), true, lo), false);
                    if (out.size() > at) {
                        out.back().paired = true;
                        out.back().qso_frame = true;  // sent twice
                        mark(out.back(), cq_of(words[j].text, lo, hi));
                    }
                }
            }
        }
        // A joined word cut by segment_word (ReadOptions::segment_joined): the copies of each believed call, each with the role its
        // neighbors on the path give (past its other copies and stray E, T, I; the words around at the word's ends).
        bool segmented = false;
        if (!joins_only && !direct && options.segment_joined != 0 && w.size() >= options.segment_min_chars &&
            (options.segment_joined == 2 || split_glued(w).empty())) {
            const std::vector<Segment> segs = segment_word(w, options.costs);
            const Word& word = words[i];
            const bool timed = !symbols.empty() && word.last <= symbols.size() && word.last - word.first == w.size();
            const auto skipped = [&](std::size_t k, const std::string& call) {
                return (segs[k].kind == Segment::Kind::Call && segs[k].text == call) ||
                       (segs[k].kind == Segment::Kind::Stray && tiny_word(segs[k].text));
            };
            std::size_t offset = 0;
            for (std::size_t k = 0; k < segs.size(); offset += segs[k].text.size(), ++k) {
                const Segment& s = segs[k];
                if (s.kind != Segment::Kind::Call || !s.believed) continue;
                std::size_t a = k;
                while (a > 0 && skipped(a - 1, s.text)) --a;
                std::size_t b = k + 1;
                while (b < segs.size() && skipped(b, s.text)) ++b;
                const std::string_view prev = a > 0 ? std::string_view(segs[a - 1].text) : before(i);
                const std::string_view next = b < segs.size() ? std::string_view(segs[b].text) : after(i + 1);
                const bool twice = (k > 0 && segs[k - 1].text == s.text) || (k + 1 < segs.size() && segs[k + 1].text == s.text);
                // The readings the segmentation cannot tell apart (ReadOptions::segment_alternatives): a call ending in E, I or K
                // that is a call without it (W3QRE, W3QR), and a call with a stray E or I or a K after it that is a call with it
                // (AK4J K, AK4JK). Each is a stripped reading, the segmentation's last, so that the stage's repeats choose and, on a
                // tie, its rule for readings that begin together (the later made) leans to the segmentation's choice.
                std::vector<std::string> readings;
                // An alternative counts only if emit would take it: a call's form, not only tiny pieces (N5AK's N5A is refused, and
                // N5AK then stays a glued reading at 1 point).
                const auto takes = [](const std::string& text) {
                    const auto p = parse_call(text);
                    return p && !only_tiny_pieces(p->base);
                };
                if (options.segment_alternatives != 0) {
                    const char end = s.text.back();
                    if ((end == 'E' || end == 'I' || end == 'K') && takes(s.text.substr(0, s.text.size() - 1)))
                        readings.push_back(s.text.substr(0, s.text.size() - 1));
                    if (k + 1 < segs.size()) {
                        const Segment& after_it = segs[k + 1];
                        const bool stray = after_it.kind == Segment::Kind::Stray && (after_it.text[0] == 'E' || after_it.text[0] == 'I');
                        const bool sign_off = after_it.kind == Segment::Kind::Keyword && after_it.text == "K";
                        if ((stray || sign_off) && takes(s.text + after_it.text[0])) readings.push_back(s.text + after_it.text[0]);
                    }
                }
                const Reading how = readings.empty() ? Reading::Glued : Reading::Stripped;
                readings.push_back(s.text);
                std::vector<std::string_view> earlier;
                for (std::size_t e = a; e > 0; --e) earlier.push_back(segs[e - 1].text);
                std::vector<std::string_view> later_pieces;
                for (std::size_t e = b; e < segs.size(); ++e) later_pieces.push_back(segs[e].text);
                const SenderMarks marks = cq_in_word(earlier, later_pieces, s.text, i);
                for (const std::string& text : readings) {
                    const std::size_t before_emit = out.size();
                    emit(text, how, i, i + 1, role_with(prev, next, a == 0, i), twice);
                    if (out.size() > before_emit) {
                        segmented = true;
                        out.back().qso_frame = qso_frame_from(prev, next, twice);
                        mark(out.back(), marks);
                        if (timed) {
                            out.back().start_s = symbols[word.first + offset].start_s;
                            out.back().end_s = symbols[word.first + offset + text.size() - 1].end_s;
                        }
                    }
                }
            }
        }
        if (!joins_only && !direct && !segmented) {
            // A word glued: its pieces, each with the role its neighbors in the word give.
            const std::vector<std::string> pieces = split_glued(w);
            const Word& word = words[i];
            // The word's characters are symbols [first, last), one each (words_of).
            const bool timed = !symbols.empty() && word.last <= symbols.size() && word.last - word.first == w.size();
            std::size_t offset = 0;  // the piece's first character in w: the pieces are w's characters in order, at most one left behind
            for (std::size_t k = 0; k < pieces.size(); offset += pieces[k].size(), ++k) {
                if (!parse_call(pieces[k])) continue;
                std::string_view prev = k > 0 ? std::string_view(pieces[k - 1]) : before(i);
                std::string_view next = k + 1 < pieces.size() ? std::string_view(pieces[k + 1]) : after(i + 1);
                const bool prev_outside = k == 0 || prev == pieces[k];
                if (prev == pieces[k]) prev = before(i);
                if (next == pieces[k]) next = after(i + 1);
                const bool twice = pieces.size() >= 2 && ((k > 0 && pieces[k - 1] == pieces[k]) || (k + 1 < pieces.size() && pieces[k + 1] == pieces[k]));
                const std::size_t before_emit = out.size();
                emit(pieces[k], Reading::Glued, i, i + 1, role_with(prev, next, prev_outside, i), twice);
                if (out.size() > before_emit) {
                    out.back().qso_frame = qso_frame_from(prev, next, twice);
                    std::vector<std::string_view> earlier;
                    for (std::size_t e = k; e > 0; --e) earlier.push_back(pieces[e - 1]);
                    std::vector<std::string_view> later_pieces;
                    for (std::size_t e = k + 1; e < pieces.size(); ++e) later_pieces.push_back(pieces[e]);
                    mark(out.back(), cq_in_word(earlier, later_pieces, pieces[k], i));
                }
                if (timed && out.size() > before_emit && offset + pieces[k].size() <= w.size() &&
                    w.compare(offset, pieces[k].size(), pieces[k]) == 0) {
                    out.back().start_s = symbols[word.first + offset].start_s;
                    out.back().end_s = symbols[word.first + offset + pieces[k].size() - 1].end_s;
                }
            }
        }
        // A stray character on either end; both sides of the question stay, for the evidence to decide.
        // An X in front is TU run onto the call when asked (ReadOptions::x_as_tu): T and U with no letter space are X.
        if (!joins_only && !lone_keyword && w.size() >= 4) {
            for (std::size_t n = 1; n <= 2 && n + 3 <= w.size(); ++n) {
                if (!stray_start(w[n - 1]) && !(options.x_as_tu != 0 && w[n - 1] == 'X')) break;
                const std::string rest = w.substr(n);
                const std::size_t before_emit = out.size();
                if (parse_call(rest)) emit(rest, Reading::Stripped, i, i + 1, role_of(rest, i, i + 1));
                if (out.size() > before_emit) {
                    out.back().stripped_front = w.substr(0, n);
                    out.back().qso_frame = frame_of(rest, i, i + 1);
                    mark(out.back(), cq_of(rest, i, i + 1));
                }
            }
            if (stray_end(w.back())) {
                const std::string rest = w.substr(0, w.size() - 1);
                const std::size_t before_emit = out.size();
                if (parse_call(rest)) emit(rest, Reading::Stripped, i, i + 1, role_of(rest, i, i + 1));
                if (out.size() > before_emit) {
                    out.back().qso_frame = frame_of(rest, i, i + 1);
                    mark(out.back(), cq_of(rest, i, i + 1));
                }
            }
        }
        // Whether the characters of words [first, last), continued through the words after them, repeat with a period shorter than
        // their own length over at least two periods and all of them (ReadOptions::joined_periodic).
        const auto periodic_text = [&](const std::string& joined, std::size_t last) {
            std::string t = joined;
            for (std::size_t j = last; j < words.size() && t.size() < 3 * joined.size() && !is_prosign(words[j].text); ++j) t += words[j].text;
            for (std::size_t p = 1; p < joined.size(); ++p) {
                std::size_t k = p;
                while (k < t.size() && t[k] == t[k - p]) ++k;
                if (k >= std::max(joined.size(), 2 * p)) return true;
            }
            return false;
        };
        // Short words that make a call together.
        if (w.size() <= 4 && !is_cw_word(w)) {
            std::string concat = w;
            // The fragment a joined reading covers: the first word as a call by itself, as the whole reading above took it. A
            // shorter joined reading from this word (K 4VR T: K4VR for K4VRT) is covered by none: as one, it lost window-confirmed
            // calls (HB9T, KZ8R, K8BZ, HC5A, W6SX) on the replays of call-arb-1. (With join_longest, below, such a shorter join is
            // not read at all, unless the longer adds only K and R words.)
            const auto first = direct && !lone_keyword ? parse_call(w) : std::nullopt;
            const std::string fragment = first ? first->base : std::string();
            // The concatenations that parse: the joined text and its last word.
            std::vector<std::pair<std::string, std::size_t>> parses;
            for (std::size_t j = i + 1; j < words.size() && j <= i + 5; ++j) {
                const std::string& next = words[j].text;
                if (is_prosign(next) || next.size() > 4) break;
                if ((is_keyword(next) && next != "K" && next != "R") || is_cw_word(next)) break;
                concat += next;
                if (concat.size() > 9) break;
                if (!parse_call(concat)) continue;
                if (options.joined_periodic != 0 && periodic_text(concat, j + 1)) continue;
                parses.emplace_back(concat, j);
            }
            // Whether words (j, k] are only K and R: a sign-off or a roger after a call, no letters of it.
            const auto only_sign_offs = [&](std::size_t j, std::size_t k) {
                for (std::size_t m = j + 1; m <= k; ++m)
                    if (words[m].text != "K" && words[m].text != "R") return false;
                return true;
            };
            for (std::size_t q = 0; q < parses.size(); ++q) {
                const std::string& joined = parses[q].first;
                const std::size_t j = parses[q].second;
                // Only the longest (ReadOptions::join_longest): a longer parse that adds any word but K and R takes it, a stray E,
                // T or I too (K Z9 V EE: KZ9VEE only), unlike the extension rule's adds_tail, which exempts those strays (A.12,
                // limitations: exempting them here measured no clear gain).
                bool longer = false;
                for (std::size_t m = q + 1; m < parses.size() && options.join_longest != 0 && !longer; ++m)
                    longer = !only_sign_offs(j, parses[m].second);
                if (longer) continue;
                if (j < options.join_reread_from) continue;  // read before, with this word
                const std::size_t before_emit = out.size();
                emit(joined, Reading::Joined, i, j + 1, role_of(joined, i, j + 1));
                if (out.size() > before_emit) {
                    out.back().qso_frame = frame_of(joined, i, j + 1);
                    mark(out.back(), cq_of(joined, i, j + 1));
                }
                // Sign-offs and rogers after a call (W4PM K, N4A K K, W4PM R R) are no letters of it: no cover.
                bool sign_off = true;
                for (std::size_t k = i + 1; k <= j && sign_off; ++k) sign_off = words[k].text == "K" || words[k].text == "R";
                if (out.size() > before_emit && !fragment.empty() && !sign_off && out.back().base != fragment) out.back().covers = fragment;
            }
        }
    }
    return out;
}

// ---- A known-call list

void KnownCalls::add(std::string_view call) {
    std::string upper(call);
    for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (const auto p = parse_form(upper)) calls_.insert(p->base);
    else if (!upper.empty()) calls_.insert(upper);
}

KnownCalls KnownCalls::read(std::istream& in) {
    KnownCalls out;
    std::string line;
    std::size_t calls = 0;  // lines whose first word has a call's form
    while (std::getline(in, line)) {
        if (line.find('\0') != std::string::npos)
            throw std::runtime_error("the known-call list is not text (it holds NUL bytes); CW Skimmer's MASTER.DTA is binary: give a list of one call a line, such as MASTER.SCP");
        std::istringstream words(line);
        std::string first;
        if (!(words >> first)) continue;
        // A comment, or a directive to the logging programs (MASTER.SCP's first line, "!!Order,1,1"): not a call.
        if (first[0] == '#' || first[0] == ';' || first.starts_with("!!")) continue;
        std::string upper = first;
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (parse_form(upper)) ++calls;
        out.add(first);
    }
    if (calls == 0) throw std::runtime_error("the known-call list holds no call (no line starts with a call's form): give a list of one call a line, such as MASTER.SCP");
    return out;
}

KnownCalls KnownCalls::read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);  // binary: a Ctrl-Z in a binary file must not end it early under Windows' text mode
    if (!in) throw std::runtime_error("cannot read the known-call list: " + path);
    try {
        return read(in);
    } catch (const std::runtime_error& e) {
        throw std::runtime_error(std::string(e.what()) + ": " + path);
    }
}

// ---- The stage

CallSearch::CallSearch(CallSearchConfig config, std::shared_ptr<const KnownCalls> known) : config_(config), known_(std::move(known)) {}

void CallSearch::set_known(std::shared_ptr<const KnownCalls> known) {
    known_ = std::move(known);
    for (auto& [base, c] : candidates_) {
        c.known = known_ && known_->contains(c.base);
        if (c.reported) update_row(c);
    }
}

void CallSearch::apply(const TrackEvent& event) {
    if (event.kind == TrackEvent::Kind::Born) {
        TrackText t;
        t.freq_hz = event.track.freq_hz;
        t.id = event.track.id;
        tracks_[event.track.id] = std::move(t);
        return;
    }
    const auto it = tracks_.find(event.track.id);
    if (it == tracks_.end()) return;
    read_track(it->second, true);
    if (config_.unproven_takes_back != 0.0 && !event.proven) take_back(it->second);
    tracks_.erase(it);
}

void CallSearch::take_back(const TrackText& t) {
    for (const std::string& base : t.bases) {
        const auto it = candidates_.find(base);
        if (it == candidates_.end()) continue;
        Candidate& c = it->second;
        const std::size_t before = c.recent.size();
        std::erase_if(c.recent, [&](const Occurrence& o) { return o.track == t.id && !o.shared; });
        const std::size_t gone = before - c.recent.size();
        if (gone == 0) continue;
        c.count -= static_cast<std::uint32_t>(std::min<std::size_t>(gone, c.count));
        if (c.reported && !stands(c, std::min(now_s_, c.last_s))) withdraw(c);
    }
    recheck_fragments(now_s_);
}

void CallSearch::apply(const DecodedTextEvent& event) {
    const auto it = tracks_.find(event.track_id);
    if (it == tracks_.end()) return;
    TrackText& t = it->second;
    t.freq_hz = event.freq_hz;
    t.symbols.insert(t.symbols.end(), event.chars.begin(), event.chars.end());
    for (const TextCorrection& k : event.corrections) {
        // What lies before what is kept cannot change here: what has been read stays read.
        std::size_t skip = 0;
        std::size_t from = k.from_index;
        if (from < t.base) {
            skip = t.base - from;
            from = t.base;
        }
        const std::size_t at = std::min(from - t.base, t.symbols.size());
        if (config_.reread_corrected != 0.0) {
            // The first symbol that differs, in the whole list's index: an unchanged tail of a correction is not news.
            std::size_t same = 0;
            while (at + same < t.symbols.size() && skip + same < k.chars.size() && t.symbols[at + same].text == k.chars[skip + same].text) ++same;
            const bool changed = at + same < t.symbols.size() || skip + same < k.chars.size();
            if (changed) t.rewind_to = std::min(t.rewind_to, t.base + at + same);
        }
        t.symbols.resize(at);
        for (std::size_t i = skip; i < k.chars.size(); ++i) t.symbols.push_back(k.chars[i]);
    }
}

void CallSearch::advance(double now_s) {
    now_s_ = now_s;
    // Read once a second of stream, on whole seconds, so that what is read does not depend on how often the clock is given (a replay, the app).
    const double second = std::floor(now_s_);
    if (second <= last_read_s_) return;
    last_read_s_ = second;
    for (auto& [id, track] : tracks_) read_track(track, false);
    if (now_s_ - last_prune_s_ >= 30.0) {
        last_prune_s_ = now_s_;
        prune(now_s_);
    }
}

void CallSearch::finish() {
    for (auto& [id, track] : tracks_) read_track(track, true);
}

void CallSearch::read_track(TrackText& t, bool all) {
    if (t.symbols.empty()) return;
    // A stretch of a neighbor's symbols (heard_from) is skipped where the neighbor's own track holds every symbol of it, the same text at
    // the same times: it is read there. A stretch the neighbor's track holds otherwise is read here, whole.
    std::vector<char> skip(t.symbols.size(), 0);
    if (config_.skip_neighbors_text != 0.0) {
        const auto heard = [&](std::size_t i) { return t.symbols[i].heard_from != 0 && t.symbols[i].text != " "; };
        const auto held = [&](const DecodedSymbol& s) {
            const auto source = tracks_.find(s.heard_from);
            if (source == tracks_.end()) return false;
            const std::vector<DecodedSymbol>& theirs = source->second.symbols;
            for (std::size_t j = theirs.size(); j-- > 0;) {
                const DecodedSymbol& o = theirs[j];
                if (o.text == " ") continue;
                if (o.end_s < s.start_s - config_.neighbor_twin_s) break;  // a track's symbols come in the order of their times
                if (o.text == s.text && std::abs(o.start_s - s.start_s) <= config_.neighbor_twin_s &&
                    std::abs(o.end_s - s.end_s) <= config_.neighbor_twin_s)
                    return true;
            }
            return false;
        };
        for (std::size_t i = 0; i < t.symbols.size();) {
            if (!heard(i)) {
                ++i;
                continue;
            }
            std::size_t j = i;
            bool whole = true;
            for (; j < t.symbols.size() && heard(j); ++j) whole = whole && held(t.symbols[j]);
            // Never part of a word: a stretch is skipped only when it is whole words, a word's end (word space, prosign, punctuation or
            // the text's end) on either side; a word only partly heard from a neighbor is read whole, as the track's own (review 18: on
            // KC2LRC-2 W7QDM's "TEST W7QDM" lost its TES to a track 27 Hz away, and the call its role of sender).
            const auto word_char = [&](std::size_t k) {
                const std::string& x = t.symbols[k].text;
                return x.size() == 1 && (is_letter(x[0]) || is_digit(x[0]) || x[0] == '/');
            };
            const bool whole_words = (i == 0 || !word_char(i - 1)) && (j == t.symbols.size() || !word_char(j));
            for (std::size_t k = i; k < j; ++k) skip[k] = whole && whole_words ? 1 : 0;
            i = j;
        }
    }
    const std::vector<Word> words = words_of(t.symbols, std::span<const char>(skip));
    if (words.empty()) return;
    if (t.rewind_to < t.read_to) {
        // Back to the start of the word the change falls in. What stays the same there is one occurrence with what was read before (CallSearch::add).
        std::size_t i = 0;
        while (i < words.size() && t.base + words[i].last <= t.rewind_to) ++i;
        t.read_to = i < words.size() ? t.base + words[i].first : t.rewind_to;
    }
    t.rewind_to = static_cast<std::size_t>(-1);
    const std::size_t read_at = t.read_to > t.base ? t.read_to - t.base : 0;
    // The first word not yet read, and the words that have settled: over before now - settle_s, or a track that has ended.
    const double settled = last_read_s_ - config_.settle_s;
    std::size_t from = 0;
    while (from < words.size() && words[from].first < read_at) ++from;
    std::size_t to = from;
    while (to < words.size() && (all || words[to].end_s <= settled)) ++to;
    if (to == from) return;
    const std::span<const DecodedSymbol> timed_by =
        config_.glued_pieces_timed != 0.0 ? std::span<const DecodedSymbol>(t.symbols) : std::span<const DecodedSymbol>();
    ReadOptions options;
    options.segment_joined = static_cast<int>(config_.segment_joined);
    options.segment_min_chars = static_cast<std::size_t>(std::max(0.0, config_.segment_min_chars));
    options.segment_alternatives = static_cast<int>(config_.segment_alternatives);
    options.costs = config_.segmentation;
    options.joined_periodic = static_cast<int>(config_.joined_periodic);
    options.x_as_tu = static_cast<int>(config_.x_as_tu);
    options.cq_event = static_cast<int>(config_.cq_event_signed);
    options.frame_near_keyword = static_cast<int>(config_.frame_near_keyword);
    options.frame_gap = static_cast<int>(config_.frame_gap);
    options.frame_fragment = static_cast<int>(config_.frame_fragment);
    options.frame_pair = static_cast<int>(config_.frame_pair);
    options.frame_exchange = static_cast<int>(config_.frame_exchange);
    options.frame_sign_off = static_cast<int>(config_.frame_sign_off);
    options.frame_buffer_chars = static_cast<std::size_t>(std::max(0.0, config_.frame_buffer_chars));
    options.cq_garbled = static_cast<int>(config_.cq_garbled);
    options.cq_exchange_rule = static_cast<int>(config_.cq_exchange_rule);
    options.cq_max_gap_spaces = std::max(0.0, config_.cq_max_gap_spaces);
    options.cq_after_call = static_cast<int>(config_.cq_after_call);
    options.cq_lookback_chars = static_cast<std::size_t>(std::max(0.0, config_.cq_lookback_chars));
    options.cq_lookback_after = static_cast<int>(config_.cq_lookback_after);
    options.cq_lookback_repeats = static_cast<int>(std::max(0.0, config_.cq_lookback_repeats));
    options.cq_lookback_gap_spaces = std::max(0.0, config_.cq_lookback_gap_spaces);
    options.join_longest = static_cast<int>(config_.join_longest);
    options.pair_copies = config_.pair_copies == 0.0 ? 0 : (config_.extension_tiny_tail != 0.0 ? 2 : 1);
    options.pair_max_gap_spaces = std::max(0.0, config_.pair_max_gap_spaces);
    // The joins of the five words before, which may reach into the words now read (CallSearchConfig::join_reread): a join takes at
    // most five words after its first.
    std::size_t read_from = from;
    if (config_.join_reread != 0.0) {
        read_from = from >= 5 ? from - 5 : 0;
        options.join_reread_from = from;
    }
    for (CallReading& r : read_calls(words, read_from, to, timed_by, options)) {
        const std::size_t a = words[r.first_word].first, b = words[r.last_word - 1].last;
        // The least margin; an unknown one (-1) wins the minimum, so that a reading is sure only if every symbol says so.
        double least = std::numeric_limits<double>::infinity();
        for (std::size_t i = a; i < b; ++i) least = std::min(least, margin_of(t.symbols[i].probability));
        r.margin_nats = std::isfinite(least) ? least : CallReading::kUnknownMargin;
        add(r, t);
    }
    if (config_.merged_split != 0.0) {
        options.join_reread_from = 0;
        read_merged(t, words, from, to, skip, options);
    }
    if (config_.prosign_split != 0.0) {
        options.join_reread_from = 0;
        read_prosigns(t, words, from, to, skip, options);
    }
    t.read_to = t.base + words[to - 1].last;
    // Keep the context, eight words back (heuristic: a call's frame is at most a few words), and what a correction may yet change.
    std::size_t keep_word = to >= 8 ? to - 8 : 0;
    if (config_.reread_corrected != 0.0) {
        while (keep_word > 0 && words[keep_word - 1].end_s >= now_s_ - config_.history_s) --keep_word;
    }
    const std::size_t drop = words[keep_word].first;
    if (drop > 0) {
        t.symbols.erase(t.symbols.begin(), t.symbols.begin() + static_cast<std::ptrdiff_t>(drop));
        t.base += drop;
    }
}

void CallSearch::read_merged(TrackText& t, const std::vector<Word>& words, std::size_t from, std::size_t to, const std::vector<char>& skip,
                             const ReadOptions& options) {
    // The symbols just read, a `$` beside them included: the words' own and the one after the last (a `$` ends a word).
    const std::size_t lo = words[from].first > 0 ? words[from].first - 1 : 0;
    const std::size_t hi = std::min(t.symbols.size(), words[to - 1].last + 1);
    bool any = false;
    for (std::size_t k = lo; k < hi && !any; ++k) any = t.symbols[k].text == "$";
    if (!any) return;
    // The two splits of ...-..- into two letters, each with its letters' lengths in dits (a dot 1, a dash 3, 1 inside a letter) and
    // the letter space lost between them (1 dit): V U 9 + 1 + 7 and S X 5 + 1 + 11, 17 dits in all.
    struct Split {
        const char* first;
        const char* second;
        double first_dits;
    };
    const Split splits[] = {{"V", "U", 9.0}, {"S", "X", 5.0}};
    const int count = config_.merged_split >= 2.0 ? 2 : 1;
    for (int n = 0; n < count; ++n) {
        const Split& sp = splits[n];
        std::vector<DecodedSymbol> alt;
        std::vector<char> alt_skip;
        std::vector<std::size_t> orig;     // per symbol of alt: its index in t.symbols
        std::vector<char> inserted;        // per symbol of alt: a letter of a split `$`
        alt.reserve(t.symbols.size() + 4);
        for (std::size_t k = 0; k < t.symbols.size(); ++k) {
            const DecodedSymbol& s = t.symbols[k];
            const char sk = k < skip.size() ? skip[k] : 0;
            if (s.text != "$") {
                alt.push_back(s);
                alt_skip.push_back(sk);
                orig.push_back(k);
                inserted.push_back(0);
                continue;
            }
            const double d = s.end_s - s.start_s;
            DecodedSymbol a = s, b = s;
            a.text = sp.first;
            b.text = sp.second;
            a.end_s = s.start_s + d * sp.first_dits / 17.0;
            b.start_s = s.start_s + d * (sp.first_dits + 1.0) / 17.0;
            for (const DecodedSymbol& x : {a, b}) {
                alt.push_back(x);
                alt_skip.push_back(sk);
                orig.push_back(k);
                inserted.push_back(1);
            }
        }
        const std::vector<Word> alt_words = words_of(alt, std::span<const char>(alt_skip));
        const std::span<const DecodedSymbol> timed_by =
            config_.glued_pieces_timed != 0.0 ? std::span<const DecodedSymbol>(alt) : std::span<const DecodedSymbol>();
        for (std::size_t wi = 0; wi < alt_words.size(); ++wi) {
            const Word& w = alt_words[wi];
            const std::size_t o = orig[w.first];
            if (o < lo || o >= hi) continue;
            if (std::none_of(inserted.begin() + static_cast<std::ptrdiff_t>(w.first), inserted.begin() + static_cast<std::ptrdiff_t>(w.last),
                             [](char c) { return c != 0; }))
                continue;
            for (CallReading& r : read_calls(alt_words, wi, wi + 1, timed_by, options)) {
                // Only readings that hold a split letter: the others are the word's readings without the `$`, read already.
                const std::size_t a = alt_words[r.first_word].first, b = alt_words[r.last_word - 1].last;
                bool split = false;
                for (std::size_t i = a; i < b && !split; ++i)
                    split = inserted[i] != 0 && alt[i].start_s >= r.start_s - 1e-9 && alt[i].end_s <= r.end_s + 1e-9;
                if (!split) continue;
                r.reading = Reading::Stripped;
                double least = std::numeric_limits<double>::infinity();
                for (std::size_t i = a; i < b; ++i) least = std::min(least, margin_of(alt[i].probability));
                r.margin_nats = std::isfinite(least) ? least : CallReading::kUnknownMargin;
                add(r, t);
            }
        }
    }
}

void CallSearch::read_prosigns(TrackText& t, const std::vector<Word>& words, std::size_t from, std::size_t to, const std::vector<char>& skip,
                               const ReadOptions& options) {
    // A prosign's two letters, each with its letters' lengths in dits (a dot 1, a dash 3, 1 inside a letter) and the letter space lost
    // between them (1 dit): <AA> A A 5 + 1 + 5, <AR> A R 5 + 1 + 7, and so on (morse.cpp's codes).
    struct Split {
        const char* sign;
        const char* first;
        const char* second;
        double first_dits;
        double total_dits;
    };
    static constexpr Split kSplits[] = {{"<AA>", "A", "A", 5, 11}, {"<AR>", "A", "R", 5, 13}, {"<AS>", "A", "S", 5, 11},
                                        {"<BT>", "B", "T", 9, 13},  {"<CL>", "C", "L", 11, 21}, {"<KA>", "K", "A", 9, 15},
                                        {"<KN>", "K", "N", 9, 15},  {"<SK>", "S", "K", 5, 15},  {"<SN>", "S", "N", 5, 11}};
    const std::span<const DecodedSymbol> none;
    for (std::size_t w = from; w < to && w + 1 < words.size(); ++w) {
        // A word of letters with a prosign right after it, no word space between (F6H<AA>).
        const Word& sign = words[w + 1];
        if (sign.first != words[w].last || sign.last != sign.first + 1) continue;
        const std::size_t k = sign.first;
        const Split* sp = nullptr;
        for (const Split& x : kSplits)
            if (t.symbols[k].text == x.sign) sp = &x;
        if (!sp) continue;
        const DecodedSymbol& s = t.symbols[k];
        std::vector<DecodedSymbol> alt(t.symbols.begin(), t.symbols.begin() + static_cast<std::ptrdiff_t>(k));
        std::vector<char> alt_skip(skip.begin(), skip.begin() + static_cast<std::ptrdiff_t>(std::min(k, skip.size())));
        alt_skip.resize(alt.size(), 0);
        const double d = s.end_s - s.start_s;
        DecodedSymbol a = s, b = s;
        a.text = sp->first;
        b.text = sp->second;
        a.end_s = s.start_s + d * sp->first_dits / sp->total_dits;
        b.start_s = s.start_s + d * (sp->first_dits + 1.0) / sp->total_dits;
        const char sk = k < skip.size() ? skip[k] : 0;
        for (const DecodedSymbol& x : {a, b}) {
            alt.push_back(x);
            alt_skip.push_back(sk);
        }
        for (std::size_t i = k + 1; i < t.symbols.size(); ++i) {
            alt.push_back(t.symbols[i]);
            alt_skip.push_back(i < skip.size() ? skip[i] : 0);
        }
        const std::vector<Word> alt_words = words_of(alt, std::span<const char>(alt_skip));
        std::size_t wi = 0;
        while (wi < alt_words.size() && alt_words[wi].last <= k) ++wi;
        if (wi == alt_words.size() || alt_words[wi].first > k) continue;
        const std::span<const DecodedSymbol> timed_by = config_.glued_pieces_timed != 0.0 ? std::span<const DecodedSymbol>(alt) : none;
        for (CallReading& r : read_calls(alt_words, wi, wi + 1, timed_by, options)) {
            // That word's own readings that hold a split letter: the others are read already, and a join reaches other words.
            if (r.first_word != wi || r.last_word != wi + 1) continue;
            bool split = false;
            for (std::size_t i = k; i < k + 2 && !split; ++i) split = alt[i].start_s >= r.start_s - 1e-9 && alt[i].end_s <= r.end_s + 1e-9;
            if (!split) continue;
            r.reading = Reading::Stripped;
            double least = std::numeric_limits<double>::infinity();
            for (std::size_t i = alt_words[wi].first; i < alt_words[wi].last; ++i) least = std::min(least, margin_of(alt[i].probability));
            r.margin_nats = std::isfinite(least) ? least : CallReading::kUnknownMargin;
            add(r, t);
        }
    }
}

void CallSearch::add(const CallReading& reading, TrackText& track) {
    const double freq_hz = track.freq_hz;
    // Around a slash with a call on both sides, the list decides when it holds exactly one of them (N4A/K4SV, K1A/W1AW).
    CallReading r = reading;
    if (!r.other_base.empty() && known_ && known_->contains(r.other_base) && !known_->contains(r.base)) {
        if (const auto other = parse_call(r.other_base)) {
            r.other_base = r.base;
            r.base = other->base;
            r.special = other->special;
            r.unusual = other->unusual;
            r.prefix_digit = other->prefix_digit;
            r.cw_word = other->cw_word;
        }
    }
    if (reading_log_) reading_log_(r, freq_hz);
    // A form set to be reported from a list only (CallSearchConfig::unusual_form and the like at 1) is not held unlisted.
    const bool listed = known_ && known_->contains(r.base);
    if (listed_only(r.base, r.special, r.unusual, r.prefix_digit, r.cw_word) && !listed) return;
    // A form with its own bar, unlisted, from whole and glued words only (CallSearchConfig::form_whole_words).
    const bool own_bar = (r.special && config_.special_form == 2.0) || (r.unusual && config_.unusual_form == 2.0) ||
                         (r.prefix_digit && config_.prefix_digit_form == 2.0) || (r.cw_word && config_.cw_word_form == 2.0);
    if (own_bar && !listed && config_.form_whole_words != 0.0 && r.reading != Reading::Whole && r.reading != Reading::Glued) return;
    if (only_tiny_pieces(r.base) && !(config_.tiny_points > 0.0)) return;
    auto [it, fresh] = candidates_.try_emplace(r.base);
    Candidate& c = it->second;
    if (fresh) {
        index_add(r.base);
        c.base = r.base;
        c.made = ++made_;
        if (config_.element_ratio > 0.0) c.elements = element_string(r.base);
        c.known = known_ && known_->contains(r.base);
        c.first_s = r.start_s;
    }
    c.special = c.special || r.special;
    c.unusual = c.unusual || r.unusual;
    c.prefix_digit = c.prefix_digit || r.prefix_digit;
    c.cw_word = c.cw_word || r.cw_word;
    c.first_s = std::min(c.first_s, r.start_s);  // a correction can read something earlier than what came first
    const bool word = r.reading == Reading::Whole || r.reading == Reading::Glued;
    const double points = word ? 1.0 : (r.reading == Reading::Joined ? config_.joined_points : config_.stripped_points);
    // A paired copy's reading counts as a word for the tiny tail's rule (CallSearchConfig::pair_copies), at its stripped points.
    const bool in_word = word || r.paired;
    // A keyword beside it, or the call sent twice: either way the word is used as a call.
    const bool framed = r.role != Role::Unknown || (r.doubled && config_.doubled_is_framed != 0.0);
    // Its place: where it last signed, else where it was last read bare, else where another named it, and among those a whole word before
    // a stripped or joined one. A second track's copy of one transmission can better what the first track's copy said.
    const int rank = 2 * (r.role == Role::Sender ? 2 : (r.role == Role::Unknown ? 1 : 0)) + (points >= 1.0 ? 1 : 0);
    if (rank >= c.freq_rank) {
        c.freq_rank = rank;
        c.freq_hz = freq_hz;
    }
    c.heard = c.heard || r.role != Role::Named;
    c.framed = c.framed || r.role == Role::Sender;
    // The CQ is another's when another reported call has called CQ at this place just before (CallSearchConfig::cq_owner_hz).
    const bool cq = r.cq && !(config_.cq_owner_hz > 0.0 && cq_owned_by_other(c, freq_hz, r.start_s));
    // With cq_place_points or cq_place_repeats, the row's flag waits for the call's repeats at the place (note_cq, once the occurrence is in).
    const bool place_cq = config_.cq_place_points > 0.0 || config_.cq_place_repeats > 0.0;
    if (!place_cq) c.cq = c.cq || cq;
    c.de = c.de || r.de;
    const double margin = word ? r.margin_nats : 0.0;
    // A reading made by stripping a stray off the front gets no listed weight in the arbitration (CallSearchConfig::flat_stripped).
    const bool flat = !r.stripped_front.empty() &&
                      (config_.flat_stripped >= 2.0 || (config_.flat_stripped >= 1.0 && r.stripped_front.find('X') != std::string::npos));
    // One transmission, one occurrence: another track's or another reading's copy of the same moment at this place only betters it.
    for (Occurrence& o : c.recent) {
        if (r.start_s < o.end_s && o.start_s < r.end_s && std::abs(o.freq_hz - freq_hz) <= config_.same_place_hz) {
            if (points > o.points) {
                o.points = points;
                o.flat = flat;
            } else if (points == o.points && !flat) {
                o.flat = false;
            }
            if (framed) o.framed = true;
            if (r.role != Role::Named) o.own = true;
            if (r.role == Role::Sender) o.sender = true;
            if (r.qso_frame) o.qso = true;
            if (r.loose_frame != 0) o.loose = true;
            if (o.track != track.id) o.shared = true;
            if (r.role != Role::Unknown && o.role == Role::Unknown) o.role = r.role;
            o.margin = std::max(o.margin, margin);
            if (o.covers.empty() && !r.covers.empty()) o.covers = r.covers;
            o.cq = o.cq || cq;
            o.de = o.de || r.de;
            o.cq_read = o.cq_read || r.cq;
            o.word = o.word || in_word;
            c.covers = c.covers || !r.covers.empty();
            if (place_cq) note_cq(c, r.end_s);
            const bool was_reported = c.reported;
            evaluate(c, freq_hz, r.end_s, &o);
            after_reading(c, was_reported ? &o : nullptr, r.end_s);
            return;
        }
    }
    Occurrence o;
    o.start_s = r.start_s;
    o.end_s = r.end_s;
    o.freq_hz = freq_hz;
    o.points = points;
    o.role = r.role;
    o.framed = framed;
    o.own = r.role != Role::Named;
    o.sender = r.role == Role::Sender;
    o.qso = r.qso_frame;
    o.loose = r.loose_frame != 0;
    o.margin = margin;
    o.flat = flat;
    o.covers = r.covers;
    o.cq = cq;
    o.de = r.de;
    o.cq_read = r.cq;
    o.word = in_word;
    o.track = track.id;
    if (std::find(track.bases.begin(), track.bases.end(), c.base) == track.bases.end()) track.bases.push_back(c.base);
    c.covers = c.covers || !r.covers.empty();
    c.recent.push_back(o);
    while (!c.recent.empty() && r.end_s - c.recent.front().end_s > config_.window_s) c.recent.pop_front();
    if (config_.element_ratio > 0.0 || config_.head_ratio > 0.0) carrier_add(c, freq_hz);
    ++c.count;
    ++c.forms[r.full];
    c.last_s = std::max(c.last_s, r.end_s);
    if (place_cq) note_cq(c, r.end_s);
    const bool was_reported = c.reported;
    evaluate(c, freq_hz, r.end_s, &c.recent.back());
    after_reading(c, was_reported ? &c.recent.back() : nullptr, r.end_s);
}

void CallSearch::after_reading(const Candidate& c, const Occurrence* touched, double now_s) {
    // A reported call's reading may now contain a reported fragment's: only the occurrence it touched, or all of a call reported just
    // now (CallSearchConfig::truncation_evidence); then the fragments of calls withdrawn meanwhile are judged again.
    if (c.reported) withdraw_fragments(c, touched, now_s);
    recheck_fragments(now_s);
}

void CallSearch::count(Support& s, const Occurrence& o, const std::vector<const Candidate*>& by) const {
    s.points += o.points;
    if (o.flat) s.flat += o.points;
    s.first_s = std::min(s.first_s, o.start_s);
    s.cq = s.cq || o.cq;
    s.de = s.de || o.de;
    s.framed = s.framed || o.framed;
    s.loose = s.loose || o.loose;
    s.sender = s.sender || o.sender;
    s.named = s.named || (o.role == Role::Named && o.points >= 1.0);
    s.sure = s.sure || (config_.known_margin_nats > 0.0 && o.points >= 1.0 && o.margin >= config_.known_margin_nats);
    if (by.empty() || !contained(o, by)) {
        s.truncation_points += o.points;
        s.clean_sender = s.clean_sender || o.sender;
    } else {
        s.truncation_points += config_.contained_weight * o.points;
    }
}

double CallSearch::frame_overs(std::vector<const Occurrence*> occurrences) const {
    std::erase_if(occurrences, [](const Occurrence* o) { return !o->qso; });
    std::sort(occurrences.begin(), occurrences.end(), [](const Occurrence* a, const Occurrence* b) {
        return a->start_s < b->start_s || (a->start_s == b->start_s && a->end_s < b->end_s);
    });
    double overs = 0.0, last_end = -std::numeric_limits<double>::infinity();
    for (const Occurrence* o : occurrences) {
        if (o->start_s - last_end > config_.over_gap_s) overs += 1.0;
        last_end = std::max(last_end, o->end_s);
    }
    return overs;
}

CallSearch::Support CallSearch::support(const Candidate& c, double freq_hz, double now_s, double within_hz, bool forms) const {
    Support s;
    const std::vector<const Candidate*> by = forms ? containers(c) : std::vector<const Candidate*>();
    std::vector<const Occurrence*> counted;
    for (const Occurrence& o : c.recent) {
        if (std::abs(o.freq_hz - freq_hz) > within_hz || std::abs(now_s - o.end_s) > config_.window_s) continue;
        count(s, o, by);
        counted.push_back(&o);
    }
    if (forms) s.frame_overs = frame_overs(counted);
    return s;
}

std::vector<const CallSearch::Candidate*> CallSearch::containers(const Candidate& c) const {
    std::vector<const Candidate*> out;
    if (c.known || config_.truncation_evidence == 0.0) return out;
    if (c.reported && c.reported_signed) return out;  // reported on a signed reading: containment no longer weighs it
    // The 1x1 and the prefix-digit form: any reported call containing it; with truncation_all, any other: one starting or ending with it.
    const bool form = is_short_call(c.base) || (c.prefix_digit && config_.prefix_digit_form == 2.0);
    if (!form && config_.truncation_all == 0.0) return out;
    for (const CallRow& row : rows_) {
        if (row.base.size() <= c.base.size()) continue;
        if (form ? row.base.find(c.base) == std::string::npos : !(row.base.starts_with(c.base) || row.base.ends_with(c.base))) continue;
        const auto it = candidates_.find(row.base);
        if (it != candidates_.end()) out.push_back(&it->second);
    }
    return out;
}

bool CallSearch::contained(const Occurrence& o, const std::vector<const Candidate*>& by) const {
    for (const Candidate* longer : by) {
        for (const Occurrence& x : longer->recent) {
            // The longer call's own occurrence, not its name sent by another: a runner names each caller on his own carrier.
            if (x.own && std::abs(x.freq_hz - o.freq_hz) <= config_.truncation_hz && x.start_s - config_.truncation_s < o.end_s &&
                o.start_s < x.end_s + config_.truncation_s)
                return true;
        }
    }
    return false;
}

void CallSearch::withdraw_fragments(const Candidate& longer, const Occurrence* touched, double now_s) {
    if (config_.truncation_evidence == 0.0 || config_.pool_places == 0.0) return;
    std::vector<const Candidate*> by{&longer};
    for (std::size_t n = 3; n < longer.base.size(); ++n) {
        for (std::size_t a = 0; a + n <= longer.base.size(); ++a) {
            const auto it = candidates_.find(longer.base.substr(a, n));
            if (it == candidates_.end()) continue;
            Candidate& f = it->second;
            if (!f.reported || containers(f).empty()) continue;
            // Only a fragment the longer call's occurrence lies beside: an occurrence of the fragment it contains.
            bool near = false;
            for (const Occurrence& o : f.recent) {
                if (touched) {
                    near = touched->own && std::abs(touched->freq_hz - o.freq_hz) <= config_.truncation_hz &&
                           touched->start_s - config_.truncation_s < o.end_s && o.start_s < touched->end_s + config_.truncation_s;
                } else {
                    near = contained(o, by);
                }
                if (near) break;
            }
            if (!near) continue;
            // Withdrawn only when the containment makes it fail: a fragment that fails for other reasons is the arbitration's.
            const double at = std::min(now_s, f.last_s);
            if (!stands(f, at) && stands(f, at, false)) withdraw(f);
        }
    }
}

void CallSearch::recheck_fragments(double now_s) {
    for (int guard = 0; !recheck_.empty() && guard < 1000; ++guard) {
        const std::string base = recheck_.back();
        recheck_.pop_back();
        const auto container = candidates_.find(base);
        if (container == candidates_.end() || container->second.reported) continue;
        const std::vector<const Candidate*> by{&container->second};
        for (std::size_t n = 3; n < base.size(); ++n) {
            for (std::size_t a = 0; a + n <= base.size(); ++a) {
                const auto it = candidates_.find(base.substr(a, n));
                if (it == candidates_.end()) continue;
                Candidate& f = it->second;
                if (f.reported || f.known || f.recent.empty()) continue;
                if (!is_short_call(f.base) && !(f.prefix_digit && config_.prefix_digit_form == 2.0) && config_.truncation_all == 0.0) continue;
                const bool was_contained = std::any_of(f.recent.begin(), f.recent.end(), [&](const Occurrence& o) { return contained(o, by); });
                if (was_contained) evaluate(f, f.freq_hz, now_s);
            }
        }
    }
}

bool CallSearch::listed_only(std::string_view base, bool special, bool unusual, bool prefix_digit, bool cw_word) const {
    return (special && config_.special_form == 1.0) || (unusual && config_.unusual_form == 1.0) ||
           (prefix_digit && config_.prefix_digit_form == 1.0) || (cw_word && config_.cw_word_form == 1.0) ||
           (config_.cut_number_form == 1.0 && is_cut_number_form(base)) || (config_.dit_run_form == 1.0 && is_dit_run(base));
}

bool CallSearch::holds_nothing(const Candidate& c) const {
    if (c.known || c.reported || config_.form_rival_reported == 0.0) return false;
    return (c.unusual && config_.unusual_form == 2.0) || (c.prefix_digit && config_.prefix_digit_form == 2.0) ||
           (c.cw_word && config_.cw_word_form == 2.0) || (c.special && config_.special_form == 2.0) ||
           (config_.dit_run_form == 2.0 && is_dit_run(c.base));
}

bool CallSearch::passes(const Candidate& c, const Support& s) const {
    const double points = s.points;
    // An unlisted call of three characters, of a number's shape in cut digits, or of a form with its own bar (four letters after the
    // digit, its only digit the prefix's, a word of CW, a special form) needs at least its bar on the points its form counts, fewer
    // when an occurrence it counts signed, whatever else it passes on; a call of two such forms, both bars (CallSearchConfig::
    // short_points, unusual_form, truncation_evidence and the like). A form set to a list only is never reported unlisted (held from
    // before a list was taken away, set_known).
    if (!c.known) {
        if (listed_only(c.base, c.special, c.unusual, c.prefix_digit, c.cw_word)) return false;
        // Whether the points a form's bar weighs reach it (the signed bar with a counted signed occurrence).
        const auto reaches = [](double counted, bool sender, double bare, double signed_points) {
            return counted >= (sender ? signed_points : bare);
        };
        const bool truncation = config_.truncation_evidence != 0.0, frame = config_.cw_word_evidence != 0.0;
        const double t_points = truncation ? s.truncation_points : points;
        const bool t_sender = truncation ? s.clean_sender : s.sender;
        bool below = false;
        if (is_short_call(c.base) && !reaches(t_points, t_sender, config_.short_points, config_.short_points_signed)) below = true;
        if (c.prefix_digit && config_.prefix_digit_form == 2.0 &&
            !reaches(t_points, t_sender, config_.prefix_digit_points, config_.prefix_digit_points_signed))
            below = true;
        if (is_cut_number_form(c.base) && config_.cut_number_form == 2.0 &&
            !reaches(points, s.sender, config_.cut_number_points, config_.cut_number_points_signed))
            below = true;
        if (c.unusual && config_.unusual_form == 2.0 && !reaches(points, s.sender, config_.unusual_points, config_.unusual_points_signed))
            below = true;
        // A word of CW: its bar on every occurrence, or framed occurrences from enough overs.
        if (c.cw_word && config_.cw_word_form == 2.0 && !reaches(points, s.sender, config_.cw_word_points, config_.cw_word_points_signed) &&
            !(frame && s.frame_overs >= config_.cw_word_frame_overs))
            below = true;
        if (c.special && config_.special_form == 2.0 && !reaches(points, s.sender, config_.special_points, config_.special_points_signed))
            below = true;
        if (config_.dit_run_form == 2.0 && is_dit_run(c.base) && !reaches(points, s.sender, config_.dit_run_points, config_.dit_run_points_signed))
            below = true;
        if (below) return false;
        if (c.cw_word && config_.cw_word_form == 2.0 && config_.keyword_report_signed != 0.0 && !s.sender && is_keyword_report(c.base))
            return false;
    }
    // With truncation_all, an unlisted call's every bar on the points truncation weighs (containers: none, they are its points).
    const double counted = !c.known && config_.truncation_all != 0.0 && config_.truncation_evidence != 0.0 ? s.truncation_points : points;
    if (only_tiny_pieces(c.base)) return counted >= config_.tiny_points;
    if (s.named && counted >= config_.points_named && (c.known || !known_ || config_.named_listed_only == 0.0)) return true;
    if (c.known) return points >= (s.framed || s.sure ? config_.points_known : config_.points_known_bare);
    // Framed, or framed tolerantly of one garbled word (CallSearchConfig::loose_frames): the framed bar, and not the cheap call's.
    if (s.framed || (s.loose && config_.loose_frames != 0.0)) return counted >= config_.points_framed;
    // A cheap call read bare needs more (CallSearchConfig::cheap_bare_nats).
    const bool cheap = config_.cheap_bare_nats > 0.0 && noise_text_nats(c.base) < config_.cheap_bare_nats;
    return counted >= (cheap ? std::max(config_.points_bare, config_.cheap_bare_points) : config_.points_bare);
}

bool CallSearch::stands_elsewhere(const Candidate& c, double freq_hz, double now_s) const {
    for (const Occurrence& a : c.recent) {
        if (std::abs(a.freq_hz - freq_hz) <= config_.variant_hz || now_s - a.end_s > config_.window_s) continue;
        Support alone;
        const std::vector<const Candidate*> by = containers(c);
        std::vector<const Occurrence*> counted;
        for (const Occurrence& o : c.recent) {
            if (std::abs(o.freq_hz - freq_hz) <= config_.variant_hz) continue;
            if (std::abs(o.freq_hz - a.freq_hz) > config_.same_place_hz || now_s - o.end_s > config_.window_s) continue;
            count(alone, o, by);
            counted.push_back(&o);
        }
        alone.frame_overs = frame_overs(counted);
        alone.named = false;  // a word named does not count here (withdraw_own_place)
        alone.flat = 0.0;
        if (passes(c, alone)) return true;
    }
    return false;
}

CallSearch::Support CallSearch::pooled_support(const Candidate& c, double now_s, bool weigh, std::optional<double> place_hz,
                                               const std::vector<char>* held, std::optional<std::pair<double, double>> span) {
    Support s;
    std::vector<const Occurrence*> counted;
    const std::vector<const Candidate*> by = weigh ? containers(c) : std::vector<const Candidate*>();
    std::vector<char> clean;  // per counted occurrence: no reported longer call contains it (truncation_evidence)
    for (std::size_t k = 0; k < c.recent.size(); ++k) {
        const Occurrence& o = c.recent[k];
        if (std::abs(now_s - o.end_s) > config_.window_s) continue;
        if (place_hz && std::abs(o.freq_hz - *place_hz) > config_.same_place_hz) continue;
        if (span && (o.start_s < span->first || o.start_s > span->second)) continue;
        if (held ? (*held)[k] != 0 : held_at(c, o.freq_hz, now_s, nullptr, nullptr)) continue;
        counted.push_back(&o);
    }
    // Pooled over the band, an unlisted call's single readings at a place do not add (CallSearchConfig::pool_min_place): an occurrence
    // counts when the call has pool_min_place transmissions (no overlap in time) among those counted within same_place_hz of it.
    if (config_.pool_min_place >= 2.0 && !c.known && !place_hz) {
        std::vector<const Occurrence*> placed;
        for (const Occurrence* o : counted) {
            double transmissions = 1.0;
            for (const Occurrence* p : counted)
                if (p != o && std::abs(p->freq_hz - o->freq_hz) <= config_.same_place_hz && !(p->start_s < o->end_s && o->start_s < p->end_s))
                    transmissions += 1.0;
            if (transmissions >= config_.pool_min_place) placed.push_back(o);
        }
        counted.swap(placed);
    }
    for (const Occurrence* op : counted) {
        const Occurrence& o = *op;
        s.first_s = std::min(s.first_s, o.start_s);
        s.cq = s.cq || o.cq;
        s.de = s.de || o.de;
        s.framed = s.framed || o.framed;
        s.loose = s.loose || o.loose;
        s.sender = s.sender || o.sender;
        s.named = s.named || (o.role == Role::Named && o.points >= 1.0);
        s.sure = s.sure || (config_.known_margin_nats > 0.0 && o.points >= 1.0 && o.margin >= config_.known_margin_nats);
    }
    // One per transmission: occurrences connected by overlaps in time are one, wherever they lie, at the best of their points. A sweep in
    // order of start, so that the groups do not depend on the order of the tracks. Each form's counted points likewise, a group at the
    // best of its occurrences that the form counts.
    std::sort(counted.begin(), counted.end(), [](const Occurrence* a, const Occurrence* b) {
        return a->start_s < b->start_s || (a->start_s == b->start_s && a->end_s < b->end_s);
    });
    for (const Occurrence* o : counted) clean.push_back(by.empty() || !contained(*o, by) ? 1 : 0);
    // The sum over transmissions of the best of each one's occurrences, each occurrence at weight(k) times its points.
    const auto groups = [&](const auto& weight) {
        double total = 0.0, group_end = -std::numeric_limits<double>::infinity(), group_points = 0.0;
        for (std::size_t k = 0; k < counted.size(); ++k) {
            const Occurrence* o = counted[k];
            const double p = weight(k) * o->points;
            if (o->start_s < group_end) {
                group_points = std::max(group_points, p);
                group_end = std::max(group_end, o->end_s);
            } else {
                total += group_points;
                group_points = p;
                group_end = o->end_s;
            }
        }
        return total + group_points;
    };
    s.points = groups([](std::size_t) { return 1.0; });
    s.truncation_points = groups([&](std::size_t k) { return clean[k] != 0 ? 1.0 : config_.contained_weight; });
    s.frame_overs = frame_overs(counted);
    for (std::size_t k = 0; k < counted.size(); ++k) s.clean_sender = s.clean_sender || (clean[k] != 0 && counted[k]->sender);
    return s;
}

bool CallSearch::pools(const Candidate& c) const {
    if (config_.pool_places == 0.0) return false;
    if (c.known) return true;
    if (config_.dit_run_form == 2.0 && is_dit_run(c.base)) return false;
    return static_cast<double>(c.base.size()) >= config_.pool_min_chars && noise_text_nats(c.base) >= config_.pool_min_nats;
}

bool CallSearch::stands(const Candidate& c, double now_s, bool weigh, Support* out) {
    const bool pooled = pools(c);
    const bool spans = !c.known && config_.repeat_span_s > 0.0;
    if (pooled && !spans) {
        const Support s = pooled_support(c, now_s, weigh);
        if (out) *out = s;
        return passes(c, s);
    }
    // At one place at a time: each place an occurrence within the window gives, the held occurrences found once. With repeat_span_s,
    // each occurrence opens a span of its own, at its place or pooled.
    std::vector<char> held(c.recent.size(), 0);
    std::vector<std::size_t> anchors;
    for (std::size_t k = 0; k < c.recent.size(); ++k) {
        const Occurrence& o = c.recent[k];
        if (std::abs(now_s - o.end_s) > config_.window_s) continue;
        held[k] = held_at(c, o.freq_hz, now_s, nullptr, nullptr) ? 1 : 0;
        if (held[k]) continue;
        // A place once: a track's occurrences share its frequency (within 1 Hz, the same support).
        if (spans || std::none_of(anchors.begin(), anchors.end(), [&](std::size_t a) { return std::abs(c.recent[a].freq_hz - o.freq_hz) < 1.0; }))
            anchors.push_back(k);
    }
    for (const std::size_t a : anchors) {
        const Occurrence& o = c.recent[a];
        const std::optional<double> place = pooled ? std::nullopt : std::optional<double>(o.freq_hz);
        const auto span = spans ? std::optional<std::pair<double, double>>({o.start_s, o.start_s + config_.repeat_span_s}) : std::nullopt;
        const Support s = pooled_support(c, now_s, weigh, place, &held, span);
        if (passes(c, s)) {
            if (out) *out = s;
            return true;
        }
    }
    if (out) *out = Support{};
    return false;
}

bool CallSearch::cq_owned_by_other(const Candidate& c, double freq_hz, double start_s) const {
    // Occurrences read calling CQ (whatever this rule made of their flags), the station's own, within cq_owner_hz of the place and
    // cq_owner_s before the reading's start.
    const auto calls_cq = [&](const Candidate& x) {
        int n = 0;
        for (const Occurrence& o : x.recent) {
            if (o.cq_read && o.own && std::abs(o.freq_hz - freq_hz) <= config_.cq_owner_hz && o.start_s < start_s &&
                o.start_s >= start_s - config_.cq_owner_s)
                ++n;
        }
        return n;
    };
    const int mine = calls_cq(c);
    const auto owns = [&](const Candidate& x) { return &x != &c && x.reported && calls_cq(x) > mine; };
    if (config_.element_ratio > 0.0) {
        // The carrier index (buckets truncation_hz wide) holds every candidate's places.
        const std::int64_t lo = carrier_bucket(freq_hz - config_.cq_owner_hz), hi = carrier_bucket(freq_hz + config_.cq_owner_hz);
        for (std::int64_t k = lo; k <= hi; ++k) {
            const auto it = carrier_index_.find(k);
            if (it == carrier_index_.end()) continue;
            for (const std::string& base : it->second) {
                const auto x = candidates_.find(base);
                if (x != candidates_.end() && owns(x->second)) return true;
            }
        }
        return false;
    }
    return std::any_of(candidates_.begin(), candidates_.end(), [&](const auto& kv) { return owns(kv.second); });
}

bool CallSearch::heard_near(const Candidate& c, double freq_hz, double now_s) const {
    for (const Occurrence& o : c.recent) {
        if (o.own && std::abs(o.freq_hz - freq_hz) <= config_.established_hz && std::abs(now_s - o.end_s) <= config_.window_s) return true;
    }
    return false;
}

bool CallSearch::held_at(const Candidate& c, double freq_hz, double now_s, double* rival_best, std::vector<Candidate*>* beaten) {
    const auto limit_for = [](std::size_t n) { return n >= 4 ? 2 : 1; };
    bool held = false;
    const Support mine_s = support(c, freq_hz, now_s, config_.variant_hz);
    const double mine = mine_s.points;
    for (Candidate* rival : near_candidates(c, freq_hz)) {
        Candidate& other = *rival;
        if (&other == &c || other.recent.empty()) continue;
        // An unlisted call of a form with its own bar, not yet reported, holds nothing back (CallSearchConfig::form_rival_reported);
        // not reported, it is no row for this call to withdraw either.
        if (holds_nothing(other)) continue;
        // A call of one letter after its digit and another with the same prefix and digit: two edits apart count (K1T, K1BX).
        const bool short_pair = config_.short_variant_ratio > 0.0 && (one_letter_suffix(c.base) || one_letter_suffix(other.base)) &&
                                call_area(c.base) == call_area(other.base);
        const int limit = short_pair ? 2 : limit_for(std::min(c.base.size(), other.base.size()));
        const bool prefix = config_.prefix_held != 0.0 && (c.base.starts_with(other.base) || other.base.starts_with(c.base));
        const int distance = edit_distance(c.base, other.base, limit);  // cheap when the lengths differ by more than limit
        // One call's elements a run of the other's (CallSearchConfig::element_ratio): judged by that rule alone when not a variant.
        const bool added = config_.element_added != 0.0;
        const bool elements = config_.element_ratio > 0.0 && (element_run(c.base, other.base, c.elements, other.elements, added) ||
                                                              element_run(other.base, c.base, other.elements, c.elements, added));
        const bool variant = distance <= limit || prefix;
        // The same last digit and suffix with another head (CallSearchConfig::head_ratio): judged by that rule alone when not a variant.
        const bool head = config_.head_ratio > 0.0 && !digit_suffix(c.base).empty() && digit_suffix(c.base) == digit_suffix(other.base);
        if (!variant && !elements && !head) continue;
        // Its occurrences' span must come within variant_s of now, on either side (now is a loser's last reading when a withdrawal is
        // judged). Tested after the distance, which rules out nearly every candidate at less cost than this scan.
        const auto [oldest, newest] = std::minmax_element(other.recent.begin(), other.recent.end(),
                                                          [](const Occurrence& a, const Occurrence& b) { return a.end_s < b.end_s; });
        if (newest->end_s < now_s - config_.variant_s || oldest->end_s > now_s + config_.variant_s) continue;
        const Support theirs_s = support(other, freq_hz, now_s, config_.variant_hz);
        const double theirs = theirs_s.points;
        if (theirs <= 0) continue;  // an established rival heard here has points here too (heard_near)
        const int d = prefix ? 1 : distance;
        // A transmission read as a fragment and as a joined reading that starts with it (CallSearchConfig::joined_covers).
        double mine_vs = mine, theirs_vs = theirs;
        if (config_.joined_covers != 0.0 && (c.covers || other.covers) && (c.base.starts_with(other.base) || other.base.starts_with(c.base))) {
            const bool c_short = other.base.starts_with(c.base);
            const auto [fragment_points, longer_points] = c_short ? covered_points(c, other, freq_hz, now_s) : covered_points(other, c, freq_hz, now_s);
            double& fragment_vs = c_short ? mine_vs : theirs_vs;
            double& longer_vs = c_short ? theirs_vs : mine_vs;
            // 3: for the longer only when it has points of its own, outside the transmissions it covers; else as before.
            const bool own = config_.joined_covers != 3.0 || longer_vs - longer_points >= config_.covers_own_points;
            if (own) fragment_vs -= fragment_points;
            if (config_.joined_covers == 2.0) {
                longer_vs -= longer_points;
                if (fragment_vs <= 0.0 && longer_vs <= 0.0) {
                    mine_vs = mine;
                    theirs_vs = theirs;
                }
            }
        }
        // Two letters' difference only against a much better call.
        const double need = d >= 2 ? (short_pair ? config_.short_variant_ratio : config_.far_variant_ratio) : 1.0;
        // A listed call's points count known_rival_factor times against an unlisted call's, but for its flat ones (flat_stripped).
        const auto listed = [&](double p, double flat) { return config_.known_rival_factor * std::max(0.0, p - flat) + std::min(p, flat); };
        // An established rival (CallSearchConfig::established_ratio): reported, heard here, far better at its best.
        const auto established = [&](const Candidate& a, const Candidate& b) {
            return config_.established_ratio > 0.0 && d == 1 && a.reported && !b.known &&
                   a.best_points >= config_.established_ratio * std::max(b.best_points, 1.0) &&
                   (config_.established_kinds == 0.0 || prefix || morse_near(c.base, other.base)) && heard_near(a, freq_hz, now_s);
        };
        // A longer call extending a shorter one on its carrier (CallSearchConfig::extension_ratio).
        const auto extends = [&](const Candidate& a, const Candidate& b) { return prefix && extension_holds(a, b, freq_hz, now_s); };
        // A call whose elements hold the other's on its carrier (CallSearchConfig::element_ratio).
        // For a pair that is also a variant, at no less than the variant's own need (a short pair's or a far variant's ratio).
        const double cut_ratio = variant ? std::max(need, config_.element_ratio) : config_.element_ratio;
        const auto cuts = [&](const Candidate& a, const Candidate& b) { return elements && element_holds(a, b, freq_hz, now_s, cut_ratio); };
        // A reported call holding another's garbled head on its carrier (CallSearchConfig::head_ratio).
        const auto heads = [&](const Candidate& a, const Candidate& b) { return head && head_holds(a, b, freq_hz, now_s); };
        const auto beats = [&](const Candidate& a, double pa, double fa, const Candidate& b, double pb, double fb) {
            if (variant && established(a, b)) return true;
            if (variant && established(b, a)) return false;
            if (extends(a, b)) return true;
            if (extends(b, a)) return false;
            if (cuts(a, b)) return true;
            if (cuts(b, a)) return false;
            if (heads(a, b)) return true;
            if (heads(b, a)) return false;
            if (!variant) return false;
            if (a.known && !b.known) return listed(pa, fa) >= pb;
            if (b.known && !a.known) return pa >= listed(pb, fb);
            if (pa > need * pb) return true;
            if (pa != pb || d != 1) return false;
            // A tie between a call and one it starts: the longer, its tail read (CallSearchConfig::prefix_tie_longer).
            if (config_.prefix_tie_longer != 0.0 && (adds_tail(a.base, b.base) || adds_tail(b.base, a.base))) return a.base.size() > b.base.size();
            // A tie: the earlier call, unless they begin on one word (within 1 s; heuristic), where the later is what a correction made of it.
            if (std::abs(a.first_s - b.first_s) <= 1.0) return a.made > b.made;
            return a.first_s < b.first_s;
        };
        if (beats(other, theirs_vs, theirs_s.flat, c, mine_vs, mine_s.flat)) {
            held = true;
            if (rival_best) *rival_best = std::max(*rival_best, other.best_points);
            if (!rival_best) return true;  // only the answer is wanted
        } else if (beaten && beats(c, mine_vs, mine_s.flat, other, theirs_vs, theirs_s.flat)) {
            if (other.reported) beaten->push_back(&other);
        }
    }
    return held;
}

bool CallSearch::extension_holds(const Candidate& longer, const Candidate& fragment, double freq_hz, double now_s) const {
    if (config_.extension_ratio <= 0.0 || fragment.known) return false;
    // A tail of E, T or I only read inside one word with the call (CallSearchConfig::extension_tiny_tail): the longer's words alone.
    const bool tiny = config_.extension_tiny_tail != 0.0 && adds_tiny_tail(longer.base, fragment.base);
    if (!tiny && !adds_tail(longer.base, fragment.base)) return false;
    const auto [longer_points, fragment_own] = carrier_points(longer, fragment, freq_hz, now_s, true, tiny);
    // A tiny tail at its own, stricter ratio (CallSearchConfig::extension_tiny_ratio): a stray glued on as often as the call is read
    // clean does not take its place.
    if (longer_points >= config_.covers_own_points &&
        longer_points >= (tiny ? config_.extension_tiny_ratio : config_.extension_ratio) * fragment_own)
        return true;
    // One letter longer: its tails on the carrier together (CallSearchConfig::tail_pool).
    return config_.tail_pool != 0.0 && longer.base.size() == fragment.base.size() + 1 && tails_hold(fragment, freq_hz, now_s);
}

bool CallSearch::tails_hold(const Candidate& fragment, double freq_hz, double now_s) const {
    // The calls the fragment and one letter make, a tail each (adds_tail: not K or R; a tiny one with extension_tiny_tail), read here.
    std::vector<const Candidate*> tails;
    for (char ch = 'A'; ch <= 'Z'; ++ch) {
        const std::string base = fragment.base + ch;
        const bool tiny = config_.extension_tiny_tail != 0.0 && adds_tiny_tail(base, fragment.base);
        if (!tiny && !adds_tail(base, fragment.base)) continue;
        const auto it = candidates_.find(base);
        if (it != candidates_.end()) tails.push_back(&it->second);
    }
    if (tails.size() < 2) return false;  // one tail alone is the extension rule's
    // Their whole and glued occurrences on the carrier in the window, and the fragment's over the band outside their transmissions.
    const auto counted = [&](const Occurrence& l) {
        return std::abs(now_s - l.end_s) <= config_.window_s && std::abs(l.freq_hz - freq_hz) <= config_.truncation_hz && l.word;
    };
    double tail_points = 0.0;
    for (const Candidate* t : tails)
        for (const Occurrence& l : t->recent)
            if (counted(l)) tail_points += l.points;
    if (tail_points < config_.covers_own_points) return false;
    double fragment_own = 0.0;
    for (const Occurrence& f : fragment.recent) {
        if (std::abs(now_s - f.end_s) > config_.window_s) continue;
        bool shared = false;
        for (const Candidate* t : tails) {
            shared = std::any_of(t->recent.begin(), t->recent.end(), [&](const Occurrence& l) {
                return counted(l) && std::abs(l.freq_hz - f.freq_hz) <= config_.truncation_hz && l.start_s < f.end_s && f.start_s < l.end_s;
            });
            if (shared) break;
        }
        if (!shared) fragment_own += f.points;
    }
    return tail_points >= config_.extension_tiny_ratio * fragment_own;
}

bool CallSearch::head_holds(const Candidate& reported, const Candidate& other, double freq_hz, double now_s) const {
    if (config_.head_ratio <= 0.0 || !reported.reported || other.known) return false;
    const std::string_view a = digit_suffix(reported.base), b = digit_suffix(other.base);
    if (a.empty() || a != b || a.size() < 2) return false;  // the digit and at least one letter after it
    if (reported.base.substr(0, reported.base.size() - a.size()) == other.base.substr(0, other.base.size() - b.size())) return false;
    // A garble of the head never longer than the reported call: a longer call is no garble of it, and a shorter reported call with
    // its digit and suffix may be its head lost (F0UVL of KF0UVL, a truncation truncation_all weighs), which holds nothing here.
    if (other.base.size() > reported.base.size()) return false;
    const auto [reported_points, other_own] = carrier_points(reported, other, freq_hz, now_s, false);
    if (reported_points < config_.covers_own_points) return false;
    return reported_points >= config_.head_ratio * other_own;
}

void CallSearch::note_cq(Candidate& c, double now_s) const {
    if (c.cq) return;
    for (const Occurrence& o : c.recent) {
        if (!o.cq) continue;
        double points = 0.0, repeats = 0.0;
        for (const Occurrence& p : c.recent) {
            if (std::abs(p.freq_hz - o.freq_hz) <= config_.same_place_hz && std::abs(now_s - p.end_s) <= config_.window_s) {
                points += p.points;
                repeats += 1.0;
            }
        }
        if (points >= config_.cq_place_points && repeats >= config_.cq_place_repeats) {
            c.cq = true;
            return;
        }
    }
}

bool CallSearch::element_holds(const Candidate& longer, const Candidate& fragment, double freq_hz, double now_s, double ratio) const {
    if (config_.element_ratio <= 0.0 || fragment.known) return false;
    if (!element_run(fragment.base, longer.base, fragment.elements, longer.elements, config_.element_added != 0.0)) return false;
    // Bounds on the cut, variants: at most so many elements lost (element_max_lost), a short call's ratio (element_short_ratio).
    if (config_.element_max_lost > 0.0) {
        const auto marks = [](const std::string& e) { return static_cast<double>(e.size() - std::count(e.begin(), e.end(), '|')); };
        if (marks(longer.elements) - marks(fragment.elements) > config_.element_max_lost) return false;
    }
    if (config_.element_short_ratio > 0.0 && fragment.base.size() <= 3) ratio = std::max(ratio, config_.element_short_ratio);
    // A run of elements inside a letter cannot come from a join of whole words (element_run refuses a run of characters), so no
    // reading of the longer call is left out as a cover.
    const auto [longer_points, fragment_own] = carrier_points(longer, fragment, freq_hz, now_s, false);
    if (longer_points < config_.covers_own_points) return false;
    return longer_points >= ratio * fragment_own;
}

std::pair<double, double> CallSearch::carrier_points(const Candidate& longer, const Candidate& fragment, double freq_hz, double now_s,
                                                     bool covers, bool words_only) const {
    // The longer call's readings on the fragment's carrier (truncation_hz, the containment's: a fragment lies within 10 Hz of its
    // longer call) in the window; with covers, but for those that cover the fragment as a whole word (S55S OK: S55SOK): those are the
    // fragment's word and the next word, the transmission counting for the longer only by covers_own_points of its own (joined_covers).
    const auto in_window = [&](const Occurrence& o) { return std::abs(now_s - o.end_s) <= config_.window_s; };
    const auto counted = [&](const Occurrence& l) {
        return in_window(l) && std::abs(l.freq_hz - freq_hz) <= config_.truncation_hz && (!covers || l.covers != fragment.base) &&
               (!words_only || l.word);
    };
    double longer_points = 0.0;
    for (const Occurrence& l : longer.recent)
        if (counted(l)) longer_points += l.points;
    if (longer_points < config_.covers_own_points) return {longer_points, 0.0};
    // The fragment's points in the window over the band, outside the transmissions those readings of the longer call also read
    // (overlapping in time): so a call reported on its own carrier is not held where another station names it with a longer
    // reading (a runner's N6RF D E: N6RFD).
    double fragment_own = 0.0;
    for (const Occurrence& f : fragment.recent) {
        if (!in_window(f)) continue;
        const bool shared = std::any_of(longer.recent.begin(), longer.recent.end(), [&](const Occurrence& l) {
            return counted(l) && std::abs(l.freq_hz - f.freq_hz) <= config_.truncation_hz && l.start_s < f.end_s && f.start_s < l.end_s;
        });
        if (!shared) fragment_own += f.points;
    }
    return {longer_points, fragment_own};
}

std::pair<double, double> CallSearch::covered_points(const Candidate& fragment, const Candidate& longer, double freq_hz, double now_s) const {
    const auto counts = [&](const Occurrence& o) {
        return std::abs(o.freq_hz - freq_hz) <= config_.variant_hz && std::abs(now_s - o.end_s) <= config_.window_s;
    };
    const auto one_transmission = [&](const Occurrence& f, const Occurrence& l) {
        return l.covers == fragment.base && f.start_s < l.end_s && l.start_s < f.end_s && std::abs(f.freq_hz - l.freq_hz) <= config_.same_place_hz;
    };
    double fragment_points = 0.0, longer_points = 0.0;
    for (const Occurrence& f : fragment.recent) {
        if (!counts(f)) continue;
        for (const Occurrence& l : longer.recent) {
            if (counts(l) && one_transmission(f, l)) {
                fragment_points += f.points;
                break;
            }
        }
    }
    for (const Occurrence& l : longer.recent) {
        if (l.covers != fragment.base || !counts(l)) continue;
        for (const Occurrence& f : fragment.recent) {
            if (counts(f) && one_transmission(f, l)) {
                longer_points += l.points;
                break;
            }
        }
    }
    return {fragment_points, longer_points};
}

void CallSearch::evaluate(Candidate& c, double freq_hz, double now_s, const Occurrence* touched) {
    const Support s = support(c, freq_hz, now_s, config_.same_place_hz, true);
    c.best_points = std::max(c.best_points, s.points);
    // Its near variants at this place: which are better supported, and what the weaker add.
    double rival_best = 0.0;  // the best any rival that beats it here has had at one place
    std::vector<Candidate*> beaten;
    const bool held = held_at(c, freq_hz, now_s, &rival_best, &beaten);
    const bool pool = config_.pool_places != 0.0;
    // Whether a call that loses here leaves the list. Pooled: when its points where nothing holds it no longer pass. Else a defeat here
    // takes it off only if the rival is the better at its best, or the call stands nowhere else: a call doubled and signed at 1 kHz does
    // not leave because of a misreading at 2 kHz.
    const bool own_place = config_.withdraw_own_place != 0.0;
    // Pooled, the loser is judged at its own last reading, against rivals within window_s of it either side: a call reported on its
    // readings does not leave because they aged out of the window before a rival came (the 2026-11-17 80 m recording's WK0B, five signed
    // readings, taken off at 2 647 s by W5FB's three at its place, when only its reading at 1 042 s was still within 30 min).
    const auto leaves = [&](Candidate& loser, double winner_best) {
        if (pool) return !stands(loser, std::min(now_s, loser.last_s));
        return !own_place || winner_best > loser.best_points || !stands_elsewhere(loser, freq_hz, now_s);
    };
    // The row's first time and flags (CallSearchConfig::row_flags_supported): from an occurrence of the reported call a reading goes
    // to, at 1 any, at 2 only where no variant holds it; at its report from its occurrences within window_s (1) or those the test
    // counted (2).
    const double flags_mode = config_.row_flags_supported;
    const auto note = [&](double first_s, bool cq, bool de) {
        c.row_first_s = std::min(c.row_first_s, first_s);
        c.row_cq = c.row_cq || cq;
        c.row_de = c.row_de || de;
    };
    if (held) {
        if (c.reported) {
            if (touched && flags_mode == 1.0) note(touched->start_s, touched->cq, touched->de);
            if (leaves(c, rival_best)) withdraw(c);
            else update_row(c);
        }
        return;
    }
    if (c.reported) {
        if (touched && flags_mode != 0.0) note(touched->start_s, touched->cq, touched->de);
        update_row(c);
    } else {
        Support at_report = s;
        if (pool ? stands(c, now_s, true, &at_report) : passes(c, s)) {
            if (flags_mode >= 2.0) {
                note(at_report.first_s, at_report.cq, at_report.de);
            } else if (flags_mode != 0.0) {
                for (const Occurrence& o : c.recent)
                    if (std::abs(now_s - o.end_s) <= config_.window_s) note(o.start_s, o.cq, o.de);
            }
            // Pooled, the test that reports is the test that withdraws (local points can exceed pooled ones: they keep held occurrences
            // within same_place_hz), so a row does not come and go.
            report(c, now_s);
            c.reported_signed = at_report.clean_sender;
        }
    }
    if (c.reported) {
        for (Candidate* b : beaten) {
            if (leaves(*b, c.best_points)) withdraw(*b);
        }
    }
}

void CallSearch::report(Candidate& c, double now_s) {
    c.reported = true;
    c.reported_s = now_s;
    rows_.emplace_back();
    rows_.back().base = c.base;
    ++version_;
    update_row(c);
}

void CallSearch::withdraw(Candidate& c) {
    c.reported = false;
    c.reported_signed = false;
    if (config_.truncation_evidence != 0.0) recheck_.push_back(c.base);  // its fragments are judged again (recheck_fragments)
    std::erase_if(rows_, [&](const CallRow& r) { return r.base == c.base; });
    ++withdrawn_;
    ++version_;
}

double CallSearch::heard_at_place_s(const Candidate& c) const {
    double latest = -1.0;
    for (const Occurrence& o : c.recent) {
        if (o.own && std::abs(o.freq_hz - c.freq_hz) <= config_.same_place_hz) latest = std::max(latest, o.end_s);
    }
    return latest;
}

void CallSearch::update_row(const Candidate& c) {
    const auto it = std::find_if(rows_.begin(), rows_.end(), [&](const CallRow& r) { return r.base == c.base; });
    if (it == rows_.end()) return;
    it->call = c.base;
    std::uint32_t most = 1;
    for (const auto& [form, n] : c.forms) {
        if (form != c.base && n >= 2 && n > most) {
            most = n;
            it->call = form;
        }
    }
    const bool supported = config_.row_flags_supported != 0.0 && std::isfinite(c.row_first_s);
    it->freq_hz = c.freq_hz;
    it->first_s = supported ? c.row_first_s : c.first_s;
    it->reported_s = c.reported_s;
    it->last_s = c.last_s;
    it->heard_s = heard_at_place_s(c);
    it->count = c.count;
    it->points = c.best_points;
    it->known = c.known;
    it->heard = c.heard;
    it->framed = c.framed;
    it->cq = config_.row_flags_supported != 0.0 ? c.row_cq : c.cq;
    it->de = config_.row_flags_supported != 0.0 ? c.row_de : c.de;
}

void CallSearch::prune(double now_s) {
    // What has not been reported and has aged out of every window goes; a live run's junk would otherwise grow without bound. A
    // withdrawal is judged as late as variant_s before now (a beaten call's readings reach that far) and counts rivals within
    // window_s of that time, so a rival matters for window_s + variant_s after its last reading (derived): prune sooner and the
    // result would depend on when prune ran.
    const double keep = config_.window_s + config_.variant_s;
    for (auto it = candidates_.begin(); it != candidates_.end();) {
        Candidate& c = it->second;
        if (!c.reported && now_s - c.last_s > keep) {
            index_remove(c.base);
            carrier_remove(c);
            it = candidates_.erase(it);
        } else {
            ++it;
        }
    }
}

void CallSearch::index_add(const std::string& base) {
    for (const std::string& key : deletion_keys(base)) near_index_[key].push_back(base);
    bases_.insert(base);
}

void CallSearch::index_remove(const std::string& base) {
    for (const std::string& key : deletion_keys(base)) {
        const auto it = near_index_.find(key);
        if (it == near_index_.end()) continue;
        std::erase(it->second, base);
        if (it->second.empty()) near_index_.erase(it);
    }
    bases_.erase(base);
}

std::int64_t CallSearch::carrier_bucket(double freq_hz) const {
    return static_cast<std::int64_t>(std::floor(freq_hz / std::max(config_.truncation_hz, 1e-3)));
}

void CallSearch::carrier_add(Candidate& c, double freq_hz) {
    const std::int64_t b = carrier_bucket(freq_hz);
    if (std::find(c.carriers.begin(), c.carriers.end(), b) != c.carriers.end()) return;
    c.carriers.push_back(b);
    carrier_index_[b].push_back(c.base);
}

void CallSearch::carrier_remove(const Candidate& c) {
    for (const std::int64_t b : c.carriers) {
        const auto it = carrier_index_.find(b);
        if (it == carrier_index_.end()) continue;
        std::erase(it->second, c.base);
        if (it->second.empty()) carrier_index_.erase(it);
    }
}

std::vector<CallSearch::Candidate*> CallSearch::near_candidates(const Candidate& c, double freq_hz) {
    std::vector<Candidate*> out;
    const auto take = [&](const std::string& base) {
        if (base == c.base) return;
        const auto it = candidates_.find(base);
        if (it != candidates_.end()) out.push_back(&it->second);
    };
    // On its carrier (CallSearchConfig::element_ratio): the buckets within truncation_hz of the place, whose calls the rule tests.
    if (config_.element_ratio > 0.0 || config_.head_ratio > 0.0) {
        const std::int64_t b = carrier_bucket(freq_hz);
        for (std::int64_t k = b - 1; k <= b + 1; ++k) {
            const auto it = carrier_index_.find(k);
            if (it == carrier_index_.end()) continue;
            for (const std::string& base : it->second) take(base);
        }
    }
    for (const std::string& key : deletion_keys(c.base)) {
        const auto it = near_index_.find(key);
        if (it == near_index_.end()) continue;
        for (const std::string& base : it->second) take(base);
    }
    // The calls it starts (any length) and those that start it.
    for (auto it = bases_.upper_bound(c.base); it != bases_.end() && it->starts_with(c.base); ++it) take(*it);
    for (std::size_t n = 1; n < c.base.size(); ++n) {
        const std::string prefix = c.base.substr(0, n);
        if (bases_.contains(prefix)) take(prefix);
    }
    std::sort(out.begin(), out.end(), [](const Candidate* a, const Candidate* b) { return a->made < b->made; });
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<CallRow> CallSearch::candidates() const {
    std::vector<CallRow> out;
    for (const auto& [base, c] : candidates_) {
        CallRow r;
        r.call = c.base;
        r.base = c.base;
        r.freq_hz = c.freq_hz;
        r.first_s = c.first_s;
        r.reported_s = c.reported ? c.reported_s : -1.0;
        r.last_s = c.last_s;
        r.heard_s = heard_at_place_s(c);
        r.count = c.count;
        r.points = c.best_points;
        r.known = c.known;
        r.heard = c.heard;
        r.framed = c.framed;
        r.cq = c.cq;
        r.de = c.de;
        out.push_back(std::move(r));
    }
    std::sort(out.begin(), out.end(), [](const CallRow& a, const CallRow& b) { return a.freq_hz < b.freq_hz; });
    return out;
}

std::string calls_csv(const std::vector<CallRow>& rows, std::optional<double> center_hz, std::optional<std::int64_t> start_unix_ms) {
    std::ostringstream out;
    out << "call,base,freq_hz,freq_khz,first_s,reported_s,last_s,count,points,known,heard,framed,first_utc,last_utc,cq,de\n";
    char line[256];
    const auto utc = [&](double stream_s) {
        return start_unix_ms ? utc_text(*start_unix_ms + static_cast<std::int64_t>(std::llround(1000.0 * stream_s))) : std::string();
    };
    for (const CallRow& r : rows) {
        const double khz = center_hz ? (*center_hz + r.freq_hz) / 1000.0 : 0.0;
        std::snprintf(line, sizeof line, ",%.1f,%s,%.1f,%.1f,%.1f,%u,%.1f,%d,%d,%d,", r.freq_hz,
                      center_hz ? std::to_string(khz).c_str() : "", r.first_s, r.reported_s, r.last_s, r.count, r.points,
                      r.known ? 1 : 0, r.heard ? 1 : 0, r.framed ? 1 : 0);
        out << r.call << ',' << r.base << line << utc(r.first_s) << ',' << utc(r.last_s) << ',' << (r.cq ? 1 : 0) << ',' << (r.de ? 1 : 0) << '\n';
    }
    return out.str();
}

}  // namespace kz4ap::callsign
