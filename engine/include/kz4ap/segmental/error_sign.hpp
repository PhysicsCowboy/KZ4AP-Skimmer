// The error sign sent as slow dits (error-sign-1). The owner, a fast-CW operator (2026-11-22): "What the <HH> can sometimes be,
// instead of 8 dits at the usual speed, is a number of dits (generally more than four) sent at a slower speed/spacing that the
// surrounding text. The change in speed clues the listener in to the fact that this is a completely different thing from a
// character, that it should indicate a correction instead."
//
// The search keeps one fist per over (search.hpp), so it reads such dits at the sender's speed, each gap between them a letter gap:
// a row of E's in one word ("MAR<AA> EEEEE" on his clip ear17, where he copied "MAR<AA><HH>"). On the clips and the live corpus the
// row's dits last the sender's dot (ear17: 61 to 64 ms at a 64.5 ms dot) and its gaps 2 to 4 of his dots, evenly (ear17: 171 to
// 211 ms): it is the spacing that is slow. So the sign is read after the search, on the story's symbols with their times: a run of
// single-dit letters (E) inside one word is the error sign when it holds enough dits, its gaps and its marks are even, its gaps lie
// between the sender's element gap and his word space, its marks are about his dot, and the letters before it read as text rather
// than as the E's and T's noise makes. The run is decided once something follows it (or the channel ends), so that a row still
// growing is not read before its end.
#pragma once

#include "kz4ap/decoder.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace kz4ap::segmental {

// The rule. The values were set on the owner's ear clips (ear17, ear10) and on the live decode-only corpus (build/livelog, 2026-11-22
// and 23: 301 runs of 5 or more E's, read by eye as error signs in text or as junk); docs/signal-processing.md A.8e, "Error sign".
struct ErrorSignRule {
    // dits: the fewest single-dit letters that make the sign; 0 turns the rule off (the old behavior: every E goes out as E). The
    // owner's description ("generally more than four"); 4 is a variant (heard on his clip ear10, and common in the corpus).
    int min_dits = 5;
    // dits: the most. Heuristic: twice the standard sign's 8; past it a row is a periodic interference's (the corpus: 32 in a row).
    int max_dits = 16;
    // 1: the largest gap between the run's dits over the smallest. Heuristic by the corpus: the signs in text read at most 1.47
    // (most under 1.3), a static crash's E's come at irregular times.
    double gap_ratio_max = 1.5;
    // 1: the longest mark over the shortest. Heuristic by the corpus: 1.6 left out three signs in text at 1.64 to 1.73 (a weak
    // station's marks read short in a fade); at 2 they are read, and a crash's ticks, 2.3 and more, are not. ear17 1.05.
    double mark_ratio_max = 2.0;
    // dots of the sender's speed: the mean gap's range. Heuristics: from halfway between the element gap's 1 and the letter gap's 3
    // dots in the ratio of their lengths, about 1.7, rounded down (the owner's "clearly slower" spacing; the decoder reads a gap
    // under about 2 dots as an element gap anyway), to 4, under the word space's 7 and the decoder's letter-word boundary, about
    // sqrt(3 x 7) = 4.6 dots (the owner's "shorter than a word space"). The 40 runs the corpus reads as signs: 2.2 to 3.7 dots (ear17 3.0,
    // ear10 3.6); 4.2 to 4.9 dots were a periodic interference's ticks a second apart and a fast junk track's.
    double gap_min_dots = 1.5;
    double gap_max_dots = 4.0;
    // dots of the sender's speed: the mean mark's range. Heuristic: about his dot (the corpus's 40 signs 0.73 to 1.25), a crash's tick
    // under half of it.
    double mark_min_dots = 0.5;
    double mark_max_dots = 2.5;
    // letters: the context read before the run, the sender's dot (the median of their own dots, as the decoder's speed,
    // segmental_decoder.hpp kSpeedLetters) and the share below; with fewer than context_min_letters there the run is not read.
    // Heuristics.
    int context_letters = 16;
    int context_min_letters = 8;
    // 1: the run is read only where the share of E, I and T among the context's letters is below this. English text holds 0.29 of
    // them (derived from its letter frequencies: E 0.127, T 0.091, I 0.070); the junk noise makes, 0.5 to 1 (measured on the corpus,
    // where the signs in text read 0.06 to 0.44). Heuristic.
    double context_tiny_max = 0.5;
};

// Throws std::invalid_argument for a rule that cannot be.
void validate(const ErrorSignRule& rule);

// One symbol of the list that goes out: the story's symbol, or the error sign standing for a run of them.
struct ShownSymbol {
    DecodedSymbol symbol;
    std::size_t raw_count = 1;  // the story's symbols it stands for
    bool sign = false;          // the error sign read from a run (its symbol "<HH>")
};

// Reads the story's symbols raw[from ...] into shown symbols, appended to `out`. `before`: the shown symbols for raw[0 ... from),
// read for the context; `from` must not lie inside a run of E's (raw[from - 1] is not an E). `closed`: raw's end is final, so a run
// of E's at its end is decided; otherwise it goes out as E's until something follows it. The sign's probability is its run's least.
void read_error_signs(const ErrorSignRule& rule, std::span<const DecodedSymbol> raw, std::size_t from,
                      std::span<const ShownSymbol> before, bool closed, std::vector<ShownSymbol>& out);

// Whether a run of single-dit letters is the error sign: dot_s the sender's dot (s; 0 if unknown), tiny_share the context's share of
// E, I and T, letters the context's letters.
bool is_error_sign(const ErrorSignRule& rule, std::span<const DecodedSymbol> run, double dot_s, double tiny_share, int letters);

// What a run is read against: the sender's dot (s; 0 if no letter), the share of E, I and T, and the letters read, from the last
// rule.context_letters letters shown before it (word spaces, symbols with no code and signs left out).
struct ErrorSignContext {
    double dot_s = 0.0;
    double tiny_share = 1.0;
    int letters = 0;
};
ErrorSignContext error_sign_context(const ErrorSignRule& rule, std::span<const ShownSymbol> before);

// A letter's own dot, s: its duration (first mark's start to last mark's end) over its units (a dot 1, a dash 3, 1 between elements);
// 0 for a symbol with no code or no duration.
double letter_dot_s(const DecodedSymbol& symbol);

}  // namespace kz4ap::segmental
