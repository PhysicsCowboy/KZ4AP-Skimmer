#include "kz4ap/birth_screen.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace kz4ap {

BirthScreen::BirthScreen(int sample_rate, int fft_size, int hop, double window_s, double half_width_hz, double dark_db, double keep_s) {
    if (sample_rate <= 0 || fft_size <= 0 || hop <= 0 || !(window_s > 0.0) || !std::isfinite(window_s) || !(half_width_hz >= 0.0) ||
        !std::isfinite(half_width_hz) || !std::isfinite(dark_db) || !(keep_s >= 0.0) || !std::isfinite(keep_s))
        throw std::invalid_argument("birth screen: rates and sizes positive, window_s positive (s), half_width_hz not negative (Hz), "
                                    "dark_db finite (dB), keep_s not negative (s)");
    fft_size_ = fft_size;
    bin_hz_ = static_cast<double>(sample_rate) / fft_size;
    enbw_hz_ = 1.5 * bin_hz_;  // the Hann window's (derived; docs/signal-processing.md, section 4)
    half_bins_ = static_cast<int>(std::lround(half_width_hz / bin_hz_));
    dark_ratio_ = std::pow(10.0, dark_db / 10.0);
    const double hop_s = static_cast<double>(hop) / sample_rate;
    window_frames_ = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(window_s / hop_s)));
    capacity_ = std::max(window_frames_, static_cast<std::size_t>(std::lround(keep_s / hop_s)));
    ring_.assign(capacity_ * static_cast<std::size_t>(fft_size_), 0.0f);
}

void BirthScreen::push(std::span<const float> power_fs2) {
    if (power_fs2.size() != static_cast<std::size_t>(fft_size_)) throw std::invalid_argument("birth screen: frame size is not fft_size");
    std::copy(power_fs2.begin(), power_fs2.end(), ring_.begin() + static_cast<std::ptrdiff_t>(next_ * static_cast<std::size_t>(fft_size_)));
    next_ = (next_ + 1) % capacity_;
    held_ = std::min(held_ + 1, capacity_);
}

int BirthScreen::bin_of(double freq_hz) const {
    const long i = std::lround(freq_hz / bin_hz_) + fft_size_ / 2;
    return static_cast<int>(std::clamp<long>(i, 0, fft_size_ - 1));
}

double BirthScreen::band_power(double freq_hz, int half_bins, std::size_t age) const {
    if (age >= held_) return 0.0;
    const std::size_t slot = (next_ + capacity_ - 1 - age) % capacity_;
    const float* frame = ring_.data() + slot * static_cast<std::size_t>(fft_size_);
    const int c = bin_of(freq_hz);
    double sum = 0.0;
    for (int b = std::max(0, c - half_bins); b <= std::min(fft_size_ - 1, c + half_bins); ++b) sum += frame[b];
    return sum;
}

bool BirthScreen::keyed(double freq_hz, double noise_fs2_per_hz) const {
    if (held_ == 0 || !(noise_fs2_per_hz > 0.0)) return true;
    const int c = bin_of(freq_hz);
    const int bins = std::min(fft_size_ - 1, c + half_bins_) - std::max(0, c - half_bins_) + 1;
    const double dark = dark_ratio_ * bins * noise_fs2_per_hz * enbw_hz_;
    const std::size_t frames = std::min(window_frames_, held_);
    for (std::size_t age = 0; age < frames; ++age)
        if (band_power(freq_hz, half_bins_, age) < dark) return true;
    return false;
}

}  // namespace kz4ap
