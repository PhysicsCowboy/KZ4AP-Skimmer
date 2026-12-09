#include "kz4ap/radio_trace.hpp"

#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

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
    }
    const std::vector<std::string> lines = lines_of(path);
    ASSERT_EQ(lines.size(), 9u);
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

}  // namespace
