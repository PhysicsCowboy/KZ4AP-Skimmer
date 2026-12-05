// The callsign stage: from each track's decoded text to a list of calls, each reported once. It reads the engine's track and text
// events and nothing else, so it does not touch the decoders' search or the detector, and it costs a stream's pipeline no time when
// nothing subscribes it. docs/signal-processing.md, section 11, describes it; A.12 has the provenance of every value below.
//
// In order: (1) words of the settled text, (2) readings of a call in them (read_calls: the callsign grammar, words glued together
// or split apart, a stray E, T or I), each with the role its neighbors give it, (3) evidence per call and place, one occurrence per
// transmission however many tracks read it, (4) the report test and the arbitration between a call and its near variants.
#pragma once

#include "kz4ap/event_bus.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <istream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace kz4ap::callsign {

// ---- The grammar

// Whether the first two characters of a call may begin a call: the ITU's table of series (Radio Regulations, Appendix 42), Q and
// the pairs with 0 or 1 unavailable, and three pairs amateurs use outside it (S0, Z6, 1A). Upper case.
bool allocated_pair(char first, char second);

struct ParsedCall {
    std::string base;     // the station's own call: K1ABC for K1ABC/P, DL/K1ABC and K1ABC/DL
    std::string full;     // as read, with what is around the slash
    // Two or more digits after the prefix (W100AW, TM100TF): a special-event form; unlisted, it needs its own bar
    // (CallSearchConfig::special_form).
    bool special = false;
    // Four letters after its one digit (VK3FABC, 8N3ACAF): a form RR 19.68 allows but few administrations issue, CW Skimmer's
    // "unusual pattern"; unlisted, it needs its own bar (CallSearchConfig::unusual_form).
    bool unusual = false;
    // No digit but the prefix's (C6AGU, E7DX, J6M, P3X): a letter-digit prefix whose digit is the call's, as administrations issue
    // outside the letter of RR 19.68; unlisted, it needs its own bar (CallSearchConfig::prefix_digit_form).
    bool prefix_digit = false;
    // A word of CW that has a call's form (is_cw_word: R5NN, TU5NN, DJ5NN); unlisted, it needs its own bar
    // (CallSearchConfig::cw_word_form).
    bool cw_word = false;
    // Around a slash, the other side when it too could be the base (K1A/W1AW: W1AW): the stage takes it when it alone is listed.
    std::string other_base;
};

// A call, or nothing. The form is the ITU's for amateur stations (Radio Regulations 19.68): an allocated prefix of one or two
// characters, or three in a half series (19.68.1: 3DA0RU, three letters at most after its digit), one digit, then one to four
// letters; or a prefix of a letter and a digit (outside the whole-letter series) directly followed by one to four letters, the
// prefix's digit being the call's (prefix_digit). A call of the United States' series (K, N, W, AA to AL) has the FCC's forms: one
// to three letters after the digit, two at most after AA to AL and NA to NZ (the FEMA stations AF#EMA and NF#EMA excepted), and a
// 1x1 never ends in X. A slash adds /P, /M, /MM, /AM, /QRP, a digit or a prefix on either side; when both sides can be the base
// (W1AW/VP2V, K1A/W1AW), the side that is not a location form (VP2V, VK9X) when exactly one is, else the left. Words of CW that have this form are marked
// (is_cw_word), not refused. Upper case. docs/signal-processing.md, A.12, "Form", has the sources.
std::optional<ParsedCall> parse_call(std::string_view word);
// The form alone, without the mark of words of CW.
std::optional<ParsedCall> parse_form(std::string_view word);
// A word with a call's form that in CW text is mostly something else: any one or two letters glued to 5NN (R5NN, TU5NN, DJ5NN,
// W5NN), the contest report run onto a word (measured: UR5NN read 14 times on one recording). Real calls among them (K5NN, DJ5NN,
// W5NN are issued) need more readings when unlisted (CallSearchConfig::cw_word_form). No fixed names of rigs, antennas or software
// (G5RV, N1MM, K9AY were, until calls-form-3's review): the owner's ruling, 2026-11-22, "No on keeping the list of calls for now";
// they are calls of their own shapes.
bool is_cw_word(std::string_view base);
// A Maidenhead locator of six characters (FN31PR): two letters A to R, two digits, two letters A to X. Contest exchanges send them;
// such a word gives no reading of a call, whole, stripped or glued, though some parse as a special form (FN31PR) or, stripped, as
// a call (EL96UD, L96UD). A heuristic: a special-event call of that shape is lost.
bool is_locator(std::string_view word);

// A call made only of E, T, I, S, H, A, N, M, U and 5: what noise and a wide signal's fragments read as (track_evidence.hpp). The stage
// takes it only as a whole word and reports it at CallSearchConfig::tiny_points whole words, with or without a known-call list. A heuristic.
bool only_tiny_pieces(std::string_view base);

// A base call of three characters, one letter, a digit, one letter (N4A, W6S, G2M): the 1x1 form (CallSearchConfig::short_points).
bool is_short_call(std::string_view base);
// A base call whose prefix is a digit 2 to 9 and A, N or T, then its digit (2T7A, 3N4D, 5T7R), outside 9A, 7N and 8N (Croatia's and
// Japan's series, which most real calls of this shape are): the shape of a number sent in cut digits (CallSearchConfig::cut_number_form).
// Not 1 or 0 first: a number's 1 and 0 are themselves sent cut, as A and T, so a cut number never starts with either digit.
bool is_cut_number_form(std::string_view base);

// Levenshtein distance, stopping once it exceeds `limit` (it then returns limit + 1).
int edit_distance(std::string_view a, std::string_view b, int limit);

// ---- Reading a text

struct Word {
    std::string text;      // upper case, no spaces; a prosign is its own word, "<BT>", and so is BK run together (words_of)
    double start_s = 0;    // s, stream time
    double end_s = 0;      // s, stream time
    std::size_t first = 0;  // the index of its first symbol among those given to words_of
    std::size_t last = 0;   // and of the one after its last; its characters are these symbols' in order (one each, but BK run together is one symbol of two)
};

// The words of a list of symbols. A word space, a prosign and any punctuation but the slash end a word. A symbol of more than one
// character is its own word: a prosign ("<BT>"), or the decoder's BK (-...-.-, the abbreviation BK with its letters run together),
// which is thus the word BK, as if its letters had been sent apart with spaces around, never glued to a call beside it (the owner,
// 2026-11-21 and 2026-11-23: BK is an abbreviation, not a prosign, run together or not). The symbol "<BK>" of an event log written
// before branch bk-text-1 reads as BK too.
std::vector<Word> words_of(std::span<const DecodedSymbol> symbols);

// How a call came out of the words.
enum class Reading {
    Whole,     // a word by itself
    Glued,     // a word with a keyword or the call again glued to it: DEK1ABC, N5JJDEWA0QZK, K1ABCK1ABC
    Stripped,  // a word with a stray E, T or I in front or an E, T or K behind: EIK0HBN
    Joined,    // several short words: N 5 JJ, K X 9 F
};

// What the words around it say of who sent it.
enum class Role {
    Unknown,  // no context: a bare call
    Sender,   // DE call, CQ ... call, TEST call, call K, TU call TEST: the station's own
    Named,    // call DE, call 5NN, call UR: another station's, sent by whoever holds this track
};

struct CallReading {
    std::string base;
    std::string full;
    bool special = false;
    bool unusual = false;  // ParsedCall::unusual
    bool prefix_digit = false;  // ParsedCall::prefix_digit
    bool cw_word = false;  // ParsedCall::cw_word
    std::string other_base;  // ParsedCall::other_base
    Reading reading = Reading::Whole;
    Role role = Role::Unknown;
    bool doubled = false;  // the same word is right before or after it (the reading log's column; nothing the stage decides reads it)
    std::size_t first_word = 0;  // the words it came from: first, and the one after its last
    std::size_t last_word = 0;
    double start_s = 0;
    double end_s = 0;
    // nats: the least margin the decoder gave the symbols it came from, word spaces between joined words included, margin = ln(p / (1 - p))
    // of a symbol's probability p (the segmental decoder: SegmentalConfig::rival_margin_nats, at most that); kUnknownMargin when any of
    // them has probability 1, which a decoder that keeps no margins gives every symbol. CallSearch fills it.
    double margin_nats = kUnknownMargin;
    static constexpr double kUnknownMargin = -1.0;
    // A joined reading whose first word is a call by itself (K4VR T: K4VRT, its first word K4VR): that call's base, the fragment the
    // same transmission also gives as a whole word (CallSearchConfig::joined_covers); empty otherwise, and when the words after it
    // are only K and R, sign-offs and rogers far more often than a call's last letters.
    std::string covers;
    // A stripped reading's characters taken off the front (EIK0HBN: EI; XW3RJ: X); empty for any other reading.
    std::string stripped_front;
    // In a call's place in an ordinary QSO: DE right before it or right after it, or the same word right before or after it (sent
    // twice); a sign-off after it alone is none. Past its repeats and stray E, T, I. Written to the reading log only (kz4ap-calls
    // --readings); nothing the stage decides reads it.
    bool qso_frame = false;
    // Read as the station calling CQ (cq-flag-1; a heuristic, read only into CallRow::cq). Past its repeats and stray E, T, I, the
    // word before it is CQ or TEST (CQ K1ABC, TEST K1ABC, CQ TEST K1ABC), or DX, POTA, SOTA or an event word (is_cq_event_word) after
    // CQ (CQ DX K1ABC, CQ CWT K1ABC); or that word is DE and the words before DE are so, or are CQ and any one other word that is no
    // call (CQ CQ DE K1ABC, CQ EU DE K1ABC; not CQ W1AW DE K1ABC). CQCQ and TESTTEST count as CQ and TEST.
    bool cq = false;
    // Read as the sender after DE (cq-flag-1; a heuristic, read only into CallRow::de): past its repeats and stray E, T, I, the word
    // before it is DE (K1ABC DE W1AW, DE W1AW, CQ DE W1AW). A garbled DE is none.
    bool de = false;
    // A whole word read as the longer copy of it right beside it (ReadOptions::pair_copies: K3XY K3XYZ gives K3XYZ at K3XY's times),
    // a stripped reading.
    bool paired = false;
};

// nats: a symbol's margin from its probability, ln(p / (1 - p)), at least 0; CallReading::kUnknownMargin for p = 1.
double margin_of(float probability);

// ---- Joined words: a segmentation into keywords and calls (docs/signal-processing.md, section 11; appendix A.12)
//
// A word the decoder joined across short word spaces (CQDXCQDXDEK8DXK8DX) is cut into tokens by dynamic programming: the most
// probable sequence (Viterbi over the split points) of keywords, calls and stray characters, under a model of tokens whose log
// probabilities are scored in nats against noise text, in which every character costs ln 36. Then a call on that path is believed
// only on the evidence noise does not give: its repeats, a DE beside it, a sign-off after it.
struct SegmentationCosts {
    // Gains are log probability ratios in nats against noise text, whose characters cost -ln p(c) each, p(c) proportional to
    // 2^-(the character's count of dots and dashes): E and T 2.10 nats, I A N M 2.80, a digit 4.87 (noise_char_nats; a model of what
    // a decoder reads from noise, heuristic). A keyword explains its characters: it gains their noise cost less its own, -ln of its
    // share of decoded words (measured, callsign.cpp's table): CQ 4.5 nats, DE 0.5, DX -1.0, K -0.7, AR -1.5.
    // nats: a new call: -ln P(a word is a call), measured: 3.32 (2026-11-17's decoded words) and 1.52 (2026-11-18's, the CWT contest),
    // their mean. Its characters cost n ln 36 less the gain of its form and length (call_form_nats, call_length_nats), against their noise cost.
    double call_nats = 2.4;
    // nats: a character no token explains (a stray or garbled one): -ln P(a stray). Heuristic: P = 1/10.
    double stray_nats = 2.3026;
    // nats: the call just sent, again, with nothing but keywords between: -ln P(a repeat); its characters are explained (K8DX again
    // gains 14.4 nats). Heuristic: P = 1/5.
    double repeat_nats = 1.6094;
    // nats: a DE right before a call, ln P(a call after DE) / P(a call); right after it (call DE call), ln P(DE after a call) / P(DE);
    // a K or KN right after it, likewise. Heuristic, of the size measured on 2026-11-17's decoded words (2.72, 1.22, 1.54 nats; the
    // CWT text of 2026-11-18 gives 1.06, -1.34, -0.03).
    double de_before_nats = 2.7726;
    double de_after_nats = 1.0;
    double sign_off_nats = 1.5;
    // When 0, a copy of a call right after a keyword that would also make it a longer call (TTW7QKW7Q: W7Q K W7Q, or W7Q KW7Q)
    // gains no evidence as a repeat: which it is, the costs decide by a few nats, and the station is as likely the longer call
    // (KW7Q, the K of its first copy garbled). 1 counts it as any repeat. Heuristic, the ambiguous K's rule turned around (call-form-1).
    double ambiguous_repeat = 0.0;
    // nats: a call on the path is believed when its evidence (its copies after the first, the DE beside them, the K after them;
    // a call's first copy is none, since noise text has many call forms) reaches this, and the whole path's gain (the word against
    // noise) reaches word_min_nats. A DE before it is enough, a DE after it only with a K, a repeat always. Heuristic.
    double believe_nats = 2.5;
    double word_min_nats = 0.0;
    // Words longer than this are not cut (CPU; heuristic).
    std::size_t max_chars = 64;
};

// One token of a segmented word, in order; their texts make up the word.
struct Segment {
    enum class Kind { Keyword, Call, Stray };
    std::string text;
    Kind kind = Kind::Stray;
    bool believed = false;  // a call whose evidence reaches SegmentationCosts::believe_nats
    double evidence_nats = 0;  // a call's: the gains of its copies on the path and of the DE and sign-off beside them
};

// nats: a character's cost as noise text (SegmentationCosts).
double noise_char_nats(char c);
// nats: the gain of a call's form among strings of n characters, -ln of the share of them parse_call takes (derived from the grammar).
double call_form_nats(std::size_t n);
// nats: ln of the share of calls that have n characters (measured on the RBN; negative).
double call_length_nats(std::size_t n);
// The most probable segmentation of a word (upper case) into keywords, calls (parse_call; not only tiny pieces) and strays.
std::vector<Segment> segment_word(std::string_view word, const SegmentationCosts& costs = {});

// How read_calls reads a word that is not a call by itself.
struct ReadOptions {
    // 0: split_glued only (read_calls's own default; the stage's, CallSearchConfig::segment_joined, is 1); 1: segment_word
    // when split_glued finds no split; 2: segment_word in place of split_glued.
    int segment_joined = 0;
    std::size_t segment_min_chars = 6;  // words shorter than this are not segmented (heuristic)
    // When not 0, a believed call ending in E, I or K that is a call without it, or followed by a stray E or I or a K with which it
    // is a call, gives both readings, each stripped (0.5 point), for the stage to choose between.
    int segment_alternatives = 0;
    SegmentationCosts costs;
    // When not 0, a joined reading is refused when its characters, continued through the words after it, repeat with a period
    // shorter than the call over at least two periods and the whole call (L 9 6LL 9 6LL: L96LL; 5RE 5RE: 5RE5RE): periodic text, no
    // call, as in segment_word. A call sent twice (N 5 JJ N 5 JJ) has the call's own period and stays. Heuristic (call-form-1).
    int joined_periodic = 0;
    // When not 0, an X in front of a call is also read as TU run onto it, a stripped reading (XW3RJ: W3RJ, 0.5 point), as a stray
    // E, T or I is: T (-) and U (..-) with their letter space lost are X (-..-) (derived), and TU before his own call ends a
    // runner's every QSO in a contest. The half point is stripped_points, a heuristic; chosen by measurement (call-arb-1).
    int x_as_tu = 0;
    // When not 0, a call after CQ and one contest or event word (is_cq_event_word: CQ CWT K5NN, CQ SST W1AW, CQ SKCC N1MM) has the role
    // Sender, as after CQ itself: the station calling CQ in the event. A heuristic (calls-list-1's review).
    int cq_event = 0;
    // When above 0, a call whose frame has a gap between its words longer than this many word spaces (7 dits each, the dit the call's
    // word's length over its length in dits) is not the CQ's sender (CallReading::cq; review of cq-flag-1). 0 off. A heuristic.
    double cq_max_gap_spaces = 0.0;
    // When not 0, a CQ or TEST right after another call (K0AD TEST W8TDA, W8CAR CQ K1RIF) ends that call's over: the call after it
    // answers and is not the CQ's sender (calls-trunc-1). The call itself before the keyword (W1AW TEST W1AW), a word containing it
    // or contained in it (a copy with a stray letter), or one edit from it (N3SD TEST N3AD, a garbled copy) is its own CQ. A heuristic.
    int cq_after_call = 0;
    // When not 0, among the joined readings from one first word only the longest is read, but for one that the longer adds only K
    // and R words to (sign-offs and rogers: W4PM K): K B 8 B G U gives KB8BGU, not KB8BG (calls-trunc-1). A heuristic.
    int join_longest = 0;
    // When not 0, a whole word right beside a longer copy of it (the word before or after it, past stray E, T, I), a call that starts
    // with it and adds a tail, is also read as that call at the word's own times, a stripped reading with CallReading::paired
    // (CallSearchConfig::pair_copies). At 2 a tiny tail (E, T, I, EE...) counts as a tail too; at 1 only adds_tail's. The two copies
    // in one over: the pause between them at most pair_max_gap_spaces word spaces (7 dits each, the dit the shorter word's duration
    // over its length in dits; 0 no bound; CallSearchConfig::pair_max_gap_spaces). One partner per longer copy, none with the same
    // short copy on both sides of it, none for a longer copy with a sign-off glued on.
    int pair_copies = 0;
    double pair_max_gap_spaces = 10.0;
    // A word that ends in CQ, its front a call (N3XUCQ: N3XU CQ; W2LCQ: W2L CQ), is cut there, a glued reading of the front. When not
    // 0, a word that is also a call whole (W2LCQ, a station's own call) is read whole as well, both readings for the stage's evidence
    // to choose between, unless the word after it, past stray E, T, I, follows a CQ (CQ, CQCQ, DE, TEST, QRZ, DX, POTA, SOTA or an
    // event word: K1A CQ CWT, a runner's CQ after his last QSO's call), when it is cut only. A heuristic; its provenance and
    // limitations at cq_follower and read_calls (cq-glue-1; CallSearchConfig::cq_glue).
    int cq_glue = 0;
};

// A contest or event word that a station calling CQ puts between CQ and its call (CQ CWT K5NN): CWT, SST, MST, NS, NAQP, SS, FD, NA,
// QRP, FOC, SKCC, BUG, ARRL, WAE, WWFF, IOTA, BOTA, LOTA, SEQP, SPRINT (TEST, POTA, SOTA and DX already sign the call after them).
bool is_cq_event_word(std::string_view word);

// Every reading of a call that begins in the words [from, to). A word can give several: they are alternatives, and the evidence
// decides among them. `words` may reach past `to` and before `from`, for context.
std::vector<CallReading> read_calls(std::span<const Word> words, std::size_t from, std::size_t to);
// As read_calls; given the symbols the words were made of (words_of), each piece of a glued word has its own characters' times
// (CallSearchConfig::glued_pieces_timed); with an empty span, the word's.
std::vector<CallReading> read_calls(std::span<const Word> words, std::size_t from, std::size_t to, std::span<const DecodedSymbol> symbols);
std::vector<CallReading> read_calls(std::span<const Word> words, std::size_t from, std::size_t to, std::span<const DecodedSymbol> symbols,
                                    const ReadOptions& options);

// ---- A known-call list

// A set of calls, by base call. MASTER.SCP's format: one call a line; a line starting with # or ; or !! (a directive, "!!Order,1,1") or
// blank is skipped; case is ignored; anything after the first white space on a line is ignored. size() counts every other first word.
class KnownCalls {
public:
    KnownCalls() = default;
    // Throws std::runtime_error for a text with a NUL byte (a binary file, such as CW Skimmer's MASTER.DTA) or with no line whose first
    // word has a call's form: such a list matches nothing, silently.
    static KnownCalls read(std::istream& in);
    // Throws std::runtime_error when the file cannot be read, or as read does, naming the file.
    static KnownCalls read_file(const std::string& path);
    void add(std::string_view call);
    bool contains(std::string_view base) const { return calls_.count(std::string(base)) != 0; }
    std::size_t size() const { return calls_.size(); }

private:
    std::unordered_set<std::string> calls_;
};

// ---- The stage

// The strictness's range and default, points (apply_strictness, below). The default, 3, is the owner's choice of 2026-12-05 from
// checkpoint 6's strictness curve (docs/plans/2026-12-04-checkpoint-6-results.md); it was 2 before. The general report bars below
// default to it, so that apply_strictness(config, kStrictnessDefault) leaves a default configuration as it is.
inline constexpr double kStrictnessDefault = 3.0;
inline constexpr double kStrictnessMin = 1.5;
inline constexpr double kStrictnessMax = 5.0;
inline constexpr double kStrictnessStep = 0.5;

struct CallSearchConfig {
    // s: the text is read this far behind the stream, so that the decoder's corrections have mostly settled. Heuristic, chosen by
    // measurement (appendix A.12); 99% of corrections on real 40 m reach within 36 s, and those past this are read again (reread_corrected).
    double settle_s = 10.0;
    // Hz: the readings of a call count together within this of each other. Heuristic, chosen by measurement: manta's bucket of 300 Hz; 100 Hz
    // loses a QSO's partner, named at one station's place and signing at his own 200 Hz away.
    double same_place_hz = 300.0;
    // s: the readings of a call count together within this of each other. Heuristic, chosen by measurement: CW Skimmer's 10 minutes between
    // spots at a place lost an ID sent every 255 s on real 40 m; 30 min added no misreading there.
    double window_s = 1800.0;
    // Hz: a near variant of a better-supported call within this is taken as its misreading. Heuristic, chosen by measurement.
    double variant_hz = 150.0;
    // s: and within this of it. Heuristic, as window_s.
    double variant_s = 1800.0;
    // Points needed to report: an unlisted call that is framed (DE, CQ, 5NN beside it: a role), an unlisted bare one, a listed framed
    // one, a listed bare one. A whole word scores 1, a stripped reading stripped_points, a joined one joined_points. Heuristics; CW
    // Skimmer's Normal level is 2, 3 or 5 repeats by pattern, 1 for its watch list. The two unlisted bars are the strictness
    // (kStrictnessDefault, 3, the owner's choice from the measured curve; 2, chosen by measurement, before 2026-12-05); a listed bare
    // call needs 2 (chosen by measurement), never more than an unlisted one (apply_strictness). The list still weighs against rivals.
    double points_framed = kStrictnessDefault;
    double points_bare = kStrictnessDefault;
    double points_known = 1.0;
    double points_known_bare = 2.0;
    double stripped_points = 0.5;
    // Letters joined across spaces (K F 0 Y U X). Heuristic, chosen by measurement: at 0.5 a call read so three times stayed at 1.5 points on
    // real 40 m (KF0YUX); at 1 three false calls came there.
    double joined_points = 0.75;
    // A whole or glued word another station names (before DE, 5NN, UR and the like) passes at this many points: the strictness, as any
    // call (2 from rob-1 to 2026-12-05). A named word is no exception: it counts as any other, so a call heard on one word is not
    // reported without a list, CW Skimmer's practice (RBN 2021). At 1 (call-1 to rob-1) one named word passed alone: 11 more true and 4
    // more false calls on the contest of 280, but on the four 2017 recordings 18 confirmed calls for 110 the RBN did not confirm
    // (appendix A.12). Standard practice (CW Skimmer's Normal level, secondhand through the RBN's 2021 post), checked by measurement.
    double points_named = kStrictnessDefault;
    // Whole words a call of tiny pieces (only_tiny_pieces) needs, unlisted (tiny_points, the strictness) and listed (tiny_points_known,
    // 2, never more than the strictness; the two were one setting before strictness-1); tiny_points 0 leaves it unread. Heuristic,
    // chosen by measurement (2 for both before 2026-12-05).
    double tiny_points = kStrictnessDefault;
    double tiny_points_known = 2.0;
    // Two letters' difference holds a call back only against a rival with more than this many times its points. Heuristic, chosen by measurement.
    double far_variant_ratio = 2.0;
    // A call that is the start of another, or starts with it, whatever their distance (K5N and K5NXY, KX9F and KX9FK), is a near variant at
    // distance 1, when not 0. Heuristic, chosen by measurement.
    double prefix_held = 1.0;
    // A rival must have this many times the points of a listed call to hold it back; a listed rival holds back an unlisted call at equal points.
    double known_rival_factor = 3.0;
    // A correction that changes text already read has it read again, when not 0: the new reading adds, and what the old text gave stays, since
    // neither text is always the better (the decoder's streams trade places). Heuristic, chosen by measurement.
    double reread_corrected = 1.0;
    // s: a track's text is kept this far back for that. Heuristic: corrections reached 165 to 206 s on real 40 m (appendix A.12).
    double history_s = 200.0;
    // A call of one letter after its digit (K1T) is held back by a call two edits away with the same prefix and digit (K1BX) and more
    // than this many times its points within variant_hz; 0 leaves such pairs to the rule of edit distance 1 (where K1T and K1BX are no
    // pair). Heuristic, chosen by measurement: the four fragments of the two 2017 recordings tuned on go, nothing else changes.
    double short_variant_ratio = 2.0;
    // Readings of a call at different places add, when not 0: one call is one station, and a station that calls several runners, or
    // that is named at one place and signs at another, is read independently at each (CW Skimmer counts a call's repeats per decoder, so
    // this goes past it). Occurrences that overlap in time count once wherever they are (one transmission), and an occurrence at a place
    // where a better-supported variant holds the call back counts for that variant, not for it. The same pooled support decides whether a
    // reported call that loses at one place leaves the list, and is reported, on these pooled points alone (at 0, any defeat at one place
    // withdraws it). Heuristic, motivated by the evidence rule (independent readings add, one transmission counts once): readings at different places
    // are not independent when the decoder misreads a call the same way at each (real30's K0HBN for IK0HBN), and the whole band and window_s
    // as its scope are choices. On by default, chosen by measurement (rob-1; appendix A.12).
    double pool_places = 1.0;
    // The pieces of a glued word take their own characters' times, when not 0, so that a call sent twice with no space between
    // (K1ABCK1ABC) is two readings, as it is with the space; at 0 every piece has the word's times and the two are one occurrence.
    // Derived from the evidence rule (one occurrence per transmission); rob-1.
    double glued_pieces_timed = 1.0;
    // Joined words read by segmentation (segment_word): 1, the default, for a word split_glued cannot split; 2 for every word of
    // segment_min_chars or more that is not a call by itself, in place of split_glued (a variant); 0 off. A believed call's copies
    // are Glued readings with the roles their neighbors on the path give. On since joined-words-1: 8 more window-confirmed calls on
    // the 2026-11-17 recordings, and the calls it adds checked against the FCC's license file (appendix A.12).
    double segment_joined = 1.0;
    double segment_min_chars = 6.0;
    // Both readings of a call whose last E, I or K the segmentation cannot place, each stripped (ReadOptions::segment_alternatives);
    // 1, the default.
    double segment_alternatives = 1.0;
    SegmentationCosts segmentation;
    // The call forms that need more than any call when unlisted, each by its setting: 2, the default, it needs *_points_signed when
    // some occurrence counted had the role Sender, else *_points, as the 1x1's bar works (short_points); 1, it is reported from a
    // known-call list only (the rule before calls-list-1); 0, as any call. A listed call needs only what any listed call needs. The
    // owner's ruling (2026-11-21): without the list no real form may be excluded outright ("poor N1MM would never be spotted when he
    // chooses to operate"), several repeats should be enough, a signature not required, fewer repeats if signed. The bars are
    // heuristics, chosen by measurement (calls-list-1's review; appendix A.12); a call of two such forms needs the higher bar. The
    // bars apply with a known-call list loaded too, to a call the list does not hold: MASTER.SCP is one-sided evidence (a call off it
    // proves nothing), and CW Skimmer does the same. The signed bar, 3 for each form: at 2, a misreading of DL3I as L3I, signed once
    // and read twice, became a false call on the generated contest (fresh seed) at every bare bar (the scorer's own call pattern
    // refuses the form, so its score lines did not show it); at 3 no generated list changes. The bare bar, 4 for each form: of 4, 5,
    // 6, 7 and 8 the lowest, and every one of them loses no window-confirmed call on the three replay sets, without the list or with
    // MASTER.SCP, and adds no generated false call. The data give no recall evidence for any bare bar: every call these forms
    // gained on their bare bar was junk, an exchange number or an RBN skimmer's own one-spot misreading (T5M); the one real call
    // gained, AM800CT, signed. CW Skimmer's bar for a pattern absent from its table is 5 repeats; the owner asked for "several".
    //
    // Four letters after the digit (ParsedCall::unusual: VK3FABC, EE4EEEE). CW Skimmer's practice in kind (an unusual pattern needs
    // 5 repeats at its Normal level, against 2 or 3; RBN 2021). Measured (call-form-1): of the base calls three or more RBN skimmers
    // spotted on 2026-11-17, 11 of 4 366 (0.25%) have this form, most of them busts (SD6MCWT, IK4EATX, W0RAUW), while on the seven
    // 2026-11-17 recordings all 8 such calls the stage reported as any call were false (EE4EEEE, TE7TTTD, GA5NNON).
    double unusual_form = 2.0;
    double unusual_points = 4.0;
    double unusual_points_signed = 3.0;
    // Its only digit its prefix's (ParsedCall::prefix_digit: C6AGU, E7DX, D4C). Measured (call-form-2): as any call, the form added
    // only junk on the three replay sets (E5E, T5E, A9E; 2026-11-17 misread 85 to 115, no confirmed call gained), though the RBN
    // spots real ones (C8K, E6DX, T2DE).
    double prefix_digit_form = 2.0;
    double prefix_digit_points = 4.0;
    double prefix_digit_points_signed = 3.0;
    // A word of CW with a call's form (ParsedCall::cw_word: R5NN, TU5NN, DJ5NN): a report glued to a word far more often than a call.
    double cw_word_form = 2.0;
    double cw_word_points = 4.0;
    double cw_word_points_signed = 3.0;
    // Two or more digits after the prefix (ParsedCall::special: W100AW, TM100TF, II0IARU), a special-event form.
    double special_form = 2.0;
    double special_points = 4.0;
    double special_points_signed = 3.0;
    // Which readings of those four forms reach a candidate, unlisted: 1, the default, whole words and glued ones only (a joined or
    // stripped reading is dropped, as a tiny call's is); 0, every reading. Joined pieces of grid squares (CM 96AX), of serial numbers
    // and of fragments (A 9E, E 7L) make these forms far more often than a station does.
    double form_whole_words = 1.0;
    // A word of CW that is a keyword run onto 5NN (R5NN, TU5NN, UR5NN, K5NN: is_keyword_report), unlisted, needs a counted signed
    // reading, when not 0: a runner's UR 5NN or TU 5NN read as one word in every exchange passes any bar of repeats.
    double keyword_report_signed = 1.0;
    // In the arbitration between near variants, an unlisted call of those four forms holds a rival back only once it is reported,
    // that is once it has passed its own bar, when not 0: a candidate that cannot be reported holds nothing back, and one that has
    // reached its bar holds and defends at its full points, as any call. Its defense is never weighed down, so its readings are
    // never left out of its own pooled support by a weaker rival. Without it, on the 2026-11-18 CWT, E5EB (never reported) held
    // G5EB and junk candidates of these forms held S58M and others. Heuristic (calls-list-1's review; appendix A.12).
    double form_rival_reported = 1.0;
    // ReadOptions::cq_event.
    double cq_event_signed = 1.0;
    // ReadOptions::joined_periodic; on since call-form-1.
    double joined_periodic = 1.0;
    // ReadOptions::x_as_tu; on since call-arb-1: on the 2026-11-18 CWT W3RJ (116 RBN skimmers) was withdrawn for XW3RJ (2), its
    // TU W3RJ run together, and listed again only at 3 455 s on 40 m.
    double x_as_tu = 1.0;
    // A transmission read both as a fragment's whole word and as a joined reading that starts with it (K4VR T: K4VR at 1 point,
    // K4VRT at joined_points; CallReading::covers) counts, in the comparison of the two calls as near variants (held_at), 3, the
    // default: for the longer only, the fragment's occurrence left out, when the longer has points of its own at this place
    // outside the transmissions it covers, else for both; 1: for the longer only, always; 2: for neither, unless neither then has
    // any points, when both count; 0: for both, each at its points (the fragment wins every such transmission, 1 against 0.75).
    // The report test is unchanged. Heuristic, chosen by measurement (call-arb-1): 1 lost window-confirmed calls read with a stray
    // letter after them (W6SX E, HC5A M), and covering a shorter joined reading too (K 4VR T) lost more (HB9T, KZ8R, K8BZ).
    double joined_covers = 3.0;
    // Points the longer call needs at the place outside the transmissions it covers for joined_covers 3 to take them: more than
    // one reading, two joined ones at least (1.5). Heuristic (review of call-arb-1: above 0, any one reading of the longer call took
    // a real call's transmissions; at 1.0, one whole word still did, the reviewer's probe W1AW T against one QRZ W1AWT). Also the
    // extension and element rules' bar on the longer call's points (extension_ratio, element_ratio).
    double covers_own_points = 1.5;
    // Points an unlisted call of three characters (one letter, a digit, one letter: a 1x1, N4A, W6S, K1A; is_short_call) needs to
    // be reported, as pooled or local points are tested: short_points_signed when some occurrence counted had the role Sender (DE
    // N4A, CQ ... N4A, N4A K), else short_points; the rules for any call (points_framed, points_bare, tiny_points) still apply, so
    // 0 leaves the bar as it is. Only 0.63% to 0.73% of the calls the RBN spots have three characters (measured; call_length_nats),
    // against 20.0% with four, while fragments of longer calls read as this form (K7U from K7UT, summed over scattered places).
    // CW Skimmer's practice in kind (more repeats for a less common pattern; RBN 2021). Heuristic, chosen by measurement
    // (call-short-1).
    double short_points = 3.0;
    double short_points_signed = 2.0;
    // A call with the shape of a number sent in cut digits (is_cut_number_form: 2T7A, 3N4D, 5A3BOB; A for 1, N for 9, T for 0, as
    // the CWT's members' numbers are sent): 2, the default, unlisted, it needs cut_number_points_signed when some occurrence counted
    // had the role Sender, else cut_number_points, as the 1x1's bar works (short_points); 1, from a list only; 0, as any call. Not
    // a signed reading required: a DX station running the CWT (CQ CWT 8T2BH) never signs by the Role rule, and a call heard often
    // enough is reported (the owner's ruling, review of call-short-1). Measured (call-short-1): outside 9A, 7N and 8N, 4 of the
    // 11 370 base calls three or more RBN skimmers spotted on 2026-11-17, 2026-11-18 and 2017-08-21 have it (5A1AL, 5N80Y, 5T5T,
    // 9N1HA), while the replays of the 2026-11-18 CWT reported 27 such strings. The bar, chosen by measurement on that CWT (review of
    // call-short-1): 3, 4 and 5 points remove 7, 10 and 13 of the 25 numbers a signed reading required removed, with no window-confirmed
    // call lost and no generated false call added; 5, the lowest to remove most. The runners' own numbers (2T7A, 3N7N), read in every
    // exchange, pass any bar of several repeats. Heuristic.
    double cut_number_form = 2.0;
    double cut_number_points = 5.0;
    double cut_number_points_signed = 2.0;
    // ---- The evidence each form's bar weighs (calls-form-3). The owner (2026-11-22): "I don't see why unusual calls such as N1MM
    // should necessarily need to have the same evidence as very short calls such as N4K, they are special in different ways." And
    // his ruling on it: evidence adjusts a form's bar, and no reading of a real call's shape is excluded outright. Each rule is for an
    // unlisted call of its form, at the form's setting 2; at 0 each bar counts every occurrence at its points, the rule before.
    //
    // Truncation forms, the 1x1 (is_short_call) and the prefix-digit form: what goes wrong is a fragment of a longer call (DL3I
    // read L3I, N3QE read N3Q). At 1 an occurrence that a reported call containing the call (a substring: L3I of DL3I, N4K of
    // KN4KX) has an occurrence of its own (not only named by another: Occurrence::own) within truncation_hz and truncation_s of
    // counts toward the form's bar (short_points,
    // prefix_digit_points) at contained_weight times its points, and lowers the bar as signed only when no such call contains it;
    // an occurrence elsewhere counts in full. A fragment read often enough is still reported. When a call is reported, a reported
    // fragment it now contains is withdrawn if the containment alone makes it fail, and when a call is withdrawn, the fragments it
    // contained are judged again. truncation_hz measured: of the 399 readings of the 1x1 and prefix-digit calls `main` reported that
    // the RBN judge calls misread or unknown and that lie within 150 Hz and 120 s of a reported call containing them, 376 lie within
    // 1 Hz of it and 382 within 10 Hz (the rest spread to 130 Hz, where a pileup's callers lie too), on the replays of 2026-11-17,
    // 2017 and 2026-11-18. truncation_s and contained_weight heuristics, chosen by measurement (A.12): 30 s and a weight of 0.75
    // lost K1LGQ (window-confirmed) to its fragment K1L, 0.25 lost N4N (spotted that day); 600 s changed nothing.
    double truncation_evidence = 1.0;
    double truncation_hz = 10.0;
    double truncation_s = 120.0;
    double contained_weight = 0.5;
    // Words of CW (ParsedCall::cw_word, the 5NN words: R5NN, DJ5NN): what goes wrong is the report run onto a word (UR 5NN read
    // UR5NN). Every occurrence counts toward the bar (cw_word_points, cw_word_points_signed).
    // ---- Short busts (short-busts-1).
    //
    // Pooling across places (pool_places) only for a call that chance text makes rarely: nats, its characters costing at least
    // pool_min_nats as noise text (noise_text_nats: E5E 9.08 nats, K1A 11.16, KR8L 16.04). Any other
    // unlisted call is judged on its support at one place at a time (the occurrences within same_place_hz, 300 Hz, of one of its
    // occurrences, those a variant holds left out: a place reaches 300 Hz either side of that occurrence, so readings up to 600 Hz
    // apart can count together), as CW Skimmer counts a call's repeats per decoder in kind; a listed call always pools. 0
    // pools every call, the rule before. Pooling assumes the readings at different places are one station; for a string that
    // noise tracks and misread text give at scattered places across the band (E5E read at 18 places in an hour, never confirmed),
    // they are not. A heuristic threshold, chosen by measurement (A.12).
    double pool_min_nats = 12.5;
    // Truncation (truncation_evidence) for every unlisted call, when not 0: an occurrence that a reported call starting or ending
    // with it (WB4HR in WB4HRL, K0FUX in IK0FUX) has an own occurrence within truncation_hz and truncation_s of counts at
    // contained_weight toward the general bars (points_framed, points_bare, points_named, tiny_points), as it already does toward
    // the 1x1's and the prefix-digit form's (which keep any substring). The bars of the cut-number, unusual, CW-word, special and
    // dit-run forms still count every occurrence in full, a contained signed one lowering them (a limitation, A.12). 0: the 1x1
    // and prefix-digit forms only, the rule before. Heuristic (A.12).
    double truncation_all = 1.0;
    // A call made only of letters of dits (is_dit_run: E, I, S, H and 5; E5E, E5I, EE5E, S55S): what noise tracks and the error sign
    // (eight or more dits, sent in runs the decoder splits at its gaps) read as. At 2, unlisted, it needs dit_run_points, or
    // dit_run_points_signed with a counted signed occurrence, and it is judged at one place, never pooled; at 1 it is reported from a
    // known-call list only, as the other forms' 1; at 0 it is as any call of tiny pieces (tiny_points). Measured (A.12): no such call
    // was confirmed on the 23 real recordings, ours or CW Skimmer's, while the RBN spots real ones (S55S, EI5HE); the bars are the
    // other forms' (unusual_points), heuristics.
    double dit_run_form = 2.0;
    double dit_run_points = 4.0;
    double dit_run_points_signed = 3.0;
    // ---- The CQ flag (cq-flag-1; CallReading::cq, CallRow::cq), read into the list's column `cq` only: it changes no call.
    //
    // ReadOptions::cq_max_gap_spaces (word spaces), 10 by default: a heuristic chosen by measurement on the 25 D1a recordings among 3,
    // 5 and 10, the calls it unflags the most often unconfirmed (12 of 22; A.12). read_calls's own default 0.
    double cq_max_gap_spaces = 10.0;
    // ---- Prefix busts, merged symbols, answerers' CQ flags (calls-trunc-1; the owner's blind ear copy of clip set A). Each a setting;
    // at 0 the rule before.
    //
    // ReadOptions::join_longest: only the longest of the joined readings from one first word (a variant).
    double join_longest = 1.0;
    // When above 0, a call L that extends a call F (L starts with F, and adds characters other than only K and R, and other than a
    // tiny word: E, T, I, EE, TT, IE, EI, ET, TE, the strays a decoder scatters) holds F at a place when L's points there (within
    // truncation_hz and window_s, leaving out L's joined readings that cover F as a whole word: S55S OK, S55SOK) reach
    // covers_own_points and at least extension_ratio times F's points within window_s over the band outside the transmissions those
    // readings of L also read (time overlap within truncation_hz): one transmission read as both counts for L, and F keeps the
    // readings where L's tail was absent, wherever they lie (a call reported on its own carrier is not held where a runner names it).
    // Then F does not hold L there. At 1, a majority over the
    // transmissions where the two readings differ, ties to L: derived for equal chances of a tail lost (a fade, a reading before the
    // last letter, a word space inside the call) and of letters added that make a longer call; the chances are not measured.
    double extension_ratio = 1.0;
    // A `$` (...-..-) is V and U (...- ..-) with their letter space lost, as an X is T and U (x_as_tu): when not 0, a word with a `$` in
    // it (KC1Y$, which ends the word KC1Y) is also read with the `$` as V U, each such reading stripped (stripped_points); at 2 also as
    // S X (... -..-), its other split into two letters. The `$` only: a heuristic (A.12).
    double merged_split = 1.0;
    // ReadOptions::cq_after_call; on by measurement (A.12).
    double cq_after_call = 1.0;
    // ReadOptions::cq_glue; on by measurement (cq-glue-1, A.12): on the 33 real logs three real calls ending in CQ are shown in place of
    // three false fronts, and nothing else changes but one call first shown 17 s later.
    double cq_glue = 1.0;
    // ---- Busts at the level of Morse elements (calls-elem-1; the owner's ear on clip set A: elements lost in a fade at one letter).
    // Each a setting; at 0 the rule before.
    //
    // When above 0, a call L whose elements hold an unlisted call S's as a run (element_cut: each letter's dots and dashes with its
    // letter gaps; S's run may start and end inside one of L's letters, W5E in W5WMQ, B0T in E70T), S not a run of L's characters,
    // holds S at a place when L's points there (within truncation_hz and window_s) reach covers_own_points and at least
    // element_ratio times S's points within window_s over the band outside the transmissions those readings of L also read (time
    // overlap within truncation_hz), as extension_ratio weighs a tail; then S does not hold L there. At 1, the extension rule's
    // majority, ties to L: derived there for equal chances of elements lost and added (q = s), a cautious choice; the evidence that losses
    // are the likelier is indirect (A.12). A pair that is also a variant is held only at its own need too (held_at). The
    // relation: the element kind of highest likelihood ratio against chance (A.12). On by
    // measurement: over the 25 D1a recordings no confirmed call lost, 16 likely-false calls fewer (A.12).
    double element_ratio = 1.0;
    // ---- The CQ stratum's busts (cq-false-1; D1a's RBN part). Each a setting; at 0 the rule before.
    //
    // When not 0, a tail that is a tiny word (E, T, I, EE, TT, IE, EI, ET, TE: the strays adds_tail exempts) counts for the extension rule
    // too (extension_ratio), with only the longer call's occurrences that hold a whole or glued reading weighed (Occurrence::word): the
    // tail read inside one word with the call, no word space between (W8UE, N0ZT), where a stray is a word of its own (W6SX E, a join).
    // The stripped reading (a last E, T or K off) gives the shorter call a reading of every such word, so without this the two tie or
    // the shorter wins (A.12). On by measurement over the 25 D1a recordings (at extension_tiny_ratio 1.5): our CQ-flagged false calls
    // 8 to 6, confirmed 1 589 to 1 591, D1b unchanged (A.12).
    double extension_tiny_tail = 1.0;
    // The ratio the tiny tail's extension rule needs in place of extension_ratio: the longer call's whole and glued points on the carrier
    // at least this many times the shorter's own (review of cq-false-1: at 1 a stray glued on in as many transmissions as the call
    // was read clean took its place, W1AWT holding W1AW for 83 s). Any ratio above 1 keeps the real call at equal counts; 1.5 is
    // covers_own_points's value, reused, a heuristic chosen after 2 was measured to lose N0ZT (post hoc: one call against 2; A.12).
    double extension_tiny_ratio = 1.5;
    // ---- The CQ stratum's busts, continued (cq-false-2). Each a setting; at 0 the rule before.
    //
    // When not 0, a call read as a whole word right beside a longer copy of it (the word before or after it, past stray E, T, I: K3XY
    // K3XYZ, K3XYZ K3XY), that copy a call that starts with it and adds a tail (adds_tail, or a tiny word with extension_tiny_tail),
    // is also read as the longer call at its own times, a stripped reading (stripped_points) that counts as a word for the tiny tail's
    // rule (Occurrence::word): one call sent twice in one over (a pause of at most pair_max_gap_spaces word spaces between the
    // copies), one copy short (CallReading::paired). A longer copy takes one paired reading at most (the short copy before it, else
    // the one after it), none with the same short copy on both sides of it (K3XY K3XYN K3XY) or a sign-off glued on (KA1RXK). The extension rule then weighs the two, the
    // shorter's copy one transmission with this reading (A.12). On by measurement over the 25 D1a recordings: our CQ-flagged false
    // calls 6 to 5, confirmed calls unchanged, D1b unchanged (A.12).
    double pair_copies = 1.0;
    // Word spaces (7 dits each, the dit the shorter word's duration over its length in dits): the longest pause between the two copies
    // for pair_copies, one over; 0 no bound. A heuristic, cq_max_gap_spaces's 10 reused (ReadOptions::pair_max_gap_spaces).
    double pair_max_gap_spaces = 10.0;
    // ---- Busts of a call heard elsewhere on the band (false-calls-1). Each a setting; at 0 the rule before.
    //
    // When not 0, an unlisted call C one character edit from another call V (edit distance 1) that is also one Morse element or
    // letter gap from it (edit distance 1 over element_string: W1WEF read M1WEF, the W's dot lost), or that V starts or is started by
    // (a lost or added tail: N6CHU read N6CH), is held at every place when V's points over the band within window_s of now reach
    // band_variant_ratio times C's there, and at least band_variant_min_points, and V is read at band_variant_places places or more
    // (same_place_hz-wide buckets of its occurrences' frequencies in window_s). A station searching and pouncing is read at each
    // runner's frequency, so its busts lie anywhere in the band, beyond variant_hz, where the rules at a place never meet it; a
    // runner's busts lie at its own place, where they do, and a call one edit from a runner heard elsewhere is as often another
    // station (K8RL beside K7RL). A noisy-channel choice with the band's well-read calls as the dictionary: the busts of V expected
    // over the band are e n_V, e the chance one reading of V reads C, so C read at most n_V / ratio times is no evidence of a second
    // station (A.12). The values are heuristics chosen on D1a (false-calls-1): ratio 15 of 3, 5, 7, 10, 15, 20, 30 (the net value of
    // the decision log's criterion, delays counted: 5.0, 8.0, 3.5 at 10, 15, 20), 8 places of 0, 4, 8 (0 lost K8RL, K5KV and other runners'
    // neighbors and delayed K0FX 282 s behind K0RX's CQs), the element relation over any one character edit (which lost N3AM, N2YC,
    // S53K beside N3AD, N2YO, S53R); min_points 4 never bound.
    double band_variant_ratio = 0.0;  // off (2026-12-03): see the decision log; 15 was the value chosen before the owner's rulings
    double band_variant_min_points = 4.0;
    double band_variant_places = 8.0;
    // When above 0, the band rule holds C only when V was read beside C: at least this share of C's occurrences in the window (and at
    // least one) have an occurrence of V within band_coincide_hz and band_coincide_s (start to start): the station misread was on the
    // air there and then. 0: no such requirement (the rule as first measured).
    double band_coincide_share = 0.0;
    double band_coincide_hz = 300.0;
    double band_coincide_s = 120.0;
    // ---- Final reports (final-reports-1). The owner (2026-12-03): "How will you ever retract a call that has already been reported
    // out on the telnet server?" A report is final; a real call first reported more than 60 s late counts as lost.
    //
    // When not 0, the default, a reported call is never taken off the list: a rival that later holds it at its place or beats it at
    // the rival's, and a longer call reported later that contains it (truncation_evidence), leave it reported (the withdrawal log
    // still says when and why it would have left). Such a call no longer weighs its fragments down as a reported call containing
    // them, and they are judged again, as after a withdrawal, until it stands again. 0: the rule before, a reported call that loses
    // leaves. On by the owner's ruling; the holds below by measurement (final-reports-1: D1a and the held-out set, every call ever
    // shown counted).
    double final_reports = 1.0;
    // With final_reports, a call that passes its report test is held before it is reported, and reported only if it passes again
    // when the hold ends, as the withdrawal tests judge it: not held at the place it passed at by a near variant, and standing on its
    // support where nothing holds it (stands, containment weighed). A call that fails then is not reported, and is held anew when it
    // next passes. Holds are in s of the readings' time (settle_s behind the stream); every track's words that end within the hold
    // have been read when it ends. The hold of a call is the larger of the free hold and the largest of the relations' holds below
    // that it has, when it passes, with a candidate that has points near it (a rival whose evidence could later take it off)
    // (hold_for). Each 0: no hold.
    //
    // The free hold, s: the larger of hold_free_s and hold_copies times the length of the reading that passed it, s: the call's next
    // copy (a call is sent twice in a row, and a misread copy is often followed by a clean one, which main's tie rule then preferred:
    // CC3M KC3M, 37 of main's 102 withdrawals of false calls, shown a median 5 s). One copy and the word space after it is about 1.2
    // copies at 5 to 7 characters a call (derived); 2 a heuristic margin (1.5, 2 and 3 measured alike). Only for a call with fewer
    // than hold_copies_below points at its place (same_place_hz) when it passes, one that passed on support from other places: the
    // report bar (points_framed, points_bare; the strictness, 3 by default), so a call its place alone has not passed (the tie rule's
    // false calls had a median of 1 point at their place when reported, its real ones 2, at the bar of 2 then; measured). 0: every call.
    double hold_free_s = 0.0;
    double hold_copies = 2.0;
    double hold_copies_below = kStrictnessDefault;
    // Points: when above 0, a rival sets its relation's hold only when its rule would take the call off were the rival read this many
    // points more at the place, by the rule's own test exactly (the carrier rules' ratio to the call's own points included): 1, one
    // whole-word reading, the rival's next (the form derived from the rules' tests; the value measured: 1 and 1.5 alike on D1a, the
    // smaller taken, 0.5 and 2 less; final-reports-1 after its review). 0, any rival with points there.
    double hold_reach = 1.0;
    // Points: when above 0, the carrier relations' holds (extension, element) are set by a longer call with at least this many points
    // on the carrier (truncation_hz, window_s), whatever its ratio to the call's own points: a heuristic in place of the rules' test.
    // Off: 1 measured a little worse than the exact test on D1a (V +8.0 against +8.5), 1.5 and 2 less.
    double hold_carrier_points = 0.0;
    // s: a rival within variant_hz one character edit from it, neither the start of the other (the variant rule at distance 1). Off:
    // main's withdrawals by this rule were mostly of real calls (13 false, 10 confirmed, 13 real by others on D1a), and holds by it
    // cost more than they gained at 20 s (measured).
    double hold_variant_s = 0.0;
    // s: a rival on its carrier (truncation_hz) that starts with it and adds a tail (the extension rule), or whose Morse elements hold
    // its own as a run (the element rule): main's withdrawals by these rules were mostly of false calls (16 false, 5 confirmed, 2 real
    // by others on D1a). 20 s a heuristic: 20, 30 and 45 s measured alike, 10 s less (the shortest of the best taken). In seconds, not
    // dits: what the hold waits for is the rival's next transmission on the carrier, the station's next over (its next CQ or its reply),
    // set by the operators' turn-taking, not by the keying speed (main withdrew by these rules a median 11 s and 82 s after the
    // report, measured). The copies hold, which waits for the next copy within one over, scales with the speed (reading lengths).
    double hold_extension_s = 20.0;
    double hold_element_s = 20.0;
    // s: a rival within variant_hz that contains it past its start (K0FUX in IK0FUX: truncation_evidence's containment). Off (main
    // withdrew 1 false call and 4 real ones so on D1a).
    double hold_fragment_s = 0.0;
    // A rival counts for the hold only with at least this share of the call's own points at the place (variant_hz), when above 0.
    double hold_rival_share = 0.0;
};

// ---- Strictness (strictness-1; the owner's ruling of 2026-12-04: D1a parity is judged at matched strictness, and strictness is an
// app setting whose default is his choice)
//
// One number, in points: the report bar an unlisted call must reach, as repeats heard (a whole word 1 point, a stripped reading
// stripped_points, a joined one joined_points). It sets the general bars together: points_framed, points_bare, points_named and
// tiny_points, and hold_copies_below, which is "the report bar" by its definition (a call with fewer points than the bar at its own
// place is held for its next copy). Every other setting stays: the bars of the special forms (short_points, unusual_points and the
// like) apply on top of it, and so at a strictness at or above theirs they no longer bind. A listed call's bars (points_known,
// points_known_bare, tiny_points_known) do not change, since the list is evidence of its own, except that none is left above S: a
// listed call never needs more than an unlisted one (points_known_bare and tiny_points_known become the smaller of their defaults, 2,
// and S, which binds below 2). The range and the default (kStrictnessDefault, 3, the owner's choice of 2026-12-05) are defined above
// CallSearchConfig, whose general bars default to it, so kStrictnessDefault leaves a default configuration as it is.
// Heuristic: one bar for framed and bare calls alike, as the defaults have it; the measured curve is in checkpoint 6's record.
// The value clamped to [kStrictnessMin, kStrictnessMax] and rounded to the nearest kStrictnessStep; a value that is not finite
// gives kStrictnessDefault.
double sanitized_strictness(double points);
// Sets config's general report bars to `points` (sanitized_strictness), as described above.
void apply_strictness(CallSearchConfig& config, double points);
// The strictness a configuration has: its points_framed (apply_strictness sets the bars together).
inline double strictness_of(const CallSearchConfig& config) { return config.points_framed; }

// Why a reported call left the list, or would have under final_reports (CallSearch::set_withdrawal_log).
struct Withdrawal {
    std::string base;      // the call taken off
    std::string rival;     // the call that held it, beat it, or contains it
    // What decided: variant (one edit), far (two edits, far_variant_ratio), short (short_variant_ratio), prefix (one the start of the
    // other, no closer by spelling), listed (known_rival_factor), tie, extension (extension_ratio), element (element_ratio), band
    // (band_variant_ratio), fragment (truncation_evidence); "+covers" when joined_covers changed the points weighed.
    std::string rule;
    bool own_reading = false;  // decided at a reading of its own (held there), else at a reading of the rival (beaten there)
    bool kept = false;         // final_reports: it stays on the list
    double at_s = 0;           // s, stream time of that reading (its end)
    double freq_hz = 0;        // Hz, the place
    double points = 0;         // its points against the rival there, as weighed; a fragment's: 0
    double rival_points = 0;
};

// A call passing its report test under final_reports with a hold (CallSearch::set_hold_log): when it passed, the hold it took and the
// rival that set it, and later whether it was reported when the hold ended.
struct HoldEvent {
    std::string base;
    std::string event;       // "pass": it passed and is held; "report": reported at the hold's end; "drop": failed then
    double at_s = 0;         // s, stream time (readings' time)
    double hold_s = 0;       // s, the hold it took
    std::string relation;    // the rival's relation (variant, extension, element, fragment), or "free"
    std::string rival;
    double points = 0;       // its points and the rival's within variant_hz of its place at the pass
    double rival_points = 0;
};

// A base call whose every character is E, I, S, H or 5, letters of dits only (CallSearchConfig::dit_run_form).
bool is_dit_run(std::string_view base);
// nats: the cost of a call's characters as noise text, the sum of noise_char_nats over them (CallSearchConfig::pool_min_nats).
double noise_text_nats(std::string_view base);
// A call's Morse elements, each letter's dots and dashes, letters separated by '|' (a letter gap): W5E ".--|.....|."; empty when a
// character has no code.
std::string element_string(std::string_view base);
// Whether `shorter`'s elements are a run of `longer`'s, shorter and not a run of its characters (the run starts or ends inside a
// letter: W5E in W5WMQ, N7V in KC7V, B0T in E70T). CallSearchConfig::element_ratio.
bool element_cut(std::string_view shorter, std::string_view longer);

// One line of the list.
struct CallRow {
    std::string call;         // what to show: the base call, or its most common form with a slash, seen at least twice
    std::string base;
    double freq_hz = 0;       // Hz from the span's center, at the latest reading where it was not named by another
    double first_s = 0;       // s, stream time of its first reading
    double reported_s = 0;    // s, stream time of the end of the reading that reported it; the list shows it at least settle_s later
    double last_s = 0;        // s, stream time of its latest reading
    // s, stream time of the end of its latest occurrence with a reading not named by another (Role::Named) within same_place_hz of
    // freq_hz: when the station itself was last heard where the row places it; -1 for none within the evidence window (window_s). The
    // app's calls on the waterfall go by it, since a reading that names the call elsewhere moves last_s but not freq_hz.
    double heard_s = -1;
    std::uint32_t count = 0;  // readings, one per transmission
    double points = 0;        // the best support it has had at one place
    bool known = false;       // on the known-call list
    bool heard = false;       // some reading was not named by another: the station itself was heard
    // Some reading had the role Sender (signed): after DE, CQ, TEST and the like, or before K, KN, AR and the like (Role). Unlike an
    // occurrence's framing, a word named by another does not set it. Every reading counts, at any place and time, held by
    // a variant or not, so that it never goes back to false. The CSV's column `framed`; is_signed reads it.
    bool framed = false;
    // Some reading of it was read as the station calling CQ (CallReading::cq), at any place and time, held by a variant or not, so
    // that it never goes back to false: the CSV's column `cq`. A heuristic, for comparison with CW Skimmer's CQ-tagged spots and the
    // Reverse Beacon Network, which spots only stations calling CQ; nothing the stage decides reads it.
    bool cq = false;
    // Some reading of it was read as the sender after DE (CallReading::de), likewise: the CSV's column `de`, for comparison with CW
    // Skimmer's spots tagged DE (D1a's strata: CQ; DE and not CQ; neither). Nothing the stage decides reads it.
    bool de = false;
};

// Whether the call signed: some reading of it had the role Sender (CallRow::framed). The list's option "signed calls only" shows these
// rows alone; by default every row is shown, signed, bare or named, as CW Skimmer lists every call (the owner's ruling, 2026-11-18).
inline bool is_signed(const CallRow& row) { return row.framed; }

// Where a call was read (CallSearch::reported_spans): its track, the stream times of the first and last symbols the reading came from,
// and the call as read (CallReading::full).
struct CallSpan {
    std::uint32_t track_id = 0;
    double start_s = 0;
    double end_s = 0;
    std::string call;
};

class CallSearch {
public:
    explicit CallSearch(CallSearchConfig config = {}, std::shared_ptr<const KnownCalls> known = nullptr);

    // A new known-call list, or none, from now on: every call held is marked listed or not by it (its rows too), and is judged so at its
    // next reading. What has been reported stays until a reading takes it back; a reading of a form from a list only (a
    // form's setting at 1, CallSearchConfig::unusual_form and the like) refused before is not read again.
    void set_known(std::shared_ptr<const KnownCalls> known);
    const std::shared_ptr<const KnownCalls>& known() const { return known_; }
    // A new strictness (apply_strictness) from now on: each call is tested against the new bars at its next test. What has been
    // reported stays reported (final_reports); a call held is judged at its hold's end by the new bars.
    void set_strictness(double points);
    double strictness() const { return strictness_of(config_); }

    void apply(const TrackEvent& event);
    void apply(const DecodedTextEvent& event);
    // The stream's clock, s: reads what has settled.
    void advance(double now_s);
    void apply(const StreamClock& clock) { advance(clock.time_s); }
    // The stream ended: reads everything.
    void finish();

    // The calls reported so far, in the order they were reported. A call that lost to a variant has left.
    const std::vector<CallRow>& calls() const { return rows_; }
    // Changes when rows are added or removed; otherwise only their values do.
    std::uint64_t version() const { return version_; }
    // Reported, then taken back for a better-supported variant.
    std::uint64_t withdrawn() const { return withdrawn_; }
    // Called for every reading, with its track's frequency, Hz (for looking into a run: kz4ap-calls --readings).
    void set_reading_log(std::function<void(const CallReading&, double)> log) { reading_log_ = std::move(log); }
    // Called for every withdrawal, and under final_reports for every one that would have been (kz4ap-calls --why).
    void set_withdrawal_log(std::function<void(const Withdrawal&)> log) { withdrawal_log_ = std::move(log); }
    // Called at each hold's start and end (kz4ap-calls --holds).
    void set_hold_log(std::function<void(const HoldEvent&)> log) { hold_log_ = std::move(log); }
    // Calls passed and held, not yet reported (final_reports' holds).
    std::size_t pending() const { return pending_.size(); }
    // Every candidate still held, reported or not, as rows (for looking into a run: kz4ap-calls --candidates).
    std::vector<CallRow> candidates() const;
    // The near-variant index's entries, its deletion keys and its ordered bases (for tests: they leave with pruned candidates).
    std::size_t index_entries() const { return near_index_.size() + bases_.size(); }
    // Every reading of every call reported now, each where it was read (word-gap-2: so that the text shown can read it as that call,
    // one whole word, call_word_edits): a call taken back takes its spans with it. In the order of the rows, then of the readings.
    std::vector<CallSpan> reported_spans() const;
    // The tracks whose reported calls' spans changed since the last call (a reading of a reported call, a call reported or taken back),
    // each with all its spans now (none: no span left), in order of track id: what the app's list takes each tick, so that its work
    // goes with what changed, not with the session's length. A track ended more than window_s + variant_s ago lets its spans go
    // (prune), as an unreported candidate's readings go, and a live track its spans older than half an hour (kSpanHorizonS): a track's
    // spans given at a change are those it still holds.
    struct SpanChange {
        std::uint32_t track_id = 0;
        double from_s = 0;  // s of stream: the spans given are all the track's that end at or after this (older ones the stage let go)
        std::vector<CallSpan> spans;
    };
    std::vector<SpanChange> take_span_changes();
    // The spans held, reported or not (for tests: they do not grow with the session).
    std::size_t spans_held() const;

private:
    struct Occurrence {
        double start_s = 0;
        double end_s = 0;
        double freq_hz = 0;
        double points = 0;
        Role role = Role::Unknown;
        bool framed = false;
        bool own = false;   // some reading of it was not Role::Named: the station itself was heard here (CallRow::heard_s)
        std::string covers;  // CallReading::covers of a joined reading it holds, the first one
        bool sender = false;  // some reading of it had the role Sender (CallSearchConfig::short_points_signed, cut_number_points_signed)
        bool word = false;     // some reading of it was a whole or glued word (CallSearchConfig::extension_tiny_tail)
    };
    struct Candidate {
        std::string base;
        std::uint64_t made = 0;  // the order of its first reading
        bool known = false;
        bool reported = false;
        // Reported on a counted signed occurrence that no reported longer call contained (Support::clean_sender): while it stays
        // reported, containment no longer weighs it (CallSearchConfig::truncation_evidence), so containment alone never withdraws
        // it; a rival at its place still can (the re-review of calls-form-3: a 1x1 running a pileup of callers containing it).
        bool reported_signed = false;
        std::deque<Occurrence> recent;       // within window_s of the latest
        std::map<std::string, std::uint32_t> forms;  // base, or with a slash: how often
        std::uint32_t count = 0;
        double first_s = 0;
        double last_s = 0;
        double reported_s = 0;
        double freq_hz = 0;
        int freq_rank = -1;  // how good the place's reading is (CallSearch::add)
        double best_points = 0;
        bool heard = false;
        bool framed = false;
        bool cq = false;  // CallRow::cq
        bool de = false;  // CallRow::de
        bool covers = false;  // some occurrence covers a fragment (Occurrence::covers)
        // Its form's marks (ParsedCall): the forms with their own bar when unlisted (CallSearchConfig::unusual_form and the like).
        bool special = false;
        bool unusual = false;
        bool prefix_digit = false;
        bool cw_word = false;
        // Its Morse elements (element_string) and the carrier buckets it has occurrences in (CallSearchConfig::element_ratio).
        std::string elements;
        std::vector<std::int64_t> carriers;
        // final_reports' hold: s of stream when it passed and was held (-1: not held), the place, and the hold.
        double pending_s = -1.0;
        double pending_hz = 0.0;
        double hold_s = 0.0;
        double reading_s = 0.0;  // s: the length of its latest reading (hold_copies), also when it is judged again without one
        // final_reports: reported, and since lost to a rival or a containing call (CallSearch::lose): kept on the list, but no longer
        // counted as a reported call that contains a fragment (containers), until it stands again.
        bool defeated = false;
    };
    // A rival a call loses to or beats at a place (held_at): which, by what rule, and the points weighed.
    struct Beat {
        Candidate* rival = nullptr;
        std::string rule;
        double mine = 0, theirs = 0;
    };
    struct TrackText {
        std::vector<DecodedSymbol> symbols;  // kept: from the context before what has been read
        std::size_t base = 0;                // the index, in the track's whole list, of symbols[0]
        std::size_t read_to = 0;             // the whole list's index up to which words have been read
        std::size_t rewind_to = static_cast<std::size_t>(-1);  // the whole list's index of the first symbol changed behind read_to, if any
        double freq_hz = 0;
        std::uint32_t id = 0;
    };
    struct Support {
        double points = 0;
        bool framed = false;
        bool named = false;  // a whole or glued word named by another (CallSearchConfig::points_named)
        bool sender = false;  // some occurrence counted is Occurrence::sender
        // What the truncation forms' bars weigh (CallSearchConfig::truncation_evidence): every occurrence, a contained one at
        // contained_weight (truncation_points; clean_sender, a signed one not contained).
        double truncation_points = 0;
        bool clean_sender = false;
    };

    void read_track(TrackText& track, bool all);
    // The words [from, to) just read again with each `$` among them split into two letters (CallSearchConfig::merged_split).
    void read_merged(TrackText& track, const std::vector<Word>& words, std::size_t from, std::size_t to, const ReadOptions& options);
    void add(const CallReading& reading, TrackText& track);
    void evaluate(Candidate& candidate, double freq_hz, double now_s);
    // Whether `well_read` holds `call` over the band at time t (CallSearchConfig::band_variant_ratio): their points in [t - window_s, t],
    // well_read's places, and the share of call's occurrences that well_read was read beside (band_coincide_share). call_points: call's
    // points in that window, computed once by the caller.
    bool band_holds(const Candidate& well_read, const Candidate& call, double call_points, double t) const;
    // A call's points in [t - window_s, t] (the band rule's window, one-sided so that a judgment at a past reading counts no later one).
    double band_points(const Candidate& c, double t) const;
    // Whether `longer`, extending `fragment`, holds it at this place (CallSearchConfig::extension_ratio).
    bool extension_holds(const Candidate& longer, const Candidate& fragment, double freq_hz, double now_s) const;
    // Whether `longer`, holding `fragment`'s elements, holds it at this place (CallSearchConfig::element_ratio).
    // ratio: element_ratio, or for a pair that is also a variant the larger of it and the variant's need.
    bool element_holds(const Candidate& longer, const Candidate& fragment, double freq_hz, double now_s, double ratio) const;
    // The two sides of those rules at this place: the longer call's points within truncation_hz and window_s (with covers, leaving
    // out its joins that cover the fragment as a whole word), and the fragment's points within window_s over the band outside the
    // transmissions those readings also read. With words_only, only the longer call's occurrences that hold a whole or glued reading
    // count (CallSearchConfig::extension_tiny_tail).
    // below: the longer call's points under which the fragment's are not computed (0 returned for them); covers_own_points when
    // negative (the rules' own bar; hold_for asks from hold_reach points lower).
    std::pair<double, double> carrier_points(const Candidate& longer, const Candidate& fragment, double freq_hz, double now_s,
                                             bool covers, bool words_only = false, double below = -1.0) const;
    // Its occurrences within within_hz of this place and window_s of now_s, on either side: now_s is the stream's present, except when
    // a withdrawal is judged at the loser's own last reading (evaluate), where a rival's later readings count up to window_s after it.
    // With forms, an occurrence a reported longer call contains is weighed down in Support::truncation_points; without, none is (cheaper).
    Support support(const Candidate& candidate, double freq_hz, double now_s, double within_hz, bool forms = false) const;
    // CallRow::heard_s for this candidate.
    double heard_at_place_s(const Candidate& candidate) const;
    bool passes(const Candidate& candidate, const Support& s) const;
    // Whether a call of these marks is reported from a known-call list only (a form's setting at 1, CallSearchConfig::unusual_form
    // and the like).
    bool listed_only(std::string_view base, bool special, bool unusual, bool prefix_digit, bool cw_word) const;
    // Whether an unlisted call of a form with its own bar holds no rival back yet (CallSearchConfig::form_rival_reported).
    bool holds_nothing(const Candidate& candidate) const;
    // The reported calls that contain this unlisted 1x1 or prefix-digit call, when its bar counts only occurrences they do not
    // contain (CallSearchConfig::truncation_evidence); else none.
    std::vector<const Candidate*> containers(const Candidate& candidate) const;
    // Whether one of those calls has an occurrence within variant_hz and truncation_s of this one.
    bool contained(const Occurrence& occurrence, const std::vector<const Candidate*>& by) const;
    // An occurrence's points and marks added to a support (the forms' counted points among them).
    void count(Support& s, const Occurrence& o, const std::vector<const Candidate*>& by) const;
    // The reported 1x1 and prefix-digit calls inside this reported call that have an occurrence within truncation_hz and
    // truncation_s of `touched` (or of any of its occurrences, when null) and that fail only because it contains them, withdrawn
    // (truncation_evidence).
    void withdraw_fragments(const Candidate& longer, const Occurrence* touched, double now_s);
    // After a reading of this call (evaluate): withdraw_fragments, then recheck_fragments.
    void after_reading(const Candidate& candidate, const Occurrence* touched, double now_s);
    // After a withdrawal: the unreported 1x1 and prefix-digit calls inside the withdrawn call, judged again (truncation_evidence).
    void recheck_fragments(double now_s);
    // Whether a better-supported near variant holds the call back at this place (CallSearchConfig::variant_hz); the reported calls
    // it beats here added to beaten, when given (then every rival is weighed, not only up to the first that holds it).
    // holder: the first rival that holds it, with the rule, when given.
    bool held_at(const Candidate& candidate, double freq_hz, double now_s, std::vector<Beat>* beaten, Beat* holder = nullptr);
    // A reported call that lost (held at its reading, beaten at the rival's, or failing by containment): logged, and withdrawn
    // unless final_reports.
    void lose(Candidate& candidate, const std::string& rival, const std::string& rule, bool own_reading, double at_s, double freq_hz,
              double points, double rival_points);
    // final_reports' hold for a call passing now at this place (hold_*_s), with the relation and rival that set it.
    double hold_for(const Candidate& candidate, double freq_hz, double now_s, HoldEvent& why);
    // The holds that have run out by the readings' time `settled`: each call reported, or dropped (all: every hold, at the end).
    void end_holds(double settled, bool all);
    // Whether a reported call that loses leaves (pooled: it no longer stands, judged at its own last reading; else always).
    bool leaves(Candidate& loser, double now_s);
    // A call reported now at this place, and the reported rivals it beats there (held_at's beaten) marked lost or withdrawn.
    void report_beating(Candidate& c, double now_s, double freq_hz, const Support& at_report, const std::vector<Beat>& beaten);
    // The points, within variant_hz of this place and window_s of now_s, of the fragment's occurrences that a joined occurrence of
    // the longer call covers (one transmission: they overlap in time within same_place_hz), and of those covering occurrences
    // (CallSearchConfig::joined_covers).
    std::pair<double, double> covered_points(const Candidate& fragment, const Candidate& longer, double freq_hz, double now_s) const;
    // The call's support over the whole band (CallSearchConfig::pool_places): its occurrences within window_s of now_s, one per
    // transmission, leaving out those at places where it is held.
    // weigh: a contained occurrence weighed down (truncation_evidence); false, as if no call contained it.
    // place_hz: only occurrences within same_place_hz of it (CallSearchConfig::pool_min_nats); held: whether each of recent is held,
    // when already known.
    Support pooled_support(const Candidate& candidate, double now_s, bool weigh = true, std::optional<double> place_hz = std::nullopt,
                           const std::vector<char>* held = nullptr);
    // Whether the call pools across places (CallSearchConfig::pool_min_nats).
    bool pools(const Candidate& candidate) const;
    // Whether the call passes on the support its tests use: pooled, or for a call that does not pool, at some one place; the
    // support that passed in out.
    bool stands(const Candidate& candidate, double now_s, bool weigh = true, Support* out = nullptr);
    void report(Candidate& candidate, double now_s);
    void withdraw(Candidate& candidate);
    void update_row(const Candidate& candidate);
    void prune(double now_s);

    CallSearchConfig config_;
    std::shared_ptr<const KnownCalls> known_;
    std::function<void(const CallReading&, double)> reading_log_;
    std::function<void(const Withdrawal&)> withdrawal_log_;
    std::function<void(const HoldEvent&)> hold_log_;
    std::set<std::string> pending_;  // bases held (final_reports' holds), in order so that their end does not depend on the library
    std::map<std::uint32_t, TrackText> tracks_;  // in the order of their ids, so that the order of reading does not depend on the library
    std::unordered_map<std::string, Candidate> candidates_;
    // The candidates near a call, found without a scan of them all (the stage's cost at density): every base with up to two of its
    // characters deleted, to the bases that give it (two strings within two edits share such a key: symmetric deletion), and the
    // bases in order, for the calls a call starts or that start with it (CallSearchConfig::prefix_held).
    std::unordered_map<std::string, std::vector<std::string>> near_index_;
    std::set<std::string> bases_;
    void index_add(const std::string& base);
    void index_remove(const std::string& base);
    // The candidates with an occurrence in each carrier bucket, truncation_hz wide (CallSearchConfig::element_ratio): those on a
    // call's carrier, whatever their characters.
    std::unordered_map<std::int64_t, std::vector<std::string>> carrier_index_;
    std::int64_t carrier_bucket(double freq_hz) const;
    void carrier_add(Candidate& candidate, double freq_hz);
    void carrier_remove(const Candidate& candidate);
    // Every other candidate within two edits of this one, or starting it, or starting with it, and with element_ratio those with an
    // occurrence within truncation_hz of freq_hz, in the order of their first readings.
    std::vector<Candidate*> near_candidates(const Candidate& candidate, double freq_hz);
    std::vector<CallRow> rows_;
    std::uint64_t version_ = 0;
    // Every reading accepted, by base (reported_spans); `given`: how many of them (from the first) track_spans_ holds, for a base
    // reported at the last take_span_changes.
    struct BaseSpans {
        std::vector<CallSpan> spans;
        std::size_t given = 0;
    };
    std::unordered_map<std::string, BaseSpans> spans_;
    std::set<std::string> given_bases_;  // the bases whose spans were given (reported at the last take_span_changes)
    std::unordered_map<std::uint32_t, std::vector<std::pair<std::string, CallSpan>>> track_spans_;  // the given spans by track, with their bases
    std::set<std::uint32_t> span_changed_;                    // tracks whose given spans changed since the last take
    std::unordered_map<std::uint32_t, double> track_ended_s_;  // ended tracks with spans: when they ended, s of stream
    // s: a live track's spans older than this go (prune); about a row's 4 000 symbols at 2.5 a second (27 min). Heuristic.
    static constexpr double kSpanHorizonS = 1800.0;
    double last_prune_spans_s_ = -1e300;  // s of stream: the last prune, which let go the spans ending before it less kSpanHorizonS
    std::set<std::string> spans_pending_;  // bases with a reading since the last take
    std::uint64_t taken_version_ = static_cast<std::uint64_t>(-1);  // version_ at the last take: the rows then
    void ungive_spans(const std::string& base);  // a base's given spans leave their tracks
    std::uint64_t withdrawn_ = 0;
    std::uint64_t made_ = 0;
    double now_s_ = 0;
    double last_read_s_ = 0;
    double last_prune_s_ = 0;
    std::vector<std::string> recheck_;  // withdrawn calls whose fragments are to be judged again (recheck_fragments)
};

// The word spaces that make each span read as its call, one whole word, in a track's shown list (texts, " " a word space, with each
// symbol's start and end, s): among the symbols other than spaces that lie within the span's times (to 1 ms), the run whose texts make
// the call; the spaces inside it dropped (a reading joined across spaces: K F0YUX), a space before its first and after its last
// (a stray letter glued on: K3XYE read as K3XY; a stripped front: EIK0HBN read as K0HBN). A span whose symbols do not hold its call
// (corrected since, or read inside one symbol) is skipped. Where two spans disagree, a drop wins: a call stays whole. word-gap-2.
struct CallWordEdits {
    std::vector<char> drop;          // per symbol: a word space not shown
    std::vector<char> space_before;  // per symbol: a letter shown after a word space, one put in where there is none
    std::size_t applied = 0, skipped = 0;
    bool any() const { return applied > 0; }
};
CallWordEdits call_word_edits(std::span<const std::string> texts, std::span<const double> starts, std::span<const double> ends,
                              std::span<const CallSpan> spans);
// The shown list with those edits applied (for a tool or a test; the app's list applies them as it shows its rows).
std::vector<std::string> with_call_words(std::span<const std::string> texts, std::span<const double> starts,
                                         std::span<const double> ends, std::span<const CallSpan> spans);

// The list as the scoring tool (training/kz4ap_proto/calls_score.py) reads it: CSV, a header line, one row per call. center_hz, when
// the radio's frequency is known, adds the absolute frequency; start_unix_ms, the stream's first sample in ms since 1970 UTC when
// known, adds first_utc and last_utc (ISO 8601); the columns stay, empty, when they are not. The last two columns, `cq` and `de`, are CallRow::cq and CallRow::de.
std::string calls_csv(const std::vector<CallRow>& rows, std::optional<double> center_hz = std::nullopt,
                      std::optional<std::int64_t> start_unix_ms = std::nullopt);

}  // namespace kz4ap::callsign
