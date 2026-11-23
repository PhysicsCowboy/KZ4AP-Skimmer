#pragma once

#include <string_view>
#include <vector>

namespace kz4ap::morse {

// A symbol is one character ("A", "5", "?"), a prosign token ("<SK>"), or "BK": the abbreviation BK with its letters run
// together (-...-.-), one symbol of two characters of text (not a prosign).

// Dot/dash pattern for a symbol (case-insensitive), e.g. ".-" for "A".
// Returns an empty view for symbols that have no Morse code.
std::string_view encode(std::string_view symbol);

// Symbol for a dot/dash pattern. Eight or more dits decode as "<HH>" (error).
// Returns an empty view if the pattern is not a known code.
std::string_view decode(std::string_view pattern);

// Splits a word into symbols, keeping "<...>" prosign tokens whole. Text does not mark a run-together BK, so "BK" splits
// into "B" and "K": two characters, as the scorers count it.
std::vector<std::string_view> symbols(std::string_view word);

}  // namespace kz4ap::morse
