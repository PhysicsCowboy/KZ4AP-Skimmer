#include "track_table.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

TrackEvent born(std::uint32_t id, double freq_hz, float snr_db = 12.0f) {
    Track t;
    t.id = id;
    t.freq_hz = freq_hz;
    t.snr_db = snr_db;
    t.start_time_s = 1.5;
    return TrackEvent{TrackEvent::Kind::Born, t};
}

TrackEvent died(std::uint32_t id, double freq_hz = 0) {
    Track t;
    t.id = id;
    t.freq_hz = freq_hz;
    return TrackEvent{TrackEvent::Kind::Died, t};
}

std::vector<DecodedSymbol> symbols(const std::vector<std::string>& texts) {
    std::vector<DecodedSymbol> out;
    for (const auto& s : texts) out.push_back(DecodedSymbol{s, 1.0f, 0.0, 0.0});
    return out;
}

DecodedTextEvent text(std::uint32_t id, double freq_hz, const std::vector<std::string>& chars, float wpm = 0) {
    return DecodedTextEvent{id, freq_hz, symbols(chars), wpm, 1.0f};
}

}  // namespace

TEST(TrackTable, KeepsRowsInOrderOfFrequency) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(born(2, -3000.0));
    table.apply(born(3, 12000.0));
    ASSERT_EQ(table.rows().size(), 3u);
    EXPECT_EQ(table.rows()[0].id, 2u);
    EXPECT_EQ(table.rows()[1].id, 1u);
    EXPECT_EQ(table.rows()[2].id, 3u);
    EXPECT_EQ(table.live_count(), 3u);
    EXPECT_EQ(table.row_of(3), 2u);
    EXPECT_FALSE(table.row_of(9));
}

TEST(TrackTable, AppendsTextAndTakesTheLatestSpeedAndFrequency) {
    TrackTable table;
    table.apply(born(1, 500.0, 17.0f));
    table.apply(text(1, 500.0, {"C", "Q"}, 25.5f));
    table.apply(text(1, 503.0, {" ", "<SK>"}, 0.0f));  // 0 WPM: no estimate, the last one stays
    const TrackRow& row = table.rows()[0];
    EXPECT_EQ(row.text(), "CQ <SK>");
    EXPECT_FLOAT_EQ(row.wpm, 25.5f);
    EXPECT_DOUBLE_EQ(row.freq_hz, 503.0);
    EXPECT_FLOAT_EQ(row.level_db, 17.0f);
}

TEST(TrackTable, TextTailCountsSymbolsNotBytes) {
    TrackRow row;
    row.symbols = {"A", "<SK>", "B"};
    EXPECT_EQ(row.text_tail(2), "<SK>B");
    EXPECT_EQ(row.text_tail(10), "A<SK>B");
    EXPECT_EQ(row.text_tail(0), "");
}

TEST(TrackTable, AppliesCharsFirstAndThenCorrectionsInOrder) {
    TrackTable table;
    table.apply(born(1, 0.0));
    table.apply(text(1, 0.0, {"C", "Q", "X"}));
    // The consumer's rule: this update appends "Y" and then replaces from index 2 ("XY") by "DE".
    DecodedTextEvent update = text(1, 0.0, {"Y"});
    update.corrections.push_back(TextCorrection{2, symbols({"D", "E"}), 0.0, "switch", 1.0});
    table.apply(update);
    EXPECT_EQ(table.rows()[0].text(), "CQDE");
}

TEST(TrackTable, ClipsACorrectionPastTheEndOfTheList) {
    TrackTable table;
    table.apply(born(1, 0.0));
    table.apply(text(1, 0.0, {"A"}));
    DecodedTextEvent update = text(1, 0.0, {});
    update.corrections.push_back(TextCorrection{5, symbols({"B"}), 0.0, "rekey", 1.0});
    table.apply(update);
    EXPECT_EQ(table.rows()[0].text(), "AB");
}

TEST(TrackTable, IgnoresTextForAnUnknownTrack) {
    TrackTable table;
    table.apply(text(7, 0.0, {"A"}));
    EXPECT_TRUE(table.rows().empty());
}

TEST(TrackTable, ADeadTrackWithoutTextLeavesAtOnce) {
    TrackTable table;
    table.apply(born(1, 0.0));
    table.apply(died(1));
    EXPECT_TRUE(table.rows().empty());
}

TEST(TrackTable, ADeadTrackWithTextStaysForItsRetention) {
    TrackTable table;
    table.apply(born(1, 0.0));
    table.apply(text(1, 0.0, {"A"}));
    table.advance(100.0);
    table.apply(died(1));
    ASSERT_EQ(table.rows().size(), 1u);
    EXPECT_FALSE(table.rows()[0].live());
    EXPECT_EQ(table.live_count(), 0u);
    table.advance(100.0 + TrackTable::kRetainEndedS);
    EXPECT_EQ(table.rows().size(), 1u);
    table.advance(100.0 + TrackTable::kRetainEndedS + 0.1);
    EXPECT_TRUE(table.rows().empty());
}

TEST(TrackTable, KeepsRetiredTracksOnlyWhenAsked) {
    TrackTable table;
    table.set_keep_retired(true);
    table.apply(born(1, 0.0));
    table.apply(text(1, 0.0, {"A"}));
    table.apply(died(1));
    table.apply(born(2, 0.0));
    table.apply(died(2));
    table.advance(1000.0);
    ASSERT_EQ(table.retired().size(), 2u);
    EXPECT_EQ(table.retired()[0].id, 2u);  // no text: it left first
    EXPECT_EQ(table.retired()[1].text(), "A");
}

TEST(TrackTable, EndOfStreamEndsEveryTrackAndRemovesNone) {
    TrackTable table;
    table.apply(born(1, 0.0));
    table.apply(born(2, 100.0));
    table.apply(text(1, 0.0, {"A"}));
    table.end_of_stream();
    EXPECT_EQ(table.rows().size(), 2u);
    EXPECT_EQ(table.live_count(), 0u);
}

TEST(TrackTable, StructureVersionMovesOnlyWhenALayoutMust) {
    TrackTable table;
    const auto start = table.structure_version();
    table.apply(born(1, 0.0));
    table.apply(born(2, 100.0));
    const auto two = table.structure_version();
    EXPECT_NE(two, start);
    table.apply(text(1, 50.0, {"A"}, 20.0f));  // moves, but the order holds
    EXPECT_EQ(table.structure_version(), two);
    table.apply(text(1, 200.0, {"B"}));  // crosses track 2
    EXPECT_NE(table.structure_version(), two);
    EXPECT_EQ(table.rows()[0].id, 2u);
    EXPECT_EQ(table.rows()[1].id, 1u);
}

TEST(TrackTablePlausibleOnly, ATrackIsListedOnlyOnceItsTextReadsAsPlausible) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 1000.0));
    EXPECT_TRUE(table.rows().empty());
    EXPECT_EQ(table.live_count(), 1u);
    EXPECT_EQ(table.opened(), 1u);
    table.apply(text(1, 1000.0, {"E", " ", "T", " ", "E"}));
    EXPECT_TRUE(table.rows().empty());
    const std::uint64_t before = table.structure_version();
    table.apply(text(1, 1000.0, {"K", "Q", "2", "R", "P"}));
    ASSERT_EQ(table.rows().size(), 1u);
    EXPECT_NE(table.structure_version(), before);
    EXPECT_EQ(table.rows()[0].text(), "E T EKQ2RP");
    EXPECT_EQ(table.live_count(), 1u);
}

TEST(TrackTablePlausibleOnly, JunkNeverAppears) {
    TrackTable table;
    table.set_keep_retired(true);
    table.set_plausible_only(true);
    table.apply(born(1, 1000.0));
    table.apply(text(1, 1000.0, {"E", " ", "T", " ", "T", " ", "E", "I", " ", "E"}));
    table.apply(died(1));
    EXPECT_TRUE(table.rows().empty());
    EXPECT_EQ(table.live_count(), 0u);
    table.advance(100.0);
    EXPECT_TRUE(table.rows().empty());
    EXPECT_TRUE(table.retired().empty());
    ASSERT_EQ(table.retired_hidden().size(), 1u);
    EXPECT_EQ(table.retired_hidden()[0].text(), "E T T EI E");
}

TEST(TrackTablePlausibleOnly, ANewTrackAtAnEndedTracksPlaceGoesOnWithItsText) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 1000.0));
    table.apply(text(1, 1000.0, {"K", "Q", "2", "R", "P"}));
    ASSERT_EQ(table.rows().size(), 1u);
    table.advance(10.0);
    table.apply(died(1));
    EXPECT_FALSE(table.rows()[0].live());
    table.advance(20.0);
    // 20 Hz away: the same place; the row goes on, under the new track's id.
    table.apply(born(2, 1020.0));
    ASSERT_EQ(table.rows().size(), 1u);
    EXPECT_TRUE(table.rows()[0].live());
    EXPECT_EQ(table.rows()[0].id, 2u);
    EXPECT_EQ(table.rows()[0].tracks, 2u);
    table.apply(text(2, 1020.0, {"C", "Q"}));
    EXPECT_EQ(table.rows()[0].text(), "KQ2RP CQ");
    // The new track's corrections count from its own first symbol.
    DecodedTextEvent corrected = text(2, 1020.0, {});
    TextCorrection k;
    k.from_index = 1;
    k.chars = symbols({"S"});
    corrected.corrections.push_back(k);
    table.apply(corrected);
    EXPECT_EQ(table.rows()[0].text(), "KQ2RP CS");
    // Another place keeps its own row.
    table.apply(born(3, 2000.0));
    table.apply(text(3, 2000.0, {"W", "1", "A", "W"}));
    EXPECT_EQ(table.rows().size(), 2u);
}

TEST(TrackTablePlausibleOnly, TheSamePlaceIsWithin30Hz) {
    // TrackTable::kSamePlaceHz, the segmental path's distance between tracks: a new track 25 Hz from an ended row goes on with it,
    // one 35 Hz away (a station that may be another) gets a row of its own.
    EXPECT_EQ(TrackTable::kSamePlaceHz, 30.0);
    for (const auto& [offset_hz, rows] : std::vector<std::pair<double, std::size_t>>{{25.0, 1u}, {-25.0, 1u}, {35.0, 2u}, {-35.0, 2u}}) {
        TrackTable table;
        table.set_plausible_only(true);
        table.apply(born(1, 1000.0));
        table.apply(text(1, 1000.0, {"K", "Q", "2", "R", "P"}));
        table.advance(10.0);
        table.apply(died(1));
        table.advance(20.0);
        table.apply(born(2, 1000.0 + offset_hz));
        table.apply(text(2, 1000.0 + offset_hz, {"W", "1", "A", "W"}));
        EXPECT_EQ(table.rows().size(), rows) << offset_hz << " Hz";
    }
}

TEST(TrackTablePlausibleOnly, HiddenTextAddsUpAcrossATracksRetirement) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 1000.0));
    table.apply(text(1, 1000.0, {"E", "K"}));
    table.advance(10.0);
    table.apply(died(1));
    EXPECT_TRUE(table.rows().empty());
    table.apply(born(2, 1000.0));
    table.apply(text(2, 1000.0, {"Q", "2", "R", "P"}));
    ASSERT_EQ(table.rows().size(), 1u);
    EXPECT_EQ(table.rows()[0].text(), "EK Q2RP");
}

TEST(TrackTablePlausibleOnly, ADuplicatesHiddenRowGoesAtOnce) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 1000.0));
    table.apply(text(1, 1000.0, {"E"}));
    TrackEvent merged = died(1);
    merged.end = TrackEnd::Merged;
    table.apply(merged);
    EXPECT_TRUE(table.hidden().empty());
}

TEST(TrackTable, ARowKeepsOnlyItsLatestSymbolsAndCorrectionsStillLand) {
    TrackTable table;
    Track t;
    t.id = 1;
    table.apply(TrackEvent{TrackEvent::Kind::Born, t});
    const auto add = [&](const std::string& symbol, std::size_t count, std::vector<TextCorrection> corrections = {}) {
        DecodedTextEvent event;
        event.track_id = 1;
        for (std::size_t i = 0; i < count; ++i) event.chars.push_back(DecodedSymbol{symbol, 1.0f, 0.0, 0.0});
        event.corrections = std::move(corrections);
        table.apply(event);
    };
    std::size_t total = 0;
    for (; total < 3 * TrackTable::kMaxRowSymbols; total += 10) {
        add("E", 10);
        ASSERT_LE(table.rows().at(0).symbols.size(), TrackTable::kMaxRowSymbols + 256);
    }
    const TrackRow& row = table.rows().at(0);
    EXPECT_GE(row.symbols.size(), TrackTable::kMaxRowSymbols);
    EXPECT_EQ(row.trimmed + row.symbols.size(), total);
    // A correction counts from the track's first symbol, however much has been trimmed.
    TextCorrection correction;
    correction.from_index = total - 3;
    correction.chars = {DecodedSymbol{"X", 1.0f, 0.0, 0.0}};
    add("E", 0, {correction});
    EXPECT_EQ(table.rows().at(0).trimmed + table.rows().at(0).symbols.size(), total - 2);
    EXPECT_EQ(table.rows().at(0).symbols.back(), "X");
    EXPECT_EQ(table.rows().at(0).symbols[table.rows().at(0).symbols.size() - 2], "E");
    // One that reaches into what has been trimmed keeps nothing before it, and goes on.
    correction.from_index = 0;
    correction.chars = {DecodedSymbol{"Q", 1.0f, 0.0, 0.0}};
    add("E", 0, {correction});
    EXPECT_EQ(table.rows().at(0).text(), "Q");
}

TEST(TrackTable, ARowsRevisionMovesWithWhatItShows) {
    using namespace kz4ap;
    using namespace kz4ap::app;
    TrackTable table;
    TrackEvent born;
    born.kind = TrackEvent::Kind::Born;
    born.track.id = 7;
    born.track.freq_hz = 1000.0;
    table.apply(born);
    ASSERT_EQ(table.rows().size(), 1u);
    const std::uint64_t at_birth = table.rows()[0].revision;
    DecodedTextEvent text;
    text.track_id = 7;
    text.freq_hz = 1000.0;
    text.chars.push_back(DecodedSymbol{"E", 1.0f, 0.0, 0.1});
    table.apply(text);
    const std::uint64_t with_text = table.rows()[0].revision;
    EXPECT_NE(with_text, at_birth);
    table.advance(1.0);
    EXPECT_EQ(table.rows()[0].revision, with_text);  // the clock alone changes nothing a row shows
    TrackEvent died = born;
    died.kind = TrackEvent::Kind::Died;
    table.apply(died);
    EXPECT_NE(table.rows()[0].revision, with_text);  // an ended row reads gray
}

// ---- A neighbor's text (DecodedSymbol::heard_from) ----

namespace {

// Symbols at 0.1 s each from t0_s, each heard from `from` (0: the track's own); a word space is always the track's own.
std::vector<DecodedSymbol> timed(const std::vector<std::string>& texts, double t0_s, std::uint32_t from = 0) {
    std::vector<DecodedSymbol> out;
    for (std::size_t i = 0; i < texts.size(); ++i) {
        const double t = t0_s + 0.1 * static_cast<double>(i);
        out.push_back(DecodedSymbol{texts[i], 1.0f, t, t + 0.08, texts[i] == " " ? 0u : from});
    }
    return out;
}

DecodedTextEvent text_of(std::uint32_t id, double freq_hz, std::vector<DecodedSymbol> chars) {
    return DecodedTextEvent{id, freq_hz, std::move(chars), 0.0f, 1.0f};
}

std::vector<DecodedSymbol> joined(std::vector<DecodedSymbol> a, const std::vector<DecodedSymbol>& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

TrackEvent copy_end(std::uint32_t id) {
    TrackEvent e = died(id);
    e.end = TrackEnd::Copy;
    return e;
}

}  // namespace

TEST(TrackTableNeighborText, ARowLeavesOutWhatItHeardFromAListedNeighborThatShowsItAndKeepsItsOwn) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 2000.0));  // the runner
    table.apply(text_of(1, 2000.0, timed({"C", "Q", " ", "T", "E", "S", "T", " ", "W", "1", "A", "W"}, 1.0)));
    table.apply(text_of(1, 2000.0, timed({" ", "5", "N", "N", " ", "C", "T"}, 10.0)));
    table.apply(born(2, 2045.0));  // his caller, whose channel hears him too
    table.apply(text_of(2, 2045.0, joined(timed({"K", "Q", "2", "R", "P", " "}, 8.0), timed({"5", "N", "N", " ", "C", "T"}, 10.1, 1))));
    table.apply(text_of(2, 2045.0, timed({" ", "T", "U", " ", "M", "A"}, 12.0)));
    ASSERT_EQ(table.rows().size(), 2u);
    EXPECT_EQ(table.rows()[1].id, 2u);
    EXPECT_EQ(table.rows()[1].text(), "KQ2RP TU MA");
    EXPECT_EQ(table.rows()[1].text_tail(6), " TU MA");
    // The symbols stay, so that corrections land where the decoder means them.
    EXPECT_EQ(table.rows()[1].symbols.size(), 18u);
    EXPECT_EQ(table.rows()[0].text(), "CQ TEST W1AW 5NN CT");
}

TEST(TrackTableNeighborText, WhatTheNeighborsRowReadsOtherwiseStays) {
    // The weaker channel's reading of the neighbor's keying is kept where the neighbor's own row has no symbol like it at those times:
    // a second reading, perhaps the better one.
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 2000.0));
    table.apply(text_of(1, 2000.0, timed({"U", "A", "8", "B", " ", "N", "R", " ", "3", "3", "9"}, 1.0)));
    table.apply(born(2, 2040.0));
    table.apply(text_of(2, 2040.0, joined(timed({"K", "Q", "2", "R", "P", " "}, 0.2), timed({"U", "A", "8", "B", " ", "N", "R", " ", "3", "5", "9"}, 1.0, 1))));
    // The stretches the neighbor's row holds whole go; "359", whose 5 is the neighbor's 3, stays whole.
    EXPECT_EQ(table.rows()[*table.row_of(2)].text(), "KQ2RP 359");
}

TEST(TrackTableNeighborText, AStretchBetweenOwnWordsBecomesOneWordSpace) {
    TrackRow row;
    row.symbols = {"K", "1", "A", "B", "C", "T", "U", "K", "4", "T", "Z", " ", "C", "Q"};
    row.heard_from = {0, 0, 0, 0, 0, 7, 7, 7, 7, 7, 7, 0, 0, 0};
    row.left_out = {0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0};
    EXPECT_EQ(row.text(), "K1ABC CQ");
    row.left_out.assign(row.symbols.size(), 0);
    EXPECT_EQ(row.text(), "K1ABCTUK4TZ CQ");
    // Left out at the start: no space in front.
    row.left_out = {1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(row.text(), "TUK4TZ CQ");
}

TEST(TrackTableNeighborText, WhatItHeardIsShownUntilTheNeighborsRowIsListedAndShowsIt) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 2045.0));  // the caller's track, listed first
    table.apply(text_of(1, 2045.0, timed({"K", "Q", "2", "R", "P", " "}, 1.0)));
    ASSERT_EQ(table.rows().size(), 1u);
    table.apply(born(2, 2000.0));  // the runner's, not listed yet: what the caller's channel heard of him shows there
    table.apply(text_of(1, 2045.0, timed({"W", "1", "A", "W"}, 3.0, 2)));
    EXPECT_EQ(table.rows()[0].text(), "KQ2RP W1AW");
    const std::uint64_t revision = table.rows()[0].revision;
    table.apply(text_of(2, 2000.0, timed({"W", "1", "A", "W", " ", "T", "E", "S", "T"}, 3.0)));
    ASSERT_EQ(table.rows().size(), 2u);
    const TrackRow& caller = table.rows()[*table.row_of(1)];
    EXPECT_EQ(caller.text(), "KQ2RP ");
    EXPECT_NE(caller.revision, revision);
}

TEST(TrackTableNeighborText, WhatItHeardIsLeftOutWhenTheListedNeighborsSymbolsComeAfter) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 2000.0));
    table.apply(text_of(1, 2000.0, timed({"W", "1", "A", "W", " "}, 1.0)));
    table.apply(born(2, 2045.0));
    table.apply(text_of(2, 2045.0, timed({"K", "Q", "2", "R", "P", " "}, 2.0)));
    table.apply(text_of(2, 2045.0, timed({"T", "E", "S", "T"}, 4.0, 1)));  // before the runner's own TEST
    EXPECT_EQ(table.rows()[*table.row_of(2)].text(), "KQ2RP TEST");
    table.apply(text_of(1, 2000.0, timed({"T", "E", "S", "T"}, 4.0)));
    EXPECT_EQ(table.rows()[*table.row_of(2)].text(), "KQ2RP ");
}

TEST(TrackTableNeighborText, ACopysHiddenRowWithTextOfItsOwnWaitsAsAFadedOnes) {
    // A caller's track that read its own call and then its runner, retired as the runner's copy before its text was listed.
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 2000.0));
    table.apply(text_of(1, 2000.0, timed({"T", "E", "S", "T", " ", "T", "U", " ", "W", "1", "A", "W"}, 1.0)));
    table.apply(born(2, 2045.0));
    table.apply(text_of(2, 2045.0, joined(timed({"N", "4", " "}, 1.2), timed({"T", "U", " ", "W", "1", "A", "W"}, 1.5, 1))));
    ASSERT_EQ(table.hidden().size(), 1u);
    table.apply(copy_end(2));
    ASSERT_EQ(table.hidden().size(), 1u);
    EXPECT_FALSE(table.hidden()[0].live());
    // Its next track at the place goes on with it.
    table.apply(born(3, 2050.0));
    table.apply(text_of(3, 2050.0, timed({"N", "4", "Z", "Z"}, 20.0)));
    ASSERT_EQ(table.rows().size(), 2u);
    EXPECT_EQ(table.rows()[*table.row_of(3)].text(), "N4 N4ZZ");
    // A copy with nothing of its own goes at once, as before.
    table.apply(born(4, 1955.0));
    table.apply(text_of(4, 1955.0, timed({"T", "E", "S", "T"}, 1.0, 1)));
    table.apply(copy_end(4));
    EXPECT_TRUE(table.hidden().empty());
}
TEST(TrackTableNeighborText, ARowLeavingTakesItsTracksAndWhatOthersLeftOutStaysLeftOut) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 2000.0));
    table.apply(text_of(1, 2000.0, timed({"W", "1", "A", "W", " ", "T", "E", "S", "T"}, 1.0)));
    table.apply(born(2, 2045.0));
    table.apply(text_of(2, 2045.0, joined(timed({"K", "Q", "2", "R", "P", " "}, 0.3), timed({"T", "E", "S", "T"}, 1.5, 1))));
    EXPECT_EQ(table.rows()[*table.row_of(2)].text(), "KQ2RP ");
    EXPECT_EQ(table.listed_tracks(), 2u);
    table.advance(10.0);
    table.apply(died(1));
    table.advance(80.0);  // the runner's row leaves (60 s after its end)
    EXPECT_FALSE(table.row_of(1));
    EXPECT_EQ(table.listed_tracks(), 1u);
    // The caller's row goes on; the runner's TEST stays left out of it.
    table.apply(text_of(2, 2045.0, timed({" ", "M", "A"}, 79.0)));
    EXPECT_EQ(table.rows()[*table.row_of(2)].text(), "KQ2RP MA");
}

// ---- Whole rows for the --decoded file (TrackTable::set_keep_whole, TrackRow::stored) ----

namespace {

// The row's whole text, as whole_shown gives it.
std::string whole_text(const TrackRow& row) {
    std::string out;
    for (const TrackRow::Timed& c : row.whole_shown()) out += c.text;
    return out;
}

double ms(double s) { return std::round(s * 1000.0) / 1000.0; }

}  // namespace

TEST(TrackTableKeepWhole, WhereverTheStoreEndsARowShowsWhatItWouldWithEverySymbolInItsVectors) {
    // A row with a stretch left out at its start, one between own words, a table's word space (0.0 and 0.0) and a stretch just
    // before an own word space; split at every place between the store and the vectors.
    const std::vector<std::string> texts = {"E", "X", " ", "K", "1", "A", "T", "U", "Z", " ", "C", "Q", " ", "W", "1", "V", " ", "D", "E"};
    const std::vector<char> out = {1, 1, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0};
    TrackRow whole;
    for (std::size_t i = 0; i < texts.size(); ++i) {
        whole.symbols.push_back(texts[i]);
        whole.left_out.push_back(out[i]);
        whole.heard_from.push_back(out[i] ? 7u : 0u);
        const bool table_space = i == 12;
        whole.starts.push_back(table_space ? 0.0 : 1.0 + 0.1234 * static_cast<double>(i));
        whole.ends.push_back(table_space ? 0.0 : 1.08 + 0.1234 * static_cast<double>(i));
    }
    const std::vector<TrackRow::Timed> expected = whole.whole_shown();
    ASSERT_EQ(whole_text(whole), whole.text());
    ASSERT_EQ(whole.text(), "K1A CQ DE");
    ASSERT_FALSE(expected[6].start_s);  // the table's word space
    for (std::size_t k = 0; k <= texts.size(); ++k) {
        TrackRow split;
        for (std::size_t i = 0; i < k; ++i) split.stored.push(texts[i], out[i] != 0, whole.starts[i], whole.ends[i]);
        const auto from = static_cast<std::ptrdiff_t>(k);
        split.symbols.assign(whole.symbols.begin() + from, whole.symbols.end());
        split.left_out.assign(whole.left_out.begin() + from, whole.left_out.end());
        split.heard_from.assign(whole.heard_from.begin() + from, whole.heard_from.end());
        split.starts.assign(whole.starts.begin() + from, whole.starts.end());
        split.ends.assign(whole.ends.begin() + from, whole.ends.end());
        split.trimmed = k;
        EXPECT_EQ(split.dropped(), 0u);
        const std::vector<TrackRow::Timed> got = split.whole_shown();
        ASSERT_EQ(got.size(), expected.size()) << k;
        for (std::size_t i = 0; i < got.size(); ++i) {
            EXPECT_EQ(got[i].text, expected[i].text) << k << " " << i;
            ASSERT_EQ(got[i].start_s.has_value(), expected[i].start_s.has_value()) << k << " " << i;
            ASSERT_EQ(got[i].end_s.has_value(), expected[i].end_s.has_value()) << k << " " << i;
            if (got[i].start_s) {
                // The store keeps times to 1 ms, as the file writes them.
                EXPECT_EQ(ms(*got[i].start_s), ms(*expected[i].start_s)) << k << " " << i;
                EXPECT_EQ(ms(*got[i].end_s), ms(*expected[i].end_s)) << k << " " << i;
            }
        }
    }
}

TEST(TrackTableKeepWhole, ARowLongerThanTheCapKeepsEverySymbolAndItsListRowIsTheSameAsWithout) {
    // The same events into a table that keeps whole rows and one that does not: the rows' vectors, and so the list, the report and
    // the pane, stay the same; the whole row holds every symbol sent, corrections applied, with its times.
    TrackTable keep, drop;
    keep.set_keep_whole(true);
    for (TrackTable* t : {&keep, &drop}) t->apply(born(1, 700.0));
    std::vector<std::string> sent;
    std::vector<double> sent_starts;
    double t_s = 2.0;
    std::size_t k = 0;
    const auto next_symbol = [&]() {
        static const char* const alphabet[] = {"C", "Q", " ", "D", "E", " ", "W", "1", "A", "W", " ", "<SK>", " ", "5", "N", "N", " "};
        const std::string s = alphabet[k++ % (sizeof alphabet / sizeof *alphabet)];
        const DecodedSymbol c{s, 1.0f, t_s, t_s + 0.2};
        t_s += 0.3;
        return c;
    };
    const auto both = [&](const DecodedTextEvent& e) {
        keep.apply(e);
        drop.apply(e);
        const TrackRow& a = keep.rows().at(0);
        const TrackRow& b = drop.rows().at(0);
        ASSERT_EQ(a.symbols, b.symbols);
        ASSERT_EQ(a.left_out, b.left_out);
        ASSERT_EQ(a.starts, b.starts);
        ASSERT_EQ(a.ends, b.ends);
        ASSERT_EQ(a.trimmed, b.trimmed);
        ASSERT_EQ(a.text(), b.text());
        ASSERT_EQ(a.dropped(), 0u);
        ASSERT_TRUE(b.stored.empty());
    };
    const auto spell = [&]() {
        std::string all;
        for (const std::string& s : sent) all += s;
        return all;
    };
    for (int event = 0; sent.size() < 3 * TrackTable::kMaxRowSymbols; ++event) {
        DecodedTextEvent e{1, 700.0, {}, 25.0f, 1.0f};
        for (int i = 0; i < 7; ++i) e.chars.push_back(next_symbol());
        for (const DecodedSymbol& c : e.chars) {
            sent.push_back(c.text);
            sent_starts.push_back(c.start_s);
        }
        if (event % 40 == 39) {
            // A correction of the last few symbols, as the live publisher sends within its 64.
            TextCorrection fix;
            fix.from_index = sent.size() - 5;
            sent.resize(fix.from_index);
            sent_starts.resize(fix.from_index);
            for (int i = 0; i < 8; ++i) {
                fix.chars.push_back(next_symbol());
                sent.push_back(fix.chars.back().text);
                sent_starts.push_back(fix.chars.back().start_s);
            }
            e.corrections.push_back(fix);
        }
        both(e);
        if (HasFatalFailure()) return;
    }
    const TrackRow& row = keep.rows().at(0);
    EXPECT_GT(row.stored.size(), 2 * TrackTable::kMaxRowSymbols - 256);
    EXPECT_EQ(row.trimmed, row.stored.size());
    const std::string all = spell();
    EXPECT_EQ(whole_text(row), all);
    const std::vector<TrackRow::Timed> shown = row.whole_shown();
    ASSERT_EQ(shown.size(), sent.size());
    for (std::size_t i = 0; i < shown.size(); ++i) {
        ASSERT_TRUE(shown[i].start_s) << i;
        ASSERT_EQ(ms(*shown[i].start_s), ms(sent_starts[i])) << i;
    }
    // The table that drops holds the end only: its text is the whole row's tail.
    const std::string tail = drop.rows().at(0).text();
    EXPECT_LT(tail.size(), all.size());
    EXPECT_EQ(all.substr(all.size() - tail.size()), tail);

    // A correction deep into the store (the decoder compares its whole text at a channel's end and when its leading stream
    // changes): the store keeps what comes before it and the vectors start there, in both tables.
    TextCorrection deep;
    deep.from_index = 1000;
    sent.resize(1000);
    for (int i = 0; i < 20; ++i) {
        deep.chars.push_back(next_symbol());
        sent.push_back(deep.chars.back().text);
    }
    DecodedTextEvent e{1, 700.0, {}, 25.0f, 1.0f};
    e.corrections.push_back(deep);
    both(e);
    if (HasFatalFailure()) return;
    EXPECT_EQ(keep.rows().at(0).stored.size(), 1000u);
    EXPECT_EQ(keep.rows().at(0).trimmed, 1000u);
    EXPECT_EQ(keep.rows().at(0).symbols.size(), 20u);
    EXPECT_EQ(drop.rows().at(0).dropped(), 1000u);
    EXPECT_EQ(whole_text(keep.rows().at(0)), spell());
    // And the next correction counts from the track's first symbol as before: it replaces the last symbol only.
    TextCorrection last;
    last.from_index = 1019;
    last.chars = {DecodedSymbol{"K", 1.0f, t_s, t_s + 0.2}};
    sent.back() = "K";
    DecodedTextEvent f{1, 700.0, {}, 25.0f, 1.0f};
    f.corrections.push_back(last);
    both(f);
    if (HasFatalFailure()) return;
    EXPECT_EQ(keep.rows().at(0).symbols.size(), 20u);
    EXPECT_EQ(whole_text(keep.rows().at(0)), spell());
}

TEST(TrackTableKeepWhole, ARetiredRowKeepsItsStoreAndAHiddenOneLeavesItBehind) {
    TrackTable table;
    table.set_keep_whole(true);
    table.set_keep_retired(true);
    table.set_plausible_only(true);
    table.apply(born(1, 1000.0));  // a station
    table.apply(born(2, 3000.0));  // junk
    for (std::size_t n = 0; n < 2 * TrackTable::kMaxRowSymbols; n += 8) {
        table.apply(text(1, 1000.0, {"C", "Q", " ", "D", "E", " ", "K", " "}));
        table.apply(text(2, 3000.0, {"E", " ", "T", " ", "E", "I", " ", "T"}));
    }
    ASSERT_EQ(table.rows().size(), 1u);
    EXPECT_FALSE(table.rows()[0].stored.empty());
    ASSERT_EQ(table.hidden().size(), 1u);
    EXPECT_FALSE(table.hidden()[0].stored.empty());
    table.apply(died(1));
    table.apply(died(2));
    table.advance(100.0);
    ASSERT_EQ(table.retired().size(), 1u);
    const TrackRow& station = table.retired()[0];
    EXPECT_EQ(station.dropped(), 0u);
    EXPECT_EQ(station.trimmed + station.symbols.size(), 2 * TrackTable::kMaxRowSymbols);
    EXPECT_EQ(whole_text(station).size(), 2 * TrackTable::kMaxRowSymbols);
    // No file holds a hidden row: its store goes, and its list row stays for the report.
    ASSERT_EQ(table.retired_hidden().size(), 1u);
    EXPECT_TRUE(table.retired_hidden()[0].stored.empty());
    EXPECT_GE(table.retired_hidden()[0].symbols.size(), TrackTable::kMaxRowSymbols);
}

TEST(TrackTableKeepWhole, TheStoreTakesAboutElevenBytesASymbol) {
    SymbolStore store;
    for (int i = 0; i < 10000; ++i) store.push(i % 6 == 5 ? " " : "E", false, 0.25 * i, 0.25 * i + 0.1);
    ASSERT_EQ(store.size(), 10000u);
    EXPECT_GE(store.bytes(), 10000u * 11u);
    EXPECT_LE(store.bytes(), 10000u * 11u * 2u);  // the vectors' spare capacity at most doubles it
    store.truncate(4);
    EXPECT_EQ(store.size(), 4u);
    std::string text;
    store.for_each([&](std::string_view s, std::size_t) { text += s; });
    EXPECT_EQ(text, "EEEE");
    EXPECT_DOUBLE_EQ(store.end_s(3), 0.85);
    EXPECT_EQ(store.flags(3), 0);
}
TEST(TrackTable, ARowShowsEachReportedCallAsOneWholeWord) {
    // The owner (2026-12-02): a reported call must be found in the text shown. The respacer joined K3XY to the next word (K3XYE); the
    // call stage read K3XY from the search's own spacing: the row shows K3XY as a word, its earlier text included, and its revision
    // moves so that the list repaints it.
    TrackTable table;
    table.apply(born(1, 500.0));
    std::vector<DecodedSymbol> chars;
    double t = 0.0;
    for (const char c : std::string("CQ K3XYE K")) {
        chars.push_back(DecodedSymbol{std::string(1, c), 1.0f, t, t + 0.1});
        t += 0.2;
    }
    table.apply(DecodedTextEvent{1, 500.0, chars, 20.0f, 1.0f});
    const TrackRow& row = table.rows()[0];
    EXPECT_EQ(row.text(), "CQ K3XYE K");
    const std::uint64_t before = row.revision;
    // K3XY: symbols 3 to 6, from the start of K to the end of Y
    table.set_call_spans_of(1, -1e300, {kz4ap::callsign::CallSpan{1, chars[3].start_s, chars[6].end_s, "K3XY"}});
    EXPECT_EQ(row.text(), "CQ K3XY E K");
    EXPECT_NE(row.revision, before);
    // Another track's spans do not touch it; its own given again (the stage gives a track's spans whole) replace what it had.
    const std::uint64_t now = row.revision;
    table.set_call_spans_of(2, -1e300, {kz4ap::callsign::CallSpan{2, 0.0, 9.0, "W1AW"}});
    EXPECT_EQ(row.revision, now);
    table.set_call_spans_of(1, -1e300, {kz4ap::callsign::CallSpan{1, chars[3].start_s, chars[6].end_s, "K3XY"}});
    EXPECT_EQ(row.call_spans.size(), 1u);
    EXPECT_EQ(row.text(), "CQ K3XY E K");
    // Spans the stage let go (from_s past them) stay on the row: --decoded's whole row keeps them.
    table.set_call_spans_of(1, chars[6].end_s + 1.0, {});
    EXPECT_EQ(row.text(), "CQ K3XY E K");
    // None left (the call taken back): the text as the decoder sent it.
    table.set_call_spans_of(1, -1e300, {});
    EXPECT_EQ(row.text(), "CQ K3XYE K");
}

TEST(TrackTable, TheDecodedFileShowsACallInARowsStoredHeadWhole) {
    // --decoded writes a row whole (set_keep_whole): its head moved to the store as the row grew. A reported call there reads as
    // itself too (the review of word-gap-2: the spans once reached the vectors only).
    TrackTable table;
    table.set_keep_whole(true);
    table.apply(born(1, 500.0));
    double t = 0.0;
    std::vector<DecodedSymbol> head;
    for (const char c : std::string("DE K1A BC K ")) {
        head.push_back(DecodedSymbol{std::string(1, c), 1.0f, t, t + 0.1});
        t += 0.2;
    }
    table.apply(DecodedTextEvent{1, 500.0, head, 20.0f, 1.0f});
    for (int k = 0; k < 60; ++k) {  // 6 000 symbols more, 100 an event: the row trims its head into the store
        std::vector<DecodedSymbol> more;
        for (int i = 0; i < 100; ++i) {
            more.push_back(DecodedSymbol{i % 2 == 0 ? "E" : " ", 1.0f, t, t + 0.1});
            t += 0.2;
        }
        table.apply(DecodedTextEvent{1, 500.0, more, 20.0f, 1.0f});
    }
    const TrackRow& row = table.rows()[0];
    ASSERT_GT(row.stored.size(), head.size());
    table.set_call_spans_of(1, -1e300, {kz4ap::callsign::CallSpan{1, head[3].start_s, head[8].end_s, "K1ABC"}});
    std::string whole;
    for (const TrackRow::Timed& s : row.whole_shown()) whole += s.text;
    EXPECT_EQ(whole.substr(0, 13), "DE K1ABC K E ");
}
