// kz4ap-listen: one station of an I/Q recording as audio, to check a decoding by ear: the signal at one frequency, shifted to
// an audio tone and filtered narrow, written as a mono 16-bit PCM WAV (docs/signal-processing.md, A.13).
//   kz4ap-listen IN.wav OUT.wav (--khz KHZ | --offset-hz HZ) --start S --seconds S [--mirror] [--center-khz KHZ]
//                [--tone-hz HZ] [--bandwidth-hz HZ] [--filter-center-hz HZ] [--rate 8000|12000] [--track-filter] [--gain-db DB]
// With --live, the app's listening chain instead (live_listen.hpp, A.15): AGC, the device's rate (--rate, default 48000), the pitch
// (--tone-hz) and the CW filter (--bandwidth-hz), in blocks of 20 ms as a recording at 1x reaches it, with the chain's CPU per second
// of stream. It writes a file only; it plays nothing.
#include "kz4ap/cpu_time.hpp"
#include "kz4ap/listen.hpp"
#include "kz4ap/live_listen.hpp"
#include "kz4ap/recording_reader.hpp"
#include "kz4ap/utc_time.hpp"
#include "kz4ap/wav_reader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <span>
#include <string>
#include <vector>

using namespace kz4ap;

namespace {

// The peak the gain sets when --gain-db is not given, dBFS (20 log10 of the peak over 1 FS): 1 dB below full scale, for a
// player's own resampling (heuristic).
constexpr double kPeakDbfs = -1.0;

double db(double ratio) { return ratio > 0.0 ? 10.0 * std::log10(ratio) : -INFINITY; }

constexpr const char* kUsage =
    "usage: kz4ap-listen IN.wav OUT.wav (--khz KHZ | --offset-hz HZ) --start S --seconds S [--mirror] [--center-khz KHZ]\n"
    "                    [--tone-hz HZ] [--bandwidth-hz HZ] [--filter-center-hz HZ] [--rate 8000|12000] [--track-filter] [--gain-db DB]\n"
    "  --khz          the station's frequency, kHz (needs the recording's center: header, file name or --center-khz)\n"
    "  --offset-hz    the station's frequency as an offset from the recording's center, Hz\n"
    "                 (either way within the band the recording holds flat: +/-86 kHz of a 250 kHz recording, resampled)\n"
    "  --start        the clip's start, s from the recording's first sample\n"
    "  --seconds      the clip's length, s (shortened to the recording's end)\n"
    "  --mirror       the receiver's spectrum is inverted (an SDR on a transceiver's IF output)\n"
    "  --tone-hz      the audio tone the station is heard at, Hz (default 600)\n"
    "  --bandwidth-hz the listening filter's width at -6 dB re the passband, Hz (default 500)\n"
    "  --rate         the audio's rate, samples/s (default 12000)\n"
    "  --filter-center-hz the audio frequency the listening filter is centered on, Hz (default: the tone): a receiver's\n"
    "                 filter, the station at --tone-hz within it (--bandwidth-hz 2400 --filter-center-hz 1500: 300 to 2700 Hz)\n"
    "  --track-filter the engine's own channel filter instead (+/-150 Hz at -6 dB re the passband): what a track's decoder reads\n"
    "  --gain-db      a fixed gain, dB re unity (1 FS in, 1 FS out), instead of setting the clip's peak to -1 dBFS\n"
    "  --live         the app's listening chain instead: AGC, the device's rate (--rate, default 48000), --tone-hz the pitch,\n"
    "                 --bandwidth-hz the CW filter (default 200); its CPU per second of stream reported. --gain-db then\n"
    "                 turns the AGC off at that gain; --volume-db DB re the AGC's level (default -10)\n";

// --live: the app's chain (LiveListener) over the clip in blocks of 20 ms, as a recording at 1x reaches the pipeline, the audio
// written as it comes (MonoWavWriter), the chain's CPU timed around each block on this thread.
int run_live(RecordingReader& reader, const std::string& out, const ListenConfig& config, bool rate_given, bool bandwidth_given,
             std::optional<double> gain_db, std::optional<double> volume_db, double start_s, double duration_s) {
    LiveListenConfig lc;
    lc.input_rate = reader.sample_rate();
    lc.output_rate = rate_given ? config.audio_rate : 48000;
    lc.pitch_hz = config.tone_hz;
    if (bandwidth_given) lc.bandwidth_hz = config.bandwidth_hz;  // else the app's default
    lc.volume_db = gain_db ? 0.0 : volume_db.value_or(-10.0);
    if (gain_db) {
        lc.agc.enabled = false;
        lc.agc.fixed_gain_db = *gain_db;
    }
    LiveListener listener(lc);
    listener.tune(config.offset_hz, true);
    MonoWavWriter wav(out, lc.output_rate);
    const auto block = static_cast<std::size_t>(lc.input_rate / 50);
    auto remaining = static_cast<std::uint64_t>(std::llround(duration_s * lc.input_rate));
    reader.seek(static_cast<std::uint64_t>(std::llround(start_s * lc.input_rate)));
    std::vector<Sample> iq(block);
    std::vector<float> audio;
    double cpu_s = 0.0, peak = 0.0;
    std::uint64_t taken = 0;
    while (remaining > 0) {
        const std::size_t n = reader.read(std::span<Sample>(iq).first(static_cast<std::size_t>(std::min<std::uint64_t>(block, remaining))));
        if (n == 0) break;
        audio.clear();
        const double from = thread_cpu_precise_seconds();
        listener.push(std::span<const Sample>(iq).first(n), audio);
        cpu_s += thread_cpu_precise_seconds() - from;
        for (const float v : audio) peak = std::max(peak, static_cast<double>(std::abs(v)));
        wav.write(audio);  // nothing reaches its 1 FS: the chain clips at kSafetyClipFs
        taken += n;
        remaining -= n;
    }
    wav.close();
    const double stream_s = static_cast<double>(taken) / lc.input_rate;
    std::fprintf(stderr, "kz4ap-listen --live: %.1f Hz from the center, %.3f s of stream from %.3f s at %d samples/s\n", config.offset_hz,
                 stream_s, start_s, lc.input_rate);
    std::fprintf(stderr, "  pitch %.0f Hz, CW filter %.0f Hz wide at -6 dB re the passband (centered on %.0f Hz of audio), %d samples/s out\n",
                 lc.pitch_hz, lc.bandwidth_hz, listener.filter_center_hz(), lc.output_rate);
    if (gain_db) std::fprintf(stderr, "  AGC off, gain %+.2f dB re unity\n", *gain_db);
    else std::fprintf(stderr, "  AGC on, volume %.1f dB re its level; noise in the band at the end %.2f dBFS (re 1 FS^2)\n", lc.volume_db,
                      listener.noise_power_fs2() ? db(*listener.noise_power_fs2()) : -INFINITY);
    std::fprintf(stderr, "  chain delay %.2f ms; CPU %.4f s on one thread: %.3f ms per s of stream\n", 1000.0 * listener.delay_s(), cpu_s,
                 stream_s > 0.0 ? 1000.0 * cpu_s / stream_s : 0.0);
    std::fprintf(stderr, "  %s: %llu samples, peak %.2f dBFS (re 1 FS^2), %llu held at the %.1f FS safety clip\n", out.c_str(),
                 static_cast<unsigned long long>(wav.samples()), db(peak * peak), static_cast<unsigned long long>(listener.clipped()),
                 LiveListener::kSafetyClipFs);
    return 0;
}

double number(const std::string& name, const char* text) {
    std::size_t used = 0;
    double v = 0.0;
    try {
        v = std::stod(text, &used);
    } catch (const std::exception&) {  // std::stod's own message names no argument
        used = 0;
    }
    if (used == 0 || used != std::string(text).size() || !std::isfinite(v))
        throw std::runtime_error(name + " wants a number: " + text);
    return v;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        std::string in, out;
        bool mirror = false;
        std::optional<double> khz, offset_hz, start_s, seconds, center_hz, gain_db, volume_db;
        bool bandwidth_given = false, live = false, rate_given = false;
        ListenConfig config;
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            auto value = [&]() -> double {
                if (i + 1 >= argc) throw std::runtime_error(a + " wants a value");
                return number(a, argv[++i]);
            };
            if (a == "--help" || a == "-h") {
                std::fputs(kUsage, stdout);
                return 0;
            } else if (a == "--mirror") mirror = true;
            else if (a == "--track-filter") config.track_filter = true;
            else if (a == "--khz") khz = value();
            else if (a == "--offset-hz") offset_hz = value();
            else if (a == "--start") start_s = value();
            else if (a == "--seconds") seconds = value();
            else if (a == "--center-khz") center_hz = 1000.0 * value();
            else if (a == "--tone-hz") config.tone_hz = value();
            else if (a == "--filter-center-hz") config.filter_center_hz = value();
            else if (a == "--bandwidth-hz") {
                config.bandwidth_hz = value();
                bandwidth_given = true;
            } else if (a == "--rate") {
                config.audio_rate = static_cast<int>(value());
                rate_given = true;
            }
            else if (a == "--gain-db") gain_db = value();
            else if (a == "--live") live = true;
            else if (a == "--volume-db") volume_db = value();
            else if (!a.empty() && a[0] != '-' && in.empty()) in = a;
            else if (!a.empty() && a[0] != '-' && out.empty()) out = a;
            else throw std::runtime_error("unknown argument: " + a + "\n" + kUsage);
        }
        if (in.empty() || out.empty() || !start_s || !seconds || khz.has_value() == offset_hz.has_value())
            throw std::runtime_error(std::string("give IN.wav, OUT.wav, one of --khz and --offset-hz, --start and --seconds\n") + kUsage);
        if (bandwidth_given && config.track_filter)
            throw std::runtime_error("--bandwidth-hz and --track-filter exclude each other: the track's filter has its own width");
        if (std::filesystem::exists(out) && std::filesystem::equivalent(in, out)) throw std::runtime_error("the clip would overwrite the recording");

        RecordingReader reader(in, RecordingOptions{.mirror = mirror, .input = RecordingInput::Iq});
        if (!center_hz) center_hz = reader.info().center_hz;
        if (!center_hz) center_hz = center_hz_from_file_name(path_text(std::filesystem::path(in).filename()), reader.file_rate());
        if (khz) {
            if (!center_hz) throw std::runtime_error("the recording's center is unknown (no header, no frequency in its name): give --center-khz, or --offset-hz");
            config.offset_hz = 1000.0 * *khz - *center_hz;
        } else {
            config.offset_hz = *offset_hz;
        }
        const double length_s = static_cast<double>(reader.total_samples()) / reader.sample_rate();
        if (*start_s >= length_s)
            throw std::runtime_error("the recording lasts " + std::to_string(length_s) + " s; the start is past its end");
        double duration = *seconds;
        if (*start_s + duration > length_s) {
            duration = length_s - *start_s;
            std::fprintf(stderr, "kz4ap-listen: the recording ends at %.3f s; the clip is shortened to %.3f s\n", length_s, duration);
        }

        if (live) {
            if (config.track_filter || config.filter_center_hz)
                throw std::runtime_error("--live has its own CW filter: no --track-filter or --filter-center-hz");
            return run_live(reader, out, config, rate_given, bandwidth_given, gain_db, volume_db, *start_s, duration);
        }
        if (volume_db) throw std::runtime_error("--volume-db goes with --live");
        const ListenClip clip = listen_clip(reader, config, *start_s, duration);
        float peak = 0.0f;
        double power = 0.0;
        for (const float v : clip.audio) {
            peak = std::max(peak, std::abs(v));
            power += static_cast<double>(v) * v;
        }
        power /= static_cast<double>(std::max<std::size_t>(1, clip.audio.size()));
        const double gain = gain_db ? std::pow(10.0, *gain_db / 20.0)
                                    : (peak > 0.0f ? std::pow(10.0, kPeakDbfs / 20.0) / peak : 1.0);
        const std::uint64_t clipped = write_mono_wav16(out, config.audio_rate, clip.audio, gain);

        std::fprintf(stderr, "%s: %.1f Hz from the center", in.c_str(), config.offset_hz);
        if (center_hz) std::fprintf(stderr, " (%.3f kHz, center %.3f kHz)", (*center_hz + config.offset_hz) / 1000.0, *center_hz / 1000.0);
        std::fprintf(stderr, ", %s; %.3f s from %.3f s", mirror ? "mirrored" : "not mirrored", duration, *start_s);
        if (reader.info().start_unix_ms) {
            const auto ms = *reader.info().start_unix_ms + static_cast<std::int64_t>(std::llround(1000.0 * *start_s));
            const CivilTime c = civil_from_unix_ms(ms);
            std::fprintf(stderr, " (%04d-%02d-%02d %02d:%02d:%02d.%03d UTC)", c.year, c.month, c.day, c.hour, c.minute, c.second, c.millisecond);
        }
        if (config.track_filter) std::fprintf(stderr, "\n  the track's channel filter (+/-150 Hz at -6 dB re the passband)");
        else std::fprintf(stderr, "\n  listening filter %.0f Hz wide at -6 dB re the passband, centered on %.0f Hz of the audio",
                          config.bandwidth_hz, config.filter_center_hz ? *config.filter_center_hz : config.tone_hz);
        std::fprintf(stderr, ", tone %.0f Hz, %d samples/s\n", config.tone_hz, config.audio_rate);
        std::fprintf(stderr, "  power in the band %.2f dBFS (re 1 FS^2, the recording's scale); gain %+.2f dB re unity (%s)\n",
                     db(clip.band_power_fs2), 20.0 * std::log10(gain), gain_db ? "fixed" : "the clip's peak to -1 dBFS");
        std::fprintf(stderr, "  %s: peak %.2f dBFS, rms %.2f dBFS (re 1 FS^2; a full-scale sine reads -3.01), %llu samples clipped\n",
                     out.c_str(), db(static_cast<double>(peak) * peak * gain * gain), db(power * gain * gain),
                     static_cast<unsigned long long>(clipped));
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "kz4ap-listen: %s\n", e.what());
        return 1;
    }
}
