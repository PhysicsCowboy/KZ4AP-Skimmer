#include "wav_recorder.hpp"

#include <algorithm>
#include <cmath>

namespace kz4ap::app {

namespace {

void put16(std::vector<unsigned char>& out, std::uint32_t v) {
    out.push_back(static_cast<unsigned char>(v & 0xFF));
    out.push_back(static_cast<unsigned char>((v >> 8) & 0xFF));
}

void put32(std::vector<unsigned char>& out, std::uint32_t v) {
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

}  // namespace

MonoWavRecorder::~MonoWavRecorder() { close(); }

bool MonoWavRecorder::open(const std::filesystem::path& path, int rate, std::string* error) {
    close();
    if (rate < 1 || rate > 768000) {
        if (error) *error = "the rate must be 1 to 768 000 samples/s";
        return false;
    }
    file_.open(path, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!file_.is_open()) {
        if (error) *error = "cannot create " + path.string();
        return false;
    }
    path_ = path;
    rate_ = rate;
    error_.clear();
    frames_ = 0;
    clipped_ = 0;
    full_ = false;
    write_header();
    if (!file_) {
        if (error) *error = "cannot write " + path.string();
        file_.close();
        return false;
    }
    return true;
}

std::vector<unsigned char> MonoWavRecorder::header() const {
    // RIFF/WAVE, format tag 1 (integer PCM), one channel, 16 bits: 44 bytes, the sizes those of what is written so far.
    const auto data = static_cast<std::uint32_t>(frames_ * 2u);
    std::vector<unsigned char> h;
    h.reserve(44);
    for (const char c : {'R', 'I', 'F', 'F'}) h.push_back(static_cast<unsigned char>(c));
    put32(h, 36u + data);
    for (const char c : {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '}) h.push_back(static_cast<unsigned char>(c));
    put32(h, 16u);
    put16(h, 1u);                                       // integer PCM
    put16(h, 1u);                                       // one channel
    put32(h, static_cast<std::uint32_t>(rate_));        // samples/s
    put32(h, static_cast<std::uint32_t>(rate_) * 2u);   // bytes/s
    put16(h, 2u);                                       // block align
    put16(h, 16u);                                      // bits
    for (const char c : {'d', 'a', 't', 'a'}) h.push_back(static_cast<unsigned char>(c));
    put32(h, data);
    return h;
}

void MonoWavRecorder::write_header() {
    header_frames_ = frames_;
    const std::vector<unsigned char> h = header();
    const auto end = file_.tellp();
    file_.seekp(0);
    file_.write(reinterpret_cast<const char*>(h.data()), static_cast<std::streamsize>(h.size()));
    if (frames_ > 0) file_.seekp(end);
}

bool MonoWavRecorder::write(std::span<const float> samples) {
    if (!file_.is_open() || samples.empty()) return true;
    std::size_t n = samples.size();
    if (frames_ * 2u + n * 2u > kMaxDataBytes) {
        full_ = true;
        n = static_cast<std::size_t>((kMaxDataBytes - frames_ * 2u) / 2u);
        if (n == 0) return true;
    }
    buffer_.resize(n * 2u);
    for (std::size_t i = 0; i < n; ++i) {
        const double v = std::round(static_cast<double>(samples[i]) * 32768.0);
        const double c = std::clamp(v, -32768.0, 32767.0);
        if (c != v) ++clipped_;
        const auto s = static_cast<std::uint16_t>(static_cast<std::int16_t>(c));
        buffer_[2 * i] = static_cast<unsigned char>(s & 0xFF);
        buffer_[2 * i + 1] = static_cast<unsigned char>(s >> 8);
    }
    file_.seekp(0, std::ios::end);
    file_.write(reinterpret_cast<const char*>(buffer_.data()), static_cast<std::streamsize>(buffer_.size()));
    if (!file_) return fail("could not write " + path_.string() + " (is the disk full?)");
    frames_ += n;
    // Flushed with the header every half second of audio, not on every delivery: a write that fails in the flush shows here.
    if (frames_ - header_frames_ >= static_cast<std::uint64_t>(rate_) / 2u) {
        write_header();
        file_.flush();
        if (!file_) return fail("could not write " + path_.string() + " (is the disk full?)");
    }
    return true;
}

bool MonoWavRecorder::fail(const std::string& why) {
    // What reached the disk is the file's size, whatever the stream counted: the header is rewritten to count only that (whole
    // samples), and the file closed.
    error_ = why;
    file_.clear();
    file_.close();
    std::error_code e;
    const std::uintmax_t size = std::filesystem::file_size(path_, e);
    const std::uint64_t on_disk = e || size < 44u ? 0u : static_cast<std::uint64_t>((size - 44u) / 2u);
    frames_ = std::min(frames_, on_disk);
    // The recording's own stream is closed (nothing of it can be flushed after this); the header is rewritten by a stream of its
    // own, closed at once.
    std::fstream fix(path_, std::ios::binary | std::ios::in | std::ios::out);
    if (fix.is_open()) {
        const std::vector<unsigned char> h = header();
        fix.seekp(0);
        fix.write(reinterpret_cast<const char*>(h.data()), static_cast<std::streamsize>(h.size()));
        fix.close();
    }
    return false;
}

void MonoWavRecorder::close() {
    if (!file_.is_open()) return;
    write_header();
    file_.close();
}

}  // namespace kz4ap::app
