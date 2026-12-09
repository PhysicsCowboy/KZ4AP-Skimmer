// SampleNumbering on made-up callback sequences, as the SDRplay API's stream callback would give them (firstSampleNum, the
// block's length, the reset flag): trust earned and lost, skips found and filled, the 32-bit wrap, a reset, a step backward,
// numbers that count nothing. No radio, no API.
#include "kz4ap/sample_numbering.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <stdexcept>

using namespace kz4ap;

namespace {

constexpr int kRate = 192000;
constexpr std::uint32_t kBlock = 1000;

// Feeds blocks and keeps the stream index as SdrplaySource does: samples delivered plus zeros filled.
struct Feed {
    SampleNumbering numbering{kRate};
    std::uint64_t at = 0;
    std::uint64_t filled = 0;
    // One block numbered `first`; returns the zeros to put before it.
    std::uint64_t block(std::uint32_t first, bool reset = false, std::uint32_t count = kBlock) {
        const std::uint64_t zeros = numbering.on_block(first, count, reset, at);
        filled += zeros;
        at += zeros + count;
        return zeros;
    }
    // `n` blocks following on from `first`; returns the number after them.
    std::uint32_t run(std::uint32_t first, int n) {
        for (int i = 0; i < n; ++i, first += kBlock) EXPECT_EQ(block(first), 0u) << "block " << i;
        return first;
    }
};

TEST(SampleNumbering, TrustIsEarnedByFourExactStepsAndASkipBeforeThatIsOnlyCounted) {
    Feed f;
    std::uint32_t n = f.run(500, 1 + SampleNumbering::kTrustSteps - 1);  // the first block and 3 steps
    EXPECT_FALSE(f.numbering.trusted());
    EXPECT_EQ(f.block(n + 7), 0u) << "a skip before trust is not filled";
    EXPECT_FALSE(f.numbering.event());
    EXPECT_EQ(f.numbering.steps_unmatched(), 1u);
    n = f.run(n + 7 + kBlock, SampleNumbering::kTrustSteps);
    EXPECT_TRUE(f.numbering.trusted());
    EXPECT_TRUE(f.numbering.ever_trusted());
    EXPECT_EQ(f.numbering.steps_checked(), 3u + 1u + 4u);
}

TEST(SampleNumbering, ATrustedSkipIsFilledAndLocated) {
    Feed f;
    std::uint32_t n = f.run(0, 10);
    ASSERT_TRUE(f.numbering.trusted());
    const std::uint64_t at = f.at;  // 10 000
    EXPECT_EQ(f.block(n + 480), 480u);
    const std::optional<StreamGap>& e = f.numbering.event();
    ASSERT_TRUE(e);
    EXPECT_EQ(e->kind, StreamGap::Kind::Skipped);
    EXPECT_EQ(e->at_sample, at);
    EXPECT_EQ(e->samples, 480u);
    EXPECT_TRUE(e->filled);
    EXPECT_TRUE(f.numbering.trusted()) << "a skip does not take trust away";
    n = f.run(n + 480 + kBlock, 3);
    EXPECT_FALSE(f.numbering.event());
    EXPECT_EQ(f.at, 14000u + 480u) << "stream time counts the filler: 14 blocks and the zeros";
}

TEST(SampleNumbering, TheWrapAt2To32IsNoGapAndASkipAcrossItIsMeasuredRight) {
    Feed f;
    // 8 blocks up to the wrap: the last one ends at 2^32 exactly, and the next starts at 0.
    std::uint32_t n = f.run(0u - 8u * kBlock, 8);
    EXPECT_EQ(n, 0u);
    n = f.run(n, 3);
    EXPECT_EQ(f.numbering.steps_unmatched(), 0u);
    // A block ending 300 before the wrap, the next 200 past it: a skip of 500.
    Feed g;
    std::uint32_t m = g.run(0u - 5u * kBlock - 300u, 5);  // ends at 2^32 − 300
    EXPECT_EQ(m, 0u - 300u);
    EXPECT_EQ(g.block(200u), 500u);
    ASSERT_TRUE(g.numbering.event());
    EXPECT_EQ(g.numbering.event()->samples, 500u);
}

TEST(SampleNumbering, AResetTakesUpNewNumbersWithoutAGapAndTrustMustBeEarnedAgain) {
    Feed f;
    f.run(123456, 10);
    ASSERT_TRUE(f.numbering.trusted());
    const std::uint64_t at = f.at;
    EXPECT_EQ(f.block(0, true), 0u) << "the numbers restart: no skip";
    ASSERT_TRUE(f.numbering.event());
    EXPECT_EQ(f.numbering.event()->kind, StreamGap::Kind::Reset);
    EXPECT_EQ(f.numbering.event()->at_sample, at);
    EXPECT_EQ(f.numbering.event()->samples, 0u) << "its loss is unknown";
    EXPECT_FALSE(f.numbering.event()->filled);
    EXPECT_FALSE(f.numbering.trusted());
    // A skip right after the reset is not believed.
    EXPECT_EQ(f.block(kBlock + 50), 0u);
    EXPECT_FALSE(f.numbering.event());
    std::uint32_t n = f.run(2 * kBlock + 50, SampleNumbering::kTrustSteps);
    EXPECT_TRUE(f.numbering.trusted());
    EXPECT_EQ(f.block(n + 10), 10u);
}

TEST(SampleNumbering, TheFirstBlocksResetIsNoRestart) {
    Feed f;
    EXPECT_EQ(f.block(777, true), 0u);
    EXPECT_FALSE(f.numbering.event());
    f.run(777 + kBlock, SampleNumbering::kTrustSteps);
    EXPECT_TRUE(f.numbering.trusted());
}

TEST(SampleNumbering, AStepBackwardIsARenumberingNotAGap) {
    Feed f;
    std::uint32_t n = f.run(10000000, 10);
    EXPECT_EQ(f.block(n - 5000), 0u);
    ASSERT_TRUE(f.numbering.event());
    EXPECT_EQ(f.numbering.event()->kind, StreamGap::Kind::Renumbered);
    EXPECT_EQ(f.numbering.event()->samples, 0u);
    EXPECT_FALSE(f.numbering.trusted());
    // Untrusted, another step backward is counted, not listed.
    EXPECT_EQ(f.block(n - 9000), 0u);
    EXPECT_FALSE(f.numbering.event());
    EXPECT_EQ(f.numbering.steps_unmatched(), 2u);
}

TEST(SampleNumbering, ASkipOverTwoSecondsIsLocatedButNotFilled) {
    Feed f;
    std::uint32_t n = f.run(0, 10);
    const auto most = static_cast<std::uint32_t>(SampleNumbering::kMaxFillS * kRate);  // 384 000
    EXPECT_EQ(f.block(n + most), most) << "2 s exactly is filled";
    n += most + kBlock;
    EXPECT_EQ(f.block(n + most + 1), 0u);
    ASSERT_TRUE(f.numbering.event());
    EXPECT_EQ(f.numbering.event()->samples, most + 1u);
    EXPECT_FALSE(f.numbering.event()->filled);
    EXPECT_TRUE(f.numbering.trusted());
}

TEST(SampleNumbering, NumbersThatCountNothingNeverEarnTrustAndFindNoGap) {
    // As the stand-in API's "unnumbered" machine: firstSampleNum 0 in every block.
    Feed f;
    for (int i = 0; i < 100; ++i) EXPECT_EQ(f.block(0), 0u);
    EXPECT_FALSE(f.numbering.ever_trusted());
    EXPECT_EQ(f.numbering.steps_checked(), 99u);
    EXPECT_EQ(f.numbering.steps_unmatched(), 99u);
    // And numbers that count in another unit, 16 per sample (as an undecimated count would at a decimation of 16).
    Feed g;
    for (std::uint32_t i = 0; i < 100; ++i) EXPECT_EQ(g.block(i * 16u * kBlock), 0u);
    EXPECT_FALSE(g.numbering.ever_trusted());
}

TEST(SampleNumbering, BlocksOfChangingLengthFollowOn) {
    Feed f;
    std::uint32_t n = 42;
    for (std::uint32_t len : {1008u, 1008u, 336u, 1008u, 2016u, 1u, 1008u}) {
        EXPECT_EQ(f.block(n, false, len), 0u);
        n += len;
    }
    EXPECT_TRUE(f.numbering.trusted());
    EXPECT_EQ(f.numbering.steps_unmatched(), 0u);
}

TEST(SampleNumbering, NamesTheKinds) {
    EXPECT_STREQ(gap_kind_name(StreamGap::Kind::Skipped), "skipped");
    EXPECT_STREQ(gap_kind_name(StreamGap::Kind::Reset), "reset");
    EXPECT_STREQ(gap_kind_name(StreamGap::Kind::Renumbered), "renumbered");
    EXPECT_STREQ(gap_kind_name(StreamGap::Kind::Disk), "disk");
    EXPECT_THROW(SampleNumbering(0), std::invalid_argument);
}

}  // namespace
