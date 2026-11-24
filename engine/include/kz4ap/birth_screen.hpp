// A keying test before a track is born (EngineConfig::birth_screen_s; docs/signal-processing.md, section 6 and A.6, "The birth
// screen"). A Morse station's key is up part of every second: between elements, letters and words its power at the band's spectrum
// falls to the noise, many times a second. A steady signal's does not: a carrier, or an FT8 signal during its 12.64 s transmission
// (8-FSK, tones 6.25 Hz apart, 50 Hz wide, constant envelope), which falls to the noise only between transmissions (2.36 s of each
// 15 s). A candidate that reads steady over the last window_s is not born: it stays a candidate and is tested again on the
// detector's next frame.
//
// The test, on the band's spectrum frames (section 4: Hann, bins of b = fs / N Hz, a frame every hop): P_k, the sum of the power of
// the 2h + 1 bins within half_width_hz of the candidate (h = round(half_width_hz / b)), FS^2, for each of the last n = round(window_s
// / hop_s) frames; Pn = (2h + 1) N0 ENBW, the noise those bins hold on average, N0 the hiss estimator's density (FS^2/Hz) and ENBW =
// 1.5 b the bin's equivalent noise bandwidth (derived). A frame is lit when P_k >= Pn 10^(dark_db / 10) and, with drop_db > 0,
// P_k >= max_k P_k 10^(-drop_db / 10) (within drop_db of the window's highest frame: a strong station's short gaps, where the
// window's skirts still hold its marks, read dark; an FT8 signal's tones, 0 to -8 dB across the bins, do not), else dark. The candidate is
// steady, and held, when over those frames it changes between lit and dark at most max_changes times and its longest lit run lasts
// at least lit_s: an FT8 signal's end, start or gap changes it at most twice; a keyed station's elements and letters many times.
//
// Why weak signals pass: on noise alone, the 2h + 1 = 3 Hann bins' sum, of mean Pn, stays below 4 Pn (dark_db = 6 dB) in all but a few
// frames in a thousand (derived for its 2 to 3 complex degrees of freedom), so a key-up frame of any station reads dark, and a weak
// signal (a steady one under about -3 dB S500, a keyed one of any level) flickers between lit and dark or stays dark: only a signal
// steady and strong in every frame is held. Its cost is a station whose key-up never reaches the noise in those bins: a strong
// neighbor's leak there, keying faster than the frames resolve, a held carrier (tuning) until it keys, or keying so slow that fewer
// than max_changes + 1 changes fall within window_s.
#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace kz4ap {

class BirthScreen {
public:
    // sample_rate, Hz; fft_size and hop, samples (the band's analyzer); window_s, s; half_width_hz, Hz; dark_db, dB re the noise in
    // those bins. keep_s, s: how much of the past the ring holds, at least window_s (a probe may ask for more).
    // max_changes, changes between lit and dark; lit_s, s; drop_db, dB re the window's highest frame (0: no such condition).
    BirthScreen(int sample_rate, int fft_size, int hop, double window_s, double half_width_hz, double dark_db, int max_changes,
                double lit_s, double drop_db, double keep_s = 0.0);

    // A band frame: fft_size powers, FS^2 per bin, lowest frequency first (SpectrumFrame::power_fs2).
    void push(std::span<const float> power_fs2);

    // Whether the candidate at freq_hz (from the span's center) may be born: false when it reads steady over the last window_s, as
    // above, noise_fs2_per_hz the hiss's N0 there; true when no frame is held yet or N0 is 0 (no estimate: nothing is held back).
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
    int max_changes_;
    std::size_t lit_frames_;
    double drop_ratio_;  // 0: no such condition
    std::size_t capacity_;
    std::vector<float> ring_;  // capacity_ frames of fft_size_ powers
    std::size_t next_ = 0;     // the slot the next frame goes to
    std::size_t held_ = 0;
};

}  // namespace kz4ap
