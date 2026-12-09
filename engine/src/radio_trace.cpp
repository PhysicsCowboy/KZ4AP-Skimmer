#include "kz4ap/radio_trace.hpp"

#include "kz4ap/utc_time.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <share.h>
#include <windows.h>
#endif

namespace kz4ap {

std::int64_t performance_ticks() {
#ifdef _WIN32
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart;
#else
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

double performance_ticks_per_s() {
#ifdef _WIN32
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(frequency.QuadPart);
#else
    return 1e9;
#endif
}

RadioTrace::RadioTrace(const std::filesystem::path& path, std::size_t max_pending) : path_(path), max_pending_(max_pending) {
#ifdef _WIN32
    file_ = _wfsopen(path.c_str(), L"wb", _SH_DENYWR);  // others may read it as it grows
#else
    file_ = std::fopen(path.c_str(), "wb");
#endif
    if (file_ == nullptr) throw std::runtime_error("cannot create the radio trace " + path.string());
    start();
}

RadioTrace::RadioTrace(std::FILE* file, const std::filesystem::path& path, std::size_t max_pending)
    : path_(path), file_(file), max_pending_(max_pending) {
    if (file_ == nullptr) throw std::invalid_argument("radio trace: no file");
    start();
}

void RadioTrace::start() {
    std::setvbuf(file_, nullptr, _IOFBF, 1 << 20);
    ticks_per_s_ = performance_ticks_per_s();
    start_ticks_ = performance_ticks();
    const std::int64_t utc = system_unix_ms();
    std::fputs("kind,t_s,first_sample_num,num_samples,params_num_samples,reset,gr_changed,rf_changed,fs_changed,event,tuner,gr_db,"
               "lna_gr_db,curr_gain_db,overload\n",
               file_);
    std::fprintf(file_, "start,0.0000000,,,,,,,,%s %.0f Hz,,,,,\n", utc_text(utc).c_str(), ticks_per_s_);
    if (std::fflush(file_) != 0 || std::ferror(file_)) {
        failed_ = true;
        std::lock_guard lock(error_mutex_);
        error_ = "writing the radio trace failed";
    }
    // Both buffers whole from the start: a callback never allocates (push), and a swap keeps their capacities.
    pending_.reserve(max_pending_);
    writer_ = std::thread([this] { write_loop(); });
}

std::string RadioTrace::error() const {
    std::lock_guard lock(error_mutex_);
    return error_;
}

RadioTrace::~RadioTrace() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_one();
    writer_.join();
    std::fclose(file_);
}

void RadioTrace::push(Row row) {
    row.ticks = performance_ticks() - start_ticks_;
    std::lock_guard lock(mutex_);
    if (pending_.size() >= max_pending_) {
        ++lost_pending_;
        lost_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    pending_.push_back(row);
}

void RadioTrace::block(bool params, std::uint32_t first, std::uint32_t count, std::uint32_t params_count, bool reset, int gr_changed,
                       int rf_changed, int fs_changed) {
    Row row;
    row.kind = Kind::Block;
    row.params = params;
    row.first = first;
    row.count = count;
    row.params_count = params_count;
    row.reset = reset;
    row.gr = gr_changed;
    row.rf = rf_changed;
    row.fs = fs_changed;
    push(row);
}

void RadioTrace::event(const char* name, int tuner, std::optional<unsigned> gr_db, std::optional<unsigned> lna_gr_db,
                       std::optional<double> curr_gain_db, const char* overload) {
    Row row;
    row.kind = Kind::Event;
    row.name = name;
    row.tuner = tuner;
    row.gr_db = gr_db;
    row.lna_gr_db = lna_gr_db;
    row.gain_db = curr_gain_db;
    row.overload = overload;
    push(row);
}

void RadioTrace::update(const char* what, int tuner) {
    Row row;
    row.kind = Kind::Update;
    row.name = what;
    row.tuner = tuner;
    push(row);
}

void RadioTrace::numbering(std::uint32_t first, std::uint64_t samples, bool back) {
    Row row;
    row.kind = Kind::Numbering;
    row.first = first;
    row.count = static_cast<std::uint32_t>(std::min<std::uint64_t>(samples, 0xFFFFFFFFu));
    row.name = back ? "back" : "skip";
    push(row);
}

void RadioTrace::loss(std::uint64_t samples, bool confirmed) {
    Row row;
    row.kind = Kind::Loss;
    row.count = static_cast<std::uint32_t>(std::min<std::uint64_t>(samples, 0xFFFFFFFFu));
    row.name = confirmed ? "confirmed" : "clock_only";
    push(row);
}

void RadioTrace::write_loop() {
    std::vector<Row> rows;
    rows.reserve(max_pending_);
    for (;;) {
        std::uint64_t lost = 0;
        bool stopping = false;
        {
            std::unique_lock lock(mutex_);
            wake_.wait_for(lock, std::chrono::milliseconds(100), [this] { return stop_; });
            rows.swap(pending_);
            lost = std::exchange(lost_pending_, 0);
            stopping = stop_;
        }
        // A row counts as written only once its flush succeeded; after a failure every row is lost, and nothing more is written.
        if (!failed_) {
            write(rows);
            if (lost > 0) {
                const double t = static_cast<double>(performance_ticks() - start_ticks_) / ticks_per_s_;
                std::fprintf(file_, "lost,%.7f,,%llu,,,,,,,,,,,\n", t, static_cast<unsigned long long>(lost));
            }
            if (std::fflush(file_) != 0 || std::ferror(file_)) {
                failed_ = true;
                std::lock_guard lock(error_mutex_);
                error_ = "writing the radio trace failed (is the disk full?)";
            }
        }
        if (failed_)
            lost_.fetch_add(rows.size(), std::memory_order_relaxed);
        else
            rows_.fetch_add(rows.size(), std::memory_order_relaxed);
        rows.clear();
        if (stopping) return;
    }
}

void RadioTrace::write(const std::vector<Row>& rows) {
    for (const Row& r : rows) {
        const double t = static_cast<double>(r.ticks) / ticks_per_s_;
        switch (r.kind) {
            case Kind::Block:
                if (r.params)
                    std::fprintf(file_, "block,%.7f,%lu,%lu,%lu,%d,%d,%d,%d,,,,,,\n", t, static_cast<unsigned long>(r.first),
                                 static_cast<unsigned long>(r.count), static_cast<unsigned long>(r.params_count), r.reset ? 1 : 0, r.gr, r.rf,
                                 r.fs);
                else
                    std::fprintf(file_, "block,%.7f,,%lu,,%d,,,,,,,,,\n", t, static_cast<unsigned long>(r.count), r.reset ? 1 : 0);
                break;
            case Kind::Event: {
                std::fprintf(file_, "event,%.7f,,,,,,,,%s,%d,", t, r.name, r.tuner);
                if (r.gr_db) std::fprintf(file_, "%u", *r.gr_db);
                std::fputc(',', file_);
                if (r.lna_gr_db) std::fprintf(file_, "%u", *r.lna_gr_db);
                std::fputc(',', file_);
                if (r.gain_db) std::fprintf(file_, "%.3f", *r.gain_db);
                std::fprintf(file_, ",%s\n", r.overload != nullptr ? r.overload : "");
                break;
            }
            case Kind::Update: std::fprintf(file_, "update,%.7f,,,,,,,,%s,%d,,,,\n", t, r.name, r.tuner); break;
            case Kind::Numbering:
                std::fprintf(file_, "numbering,%.7f,%lu,%lu,,,,,,%s,,,,,\n", t, static_cast<unsigned long>(r.first),
                             static_cast<unsigned long>(r.count), r.name);
                break;
            case Kind::Loss: std::fprintf(file_, "loss,%.7f,,%lu,,,,,,%s,,,,,\n", t, static_cast<unsigned long>(r.count), r.name); break;
        }
    }
}

}  // namespace kz4ap
