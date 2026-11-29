// Receiver audio's Qt-free part (core/receiver_audio.hpp) and the plain decoder's (core/plain_decoder.hpp), with no sound device.
#include "plain_decoder.hpp"
#include "receiver_audio.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <set>
#include <string>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

std::vector<unsigned char> pcm(const std::vector<float>& mono, PcmFormat format, int channels) {
    std::vector<unsigned char> out(mono.size() * pcm_bytes(format) * static_cast<std::size_t>(channels));
    write_pcm(mono, format, channels, out.data());
    return out;
}

AudioInputDevice device(const std::string& name, int rate = 48000, int channels = 2, std::optional<PcmFormat> format = PcmFormat::Int16) {
    return AudioInputDevice{.id = "id-" + name, .name = name, .preferred_rate = rate, .preferred_channels = channels,
                            .preferred_format = format, .max_channels = channels};
}

}  // namespace

// Each format back to FS as write_pcm wrote it, to its quantization; any split of the bytes, a frame cut between two deliveries too.
TEST(PcmToMono, ReadsEveryFormatWhateverTheSplit) {
    const std::vector<float> mono = {0.0f, 0.5f, -0.5f, 0.25f, -1.0f, 0.999f, -0.125f};
    for (const PcmFormat format : {PcmFormat::UInt8, PcmFormat::Int16, PcmFormat::Int32, PcmFormat::Float}) {
        const std::vector<unsigned char> bytes = pcm(mono, format, 1);
        const double step = format == PcmFormat::UInt8 ? 1.0 / 128 : format == PcmFormat::Int16 ? 1.0 / 32768 : 1e-7;
        for (const std::size_t piece : {bytes.size(), std::size_t{1}, std::size_t{3}, std::size_t{5}}) {
            PcmToMono decode(format, 1, 0);
            std::vector<float> out;
            for (std::size_t i = 0; i < bytes.size(); i += piece)
                decode.push(std::span<const unsigned char>(bytes).subspan(i, std::min(piece, bytes.size() - i)), out);
            ASSERT_EQ(out.size(), mono.size());
            for (std::size_t i = 0; i < mono.size(); ++i) EXPECT_NEAR(out[i], mono[i], step) << i;
        }
    }
}

TEST(PcmToMono, TakesOneChannelOrTheMeanOfAll) {
    // Left 0.5, right -0.25, frame by frame (write_pcm writes every channel the same: build stereo by hand).
    std::vector<unsigned char> stereo;
    for (int i = 0; i < 4; ++i) {
        const std::vector<unsigned char> l = pcm({0.5f}, PcmFormat::Int16, 1), r = pcm({-0.25f}, PcmFormat::Int16, 1);
        stereo.insert(stereo.end(), l.begin(), l.end());
        stereo.insert(stereo.end(), r.begin(), r.end());
    }
    for (const auto& [channel, want] : {std::pair{0, 0.5f}, std::pair{1, -0.25f}, std::pair{kAllChannels, 0.125f}}) {
        PcmToMono decode(PcmFormat::Int16, 2, channel);
        EXPECT_EQ(decode.frame_bytes(), 4u);
        std::vector<float> out;
        decode.push(stereo, out);
        ASSERT_EQ(out.size(), 4u);
        for (const float v : out) EXPECT_FLOAT_EQ(v, want) << channel_name(channel);
    }
    EXPECT_THROW(PcmToMono(PcmFormat::Int16, 2, 2), std::invalid_argument);
    EXPECT_THROW(PcmToMono(PcmFormat::Int16, 0, 0), std::invalid_argument);
    EXPECT_EQ(channel_name(kAllChannels), "Both (mean)");
    EXPECT_EQ(channel_name(1), "Right");
}

// No device is opened unless the user named it, exactly and alone: never the default by itself.
// No device is opened unless the user named it exactly: never the default by itself. Two devices of one name are told apart by " #k".
TEST(PickAudioDevice, OpensOnlyTheDeviceNamedExactly) {
    std::vector<AudioInputDevice> devices = {device("Line In (USB Audio CODEC)"), device("Microphone (Realtek)")};
    devices[1].is_default = true;
    EXPECT_EQ(pick_audio_device(devices, "Line In (USB Audio CODEC)").index, 0u);
    const DevicePick none = pick_audio_device(devices, "");
    EXPECT_FALSE(none.index);
    EXPECT_NE(none.problem.find("no sound device chosen"), std::string::npos);
    EXPECT_NE(none.problem.find("Microphone (Realtek)"), std::string::npos);  // the list, for the user
    EXPECT_FALSE(pick_audio_device(devices, "Line In").index);                // not a prefix
    EXPECT_NE(pick_audio_device({}, "X").problem.find("no sound input device is there"), std::string::npos);
    // The same name twice (two identical USB codecs): each by its number in the system's order; the bare name picks neither.
    devices.push_back(device("Line In (USB Audio CODEC)"));
    devices[2].id = "the second";
    EXPECT_EQ(device_pick_names(devices),
              (std::vector<std::string>{"Line In (USB Audio CODEC) #1", "Microphone (Realtek)", "Line In (USB Audio CODEC) #2"}));
    EXPECT_EQ(pick_audio_device(devices, "Line In (USB Audio CODEC) #1").index, 0u);
    EXPECT_EQ(pick_audio_device(devices, "Line In (USB Audio CODEC) #2").index, 2u);
    const DevicePick bare = pick_audio_device(devices, "Line In (USB Audio CODEC)");
    EXPECT_FALSE(bare.index);
    EXPECT_NE(bare.problem.find("Line In (USB Audio CODEC) #2"), std::string::npos);
    // A device named literally like a generated name: that name picks neither (a stated limitation).
    devices.push_back(device("Line In (USB Audio CODEC) #1"));
    const DevicePick clash = pick_audio_device(devices, "Line In (USB Audio CODEC) #1");
    EXPECT_FALSE(clash.index);
    EXPECT_NE(clash.problem.find("more than one"), std::string::npos);
    EXPECT_EQ(pick_audio_device(devices, "Line In (USB Audio CODEC) #2").index, 2u);
}

TEST(ChooseCaptureFormat, TheDevicesOwnFormatFirstThenStandardOnes) {
    const auto all = [](const CaptureFormat&) { return true; };
    EXPECT_EQ(choose_capture_format(device("A", 44100, 2, PcmFormat::Float), 1, all), (CaptureFormat{44100, 2, PcmFormat::Float}));
    // A rate the engine does not take, or a format not read: 48 kHz 16-bit.
    EXPECT_EQ(choose_capture_format(device("B", 7000, 2), 0, all), (CaptureFormat{48000, 2, PcmFormat::Int16}));
    EXPECT_EQ(choose_capture_format(device("C", 48000, 2, std::nullopt), 0, all), (CaptureFormat{48000, 2, PcmFormat::Int16}));
    // A device with one channel only cannot give the right one.
    EXPECT_FALSE(choose_capture_format(device("D", 48000, 1), 1, all));
    EXPECT_EQ(choose_capture_format(device("D", 48000, 1), kAllChannels, all), (CaptureFormat{48000, 1, PcmFormat::Int16}));
    // One that prefers mono but has two channels gives the right one in stereo, at its own rate and format.
    AudioInputDevice mono_pref = device("E", 44100, 1, PcmFormat::Float);
    mono_pref.max_channels = 2;
    EXPECT_EQ(choose_capture_format(mono_pref, 1, all), (CaptureFormat{44100, 2, PcmFormat::Float}));
    EXPECT_EQ(choose_capture_format(mono_pref, 0, all), (CaptureFormat{44100, 1, PcmFormat::Float}));
    // What the device supports decides among the candidates, in order.
    const auto only_float_mono = [](const CaptureFormat& f) { return f.format == PcmFormat::Float && f.channels == 1 && f.rate == 44100; };
    EXPECT_EQ(choose_capture_format(device("F", 96000, 2), 0, only_float_mono), (CaptureFormat{44100, 1, PcmFormat::Float}));
    EXPECT_FALSE(choose_capture_format(device("F", 96000, 2), 0, [](const CaptureFormat&) { return false; }));
}

// The owner (2026-11-28): "We can't do receiver audio while you use the SDR, I only have the one antenna." And one receiver-audio input
// a program (coordinator's ruling, 2026-11-29).
TEST(LiveInputs, ReceiverAudioAndTheSdrNeverRunAtOnceAndOneReceiverAudio) {
    LiveInputs inputs;
    int window_a = 0, window_b = 0;
    EXPECT_FALSE(inputs.refusal(LiveInput::ReceiverAudio, &window_a));
    inputs.claim(LiveInput::Sdr, &window_a);
    const std::optional<std::string> why = inputs.refusal(LiveInput::ReceiverAudio, &window_b);
    ASSERT_TRUE(why);
    EXPECT_NE(why->find("one antenna"), std::string::npos);
    EXPECT_TRUE(inputs.refusal(LiveInput::ReceiverAudio, &window_a));  // in the same window too
    EXPECT_FALSE(inputs.refusal(LiveInput::Sdr, &window_a));            // the SDR's own restart
    inputs.release(LiveInput::Sdr, &window_b);                          // another window's release frees nothing
    EXPECT_TRUE(inputs.refusal(LiveInput::ReceiverAudio, &window_b));
    inputs.release(LiveInput::Sdr, &window_a);
    EXPECT_FALSE(inputs.refusal(LiveInput::ReceiverAudio, &window_b));
    inputs.claim(LiveInput::ReceiverAudio, &window_b);
    EXPECT_FALSE(inputs.refusal(LiveInput::ReceiverAudio, &window_b));  // its own restart with new settings
    const std::optional<std::string> second = inputs.refusal(LiveInput::ReceiverAudio, &window_a);
    ASSERT_TRUE(second);
    EXPECT_NE(second->find("another window"), std::string::npos);
    EXPECT_TRUE(inputs.refusal(LiveInput::Sdr, &window_a));
    EXPECT_TRUE(inputs.refusal(LiveInput::Sdr, &window_b));
    inputs.release(LiveInput::ReceiverAudio, &window_b);
    EXPECT_FALSE(inputs.refusal(LiveInput::Sdr, &window_a));
    EXPECT_FALSE(inputs.running(LiveInput::ReceiverAudio));
}
namespace {

TrackEvent born(std::uint32_t id, double freq_hz) {
    Track t;
    t.id = id;
    t.freq_hz = freq_hz;
    t.snr_db = 12.0f;
    t.start_time_s = 1.0;
    return TrackEvent{TrackEvent::Kind::Born, t};
}

TrackEvent died(std::uint32_t id) {
    Track t;
    t.id = id;
    return TrackEvent{TrackEvent::Kind::Died, t};
}

DecodedTextEvent moved(std::uint32_t id, double freq_hz) { return DecodedTextEvent{id, freq_hz, {DecodedSymbol{"E", 1.0f, 2.0, 2.05}}, 20.0f, 1.0f}; }

}  // namespace

// The automatic pane: the live signal nearest the pitch within 250 Hz; it stays on its signal unless another is nearer the pitch by
// more than 50 Hz, or its own has ended or left the reach.
TEST(PlainDecoder, TheAutomaticPaneFollowsTheSignalNearestThePitch) {
    TrackTable table;
    SignalFollow follow;
    EXPECT_FALSE(auto_pick(table, follow, 600.0));
    table.apply(born(1, 1000.0));  // 400 Hz off: out of reach
    EXPECT_FALSE(auto_pick(table, follow, 600.0));
    table.apply(born(2, 700.0));
    table.apply(born(3, 820.0));
    EXPECT_EQ(auto_pick(table, follow, 600.0), 2u);
    ASSERT_TRUE(follow.follow(table, 2));
    EXPECT_FALSE(auto_pick(table, follow, 600.0));  // already on it
    table.apply(born(4, 660.0));                    // 40 Hz nearer: not enough
    follow.update(table);
    EXPECT_FALSE(auto_pick(table, follow, 600.0));
    table.apply(born(5, 610.0));  // 90 Hz nearer: moves
    EXPECT_EQ(auto_pick(table, follow, 600.0), 5u);
    ASSERT_TRUE(follow.follow(table, 5));
    table.apply(died(5));
    follow.update(table);
    EXPECT_EQ(auto_pick(table, follow, 600.0), 4u);  // its own ended
    ASSERT_TRUE(follow.follow(table, 4));
    table.apply(moved(4, 900.0));  // drifted (or the radio retuned) out of reach
    follow.update(table);
    EXPECT_EQ(auto_pick(table, follow, 600.0), 2u);
    // The lower sideband's pitch is negated.
    TrackTable lower;
    lower.apply(born(7, -640.0));
    EXPECT_EQ(auto_pick(lower, SignalFollow{}, -600.0), 7u);
    EXPECT_FALSE(auto_pick(lower, SignalFollow{}, 600.0));
}

// The passband's view of a row at 48 kHz (2 048 bins of 23.4375 Hz): 200 to 3 100 Hz of audio, rising left to right on both sidebands.
TEST(PlainDecoder, ThePassbandViewCutsTheRowInAudioOrder) {
    const PassbandView usb = passband_view(48000, 2048, 300.0, 3000.0, false);
    EXPECT_EQ(usb.first_audio_bin, 9);  // ceil(200 / 23.4375)
    EXPECT_EQ(usb.columns, 132 - 9 + 1);  // floor(3100 / 23.4375) = 132
    EXPECT_DOUBLE_EQ(usb.center_audio_hz, (9 + 124 / 2.0) * 23.4375);
    WaterfallRow row;
    row.time_s = 3.5;
    for (int k = 0; k < 2048; ++k) row.dbfs.push_back(static_cast<float>(k));  // each bin's value its index
    const WaterfallRow cut = usb.cut(row);
    ASSERT_EQ(cut.dbfs.size(), 124u);
    EXPECT_EQ(cut.dbfs.front(), 1024.0f + 9);
    EXPECT_EQ(cut.dbfs.back(), 1024.0f + 132);
    EXPECT_EQ(cut.time_s, 3.5);
    const PassbandView lsb = passband_view(48000, 2048, 300.0, 3000.0, true);
    const WaterfallRow lcut = lsb.cut(row);
    EXPECT_EQ(lcut.dbfs.front(), 1024.0f - 9);  // audio 211 Hz is the engine's -211 Hz
    EXPECT_EQ(lcut.dbfs.back(), 1024.0f - 132);
    EXPECT_DOUBLE_EQ(lsb.audio_hz(-700.0), 700.0);
    EXPECT_DOUBLE_EQ(usb.widget_hz(usb.center_audio_hz + 50.0), 50.0);
    EXPECT_TRUE(usb.cut(WaterfallRow{0.0, std::vector<float>(100, 0.0f)}).dbfs.empty());
    // Clipped at 0 Hz.
    EXPECT_EQ(passband_view(48000, 2048, 50.0, 3000.0, false).first_audio_bin, 0);
    // The skimmer's form: the engine's passband on the lower sideband, in the engine's order (RF rising to the right).
    const PassbandView engine = passband_view(48000, 2048, -3000.0, -300.0, false, -24000.0);
    EXPECT_EQ(engine.first_audio_bin, -132);
    EXPECT_EQ(engine.columns, 124);
    const WaterfallRow ecut = engine.cut(row);
    EXPECT_EQ(ecut.dbfs.front(), 1024.0f - 132);
    EXPECT_EQ(ecut.dbfs.back(), 1024.0f - 9);
    EXPECT_DOUBLE_EQ(engine.widget_hz(-1000.0), -1000.0 - engine.center_audio_hz);
}

// The status line's warnings for a running sound card: nothing delivered (the radio's watch), only exact zeros for 5 s, or the audio
// received short of the clock beyond the allowance (buffer + 0.5 s + 200 ppm of the time).
TEST(SoundCardHealth, WarnsOfSilenceZerosAndAudioLostToTheClock) {
    EXPECT_DOUBLE_EQ(clock_shortfall_s(48000 * 10, 48000, 12.0), 2.0);
    EXPECT_DOUBLE_EQ(clock_allowance_s(1.0, 1000.0), 1.0 + 0.5 + 0.2);
    EXPECT_TRUE(sound_card_warnings(false, 0.0, 480000, 0, 48000, 0.3, 1.5).empty());
    const auto silent = sound_card_warnings(true, 7.0, 480000, 0, 48000, 7.0, 1.5);
    ASSERT_EQ(silent.size(), 1u);  // the silence, not the clock as well
    EXPECT_EQ(silent[0], "THE SOUND CARD HAS DELIVERED NOTHING FOR 7 s");
    const auto zeros = sound_card_warnings(false, 0.0, 480000, 48000 * 5, 48000, 0.0, 1.5);
    ASSERT_EQ(zeros.size(), 1u);
    EXPECT_NE(zeros[0].find("only zeros (5 s): muted, or blocked in Windows' privacy settings?"), std::string::npos);
    EXPECT_TRUE(sound_card_warnings(false, 0.0, 480000, 48000 * 5 - 1, 48000, 0.0, 1.5).empty());  // 1 sample short of 5 s
    EXPECT_TRUE(sound_card_warnings(false, 0.0, 0, 0, 48000, 0.0, 1.5).empty());                   // nothing yet: the watch's
    const auto lost = sound_card_warnings(false, 0.0, 480000, 0, 48000, 2.25, 1.5);
    ASSERT_EQ(lost.size(), 1u);
    EXPECT_NE(lost[0].find("2.25 s behind the clock"), std::string::npos);
}