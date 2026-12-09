#include "kz4ap/radio_trace.hpp"

#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <share.h>
#endif

using namespace kz4ap;

namespace {

std::vector<std::string> lines_of(const std::filesystem::path& path) {
    std::ifstream file(path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(file, line);) lines.push_back(line);
    return lines;
}

// Everything after the row's time: the time itself is the counter's.
std::string after_time(const std::string& row) {
    const std::size_t first = row.find(',');
    return row.substr(row.find(',', first + 1));
}

TEST(RadioTrace, WritesEachKindOfRowAsTheApiGaveIt) {
    const auto path = test::temp_path("kz4ap_radio_trace.csv");
    {
        RadioTrace trace(path);
        trace.block(true, 4294967233u, 63, 63, true, 0, 0, 0);
        trace.block(true, 0, 63, 63, false, 1, 0, 1);
        trace.block(false, 0, 63, 0, false, 0, 0, 0);
        trace.event("gain_change", 1, 40u, 0u, 61.25);
        trace.event("power_overload_change", 1, std::nullopt, std::nullopt, std::nullopt, "corrected");
        trace.update("gain", 1);
        trace.event("device_removed", 2);
        trace.numbering(268435420u, 842, false);
        trace.numbering(5000u, 193536, true);
        trace.loss(1920, true);
        trace.loss(96000, false);
    }
    const std::vector<std::string> lines = lines_of(path);
    ASSERT_EQ(lines.size(), 13u);
    EXPECT_EQ(lines[0], "kind,t_s,first_sample_num,num_samples,params_num_samples,reset,gr_changed,rf_changed,fs_changed,event,tuner,"
                        "gr_db,lna_gr_db,curr_gain_db,overload");
    EXPECT_EQ(lines[1].rfind("start,0.0000000,,,,,,,,", 0), 0u) << lines[1];
    EXPECT_NE(lines[1].find("Z "), std::string::npos) << "the UTC, then the counter's frequency: " << lines[1];
    EXPECT_EQ(lines[1].substr(lines[1].size() - 8), " Hz,,,,,") << lines[1];
    EXPECT_EQ(after_time(lines[2]), ",4294967233,63,63,1,0,0,0,,,,,,");
    EXPECT_EQ(after_time(lines[3]), ",0,63,63,0,1,0,1,,,,,,");
    EXPECT_EQ(after_time(lines[4]), ",,63,,0,,,,,,,,,");
    EXPECT_EQ(after_time(lines[5]), ",,,,,,,,gain_change,1,40,0,61.250,");
    EXPECT_EQ(after_time(lines[6]), ",,,,,,,,power_overload_change,1,,,,corrected");
    EXPECT_EQ(after_time(lines[7]), ",,,,,,,,gain,1,,,,");
    EXPECT_EQ(after_time(lines[8]), ",,,,,,,,device_removed,2,,,,");
    EXPECT_EQ(lines[9].rfind("numbering,", 0), 0u);
    EXPECT_EQ(after_time(lines[9]), ",268435420,842,,,,,,skip,,,,,");
    EXPECT_EQ(after_time(lines[10]), ",5000,193536,,,,,,back,,,,,");
    EXPECT_EQ(lines[11].rfind("loss,", 0), 0u);
    EXPECT_EQ(after_time(lines[11]), ",,1920,,,,,,confirmed,,,,,");
    EXPECT_EQ(after_time(lines[12]), ",,96000,,,,,,clock_only,,,,,");
    EXPECT_EQ(lines[2].rfind("block,", 0), 0u);
    EXPECT_EQ(lines[7].rfind("update,", 0), 0u);
    // The times never go back.
    double last = 0.0;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const double t = std::stod(lines[i].substr(lines[i].find(',') + 1));
        EXPECT_GE(t, last) << lines[i];
        last = t;
    }
    std::filesystem::remove(path);
}

TEST(RadioTrace, CountsItsRowsAndSaysWhenItCannotCreateItsFile) {
    const auto path = test::temp_path("kz4ap_radio_trace_count.csv");
    {
        RadioTrace trace(path);
        for (int i = 0; i < 10000; ++i) trace.block(true, static_cast<std::uint32_t>(63 * i), 63, 63, false, 0, 0, 0);
        EXPECT_EQ(trace.lost(), 0u);
    }
    EXPECT_EQ(lines_of(path).size(), 10002u);
    std::filesystem::remove(path);
    EXPECT_THROW(RadioTrace(path.parent_path() / "no such folder" / "trace.csv"), std::runtime_error);
}

// Waits up to 5 s for the writer to have dealt with `total` rows, written or lost.
bool settled(const RadioTrace& trace, std::uint64_t total) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (trace.rows() + trace.lost() < total && std::chrono::steady_clock::now() < limit)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return trace.rows() + trace.lost() == total;
}

TEST(RadioTrace, RowsThatFindItsBufferFullAreCountedLostAndTheFileSaysHowMany) {
    // A buffer of 16 rows and 5 000 rows at once: the writer, every 100 ms, cannot keep up, so most are lost.
    const auto path = test::temp_path("kz4ap_radio_trace_lost.csv");
    constexpr std::uint64_t kRows = 5000;
    std::uint64_t written = 0, lost = 0;
    {
        RadioTrace trace(path, 16);
        for (std::uint64_t i = 0; i < kRows; ++i) trace.block(true, static_cast<std::uint32_t>(63 * i), 63, 63, false, 0, 0, 0);
        ASSERT_TRUE(settled(trace, kRows));
        written = trace.rows();
        lost = trace.lost();
        EXPECT_TRUE(trace.error().empty());
    }
    EXPECT_GT(lost, 0u);
    EXPECT_EQ(written, kRows - lost);
    std::uint64_t blocks = 0, lost_in_file = 0;
    for (const std::string& line : lines_of(path)) {
        if (line.rfind("block,", 0) == 0) ++blocks;
        if (line.rfind("lost,", 0) == 0) {
            const std::size_t a = line.find(',', line.find(',') + 1);
            const std::size_t b = line.find(',', a + 1);
            lost_in_file += std::stoull(line.substr(b + 1, line.find(',', b + 1) - b - 1));
        }
    }
    EXPECT_EQ(blocks, written);
    EXPECT_EQ(lost_in_file, lost);
    std::filesystem::remove(path);
}

TEST(RadioTrace, AFileThatTakesNoWriteCountsEveryRowLostAndSaysSo) {
    // A file opened for reading stands in for a disk that refuses: every write fails.
    const auto path = test::temp_path("kz4ap_radio_trace_refused.csv");
    { std::ofstream(path) << "x\n"; }
#ifdef _WIN32
    std::FILE* file = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
#else
    std::FILE* file = std::fopen(path.c_str(), "rb");
#endif
    ASSERT_NE(file, nullptr);
    {
        RadioTrace trace(file, path, 64);
        for (std::uint32_t i = 0; i < 100; ++i) trace.block(true, 63 * i, 63, 63, false, 0, 0, 0);
        ASSERT_TRUE(settled(trace, 100));
        EXPECT_EQ(trace.rows(), 0u);
        EXPECT_EQ(trace.lost(), 100u);
        EXPECT_NE(trace.error().find("failed"), std::string::npos) << trace.error();
    }
    EXPECT_EQ(lines_of(path), std::vector<std::string>{"x"}) << "nothing written";
    std::filesystem::remove(path);
}

}  // namespace
