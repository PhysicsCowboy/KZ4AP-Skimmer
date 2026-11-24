// A keying test before a track is born (EngineConfig::birth_screen_s; docs/signal-processing.md, section 6 and A.6, "The birth
// screen"). A Morse station's key is up part of every second: between elements, letters and words its power at the band's spectrum
// falls to the noise. A steady signal's does not: a carrier, or an FT8 signal during its 12.64 s transmission (8-FSK, tones 6.25 Hz
// apart, 50 Hz wide, constant envelope). A candidate whose power has stood well above the noise in every frame of the last
// window_s is not born: it stays a candidate and is tested again on the detector's next frame.
//
// The test, on the band's spectrum frames (section 4: Hann, bins of b = fs / N Hz, a frame every hop): P_k, the sum of the power of
// the 2h + 1 bins within half_width_hz of the candidate (h = round(half_width_hz / b)), FS^2, for each of the last n = round(window_s
// / hop_s) frames; Pn = (2h + 1) N0 ENBW, the noise those bins hold on average, N0 the hiss estimator's density (FS^2/Hz) and ENBW =
// 1.5 b the bin's equivalent noise bandwidth (derived). The candidate is keyed when some P_k < Pn 10^(dark_db / 10).
//
// Why noise is safe: on noise alone, the 2h + 1 = 3 Hann bins' sum, of mean Pn, stays below 4 Pn (dark_db = 6 dB) in all but a few
// frames in a thousand (derived for its 2 to 3 complex degrees of freedom), so a key-up frame of any station reads dark, and so does a
// weak steady signal's frame at a few dB above the noise most of the time: only a signal steady and strong (several dB above dark_db
// in every frame) is held. Its cost is a station whose key-up never reaches the noise within window_s in those bins: a strong
// neighbor's leak there, keying faster than the frames resolve, or a held carrier (tuning) until it keys.
#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace kz4ap {

class BirthScreen {
public:
    // sample_rate, Hz; fft_size and hop, samples (the band's analyzer); window_s, s; half_width_hz, Hz; dark_db, dB re the noise in
    // those bins. keep_s, s: how much of the past the ring holds, at least window_s (a probe may ask for more).
    BirthScreen(int sample_rate, int fft_size, int hop, double window_s, double half_width_hz, double dark_db, double keep_s = 0.0);

    // A band frame: fft_size powers, FS^2 per bin, lowest frequency first (SpectrumFrame::power_fs2).
    void push(std::span<const float> power_fs2);

    // Whether the candidate at freq_hz (from the span's center) shows a key-up within the last window_s: true when a frame's P_k stood
    // below dark_db above the noise, noise_fs2_per_hz the hiss's N0 there; true too when no frame is held yet or N0 is 0 (no
    // estimate: nothing is held back).
    bool keyed(double freq_hz, double noise_fs2_per_hz) const;

    // The bins' power P_k, FS^2, of the frame `age` frames back (0 the latest), over the bins within `half_bins` of freq_hz's bin.
    double band_power(double freq_hz, int half_bins, std::size_t age) const;
    std::size_t frames_held() const { return held_; }
    std::size_t window_frames() const { return window_frames_; }
    int half_bins() const { return half_bins_; }
    double noise_per_bin_fs2(double noise_fs2_per_hz) const { return noise_fs2_per_hz * enbw_hz_; }
    int bin_of(double freq_hz) const;  // the frame's index of the bin nearest freq_hz, clamped to the span

private:
    int fft_size_;
    double bin_hz_;
    double enbw_hz_;
    int half_bins_;
    double dark_ratio_;
    std::size_t window_frames_;
    std::size_t capacity_;
    std::vector<float> ring_;  // capacity_ frames of fft_size_ powers
    std::size_t next_ = 0;     // the slot the next frame goes to
    std::size_t held_ = 0;
};

}  // namespace kz4ap
