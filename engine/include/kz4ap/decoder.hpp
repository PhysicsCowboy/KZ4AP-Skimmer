#pragma once

#include "kz4ap/types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kz4ap {

struct ImpulseSeries;  // impulse_blanker.hpp

struct DecodedSymbol {
    std::string text;   // "A", "?", "<SK>"; " " marks a word space, "*" a pattern with no Morse code
    float probability;  // the decoder's belief that text is right, 0..1
    double start_s;
    double end_s;
    // The engine's attribution (EngineConfig::attribute_pad_s; docs/signal-processing.md, section 6, "A neighbor's text"): 0 when the
    // keying this symbol was read from is the channel's own; else the id of the neighbor's track whose keying it is, heard through the
    // channel's skirt, which that track reads itself. Decoders leave it 0; the engine sets it before the text goes out.
    std::uint32_t heard_from = 0;
};

// A correction of a channel's published text (the bank and segmental decoders; Envelope and Matched never correct). The channel's
// characters form one list, indexed from 0 in the order they were published; a correction keeps the first
// from_index characters and replaces everything after them by chars. A consumer applies an update's chars first
// (appended to the list) and then its corrections, in order, clipping from_index to the list's length; chars are
// the channel's characters from from_index on as they stand after the update (so they include characters the same
// update appended after the correction was made, and any kept character after from_index). from_index is never
// past the first character whose text the correction changed, so the consumer's list is always the decoder's.
struct TextCorrection {
    std::size_t from_index = 0;
    std::vector<DecodedSymbol> chars;
    double t_s = 0;      // when the decoder made the correction, s (stream time)
    // the segmental decoder's reason: "story" (its best story changed its mind), "error sign" (a run of E's it had sent read as <HH>,
    // segmental/error_sign.hpp), or with its margins' variant "confidence" (a margin changed, the text not). The bank's: "switch", "rekey" or "timeout"; "resync" for one the BankDecoder adds when the list's text
    // changed without a correction (measured: never on the suite, 0 of 31 205; see docs/signal-processing.md
    // appendix A.8c)
    std::string reason;
    // t_s minus the start of the first replaced character, s: at most the correction reach (20 s), except for a
    // "resync", whose first replaced character can be an older kept one that a same-text replacement moved, so its
    // reach has no bound but the channel's start
    double reach_s = 0;
};

struct DecodeUpdate {
    std::vector<DecodedSymbol> chars;  // characters newly published, appended to the channel's list
    std::vector<TextCorrection> corrections;  // applied after chars, in order (always empty for Envelope and Matched)
    float wpm = 0;
    float confidence = 0;  // running average of recent character probabilities
    std::optional<double> freq_offset_hz;  // the station's offset from its channel's center, Hz, if the decoder tracks it
    // The same channel's text as its search spaced it, for the call stage, from a decoder that reads the word spaces again for what is
    // shown (the segmental decoder, SegmentalConfig::word_space; word-gap-2): its own list, indexed from 0 as chars and corrections
    // are. has_search_text false: the call stage reads chars and corrections.
    bool has_search_text = false;
    std::vector<DecodedSymbol> search_chars;
    std::vector<TextCorrection> search_corrections;
};

// The part of an update that changes the list Decoder::published_symbols() holds: the search's list where the decoder sends one
// (has_search_text), else the update's own. What the engine's track judge is told of (word-gap-2).
inline const std::vector<DecodedSymbol>& published_chars(const DecodeUpdate& u) { return u.has_search_text ? u.search_chars : u.chars; }
inline const std::vector<TextCorrection>& published_corrections(const DecodeUpdate& u) {
    return u.has_search_text ? u.search_corrections : u.corrections;
}

// A decoder's running evidence, nats, summed from the channel's start, each against key-up throughout at the channel's noise
// (a sample of key-up scores 0): what the engine reads to decide whether a track holds keyed Morse (track_evidence.hpp).
struct KeyingEvidence {
    double morse_nats = 0;     // the best Morse story: its timing and text included
    double free_key_nats = 0;  // an on-off key with no timing and no text at the same level: a two-state chain, 5 changes a second
    // The same two for the decoder's other views of the channel, each on its own evidence: the segmental decoder's narrower filter
    // scales, in the order of SegmentalConfig::filter_scales after the widest (the first kOtherStreams of them); NaN for a view the
    // decoder does not have or no longer runs (a stream dropped). The widest is the one above.
    static constexpr std::size_t kOtherStreams = 3;
    static constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
    std::array<double, kOtherStreams> other_morse_nats = {kNone, kNone, kNone};
    std::array<double, kOtherStreams> other_free_key_nats = {kNone, kNone, kNone};
};

// Decodes one channel's baseband stream into characters.
class Decoder {
public:
    virtual ~Decoder() = default;
    // samples: channel baseband; t0_s: time of samples[0].
    virtual DecodeUpdate process(std::span<const Sample> samples, double t0_s) = 0;
    // Emits any partly received character (end of input, or the track died).
    virtual DecodeUpdate flush() = 0;
    // Forgets all state (e.g. after a gap in the input).
    virtual void reset() = 0;
    // Where the signal detector says the station is, Hz from the channel's center (option 1,
    // owner decisions 2026-09-29: the detector decides which station a channel follows). The
    // engine calls it before every block. Decoders that do not track frequency ignore it.
    virtual void set_frequency_anchor_hz(double /*offset_hz*/) {}
    // The density of the noise around the channel, N0 (FS^2/Hz), from the engine's hiss estimator (the new decoder's
    // HissEstimator, viterbi/hiss.hpp; 0 before it has a frame and on exact zeros). The engine calls it before every
    // block, as it does the frequency anchor, when the decoder is the new decoder (FrontEnd::Viterbi); the other
    // decoders estimate their noise themselves and ignore it.
    virtual void set_noise_density_fs2_per_hz(double /*n0_fs2_per_hz*/) {}
    // The band's latest spectrum (SpectrumFrame::power_fs2), and the index in it of the channel's center: what stands beside the channel. The
    // engine calls it before every block that is not a replay's, when the decoder is the segmental decoder.
    virtual void set_band_spectrum(std::span<const float> /*power_fs2*/, int /*center_index*/) {}
    // The impulse blanker's series (impulse_blanker.hpp), or nullptr for none: the band's broadband pulses by channel sample. The
    // engine calls it before every block, a replay's too, when the decoder is the segmental decoder and the blanker is on; the
    // series stays valid and unchanged until the block's process() returns. Other decoders ignore it.
    virtual void set_impulse_series(const ImpulseSeries* /*series*/) {}
    // The evidence above, if this decoder has any.
    virtual std::optional<KeyingEvidence> keying_evidence() const { return std::nullopt; }
    // The text as published so far (the consumer's list above), if this decoder keeps it.
    virtual std::span<const std::string> published_symbols() const { return {}; }
    // What the last block of process() gave at the filter whose text goes out: the mean of its envelope samples' power, e^2, FS^2 (the
    // keying the decoder hears, which the engine compares between neighbors: keying_coherence.hpp). Negative if this decoder has
    // none, or the block gave no sample.
    virtual double block_envelope_fs2() const { return -1.0; }
    // The noise of that envelope's samples, sigma^2 at that filter's output from the band's hiss alone (no neighbor's leak), FS^2;
    // negative if none.
    virtual double block_noise_fs2() const { return -1.0; }
    // Whether the engine's track judge holds the track proven (TrackJudge::proven): false at a judged track's start, true once proven
    // (never false again). Not called for a track that is not judged. A decoder may search more cheaply while it is false.
    virtual void set_track_proven(bool /*proven*/) {}
};

}  // namespace kz4ap
