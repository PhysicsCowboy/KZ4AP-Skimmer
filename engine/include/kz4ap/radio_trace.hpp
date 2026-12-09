#pragma once

// A trace of a live radio's API callbacks, for diagnosing its sample numbers (docs/decision-log.md, 2026-12-09, sample-count-2):
// one CSV row per stream callback and per event, each stamped with the performance counter (QueryPerformanceCounter on Windows,
// std::chrono::steady_clock elsewhere), opt-in (the app's --radio-trace FILE).
//
// The file, UTF-8, a header line, then one row each:
//   kind                start (the first row) | block (a stream callback) | event (an event callback) | update (an Update the
//                       program asked of the API) | numbering (SampleNumbering: the numbers skipped or stepped back) | loss
//                       (the clock check found one; DeliveryClock) | lost (rows this trace could not keep; num_samples holds how many)
//   t_s                 the performance counter at the call, s since the trace started, to 0.1 µs
//   first_sample_num    block: params->firstSampleNum (unsigned 32 bits); empty if the API gave no parameters
//                       numbering: the block's firstSampleNum where the numbers skipped or stepped back
//   num_samples         block: the callback's numSamples argument; lost: the rows lost; numbering: how far the numbers skipped
//                       or stepped back; loss: the samples lost
//   params_num_samples  block: params->numSamples; empty if no parameters
//   reset               block: the callback's reset argument, 0 or 1
//   gr_changed, rf_changed, fs_changed   block: params->grChanged, rfChanged, fsChanged as given (ints); empty if no parameters
//   event               start: the system clock at the start, ISO 8601 UTC with ms, and the counter's frequency ("2026-...Z
//                       10000000 Hz"); event: gain_change, power_overload_change, device_removed, rspduo_mode_change,
//                       device_failure or event_<n>; update: what was asked (overload_ack, gain); numbering:
//                       skip or back; loss: confirmed (the numbers agree) or clock_only. A loss row comes when the loss is found,
//                       kCompareWindows s after it (delivery_clock.hpp); the report and the sidecar place it
//   tuner               event, update: the tuner's number as the API gives it
//   gr_db, lna_gr_db, curr_gain_db   gain_change: gainParams.gRdB, lnaGRdB (dB) and currGain (dB)
//   overload            power_overload_change: detected or corrected
//
// Cost: a callback takes the counter and copies a record into a buffer allocated up front, under a mutex the writer holds only to
// swap buffers (no allocation in the callback); a thread writes the file every 100 ms. Rows that find the buffer full, and rows
// whose write failed, are counted lost, never written (lost rows in the file say how many, while it can still be written). At 192 kHz the RSP1A's callbacks carry 63 samples each (the first radio run, 2026-12-09): about 3 050 rows/s,
// about 50 bytes each, about 0.55 GB per hour.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace kz4ap {

class RadioTrace {
public:
    // Creates the file and writes its header and start row. Throws std::runtime_error if it cannot create it. max_pending: the rows
    // that may wait for the writer (kMaxPending; tests give fewer).
    explicit RadioTrace(const std::filesystem::path& path, std::size_t max_pending = kMaxPending);
    // For tests: writes to `file`, already open (a file opened for reading stands in for a disk that fails), and closes it at the end.
    RadioTrace(std::FILE* file, const std::filesystem::path& path, std::size_t max_pending = kMaxPending);
    // Writes every row kept and closes the file.
    ~RadioTrace();
    RadioTrace(const RadioTrace&) = delete;
    RadioTrace& operator=(const RadioTrace&) = delete;

    // The stream callback's arguments. params: whether the API gave its parameters (then first, params_count and the flags).
    void block(bool params, std::uint32_t first, std::uint32_t count, std::uint32_t params_count, bool reset, int gr_changed,
               int rf_changed, int fs_changed);
    // An event callback. name: a string literal (it is kept, not copied). The optional fields as the event has them.
    void event(const char* name, int tuner, std::optional<unsigned> gr_db = std::nullopt, std::optional<unsigned> lna_gr_db = std::nullopt,
               std::optional<double> curr_gain_db = std::nullopt, const char* overload = nullptr);
    // An Update the program asked of the API. what: a string literal.
    void update(const char* what, int tuner);
    // The numbers skipped (back: stepped back) `samples` at the block numbered `first` (SampleNumbering).
    void numbering(std::uint32_t first, std::uint64_t samples, bool back);
    // The clock check found a loss of `samples` (DeliveryClock).
    void loss(std::uint64_t samples, bool confirmed);

    std::filesystem::path path() const { return path_; }
    std::uint64_t rows() const { return rows_.load(std::memory_order_relaxed); }  // written so far
    std::uint64_t lost() const { return lost_.load(std::memory_order_relaxed); }  // not written: the buffer full, or a write failed
    // Empty while the file takes every write; else what went wrong (then every later row is lost too).
    std::string error() const;

    // The most rows waiting for the writer, 2^18: 86 s of 192 kHz callbacks (heuristic: the writer runs every 100 ms, so only a stalled
    // disk fills it). Two buffers of it are allocated up front, sizeof(Row) (about 100 bytes on x64) each row: about 50 MB in all.
    static constexpr std::size_t kMaxPending = 1u << 18;

private:
    enum class Kind : std::uint8_t { Block, Event, Update, Numbering, Loss };
    struct Row {
        Kind kind = Kind::Block;
        std::int64_t ticks = 0;  // the counter, since the start
        bool params = false;
        bool reset = false;
        std::uint32_t first = 0, count = 0, params_count = 0;
        int gr = 0, rf = 0, fs = 0, tuner = 0;
        const char* name = nullptr;
        const char* overload = nullptr;
        std::optional<unsigned> gr_db, lna_gr_db;
        std::optional<double> gain_db;
    };
    void start();
    void push(Row row);
    void write_loop();
    void write(const std::vector<Row>& rows);  // to the file's buffer; the caller flushes and checks

    std::filesystem::path path_;
    std::FILE* file_ = nullptr;
    std::int64_t start_ticks_ = 0;
    double ticks_per_s_ = 1.0;
    std::size_t max_pending_ = kMaxPending;
    std::mutex mutex_;  // pending_, lost_pending_, stop_
    std::condition_variable wake_;
    std::vector<Row> pending_;
    std::uint64_t lost_pending_ = 0;  // lost since the last lost row
    bool stop_ = false;
    std::atomic<std::uint64_t> rows_{0};
    std::atomic<std::uint64_t> lost_{0};
    std::atomic<bool> failed_{false};
    mutable std::mutex error_mutex_;
    std::string error_;
    std::thread writer_;
};

// The performance counter now, ticks, and its frequency, ticks/s.
std::int64_t performance_ticks();
double performance_ticks_per_s();

}  // namespace kz4ap
