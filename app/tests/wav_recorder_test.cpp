#include "wav_recorder.hpp"

#include "kz4ap/wav_reader.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

using kz4ap::WavAudioReader;
using kz4ap::app::MonoWavRecorder;

namespace {

std::filesystem::path temp_path(const char* name) { return std::filesystem::temp_directory_path() / name; }

std::vector<unsigned char> bytes_of(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

}  // namespace

TEST(MonoWavRecorder, WritesA16BitMonoFileTheReaderReadsBack) {
    const auto path = temp_path("kz4ap_wav_recorder_test.wav");
    std::vector<float> tone(12000);
    for (std::size_t i = 0; i < tone.size(); ++i) tone[i] = static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979 * 600.0 * i / 12000.0));
    {
        MonoWavRecorder r;
        ASSERT_TRUE(r.open(path, 12000));
        r.write(std::span<const float>(tone).first(5000));  // deliveries of any size
        r.write(std::span<const float>(tone).subspan(5000));
        EXPECT_EQ(r.frames(), 12000u);
        EXPECT_DOUBLE_EQ(r.seconds(), 1.0);
        EXPECT_EQ(r.clipped(), 0u);
        r.close();
    }
    const std::vector<unsigned char> b = bytes_of(path);
    ASSERT_EQ(b.size(), 44u + 2u * 12000u);
    EXPECT_EQ(b[22], 1);   // one channel
    EXPECT_EQ(b[34], 16);  // 16 bits
    {
        WavAudioReader reader(path);
        EXPECT_EQ(reader.sample_rate(), 12000);
        EXPECT_EQ(reader.channels(), 1);
        std::vector<float> back(12000);
        ASSERT_EQ(reader.read(back), 12000u);
        for (std::size_t i = 0; i < back.size(); ++i) EXPECT_NEAR(back[i], tone[i], 0.5 / 32768.0 + 1e-7) << i;
    }
    std::filesystem::remove(path);
}

TEST(MonoWavRecorder, ClipsAndCountsAtFullScale) {
    const auto path = temp_path("kz4ap_wav_recorder_clip.wav");
    MonoWavRecorder r;
    ASSERT_TRUE(r.open(path, 48000));
    const std::vector<float> loud = {1.0f, -1.0f, 2.0f, -2.0f, 0.25f};
    r.write(loud);
    r.close();
    EXPECT_EQ(r.clipped(), 3u);  // 1.0 (32 768 is past 32 767), 2.0 and -2.0; -1.0 is -32 768 exactly
    const std::vector<unsigned char> b = bytes_of(path);
    ASSERT_EQ(b.size(), 44u + 10u);
    const auto at = [&](int k) { return static_cast<std::int16_t>(b[44 + 2 * k] | (b[45 + 2 * k] << 8)); };
    EXPECT_EQ(at(0), 32767);
    EXPECT_EQ(at(1), -32768);
    EXPECT_EQ(at(2), 32767);
    EXPECT_EQ(at(3), -32768);
    EXPECT_EQ(at(4), 8192);
    std::filesystem::remove(path);
}

TEST(MonoWavRecorder, KeepsItsHeaderUpToDateWhileRecording) {
    const auto path = temp_path("kz4ap_wav_recorder_live.wav");
    MonoWavRecorder r;
    ASSERT_TRUE(r.open(path, 8000));
    r.write(std::vector<float>(4000, 0.1f));  // half a second: the header is rewritten
    {
        WavAudioReader reader(path);  // read while still open, as after a crash
        EXPECT_EQ(reader.total_samples(), 4000u);
    }
    r.close();
    std::filesystem::remove(path);
}

TEST(MonoWavRecorder, RefusesABadRateOrPath) {
    MonoWavRecorder r;
    std::string why;
    EXPECT_FALSE(r.open(temp_path("kz4ap_wav_recorder_bad.wav"), 0, &why));
    EXPECT_FALSE(why.empty());
    EXPECT_FALSE(r.open(temp_path("no_such_folder_kz4ap") / "x.wav", 48000, &why));
    EXPECT_FALSE(r.is_open());
    r.write(std::vector<float>(10, 0.0f));  // nothing while not open
    EXPECT_EQ(r.frames(), 0u);
}
