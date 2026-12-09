// SdrplaySource against a stand-in for the API's library (sdrplay_fake_api.cpp): the error messages for no service and no
// radio, which of two radios is taken (only the one with the serial number asked for, never the first listed by default),
// listing them without taking any, the API's lock let go on every path, the settings as the API receives them, the samples, the gain, the overload's acknowledgment, the radio's going away,
// and an orderly end, all with no radio attached and whatever the machine has installed.
#include "kz4ap/sdrplay_source.hpp"
#include "kz4ap/stream_runner.hpp"
#include "kz4ap/utc_time.hpp"
#include "kz4ap/wav_reader.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace kz4ap;
using namespace std::chrono_literals;

namespace {

const std::filesystem::path kFake = KZ4AP_FAKE_SDRPLAY_DLL;

// Held from the program's start, never let go: else a source's FreeLibrary unloads the stand-in after the first test to run
// and the next load counts from zero again, which once let a test of the lock pass with the lock left taken.
[[maybe_unused]] const HMODULE kHeld = LoadLibraryW(kFake.c_str());

// The stand-in's own counters. The module stays loaded for the whole test program (kHeld), so they are cumulative.
struct Fake {
    HMODULE module = LoadLibraryW(kFake.c_str());
    template <class R = int>
    R call(const char* name) const {
        return reinterpret_cast<R (*)()>(GetProcAddress(module, name))();
    }
    void event(int which) const { reinterpret_cast<void (*)(int)>(GetProcAddress(module, "fake_event"))(which); }
    void hold(bool on) const { reinterpret_cast<void (*)(int)>(GetProcAddress(module, "fake_hold"))(on ? 1 : 0); }
};

// Holds the stand-in's stream (fake_hold) from its making to release() or its end, whichever comes first: a test that fails while
// holding never leaves the stream held for the tests after it.
class Hold {
public:
    explicit Hold(const Fake& fake) : fake_(fake) { fake_.hold(true); }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;
    ~Hold() { release(); }
    void release() { fake_.hold(false); }

private:
    const Fake& fake_;
};

void pretend(const char* scenario) { SetEnvironmentVariableA("KZ4AP_FAKE_SDRPLAY", scenario); }

// The settings for the stand-in's radio of that serial number: FAKE0001 is listed first, FAKE0002 second.
SdrplaySettings radio_with_serial(const char* serial) {
    SdrplaySettings settings;
    settings.serial = serial;
    return settings;
}
SdrplaySettings first_radio() { return radio_with_serial("FAKE0001"); }

std::string failure_of(const char* scenario, const SdrplaySettings& settings = first_radio()) {
    pretend(scenario);
    try {
        SdrplaySource source(settings, kFake);
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return "";
}

// What the stand-in counted: a source refused before taking a radio leaves selects and inits as they were and the API
// unlocked.
struct Counts {
    int listings, selects, inits, releases, closes;
    static Counts of(const Fake& fake) {
        return {fake.call("fake_listings"), fake.call("fake_selects"), fake.call("fake_inits"), fake.call("fake_releases"),
                fake.call("fake_closes")};
    }
};

// Waits until at least count samples have been read.
std::vector<Sample> read_samples(IqSource& source, std::size_t count) {
    std::vector<Sample> all;
    std::vector<Sample> block(4096);
    const auto limit = std::chrono::steady_clock::now() + 20s;
    while (all.size() < count && std::chrono::steady_clock::now() < limit) {
        const IqRead got = source.read(block, 50ms);
        all.insert(all.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(got.count));
    }
    return all;
}

// Reads on (and lets go of the samples) until the radio has delivered `samples`, or 20 s have passed: past the 192 blocks
// SampleNumbering passes over at a stream's start.
void read_until_received(SdrplaySource& source, std::uint64_t samples) {
    std::vector<Sample> block(4096);
    const auto limit = std::chrono::steady_clock::now() + 20s;
    while (source.radio_status().received < samples && std::chrono::steady_clock::now() < limit) source.read(block, 50ms);
}

TEST(SdrplaySourceFake, SaysWhenTheServiceIsNotAnswering) {
    const std::string message = failure_of("no-service");
    EXPECT_NE(message.find("service"), std::string::npos) << message;
}

TEST(SdrplaySourceFake, SaysWhenThereIsNoRadio) {
    const std::string message = failure_of("no-device");
    EXPECT_NE(message.find("No SDRplay radio"), std::string::npos) << message;
    EXPECT_EQ(Fake{}.call("fake_locked"), 0) << "the API must not stay locked";
}

TEST(SdrplaySourceFake, SaysWhenAnotherProgramHasTheRadio) {
    const std::string message = failure_of("busy");
    EXPECT_NE(message.find("another program"), std::string::npos) << message;
    EXPECT_EQ(Fake{}.call("fake_locked"), 0) << "the API must not stay locked";
}

TEST(SdrplaySourceFake, SaysWhenTheApiCannotListItsDevicesAndLetsGoOfTheLock) {
    const Fake fake;
    const Counts before = Counts::of(fake);
    const std::string message = failure_of("list-error");
    EXPECT_NE(message.find("could not list"), std::string::npos) << message;
    EXPECT_EQ(fake.call("fake_locked"), 0) << "the API must not stay locked";
    EXPECT_EQ(Counts::of(fake).selects, before.selects);
    EXPECT_EQ(Counts::of(fake).closes, before.closes + 1) << "the API is closed again";
}

TEST(SdrplaySourceFake, OfTwoRadiosTakesTheOneWithTheSerialAskedForEvenIfListedSecond) {
    pretend("");
    const Fake fake;
    const Counts before = Counts::of(fake);
    {
        SdrplaySource source(radio_with_serial("FAKE0002"), kFake);
        EXPECT_EQ(std::string(fake.call<const char*>("fake_selected_serial")), "FAKE0002");
        EXPECT_EQ(fake.call("fake_init_device"), 2) << "the stream started on FAKE0002's handle";
        EXPECT_EQ(fake.call("fake_locked"), 0) << "the lock is let go once the radio is taken";
        EXPECT_EQ(Counts::of(fake).selects, before.selects + 1) << "one radio taken, and only one";
        EXPECT_NE(source.description().find("FAKE0002"), std::string::npos) << source.description();
        EXPECT_NE(source.description().find("RSPdx"), std::string::npos) << source.description();
        ASSERT_GE(read_samples(source, 1000).size(), 1000u);
    }
    EXPECT_EQ(Counts::of(fake).releases, before.releases + 1);
}

TEST(SdrplaySourceFake, TakesTheFirstListedOnlyWhenItsSerialIsAskedFor) {
    pretend("");
    const Fake fake;
    SdrplaySource source(first_radio(), kFake);
    EXPECT_EQ(std::string(fake.call<const char*>("fake_selected_serial")), "FAKE0001");
    EXPECT_EQ(fake.call("fake_init_device"), 1);
    EXPECT_NE(source.description().find("FAKE0001"), std::string::npos) << source.description();
}

TEST(SdrplaySourceFake, RefusesASerialNoRadioHasNamingThoseFound) {
    const Fake fake;
    for (const char* wrong : {"FAKE0003", "fake0002", "FAKE000", "FAKE00021", " FAKE0002"}) {
        const Counts before = Counts::of(fake);
        const std::string message = failure_of("", radio_with_serial(wrong));
        EXPECT_NE(message.find(std::string("\"") + wrong + "\""), std::string::npos) << message;
        EXPECT_NE(message.find("FAKE0001 (RSP1A)"), std::string::npos) << message;
        EXPECT_NE(message.find("FAKE0002 (RSPdx)"), std::string::npos) << message;
        EXPECT_NE(message.find("none was opened"), std::string::npos) << message;
        const Counts after = Counts::of(fake);
        EXPECT_EQ(after.listings, before.listings + 1) << wrong;
        EXPECT_EQ(after.selects, before.selects) << "no radio may be taken for " << wrong;
        EXPECT_EQ(after.inits, before.inits) << wrong;
        EXPECT_EQ(after.closes, before.closes + 1) << wrong;
        EXPECT_EQ(fake.call("fake_locked"), 0) << "the API must not stay locked: " << wrong;
    }
}

TEST(SdrplaySourceFake, WithNoSerialTakesNoRadioAndSaysWhichThereAre) {
    const Fake fake;
    for (const char* scenario : {"", "one-device"}) {
        const Counts before = Counts::of(fake);
        const std::string message = failure_of(scenario, radio_with_serial(""));
        EXPECT_NE(message.find("No SDRplay radio was named"), std::string::npos) << message;
        EXPECT_NE(message.find("FAKE0001 (RSP1A)"), std::string::npos) << message;
        EXPECT_EQ(message.find("FAKE0002") != std::string::npos, std::string(scenario).empty()) << message;
        EXPECT_NE(message.find("--sdrplay-serial"), std::string::npos) << message;
        const Counts after = Counts::of(fake);
        EXPECT_EQ(after.selects, before.selects) << "not even the only radio is taken (scenario \"" << scenario << "\")";
        EXPECT_EQ(after.inits, before.inits) << scenario;
        EXPECT_EQ(fake.call("fake_locked"), 0) << "the API must not stay locked (scenario \"" << scenario << "\")";
    }
}

TEST(SdrplaySourceFake, TakesAnRspduoAsASingleTunerOnTunerA) {
    pretend("duo");
    const Fake fake;
    SdrplaySource source(radio_with_serial("FAKE0002"), kFake);
    EXPECT_EQ(std::string(fake.call<const char*>("fake_selected_serial")), "FAKE0002");
    // The API's values (sdrplay_api_tuner.h, sdrplay_api_rspDuo.h): sdrplay_api_Tuner_A = 1, sdrplay_api_RspDuoMode_Single_Tuner
    // = 1; the stand-in listed it with tuner 3 (both) and modes 7 (single, dual, master).
    EXPECT_EQ(fake.call("fake_selected_tuner"), 1);
    EXPECT_EQ(fake.call("fake_selected_duo_mode"), 1);
    EXPECT_NE(source.description().find("RSPduo"), std::string::npos) << source.description();
}

TEST(SdrplaySourceFake, ListsTheRadiosWithoutTakingOrStartingAny) {
    pretend("");
    const Fake fake;
    const Counts before = Counts::of(fake);
    const std::vector<SdrplayDevice> devices = list_sdrplay_devices(kFake);
    ASSERT_EQ(devices.size(), 2u);
    EXPECT_EQ(devices[0].serial, "FAKE0001");
    EXPECT_EQ(devices[0].model, "RSP1A");
    EXPECT_EQ(devices[1].serial, "FAKE0002");
    EXPECT_EQ(devices[1].model, "RSPdx");
    const Counts after = Counts::of(fake);
    EXPECT_EQ(after.listings, before.listings + 1);
    EXPECT_EQ(after.selects, before.selects) << "listing must never call SelectDevice";
    EXPECT_EQ(after.inits, before.inits) << "listing must never call Init";
    EXPECT_EQ(after.releases, before.releases);
    EXPECT_EQ(after.closes, before.closes + 1) << "the API is closed again";
    EXPECT_EQ(fake.call("fake_locked"), 0) << "the API must not stay locked";

    pretend("no-device");
    EXPECT_TRUE(list_sdrplay_devices(kFake).empty());
    EXPECT_EQ(Counts::of(fake).selects, before.selects);
}

TEST(SdrplaySourceFake, ListingSaysWhatIsWrongAndLetsGoOfTheLock) {
    const Fake fake;
    const auto failure = [](const char* scenario) -> std::string {
        pretend(scenario);
        try {
            list_sdrplay_devices(kFake);
        } catch (const std::runtime_error& e) {
            return e.what();
        }
        return "";
    };
    EXPECT_NE(failure("no-service").find("service"), std::string::npos);
    EXPECT_NE(failure("old-version").find("version"), std::string::npos);
    EXPECT_NE(failure("list-error").find("could not list"), std::string::npos);
    EXPECT_EQ(fake.call("fake_locked"), 0) << "the API must not stay locked";
}

TEST(SdrplaySourceFake, RefusesAnotherVersionOfTheApi) {
    const std::string message = failure_of("old-version");
    EXPECT_NE(message.find("version"), std::string::npos) << message;
}

TEST(SdrplaySourceFake, CheckingSettingsComesBeforeTheRadio) {
    pretend("");
    SdrplaySettings settings = first_radio();
    settings.if_gain_reduction_db = 10;
    EXPECT_THROW(SdrplaySource(settings, kFake), std::invalid_argument);
}

TEST(SdrplaySourceFake, GivesTheApiTheSettingsAndReadsTheSamples) {
    pretend("");
    const Fake fake;
    SdrplaySettings settings = first_radio();
    settings.center_hz = 14025000.0;
    settings.sample_rate = 384000;
    settings.if_gain_reduction_db = 33;
    settings.lna_state = 2;
    const std::int64_t before_ms = system_unix_ms();
    SdrplaySource source(settings, kFake);
    EXPECT_EQ(fake.call<double>("fake_center_hz"), 14025000.0);
    EXPECT_EQ(fake.call<double>("fake_adc_hz"), 3072000.0);
    EXPECT_EQ(fake.call("fake_decimation"), 8);
    EXPECT_EQ(fake.call("fake_bandwidth_khz"), 600);
    EXPECT_EQ(fake.call("fake_if_reduction_db"), 33);
    EXPECT_EQ(fake.call("fake_lna_state"), 2);
    EXPECT_EQ(fake.call("fake_agc_enable"), 0);
    EXPECT_EQ(source.sample_rate(), 384000);
    EXPECT_EQ(source.center_frequency_hz(), 14025000.0);
    EXPECT_NE(source.description().find("RSP1A"), std::string::npos);
    EXPECT_EQ(std::string(fake.call<const char*>("fake_selected_serial")), "FAKE0001");
    EXPECT_FALSE(source.playback());
    EXPECT_TRUE(source.radio());
    EXPECT_TRUE(source.recorder());

    const std::vector<Sample> samples = read_samples(source, 5000);
    ASSERT_GE(samples.size(), 5000u);
    for (std::size_t i = 1; i < samples.size(); ++i) {
        ASSERT_EQ(samples[i].real() * 32768.0f, samples[i - 1].real() * 32768.0f + 1.0f) << i;
        ASSERT_EQ(samples[i].imag(), -samples[i].real());
    }
    EXPECT_EQ(source.dropped_samples(), 0u);
    EXPECT_EQ(source.radio_status().resets, 0u) << "the API's first block's reset is not a restart";
    read_until_received(source, 250000);
    EXPECT_TRUE(source.radio_status().numbers_trusted) << "the stand-in numbers its samples one by one";
    EXPECT_EQ(source.radio_status().unmatched_steps, 0u);
    EXPECT_EQ(source.radio_status().filled_samples, 0u);
    EXPECT_TRUE(source.radio_gaps().empty());
    // Dated from the system clock at the fake's first block (1000 samples, 2.6 ms at 384 kHz, before its arrival): between the
    // source's making, less that block's length, and now.
    ASSERT_TRUE(source.start_unix_ms());
    EXPECT_GE(*source.start_unix_ms(), before_ms - 3);
    EXPECT_LE(*source.start_unix_ms(), system_unix_ms());
}

TEST(SdrplaySourceFake, ChangesTheGainAsItRunsAndSaysWhenTheRadioRefuses) {
    pretend("");
    const Fake fake;
    SdrplaySource source(first_radio(), kFake);
    source.set_gain(50, 3);
    EXPECT_EQ(fake.call("fake_if_reduction_db"), 50);
    EXPECT_EQ(fake.call("fake_lna_state"), 3);
    RadioStatus status = source.radio_status();
    EXPECT_EQ(status.if_gain_reduction_db, 50);
    EXPECT_EQ(status.lna_state, 3);
    ASSERT_TRUE(status.gain_db.has_value());
    EXPECT_DOUBLE_EQ(*status.gain_db, 10.0);
    EXPECT_THROW(source.set_gain(70, 0), std::invalid_argument);
    EXPECT_THROW(source.set_gain(50, 8), std::runtime_error);  // a state the stand-in's radio does not have
    status = source.radio_status();
    EXPECT_EQ(status.lna_state, 3);
    EXPECT_EQ(fake.call("fake_lna_state"), 3);
}

TEST(SdrplaySourceFake, AcknowledgesAnOverloadAndSaysSo) {
    pretend("");
    const Fake fake;
    SdrplaySource source(first_radio(), kFake);
    const int before = fake.call("fake_overload_acks");
    fake.event(0);
    EXPECT_TRUE(source.radio_status().overload);
    EXPECT_EQ(fake.call("fake_overload_acks"), before + 1);
    fake.event(1);
    EXPECT_FALSE(source.radio_status().overload);
    EXPECT_EQ(fake.call("fake_overload_acks"), before + 2);
}

TEST(SdrplaySourceFake, ASourceThatLosesItsRadioEndsTheStreamSayingWhy) {
    pretend("");
    const Fake fake;
    auto owned = std::make_unique<SdrplaySource>(first_radio(), kFake);
    StreamRunner runner(std::move(owned), EngineConfig{}, [](const Event&) {});
    std::this_thread::sleep_for(100ms);
    fake.event(2);
    const auto limit = std::chrono::steady_clock::now() + 20s;
    while (runner.status().state != StreamStatus::State::Failed && std::chrono::steady_clock::now() < limit)
        std::this_thread::sleep_for(5ms);
    EXPECT_EQ(runner.status().state, StreamStatus::State::Failed);
    EXPECT_NE(runner.status().error.find("unplugged"), std::string::npos) << runner.status().error;
}

TEST(SdrplaySourceFake, InterruptEndsAWaitingRead) {
    pretend("");
    SdrplaySource source(first_radio(), kFake);
    source.interrupt();
    std::vector<Sample> block(1);
    // Samples still come while there are any; none are lost to a caller that stops reading.
    EXPECT_NO_THROW(source.read(block, 10ms));
}

TEST(SdrplaySourceFake, LetsGoOfTheRadioInOrder) {
    pretend("");
    const Fake fake;
    const int uninits = fake.call("fake_uninits"), releases = fake.call("fake_releases"), closes = fake.call("fake_closes");
    {
        SdrplaySource source(first_radio(), kFake);
        read_samples(source, 1000);
    }
    EXPECT_EQ(fake.call("fake_uninits"), uninits + 1);
    EXPECT_EQ(fake.call("fake_releases"), releases + 1);
    EXPECT_EQ(fake.call("fake_closes"), closes + 1);
}

TEST(SdrplaySourceFake, AFullRingIsCountedAndTheReaderGoesOnFromNewSamples) {
    // What a reader that stops for longer than the ring holds meets (at the lowest rate, the smallest ring: 5.46 s of samples): the
    // samples that did not fit are counted, what the ring held is thrown away with them, and what follows has no gap.
    pretend("");
    SdrplaySettings settings = first_radio();
    settings.sample_rate = 96000;
    SdrplaySource source(settings, kFake);
    const auto limit = std::chrono::steady_clock::now() + 60s;
    while (source.dropped_samples() == 0 && std::chrono::steady_clock::now() < limit) std::this_thread::sleep_for(50ms);
    ASSERT_GT(source.dropped_samples(), 0u) << "the stand-in delivers faster than the rate, so an unread ring fills";
    const std::vector<Sample> samples = read_samples(source, 5000);
    ASSERT_GE(samples.size(), 5000u);
    EXPECT_GE(source.dropped_samples(), 96000u * 5u) << "the ring's contents count as lost";
    for (std::size_t i = 1; i < samples.size(); ++i) {
        const float step = samples[i].real() * 32768.0f - samples[i - 1].real() * 32768.0f;
        ASSERT_TRUE(step == 1.0f || step == -65535.0f) << "a gap at " << i;
    }
}

TEST(SdrplaySourceFake, RecordsTheRawSamplesEvenIfThePipelineReadsNothing) {
    pretend("");
    const auto path = kz4ap::test::temp_path("kz4ap_sdrplay_recording.wav");
    {
        SdrplaySource source(first_radio(), kFake);
        source.start_recording(path);
        EXPECT_TRUE(source.recording_status().active);
        std::this_thread::sleep_for(300ms);
        source.stop_recording();
        const RecordingStatus status = source.recording_status();
        EXPECT_FALSE(status.active);
        EXPECT_GT(status.samples, 1000u);
        EXPECT_EQ(status.dropped, 0u);
        EXPECT_EQ(WavIqReader(path).total_samples(), status.samples);
        EXPECT_EQ(WavIqReader(path).sample_rate(), 192000);
    }
    {
        WavIqReader reader(path);
        std::vector<Sample> samples(static_cast<std::size_t>(reader.total_samples()));
        reader.read(samples);
        for (std::size_t i = 1; i < samples.size(); ++i)
            ASSERT_EQ(samples[i].real() * 32768.0f, samples[i - 1].real() * 32768.0f + 1.0f) << "a gap at " << i;
    }
    std::filesystem::remove(path);
    std::filesystem::remove(gaps_sidecar_path(path));
}

// The stand-in's "gaps" machine (sdrplay_fake_api.cpp, gaps_script) as the source should pass it on, its first `blocks` blocks of
// 1 000: I is each sample's number's low 16 bits, Q is −I, and, when filling (SdrplaySettings::fill_gaps), 480 zeros come before
// block 200, the one skip trusted and small enough to fill. Block 300's reset restarts the numbers (no filler: the loss is unknown),
// block 500's skip of 400 000 (2.08 s at 192 kHz) is over the 2 s filled, and block 550 steps back.
std::uint32_t gaps_number(unsigned int b, std::uint32_t number) {
    switch (b) {
        case 0: return (1u << 28) - 7000u;
        case 200: return number + 480u;
        case 300: return 0u;
        case 500: return number + 400000u;
        case 550: return number - 5000u;
        default: return number;
    }
}

std::vector<Sample> gaps_stream(unsigned int blocks, bool filled) {
    std::vector<Sample> out;
    std::uint32_t number = 0;
    constexpr float kScale = 1.0f / 32768.0f;
    for (unsigned int b = 0; b < blocks; ++b) {
        number = gaps_number(b, number);
        if (b == 200 && filled) out.insert(out.end(), 480, Sample{});
        for (std::uint32_t i = 0; i < 1000; ++i) {
            const auto xi = static_cast<short>(static_cast<std::uint16_t>(number + i));
            const auto xq = static_cast<short>(-xi);
            out.emplace_back(xi * kScale, xq * kScale);
        }
        number += 1000u;
    }
    return out;
}

TEST(SdrplaySourceFake, FillsTheApisSkipsWithZerosAndSaysWhereInTheStreamAndTheRecording) {
    pretend("gaps");
    const Fake fake;
    Hold hold(fake);  // no block until the recording runs, so that the file starts where the stream does
    const auto path = kz4ap::test::temp_path("kz4ap_sdrplay_gaps.wav");
    SdrplaySettings settings = first_radio();  // 192 kHz
    settings.fill_gaps = true;
    SdrplaySource source(settings, kFake);
    source.start_recording(path);
    hold.release();
    const std::vector<Sample> expected = gaps_stream(600, true);
    const std::vector<Sample> got = read_samples(source, expected.size());
    ASSERT_GE(got.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) ASSERT_EQ(got[i], expected[i]) << "sample " << i;
    source.stop_recording();

    const RadioStatus status = source.radio_status();
    EXPECT_EQ(status.numbering_skips, 2u);
    EXPECT_EQ(status.numbering_skipped_samples, 400480u);
    EXPECT_EQ(status.filled_samples, 480u);
    EXPECT_EQ(status.numbering_steps_back, 1u);
    EXPECT_EQ(status.resets, 1u);
    EXPECT_EQ(status.losses, 0u) << "the clock check compares nothing before 30 s";
    EXPECT_FALSE(status.clock_armed);
    EXPECT_TRUE(status.numbers_ever_trusted);
    EXPECT_EQ(source.dropped_samples(), 0u);

    const std::vector<RadioGap> gaps = source.radio_gaps();
    ASSERT_EQ(gaps.size(), 4u);
    // Where: blocks of 1 000 before it, and the 480 zeros for any after block 200. The wrap at 2^28 is no gap.
    const struct {
        StreamGap::Kind kind;
        std::uint64_t at, samples;
        bool filled;
    } want[] = {{StreamGap::Kind::Numbering, 200000, 480, true},
                {StreamGap::Kind::Reset, 300480, 0, false},
                {StreamGap::Kind::Numbering, 500480, 400000, false},
                {StreamGap::Kind::NumberingBack, 550480, 5000, false}};
    ASSERT_TRUE(source.start_unix_ms());
    for (std::size_t k = 0; k < gaps.size(); ++k) {
        EXPECT_EQ(gaps[k].gap.kind, want[k].kind) << k;
        EXPECT_EQ(gaps[k].gap.at_sample, want[k].at) << k;
        EXPECT_EQ(gaps[k].gap.samples, want[k].samples) << k;
        EXPECT_EQ(gaps[k].gap.filled, want[k].filled) << k;
        EXPECT_FALSE(gaps[k].gap.confirmed) << k;
        EXPECT_DOUBLE_EQ(gaps[k].stream_s, static_cast<double>(want[k].at) / 192000.0) << k;
        ASSERT_TRUE(gaps[k].utc_unix_ms) << k;
        EXPECT_EQ(*gaps[k].utc_unix_ms, *source.start_unix_ms() + std::llround(gaps[k].stream_s * 1000.0)) << k;
    }

    // The recording: the same samples, the zeros included, and a sidecar row for each.
    const RecordingStatus recording = source.recording_status();
    EXPECT_EQ(recording.filled, 480u);
    EXPECT_EQ(recording.gaps, 4u);
    EXPECT_EQ(recording.gaps_path, gaps_sidecar_path(path));
    {
        WavIqReader reader(path);
        ASSERT_GE(reader.total_samples(), expected.size());
        std::vector<Sample> samples(expected.size());
        ASSERT_EQ(reader.read(samples), expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i) ASSERT_EQ(samples[i], expected[i]) << "the file's sample " << i;
    }
    std::ifstream sidecar(gaps_sidecar_path(path));
    std::vector<std::string> lines;
    for (std::string line; std::getline(sidecar, line);) lines.push_back(line);
    sidecar.close();
    ASSERT_EQ(lines.size(), 5u);
    const char* rows[] = {"numbering,200000,1.041667,480,2.500,480,", "reset,300480,1.565000,,,0,",
                          "numbering,500480,2.606667,400000,2083.333,0,", "numbering_back,550480,2.867083,5000,26.042,0,"};
    for (std::size_t k = 0; k < 4; ++k) {
        EXPECT_EQ(lines[k + 1].rfind(rows[k], 0), 0u) << lines[k + 1];
        EXPECT_EQ(lines[k + 1].substr(std::string(rows[k]).size()), utc_text(*gaps[k].utc_unix_ms) + ",") << lines[k + 1];
    }
    std::filesystem::remove(path);
    std::filesystem::remove(gaps_sidecar_path(path));
}

// By default the same skips are reported, as numbering, and nothing is put in: stream time counts the samples received.
TEST(SdrplaySourceFake, ByDefaultReportsTheApisSkipsWithoutFillingThem) {
    pretend("gaps");
    const Fake fake;
    Hold hold(fake);
    const auto path = kz4ap::test::temp_path("kz4ap_sdrplay_gaps_unfilled.wav");
    SdrplaySource source(first_radio(), kFake);
    source.start_recording(path);
    hold.release();
    const std::vector<Sample> expected = gaps_stream(600, false);
    const std::vector<Sample> got = read_samples(source, expected.size());
    ASSERT_GE(got.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) ASSERT_EQ(got[i], expected[i]) << "sample " << i;
    source.stop_recording();

    const RadioStatus status = source.radio_status();
    EXPECT_FALSE(status.fills_gaps);
    EXPECT_EQ(status.numbering_skips, 2u);
    EXPECT_EQ(status.numbering_skipped_samples, 400480u);
    EXPECT_EQ(status.filled_samples, 0u);
    EXPECT_EQ(status.numbering_steps_back, 1u);
    const std::vector<RadioGap> gaps = source.radio_gaps();
    ASSERT_EQ(gaps.size(), 4u);
    const std::uint64_t at[] = {200000, 300000, 500000, 550000};  // blocks of 1 000 before each, no filler
    for (std::size_t k = 0; k < gaps.size(); ++k) {
        EXPECT_EQ(gaps[k].gap.at_sample, at[k]) << k;
        EXPECT_FALSE(gaps[k].gap.filled) << k;
        EXPECT_DOUBLE_EQ(gaps[k].stream_s, static_cast<double>(at[k]) / 192000.0) << k;
    }
    EXPECT_EQ(gaps[0].gap.samples, 480u);
    const RecordingStatus recording = source.recording_status();
    EXPECT_EQ(recording.filled, 0u);
    EXPECT_EQ(recording.gaps, 4u);
    std::ifstream sidecar(gaps_sidecar_path(path));
    std::string header, first;
    std::getline(sidecar, header);
    std::getline(sidecar, first);
    sidecar.close();
    EXPECT_EQ(header, "kind,file_sample,file_s,samples,ms,filled_samples,utc,confirmed");
    EXPECT_EQ(first.rfind("numbering,200000,1.041667,480,2.500,0,", 0), 0u) << first;
    std::filesystem::remove(path);
    std::filesystem::remove(gaps_sidecar_path(path));
}

// A CSV row of the trace, split at commas.
std::vector<std::string> fields_of(const std::string& line) {
    std::vector<std::string> out(1);
    for (char c : line) {
        if (c == ',') out.emplace_back();
        else out.back() += c;
    }
    return out;
}

// --radio-trace: a row for every stream callback, with the API's numbers and flags as given, for every event and the program's
// Update answering it, and for every numbering skip and step back.
TEST(SdrplaySourceFake, TracesEveryCallbackAndEvent) {
    pretend("gaps");
    const Fake fake;
    const auto path = kz4ap::test::temp_path("kz4ap_sdrplay_trace.csv");
    {
        SdrplaySettings settings = first_radio();
        settings.trace_path = path;
        SdrplaySource source(settings, kFake);
        ASSERT_GE(read_samples(source, 600000).size(), 600000u);
        fake.event(0);
        ASSERT_TRUE(source.radio_trace_status());
        EXPECT_EQ(source.radio_trace_status()->path, path);
    }
    std::ifstream trace(path);
    std::vector<std::vector<std::string>> blocks, events, updates, numbering;
    std::string line;
    std::getline(trace, line);
    EXPECT_EQ(line, "kind,t_s,first_sample_num,num_samples,params_num_samples,reset,gr_changed,rf_changed,fs_changed,event,tuner,gr_db,"
                    "lna_gr_db,curr_gain_db,overload");
    std::getline(trace, line);
    EXPECT_EQ(line.rfind("start,0.0000000,,,,,,,,", 0), 0u) << line;
    double last_t = 0.0;
    while (std::getline(trace, line)) {
        const std::vector<std::string> f = fields_of(line);
        ASSERT_EQ(f.size(), 15u) << line;
        const double t = std::stod(f[1]);
        EXPECT_GE(t, last_t) << line;
        last_t = t;
        if (f[0] == "block") blocks.push_back(f);
        else if (f[0] == "event") events.push_back(f);
        else if (f[0] == "update") updates.push_back(f);
        else if (f[0] == "numbering") numbering.push_back(f);
        else ADD_FAILURE() << line;
    }
    trace.close();
    ASSERT_GE(blocks.size(), 600u);
    std::uint32_t number = 0;
    for (unsigned int b = 0; b < 600; ++b) {
        number = gaps_number(b, number);
        const auto& f = blocks[b];
        EXPECT_EQ(f[2], std::to_string(number & ((1u << 28) - 1u))) << b;
        EXPECT_EQ(f[3], "1000") << b;
        EXPECT_EQ(f[4], "1000") << b;
        EXPECT_EQ(f[5], b == 0 || b == 300 ? "1" : "0") << b;
        EXPECT_EQ(f[6], b == 25 ? "1" : "0") << b;
        EXPECT_EQ(f[7], b == 26 ? "1" : "0") << b;
        EXPECT_EQ(f[8], b == 27 ? "1" : "0") << b;
        number += 1000u;
    }
    ASSERT_EQ(numbering.size(), 3u);
    EXPECT_EQ(numbering[0][2], blocks[200][2]);
    EXPECT_EQ(numbering[0][3], "480");
    EXPECT_EQ(numbering[0][9], "skip");
    EXPECT_EQ(numbering[1][3], "400000");
    EXPECT_EQ(numbering[1][9], "skip");
    EXPECT_EQ(numbering[2][2], blocks[550][2]);
    EXPECT_EQ(numbering[2][3], "5000");
    EXPECT_EQ(numbering[2][9], "back");
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0][9], "power_overload_change");
    EXPECT_EQ(events[0][10], "1");
    EXPECT_EQ(events[0][14], "detected");
    ASSERT_EQ(updates.size(), 1u);
    EXPECT_EQ(updates[0][9], "overload_ack");
    EXPECT_GE(std::stod(updates[0][1]), std::stod(events[0][1]));
    std::filesystem::remove(path);
}

// The clock check through the source: the stand-in delivers 6 000 blocks of 1 000 at 96 kHz as fast as it can, its numbers
// skipping 48 000 at block 2 400, and the test's clock says each block arrived 1 000 / 96 000 s after the one before, and block 2 400
// 0.5 s late on top: 48 000 samples lost, which the numbers confirm. Found 20 windows on, put in its place in the stream, the
// status, the recording's sidecar and the trace.
TEST(SdrplaySourceFake, TheClockCheckFindsALossAndTheNumbersConfirmIt) {
    pretend("clock-loss");
    const Fake fake;
    Hold hold(fake);
    const auto path = kz4ap::test::temp_path("kz4ap_sdrplay_clock_loss.wav");
    const auto trace_path = kz4ap::test::temp_path("kz4ap_sdrplay_clock_loss.csv");
    {
        SdrplaySettings settings = first_radio();
        settings.sample_rate = 96000;
        settings.trace_path = trace_path;
        auto calls = std::make_shared<std::uint64_t>(0);  // the API's callback thread alone calls it
        settings.clock_s = [calls] {
            const std::uint64_t n = (*calls)++;
            return static_cast<double>(n) * 1000.0 / 96000.0 + (n >= 2400 ? 0.5 : 0.0);
        };
        SdrplaySource source(settings, kFake);
        source.start_recording(path);
        hold.release();
        read_until_received(source, 6000u * 1000u);  // reading, so that the pipeline's ring drops nothing
        // The loss, at 25 s of a 62.5 s stream, is held for a catch-up past the stream's end: ending it judges it.
        EXPECT_EQ(source.radio_status().losses, 0u);
        source.stop_stream();
        source.stop_recording();
        const RadioStatus status = source.radio_status();
        ASSERT_EQ(status.received, 6000u * 1000u);
        EXPECT_EQ(source.dropped_samples(), 0u);
        EXPECT_TRUE(status.clock_armed);
        ASSERT_EQ(status.losses, 1u);
        EXPECT_EQ(status.losses_confirmed, 1u);
        EXPECT_NEAR(static_cast<double>(status.lost_samples), 48000.0, DeliveryClock::kSizeToleranceMs * 96.0);
        EXPECT_EQ(status.numbering_skips, 1u);
        const std::vector<RadioGap> gaps = source.radio_gaps();
        ASSERT_EQ(gaps.size(), 2u);
        // In stream order (at one place, the numbers' skip first: it was listed first): the loss, placed at the start of a window
        // within one of block 2 400 (2 400 000 samples, 25 s), and the numbers' skip there.
        EXPECT_LE(gaps[0].gap.at_sample, gaps[1].gap.at_sample);
        const bool skip_first = gaps[0].gap.kind == StreamGap::Kind::Numbering;
        const RadioGap& lost = gaps[skip_first ? 1 : 0];
        const RadioGap& skip = gaps[skip_first ? 0 : 1];
        EXPECT_EQ(lost.gap.kind, StreamGap::Kind::Lost);
        EXPECT_TRUE(lost.gap.confirmed);
        EXPECT_EQ(lost.gap.samples, status.lost_samples);
        EXPECT_NEAR(static_cast<double>(lost.gap.at_sample), 2400000.0, 96000.0 * (1.0 + DeliveryClock::kWindowS));
        EXPECT_DOUBLE_EQ(lost.stream_s, static_cast<double>(lost.gap.at_sample) / 96000.0);
        EXPECT_EQ(skip.gap.kind, StreamGap::Kind::Numbering);
        EXPECT_EQ(skip.gap.at_sample, 2400000u);
        EXPECT_EQ(skip.gap.samples, 48000u);
        ASSERT_TRUE(lost.utc_unix_ms && skip.utc_unix_ms);
        // The sidecar: a row for each (and disk rows if this machine's disk fell behind the stand-in, which delivers as fast as it
        // can; then the places move, and only the rows' kinds are checked).
        const RecordingStatus recording = source.recording_status();
        std::vector<std::string> rows;
        {
            std::ifstream sidecar(gaps_sidecar_path(path));
            std::string line;
            std::getline(sidecar, line);  // the header
            while (std::getline(sidecar, line))
                if (line.rfind("disk,", 0) != 0) rows.push_back(line);
        }
        ASSERT_EQ(rows.size(), 2u);
        const std::string& lost_row = rows[skip_first ? 1 : 0];
        const std::string& skip_row = rows[skip_first ? 0 : 1];
        EXPECT_EQ(lost_row.rfind("lost,", 0), 0u) << lost_row;
        EXPECT_EQ(lost_row.substr(lost_row.size() - 2), ",1") << lost_row;
        EXPECT_EQ(skip_row.rfind("numbering,", 0), 0u) << skip_row;
        if (recording.dropped == 0) {
            EXPECT_EQ(lost_row.rfind("lost," + std::to_string(lost.gap.at_sample) + ",", 0), 0u) << lost_row;
            EXPECT_EQ(skip_row.rfind("numbering,2400000,25.000000,48000,500.000,0,", 0), 0u) << skip_row;
        }
    }
    std::ifstream trace(trace_path);
    int losses = 0;
    for (std::string line; std::getline(trace, line);) {
        if (line.rfind("loss,", 0) != 0) continue;
        ++losses;
        const std::vector<std::string> f = fields_of(line);
        EXPECT_EQ(f[9], "confirmed");
    }
    trace.close();
    EXPECT_EQ(losses, 1);
    std::filesystem::remove(path);
    std::filesystem::remove(gaps_sidecar_path(path));
    std::filesystem::remove(trace_path);
}

TEST(SdrplaySourceFake, NumbersThatCountNothingFillNothingAndSaySo) {
    pretend("unnumbered");
    SdrplaySource source(first_radio(), kFake);
    const std::vector<Sample> samples = read_samples(source, 5000);
    ASSERT_GE(samples.size(), 5000u);
    for (std::size_t i = 1; i < samples.size(); ++i)
        ASSERT_EQ(samples[i].real() * 32768.0f, samples[i - 1].real() * 32768.0f + 1.0f) << "nothing put in at " << i;
    read_until_received(source, 250000);
    const RadioStatus status = source.radio_status();
    EXPECT_FALSE(status.numbers_ever_trusted);
    EXPECT_GT(status.numbered_steps, 0u);
    EXPECT_EQ(status.unmatched_steps, status.numbered_steps);
    EXPECT_EQ(status.filled_samples, 0u);
    EXPECT_EQ(status.numbering_skips, 0u);
    EXPECT_TRUE(source.radio_gaps().empty());
}

}  // namespace
