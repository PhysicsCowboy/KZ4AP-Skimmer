#include "decoded_file.hpp"

#include "kz4ap/utc_time.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace kz4ap::app {

namespace {

double ms_rounded(double s) { return std::round(s * 1000.0) / 1000.0; }

nlohmann::json row_json(const TrackRow& row, double stream_s) {
    nlohmann::json track;
    track["id"] = row.id;
    track["freq_hz"] = row.freq_hz;
    track["last_freq_hz"] = row.freq_hz;
    const std::vector<TrackRow::Timed> shown = row.whole_shown();
    std::string text;
    for (const TrackRow::Timed& c : shown) text += c.text;
    track["text"] = text;
    track["track_ids"] = row.track_ids;
    const double died_s = row.ended_at_s.value_or(stream_s);
    double start_s = row.start_s, end_s = died_s;
    nlohmann::json symbols = nlohmann::json::array();
    for (const TrackRow::Timed& c : shown) {
        if (c.start_s && c.end_s) {
            symbols.push_back({c.text, ms_rounded(*c.start_s), ms_rounded(*c.end_s)});
            start_s = std::min(start_s, *c.start_s);
            end_s = std::max(end_s, *c.end_s);
        } else {
            symbols.push_back({c.text, nullptr, nullptr});
        }
    }
    track["born_s"] = ms_rounded(row.start_s);
    track["died_s"] = row.ended_at_s ? nlohmann::json(ms_rounded(*row.ended_at_s)) : nlohmann::json(nullptr);
    track["start_s"] = ms_rounded(start_s);
    track["end_s"] = ms_rounded(end_s);
    track["live"] = row.live();
    track["trimmed"] = row.dropped();
    track["stored"] = row.stored.size();
    track["symbols"] = std::move(symbols);
    return track;
}

}  // namespace

std::string decoded_json(const DecodedFileInfo& info, const std::vector<TrackRow>& rows, const std::vector<TrackRow>& retired) {
    nlohmann::json tracks = nlohmann::json::array();
    for (const TrackRow& row : rows) tracks.push_back(row_json(row, info.stream_s));
    for (const TrackRow& row : retired) tracks.push_back(row_json(row, info.stream_s));
    nlohmann::json root;
    root["format_version"] = kDecodedFormatVersion;
    root["front_end"] = info.front_end;
    root["recording"] = info.recording;
    root["stream_start_utc"] = info.stream_start_unix_ms ? nlohmann::json(utc_text(*info.stream_start_unix_ms)) : nlohmann::json(nullptr);
    root["stream_s"] = ms_rounded(info.stream_s);
    root["written_utc"] = utc_text(info.written_unix_ms);
    root["lost_samples"] = info.lost_samples;
    root["radio_resets"] = info.radio_resets ? nlohmann::json(*info.radio_resets) : nlohmann::json(nullptr);
    root["tracks"] = std::move(tracks);
    // One line; a byte that is not UTF-8 (none is expected: the symbols are ASCII) becomes U+FFFD rather than failing the file.
    return root.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
}

}  // namespace kz4ap::app
