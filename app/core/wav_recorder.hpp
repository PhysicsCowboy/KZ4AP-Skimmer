// The plain decoder's "Record receiver audio" (app/src/plain_window.hpp), free of Qt: the receiver's audio as the sound card delivered
// it (mono, FS, at the card's own rate, before any resampling: core/receiver_audio.hpp, PcmToMono), written as a 16-bit mono PCM WAV
// file, so that the owner can send a real recording to decode again. Samples are rounded to 16 bits (x 32 768) and clipped at full
// scale, the clipped ones counted. The header's sizes are rewritten every half second of audio written and at the end, so a file cut
// short by a crash still reads, to within its last half second.
// docs/user-guide.md, "The plain decoder".
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

namespace kz4ap::app {

class MonoWavRecorder {
public:
    // The largest file, bytes of samples: a RIFF size is 32 bits (4 GiB), about 12.4 h at 48 kHz in 16 bits. Past it, writes are
    // dropped and full() says so.
    static constexpr std::uint64_t kMaxDataBytes = 0xFFFFFFFFull - 36u;

    ~MonoWavRecorder();
    // Creates (or replaces) the file and writes its header. False, with the reason in `error`, if it cannot (or the rate is not 1 to
    // 768 000 samples/s); an open recording is closed first.
    bool open(const std::filesystem::path& path, int rate, std::string* error = nullptr);
    // Appends the samples (FS; clipped to [-1, 1) at 16 bits); the header is brought up to date each half second of audio. Nothing
    // while not open. False if the write failed (a full disk, a removed drive): the recording is then closed, its header counting
    // only the samples written before, and error() says why.
    bool write(std::span<const float> samples);
    const std::string& error() const { return error_; }
    // Finishes the file (its header already holds its sizes) and closes it.
    void close();

    bool is_open() const { return file_.is_open(); }
    bool full() const { return full_; }
    int rate() const { return rate_; }
    std::uint64_t frames() const { return frames_; }  // samples written
    std::uint64_t clipped() const { return clipped_; }
    double seconds() const { return rate_ > 0 ? static_cast<double>(frames_) / rate_ : 0.0; }
    const std::filesystem::path& path() const { return path_; }

private:
    std::vector<unsigned char> header() const;
    void write_header();
    bool fail(const std::string& why);

    std::fstream file_;
    std::filesystem::path path_;
    int rate_ = 0;
    std::uint64_t frames_ = 0;
    std::uint64_t clipped_ = 0;
    std::uint64_t header_frames_ = 0;  // frames the header last counted
    bool full_ = false;
    std::string error_;
    std::vector<unsigned char> buffer_;
};

}  // namespace kz4ap::app
