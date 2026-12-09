#include "signal_follow.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

TrackEvent born(std::uint32_t id, double freq_hz, double start_s = 1.0) {
    Track t;
    t.id = id;
    t.freq_hz = freq_hz;
    t.snr_db = 12.0f;
    t.start_time_s = start_s;
    return TrackEvent{TrackEvent::Kind::Born, t};
}

TrackEvent died(std::uint32_t id) {
    Track t;
    t.id = id;
    return TrackEvent{TrackEvent::Kind::Died, t};
}

// The symbols at 0 s, or one each 0.1 s from at_s, each 0.08 s long.
DecodedTextEvent text(std::uint32_t id, double freq_hz, const std::vector<std::string>& chars, float wpm = 0, double at_s = -1) {
    std::vector<DecodedSymbol> out;
    for (const auto& s : chars) {
        const double start_s = at_s < 0 ? 0.0 : at_s + 0.1 * static_cast<double>(out.size());
        out.push_back(DecodedSymbol{s, 1.0f, start_s, at_s < 0 ? 0.0 : start_s + 0.08});
    }
    return DecodedTextEvent{id, freq_hz, out, wpm, 1.0f};
}

// Text that reads as plausible to a table that keeps to it (text_evidence; as in track_table_test.cpp).
const std::vector<std::string> kCall = {"K", "Q", "2", "R", "P"};

}  // namespace

TEST(SignalFollow, ShowsTheChosenRowsTextFrequencyAndSpeedAsTheyCome) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(born(2, 900.0));
    SignalFollow follow;
    ASSERT_TRUE(follow.follow(table, 2));
    table.apply(text(2, 901.0, {"C", "Q"}, 24.0f));
    EXPECT_TRUE(follow.update(table));
    EXPECT_EQ(follow.text(), "CQ");
    EXPECT_DOUBLE_EQ(follow.freq_hz(), 901.0);
    EXPECT_FLOAT_EQ(follow.wpm(), 24.0f);
    EXPECT_TRUE(follow.live());
    EXPECT_EQ(follow.row_id(), 2u);
    EXPECT_FALSE(follow.update(table));  // nothing new
    table.apply(text(1, 500.0, {"T", "E", "S", "T"}));
    EXPECT_FALSE(follow.update(table));  // another row's text
    EXPECT_EQ(follow.text(), "CQ");
}

TEST(SignalFollow, RefusesATrackNoRowHolds) {
    TrackTable table;
    table.apply(born(1, 500.0));
    SignalFollow follow;
    EXPECT_FALSE(follow.follow(table, 7));
    EXPECT_FALSE(follow.active());
}

TEST(SignalFollow, StaysOnTheRowWhenThePlausibleTableGoesOnWithANewTrack) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 500.0));
    table.apply(text(1, 500.0, kCall, 22.0f));
    ASSERT_EQ(table.rows().size(), 1u);
    SignalFollow follow;
    ASSERT_TRUE(follow.follow(table, 1));
    table.advance(10.0);
    table.apply(died(1));
    EXPECT_TRUE(follow.update(table));
    EXPECT_FALSE(follow.live());
    // A new track 12 Hz away: the table's row takes it (TrackTable::kSamePlaceHz), and the pane stays with that row.
    table.advance(12.0);
    table.apply(born(5, 512.0));
    table.apply(text(5, 512.0, {"T", "U"}));
    EXPECT_TRUE(follow.update(table));
    EXPECT_TRUE(follow.live());
    EXPECT_EQ(follow.row_id(), 5u);
    EXPECT_EQ(follow.rows_followed(), 1u);
    EXPECT_EQ(follow.text(), "KQ2RP TU");
}

TEST(SignalFollow, MovesOnToANewTrackAtThePlaceInATableThatListsItApart) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(born(2, 560.0));  // a neighbor 60 Hz away, live all along
    table.apply(text(1, 500.0, {"C", "Q"}, 20.0f));
    SignalFollow follow;
    ASSERT_TRUE(follow.follow(table, 1));
    table.advance(5.0);
    table.apply(died(1));
    follow.update(table);
    EXPECT_FALSE(follow.live());
    EXPECT_EQ(follow.row_id(), 1u);  // the neighbor is too far, and older
    // A new track 20 Hz away: the pane goes on with it, after the text it had.
    table.apply(born(3, 520.0));
    table.apply(text(3, 520.0, {"D", "E"}, 21.0f));
    EXPECT_TRUE(follow.update(table));
    EXPECT_EQ(follow.row_id(), 3u);
    EXPECT_TRUE(follow.live());
    EXPECT_EQ(follow.text(), "CQ DE");
    EXPECT_FLOAT_EQ(follow.wpm(), 21.0f);
    EXPECT_EQ(follow.rows_followed(), 2u);
}

TEST(SignalFollow, DoesNotJumpToANeighborBornBeforeIt) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(born(2, 515.0));  // older than the followed track, 15 Hz away
    table.apply(text(2, 515.0, {"A"}));
    table.apply(born(3, 1000.0));
    SignalFollow follow;
    ASSERT_TRUE(follow.follow(table, 3));
    table.apply(text(3, 1000.0, {"B"}));
    table.apply(died(3));
    follow.update(table);
    EXPECT_EQ(follow.row_id(), 3u);
    // Following track 2, which ends: track 1 is older, so it is not its successor.
    ASSERT_TRUE(follow.follow(table, 2));
    table.apply(died(2));
    follow.update(table);
    EXPECT_EQ(follow.row_id(), 2u);
    EXPECT_FALSE(follow.live());
}

TEST(SignalFollow, KeepsTheTextWhenTheRowLeavesTheTable) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(text(1, 500.0, {"7", "3"}, 18.0f));
    SignalFollow follow;
    ASSERT_TRUE(follow.follow(table, 1));
    table.advance(1.0);
    table.apply(died(1));
    follow.update(table);
    table.advance(1.0 + TrackTable::kRetainEndedS + 1.0);
    ASSERT_TRUE(table.rows().empty());
    EXPECT_TRUE(follow.update(table));
    EXPECT_FALSE(follow.row_id());
    EXPECT_EQ(follow.text(), "73");
    EXPECT_DOUBLE_EQ(follow.freq_hz(), 500.0);
    // A new track at the place, after the row has gone, still goes on with it.
    table.apply(born(4, 495.0));
    EXPECT_TRUE(follow.update(table));
    EXPECT_EQ(follow.row_id(), 4u);
}

TEST(SignalFollow, RowNearPicksTheNearestLiveRowWithinTheDistance) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(born(2, 520.0));
    table.apply(text(2, 520.0, {"E"}));
    table.apply(born(3, 2000.0));
    EXPECT_EQ(row_near(table, 505.0, 30.0), 1u);
    EXPECT_EQ(row_near(table, 515.0, 30.0), 2u);
    EXPECT_FALSE(row_near(table, 1500.0, 30.0));
    table.apply(died(2));
    EXPECT_EQ(row_near(table, 519.0, 30.0), 1u);  // live first
    EXPECT_EQ(row_near(table, 519.0, 10.0), 2u);  // the ended one when it alone is near
}

TEST(SignalFollow, DoesNotMoveToANeighborThatStartedWhileItWasStillKeyed) {
    TrackTable table;
    table.apply(born(1, 500.0, 1.0));
    table.apply(text(1, 500.0, {"C", "Q"}, 20.0f, 9.8));  // last heard at 9.98 s
    // A neighbor 20 Hz away, born after track 1 but started at 5 s, while track 1 was still keyed.
    table.apply(born(2, 520.0, 5.0));
    table.apply(text(2, 520.0, {"T", "U"}, 25.0f, 6.0));
    SignalFollow follow;
    ASSERT_TRUE(follow.follow(table, 1));
    table.advance(12.0);
    table.apply(died(1));
    follow.update(table);
    EXPECT_EQ(follow.row_id(), 1u);
    EXPECT_FALSE(follow.live());
    EXPECT_EQ(follow.text(), "CQ");
    // A track that starts 1 s after it fell silent, 10 Hz away: within kSuccessorOverlapS, it goes on with it.
    table.apply(born(3, 510.0, 11.0));
    table.apply(text(3, 510.0, {"D", "E"}, 21.0f, 11.5));
    EXPECT_TRUE(follow.update(table));
    EXPECT_EQ(follow.row_id(), 3u);
    EXPECT_EQ(follow.text(), "CQ DE");
}

TEST(SignalFollow, AFailedFollowLeavesTheSignalFollowedAsItWas) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(text(1, 500.0, {"7", "3"}, 18.0f));
    SignalFollow follow;
    ASSERT_TRUE(follow.follow(table, 1));
    EXPECT_FALSE(follow.follow(table, 99));
    EXPECT_TRUE(follow.active());
    EXPECT_EQ(follow.row_id(), 1u);
    EXPECT_EQ(follow.text(), "73");
    EXPECT_TRUE(follow.live());
}

// A click on the waterfall where no marker is near (owner, 2026-12-08: "I am unable to click on a track until a few seconds in"): the
// pane waits at that frequency, follows nothing meanwhile, and takes the first row listed within TrackTable::kSamePlaceHz of it.
TEST(SignalFollow, WaitsAtAFrequencyAndFollowsTheFirstRowListedNearIt) {
    TrackTable table;
    table.set_plausible_only(true);
    table.apply(born(1, 500.0));
    table.apply(born(2, 900.0));
    table.apply(text(2, 900.0, kCall, 20.0f));
    SignalFollow follow;
    ASSERT_TRUE(follow.follow(table, 2));
    // Track 1 is decoding but not yet listed (its text does not yet read as plausible).
    table.apply(text(1, 500.0, {"E", " ", "T"}));
    ASSERT_EQ(table.rows().size(), 1u);
    follow.wait_at(520.0);
    EXPECT_FALSE(follow.active());  // what was followed is forgotten
    ASSERT_TRUE(follow.waiting_hz());
    EXPECT_DOUBLE_EQ(*follow.waiting_hz(), 520.0);
    EXPECT_EQ(follow.text(), "");
    EXPECT_FALSE(follow.update(table));  // nothing near is listed yet
    EXPECT_TRUE(follow.waiting_hz());
    // Its text now reads as plausible: the row is listed, 20 Hz from the click, and the pane takes it.
    table.apply(text(1, 500.0, kCall, 22.0f));
    ASSERT_EQ(table.rows().size(), 2u);
    EXPECT_TRUE(follow.update(table));
    EXPECT_FALSE(follow.waiting_hz());
    EXPECT_TRUE(follow.active());
    EXPECT_EQ(follow.row_id(), 1u);
    EXPECT_EQ(follow.text(), "E TKQ2RP");
    EXPECT_DOUBLE_EQ(follow.freq_hz(), 500.0);
    EXPECT_TRUE(follow.live());
    EXPECT_EQ(follow.rows_followed(), 1u);
}

TEST(SignalFollow, WaitingIgnoresRowsFartherThanTheSamePlace) {
    TrackTable table;
    table.apply(born(1, 500.0));
    SignalFollow follow;
    follow.wait_at(500.0 + TrackTable::kSamePlaceHz + 1.0);
    EXPECT_FALSE(follow.update(table));
    EXPECT_TRUE(follow.waiting_hz());
    // A row born within the distance later is taken, the nearest live one as row_near picks it.
    table.apply(born(2, 540.0));
    table.apply(born(3, 525.0));
    EXPECT_TRUE(follow.update(table));
    EXPECT_EQ(follow.row_id(), 3u);
}

TEST(SignalFollow, ARowAlreadyNearIsTakenAtTheFirstUpdate) {
    TrackTable table;
    table.apply(born(1, 500.0));
    SignalFollow follow;
    follow.wait_at(510.0);
    EXPECT_TRUE(follow.update(table));
    EXPECT_EQ(follow.row_id(), 1u);
}

TEST(SignalFollow, FollowingOrClearingEndsTheWait) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(born(2, 2000.0));
    SignalFollow follow;
    follow.wait_at(1000.0);
    ASSERT_TRUE(follow.follow(table, 2));  // a click on a marker, the track list or the call list
    EXPECT_FALSE(follow.waiting_hz());
    follow.wait_at(1000.0);
    follow.clear();
    EXPECT_FALSE(follow.waiting_hz());
    follow.wait_at(1000.0);
    ASSERT_TRUE(follow.follow_on(table, 1));
    EXPECT_FALSE(follow.waiting_hz());
    EXPECT_EQ(follow.rows_followed(), 1u);
    // A follow that fails leaves the wait as it was, as it leaves a followed signal.
    follow.wait_at(1000.0);
    EXPECT_FALSE(follow.follow(table, 99));
    EXPECT_TRUE(follow.waiting_hz());
}

// At a coarse zoom the wait reaches a pixel: at 192 kHz on a plot about 1 780 pixels wide a pixel is about 108 Hz, and a click on the
// station's pixel lands up to half a pixel from it, beyond 30 Hz.
TEST(SignalFollow, AtACoarseZoomTheWaitReachesAPixel) {
    EXPECT_DOUBLE_EQ(click_reach_hz(10.0), TrackTable::kSamePlaceHz);  // a fine zoom: 30 Hz
    EXPECT_DOUBLE_EQ(click_reach_hz(108.0), 108.0);
    TrackTable table;
    SignalFollow follow;
    follow.wait_at(1000.0, click_reach_hz(192000.0 / 1778));
    EXPECT_NEAR(follow.waiting_reach_hz(), 108.0, 0.1);
    table.apply(born(1, 1086.0));  // 86 Hz away: within the pixel, beyond 30 Hz
    table.apply(born(2, 1200.0));
    EXPECT_TRUE(follow.update(table));
    EXPECT_EQ(follow.row_id(), 1u);
    // The floor stays 30 Hz whatever reach is asked for.
    follow.wait_at(1000.0, 5.0);
    EXPECT_DOUBLE_EQ(follow.waiting_reach_hz(), TrackTable::kSamePlaceHz);
}

// The wait takes a live row only: an ended one near the click is another station's past, not the one clicked.
TEST(SignalFollow, WaitingTakesNoEndedRow) {
    TrackTable table;
    table.apply(born(1, 500.0));
    table.apply(text(1, 500.0, {"7", "3"}));
    table.advance(5.0);
    table.apply(died(1));
    ASSERT_EQ(table.rows().size(), 1u);
    ASSERT_FALSE(table.rows()[0].live());
    SignalFollow follow;
    follow.wait_at(510.0);
    EXPECT_FALSE(follow.update(table));
    EXPECT_TRUE(follow.waiting_hz());
    table.apply(born(2, 515.0));
    EXPECT_TRUE(follow.update(table));
    EXPECT_EQ(follow.row_id(), 2u);
    EXPECT_EQ(live_row_near(table, 500.0, 30.0), 2u);
    EXPECT_FALSE(live_row_near(table, 470.0, 30.0));  // the ended row alone is that near
}
