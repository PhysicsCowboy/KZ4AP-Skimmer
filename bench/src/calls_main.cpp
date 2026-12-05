// kz4ap-calls: the callsign stage over a recording, without the app: the list it reports, as CSV, and the stage's own CPU.
//   kz4ap-calls FILE.wav --out CALLS.csv [--decoder segmental] [--threads N] [--center-khz KHZ] [--mirror] [--known MASTER.SCP] [--strictness POINTS] [--log EVENTS.jsonl] [--candidates ALL.csv] [--readings ALL.csv] [--withdrawals W.csv] [--why WHY.csv] [--holds HOLDS.csv] [--row-events R.csv] [--shown SHOWN.jsonl] [--set NAME=VALUE]... [--dset NAME=VALUE]...
//   kz4ap-calls --replay EVENTS.jsonl --out CALLS.csv [--known MASTER.SCP] [--strictness POINTS] [--set NAME=VALUE]...
// --log keeps the decoder's events, so that --replay can try the stage's settings in seconds, on the same text.
// --dset sets the segmental decoder's settings, as kz4ap-bench's --set does; --set is the stage's.
// --strictness sets the stage's report bars together (callsign::apply_strictness, the app's Strictness box), before any --set that follows it;
// without it the bars are the stage's defaults, which equal --strictness 3 (callsign::kStrictnessDefault, points).
// --shown writes each track's text as shown at the end, raw and with the reported calls read as the calls (one JSON line a track).
// Receiver audio (a one-channel WAV, or --audio): [--audio] [--audio-channel N] [--passband-hz LO,HI] [--dial-khz KHZ] [--pitch-hz HZ]
// [--sideband usb|lsb] (audio_options.hpp); without --dial-khz the list's freq_hz are audio tone frequencies and freq_khz is empty.
#include "kz4ap/callsign.hpp"
#include "kz4ap/decoder_name.hpp"
#include "kz4ap/engine.hpp"
#include "kz4ap/event_bus.hpp"
#include "kz4ap/recording_reader.hpp"
#include "kz4ap/wav_reader.hpp"
#include "audio_options.hpp"
#include "viterbi_json.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <set>
#include <string>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::callsign;

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    std::string wav, replay, out, known, log, candidates, readings, withdrawals, why, holds, row_events, shown, decoder = "segmental";
    std::optional<double> center_hz;  // --center-khz, Hz: overrides the recording's header and file name
    bool mirror = false;              // --mirror: the receiver's spectrum is mirrored (RecordingOptions::mirror)
    int threads = 4;
    CallSearchConfig config;
    std::vector<std::string> decoder_settings;  // --dset
    std::vector<std::string> detector_settings;  // --detector NAME=VALUE (kz4ap::bench::apply_detector_setting)
    kz4ap::bench::AudioOptions audio;            // receiver audio (audio_options.hpp)
};

void set_value(CallSearchConfig& c, const std::string& assignment) {
    const auto eq = assignment.find('=');
    if (eq == std::string::npos) throw std::runtime_error("--set wants NAME=VALUE: " + assignment);
    const std::string name = assignment.substr(0, eq);
    const double value = std::stod(assignment.substr(eq + 1));
    const std::map<std::string, double*> fields = {
        {"settle_s", &c.settle_s},           {"same_place_hz", &c.same_place_hz},
        {"window_s", &c.window_s},           {"variant_hz", &c.variant_hz},
        {"variant_s", &c.variant_s},         {"points_framed", &c.points_framed},
        {"points_bare", &c.points_bare},     {"points_known", &c.points_known}, {"points_known_bare", &c.points_known_bare},
        {"stripped_points", &c.stripped_points}, {"joined_points", &c.joined_points}, {"points_named", &c.points_named},
        {"tiny_points", &c.tiny_points}, {"tiny_points_known", &c.tiny_points_known}, {"far_variant_ratio", &c.far_variant_ratio},
        {"prefix_held", &c.prefix_held}, {"known_rival_factor", &c.known_rival_factor},
        {"reread_corrected", &c.reread_corrected}, {"history_s", &c.history_s},
        {"short_variant_ratio", &c.short_variant_ratio},
        {"pool_places", &c.pool_places}, {"glued_pieces_timed", &c.glued_pieces_timed},
        {"segment_joined", &c.segment_joined}, {"segment_min_chars", &c.segment_min_chars},
        {"segment_alternatives", &c.segment_alternatives},
        {"unusual_form", &c.unusual_form}, {"unusual_points", &c.unusual_points}, {"unusual_points_signed", &c.unusual_points_signed},
        {"prefix_digit_form", &c.prefix_digit_form}, {"prefix_digit_points", &c.prefix_digit_points},
        {"prefix_digit_points_signed", &c.prefix_digit_points_signed},
        {"cw_word_form", &c.cw_word_form}, {"cw_word_points", &c.cw_word_points}, {"cw_word_points_signed", &c.cw_word_points_signed},
        {"special_form", &c.special_form}, {"special_points", &c.special_points}, {"special_points_signed", &c.special_points_signed},
        {"form_whole_words", &c.form_whole_words}, {"keyword_report_signed", &c.keyword_report_signed}, {"form_rival_reported", &c.form_rival_reported},
        {"cq_event_signed", &c.cq_event_signed},
        // The names before calls-list-1: 1 from a list only, 0 as any call, as the *_form settings take them.
        {"unusual_listed_only", &c.unusual_form}, {"prefix_digit_listed_only", &c.prefix_digit_form},
        {"joined_periodic", &c.joined_periodic}, {"x_as_tu", &c.x_as_tu}, {"joined_covers", &c.joined_covers}, {"covers_own_points", &c.covers_own_points},
        {"short_points", &c.short_points}, {"short_points_signed", &c.short_points_signed}, {"cut_number_form", &c.cut_number_form},
        {"cut_number_points", &c.cut_number_points}, {"cut_number_points_signed", &c.cut_number_points_signed},
        {"truncation_evidence", &c.truncation_evidence}, {"truncation_hz", &c.truncation_hz}, {"truncation_s", &c.truncation_s},
        {"contained_weight", &c.contained_weight},
        {"pool_min_nats", &c.pool_min_nats}, {"truncation_all", &c.truncation_all},
        {"dit_run_form", &c.dit_run_form}, {"dit_run_points", &c.dit_run_points}, {"dit_run_points_signed", &c.dit_run_points_signed},
        {"cq_max_gap_spaces", &c.cq_max_gap_spaces},
        {"join_longest", &c.join_longest}, {"extension_ratio", &c.extension_ratio},
        {"merged_split", &c.merged_split}, {"cq_after_call", &c.cq_after_call}, {"cq_glue", &c.cq_glue},
        {"element_ratio", &c.element_ratio}, {"extension_tiny_tail", &c.extension_tiny_tail}, {"extension_tiny_ratio", &c.extension_tiny_ratio},
        {"pair_copies", &c.pair_copies}, {"pair_max_gap_spaces", &c.pair_max_gap_spaces},
        {"band_variant_ratio", &c.band_variant_ratio}, {"band_variant_min_points", &c.band_variant_min_points},
        {"band_variant_places", &c.band_variant_places}, {"band_coincide_share", &c.band_coincide_share},
        {"band_coincide_hz", &c.band_coincide_hz}, {"band_coincide_s", &c.band_coincide_s},
        {"final_reports", &c.final_reports}, {"hold_free_s", &c.hold_free_s}, {"hold_variant_s", &c.hold_variant_s},
        {"hold_extension_s", &c.hold_extension_s}, {"hold_element_s", &c.hold_element_s}, {"hold_fragment_s", &c.hold_fragment_s},
        {"hold_rival_share", &c.hold_rival_share}, {"hold_copies", &c.hold_copies}, {"hold_copies_below", &c.hold_copies_below}, {"hold_reach", &c.hold_reach}, {"hold_carrier_points", &c.hold_carrier_points},
        {"segment_stray_nats", &c.segmentation.stray_nats}, {"segment_call_nats", &c.segmentation.call_nats},
        {"segment_repeat_nats", &c.segmentation.repeat_nats}, {"segment_de_before_nats", &c.segmentation.de_before_nats},
        {"segment_de_after_nats", &c.segmentation.de_after_nats}, {"segment_word_min_nats", &c.segmentation.word_min_nats},
        {"segment_sign_off_nats", &c.segmentation.sign_off_nats}, {"segment_ambiguous_repeat", &c.segmentation.ambiguous_repeat}, {"segment_believe_nats", &c.segmentation.believe_nats},
    };
    const auto it = fields.find(name);
    if (it == fields.end()) throw std::runtime_error("no such setting: " + name);
    *it->second = value;
}

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> std::string {
            if (++i >= argc) throw std::runtime_error("missing value after " + a);
            return argv[i];
        };
        if (a == "--replay") o.replay = next();
        else if (a == "--out") o.out = next();
        else if (a == "--known") o.known = next();
        else if (a == "--log") o.log = next();
        else if (a == "--candidates") o.candidates = next();
        else if (a == "--readings") o.readings = next();
        else if (a == "--shown") o.shown = next();
        else if (a == "--withdrawals") o.withdrawals = next();
        else if (a == "--row-events") o.row_events = next();
        else if (a == "--why") o.why = next();
        else if (a == "--holds") o.holds = next();
        else if (a == "--decoder") o.decoder = next();
        else if (a == "--threads") o.threads = std::stoi(next());
        else if (a == "--center-khz") o.center_hz = 1000.0 * std::stod(next());
        else if (a == "--mirror") o.mirror = true;
        else if (a == "--strictness") {
            // Refused off the app's steps, as the app refuses it (1.5 to 5 points in steps of 0.5).
            const std::string v = next();
            std::size_t used = 0;
            double points = std::nan("");
            try {
                points = std::stod(v, &used);
            } catch (const std::exception&) {
            }
            if (used != v.size() || !(sanitized_strictness(points) == points))
                throw std::runtime_error("--strictness must be 1.5 to 5 points in steps of 0.5, not " + v);
            apply_strictness(o.config, points);
        }
        else if (a == "--set") set_value(o.config, next());
        else if (a == "--dset") o.decoder_settings.push_back(next());
        else if (a == "--detector") o.detector_settings.push_back(next());
        else if (kz4ap::bench::parse_audio_option(a, next, o.audio)) {}
        else if (!a.empty() && a[0] != '-' && o.wav.empty()) o.wav = a;
        else throw std::runtime_error("unknown argument: " + a);
    }
    if (o.wav.empty() == o.replay.empty()) throw std::runtime_error("give one recording, or --replay with a log");
    if (!o.replay.empty() && o.audio.given)
        throw std::runtime_error("--replay takes receiver audio's RF center from the log's \"input\" line: give no receiver-audio options");
    return o;
}

nlohmann::json symbols_json(const std::vector<DecodedSymbol>& symbols) {
    nlohmann::json a = nlohmann::json::array();
    // The probability only when below 1, so that a log of a decoder without margins reads as before; the neighbor whose keying a
    // symbol is (DecodedSymbol::heard_from) fifth, only when there is one.
    for (const DecodedSymbol& s : symbols) {
        if (s.heard_from != 0) a.push_back({s.text, s.start_s, s.end_s, s.probability, s.heard_from});
        else if (s.probability < 1.0f) a.push_back({s.text, s.start_s, s.end_s, s.probability});
        else a.push_back({s.text, s.start_s, s.end_s});
    }
    return a;
}

std::vector<DecodedSymbol> symbols_from(const nlohmann::json& a) {
    std::vector<DecodedSymbol> out;
    out.reserve(a.size());
    for (const auto& s : a)
        out.push_back({s[0].get<std::string>(), s.size() > 3 ? s[3].get<float>() : 1.0f, s[1].get<double>(), s[2].get<double>(),
                       s.size() > 4 ? s[4].get<std::uint32_t>() : 0u});
    return out;
}

// --shown: each track's text as shown (the decoder's list for display; with the word spaces read again, not the stage's), kept from the
// run's events or a log's kind "s" (and "t" for a decoder without a second list).
struct ShownTrack {
    double freq_hz = 0;
    std::vector<DecodedSymbol> symbols;
};
void apply_shown(ShownTrack& t, const std::vector<DecodedSymbol>& chars, const std::vector<TextCorrection>& corrections) {
    t.symbols.insert(t.symbols.end(), chars.begin(), chars.end());
    for (const TextCorrection& k : corrections) {
        t.symbols.resize(std::min(k.from_index, t.symbols.size()));
        t.symbols.insert(t.symbols.end(), k.chars.begin(), k.chars.end());
    }
}
// One JSON line per track: its id, frequency (Hz), the text shown, and the text shown with the reported calls' spans read as the calls
// (callsign::with_call_words, as the app's list shows it).
void write_shown(const std::string& path, const std::map<std::uint32_t, ShownTrack>& shown, const std::vector<CallSpan>& spans) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write " + path);
    for (const auto& [id, t] : shown) {
        std::vector<std::string> texts;
        std::vector<double> starts, ends;
        std::string raw;
        for (const DecodedSymbol& s : t.symbols) {
            texts.push_back(s.text);
            starts.push_back(s.start_s);
            ends.push_back(s.end_s);
            raw += s.text;
        }
        std::vector<CallSpan> mine;
        for (const CallSpan& s : spans)
            if (s.track_id == id) mine.push_back(s);
        std::string edited;
        for (const std::string& s : with_call_words(texts, starts, ends, mine)) edited += s;
        const CallWordEdits e = call_word_edits(texts, starts, ends, mine);
        out << nlohmann::json{{"id", id}, {"f", t.freq_hz}, {"text", raw}, {"with_calls", edited}, {"spans", mine.size()},
                              {"spans_skipped", e.skipped}}.dump() << '\n';
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const Options o = parse(argc, argv);
        std::shared_ptr<const KnownCalls> known;
        if (!o.known.empty()) {
            known = std::make_shared<const KnownCalls>(KnownCalls::read_file(o.known));
            std::fprintf(stderr, "known-call list: %zu calls from %s\n", known->size(), o.known.c_str());
        }
        CallSearch stage(o.config, known);
        std::map<std::uint32_t, ShownTrack> shown_text;  // --shown
        std::ofstream readings;
        if (!o.readings.empty()) {
            readings.open(o.readings);
            readings << "call,how,role,doubled,start_s,end_s,freq_hz,margin_nats,qso_frame,cq,de\n";
            stage.set_reading_log([&](const CallReading& r, double freq_hz) {
                static constexpr const char* kHow[] = {"whole", "glued", "stripped", "joined"};
                static constexpr const char* kRole[] = {"unknown", "sender", "named"};
                readings << r.full << ',' << kHow[static_cast<int>(r.reading)] << ',' << kRole[static_cast<int>(r.role)] << ',' << (r.doubled ? 1 : 0) << ','
                         << r.start_s << ',' << r.end_s << ',' << freq_hz << ',' << r.margin_nats  // nats; -1: unknown
                         << ',' << (r.qso_frame ? 1 : 0)
                         << ',' << (r.cq ? 1 : 0) << ',' << (r.de ? 1 : 0) << '\n';
            });
        }
        double stage_s = 0.0, channel_seconds = 0.0, stream_s = 0.0;
        // --why: each withdrawal (and under final_reports each that would have been), with its rule and rival; the stream time the
        // stage was at (stream_s) besides the reading's (at_s).
        std::ofstream why;
        if (!o.why.empty()) {
            why.open(o.why);
            why << "base,rival,rule,own_reading,kept,at_s,stream_s,freq_hz,points,rival_points\n";
            stage.set_withdrawal_log([&](const Withdrawal& w) {
                why << w.base << ',' << w.rival << ',' << w.rule << ',' << (w.own_reading ? 1 : 0) << ',' << (w.kept ? 1 : 0) << ',' << w.at_s << ','
                    << stream_s << ',' << w.freq_hz << ',' << w.points << ',' << w.rival_points << '\n';
            });
        }
        // --holds: final_reports' holds, each start and end.
        std::ofstream holds;
        if (!o.holds.empty()) {
            holds.open(o.holds);
            holds << "base,event,at_s,stream_s,hold_s,relation,rival,points,rival_points\n";
            stage.set_hold_log([&](const HoldEvent& h) {
                holds << h.base << ',' << h.event << ',' << h.at_s << ',' << stream_s << ',' << h.hold_s << ',' << h.relation << ',' << h.rival << ','
                      << h.points << ',' << h.rival_points << '\n';
            });
        }
        std::optional<double> center_hz = o.center_hz;
        std::optional<std::int64_t> start_unix_ms;
        // --withdrawals: each row that leaves the list, with the stream time it left (outside the stage's timed work).
        std::ofstream withdrawals;
        std::uint64_t seen_version = 0;
        std::set<std::string> listed;
        if (!o.withdrawals.empty()) {
            withdrawals.open(o.withdrawals);
            withdrawals << "base,withdrawn_s\n";
        }
        // --row-events: each row's coming onto the list and leaving it, with the stream time (the live record, which the final list's
        // reported_s, the latest report, does not keep).
        std::ofstream row_events;
        if (!o.row_events.empty()) {
            row_events.open(o.row_events);
            row_events << "base,event,stream_s\n";
        }
        const auto timed = [&](auto&& work) {
            const auto t0 = Clock::now();
            work();
            stage_s += std::chrono::duration<double>(Clock::now() - t0).count();
            if ((withdrawals.is_open() || row_events.is_open()) && stage.version() != seen_version) {
                seen_version = stage.version();
                std::set<std::string> now;
                for (const auto& row : stage.calls()) now.insert(row.base);
                for (const std::string& b : listed) {
                    if (now.count(b)) continue;
                    if (withdrawals.is_open()) withdrawals << b << ',' << stream_s << '\n';
                    if (row_events.is_open()) row_events << b << ",off," << stream_s << '\n';
                }
                if (row_events.is_open())
                    for (const std::string& b : now)
                        if (!listed.count(b)) row_events << b << ",on," << stream_s << '\n';
                listed.swap(now);
            }
        };
        if (!o.replay.empty()) {
            std::ifstream in(o.replay);
            if (!in) throw std::runtime_error("cannot read " + o.replay);
            std::string line;
            while (std::getline(in, line)) {
                const nlohmann::json j = nlohmann::json::parse(line);
                const std::string kind = j["k"];
                if (kind == "a") {
                    stream_s = j["t"];
                    timed([&] { stage.advance(stream_s); });
                } else if (kind == "b" || kind == "d") {
                    TrackEvent e{};
                    e.kind = kind == "b" ? TrackEvent::Kind::Born : TrackEvent::Kind::Died;
                    e.track.id = j["id"];
                    e.track.freq_hz = j["f"];
                    e.proven = j.value("p", 1) != 0;  // a log written before the judge's verdict was logged: proven
                    timed([&] { stage.apply(e); });
                } else if (kind == "t") {
                    DecodedTextEvent e{};
                    e.track_id = j["id"];
                    e.freq_hz = j["f"];
                    e.chars = symbols_from(j["c"]);
                    if (j.contains("x")) {
                        for (const auto& x : j["x"]) {
                            TextCorrection k;
                            k.from_index = x[0];
                            k.chars = symbols_from(x[1]);
                            e.corrections.push_back(std::move(k));
                        }
                    }
                    timed([&] { stage.apply(e); });
                } else if (kind == "s") {
                    ShownTrack& t = shown_text[j["id"].get<std::uint32_t>()];
                    t.freq_hz = j["f"];
                    std::vector<TextCorrection> corrections;
                    if (j.contains("sx"))
                        for (const auto& x : j["sx"]) corrections.push_back(TextCorrection{x[0].get<std::size_t>(), symbols_from(x[1])});
                    apply_shown(t, symbols_from(j["sc"]), corrections);
                } else if (kind == "input") {
                    // Receiver audio: the RF center its run used (dial and pitch), unless --center-khz overrides it.
                    if (!o.center_hz && j.contains("center_hz")) center_hz = j["center_hz"].get<double>();
                } else if (kind == "end") {
                    channel_seconds = j["channel_seconds"];
                }
            }
        } else {
            RecordingReader reader(o.wav, kz4ap::bench::recording_options(o.audio, o.mirror));
            kz4ap::bench::check_audio_options(o.audio, reader);
            if (reader.is_audio()) {
                // Receiver audio: no RF center in the file; with the dial frequency, RF = dial +/- (audio - pitch).
                if (o.center_hz) throw std::runtime_error("receiver audio: give the radio's dial frequency with --dial-khz, not --center-khz");
                if (o.mirror) throw std::runtime_error("receiver audio: give --sideband lsb, not --mirror");
                center_hz = kz4ap::bench::audio_center_hz(o.audio);
                std::fprintf(stderr, "%s\n", kz4ap::bench::describe_audio_input(reader, o.audio).c_str());
            } else {
                // As FileIqSource: the caller's center, else the header's, else the file name's.
                center_hz = o.center_hz ? o.center_hz : reader.info().center_hz;
                if (!center_hz) center_hz = center_hz_from_file_name(path_text(std::filesystem::path(o.wav).filename()), reader.file_rate());
            }
            if (reader.resampled())
                std::fprintf(stderr, "resampling %d to %d samples/s\n", reader.file_rate(), reader.sample_rate());
            start_unix_ms = reader.info().start_unix_ms;
            EngineConfig config = engine_config_for_decoder(o.decoder);
            config.sample_rate = reader.sample_rate();
            if (reader.is_audio()) kz4ap::bench::apply_audio_passband(config, o.audio);
            config.worker_threads = o.threads;
            for (const std::string& setting : o.decoder_settings) kz4ap::bench::apply_segmental_setting(config.segmental, setting);
            if (!o.detector_settings.empty()) {
                apply_path_defaults(config);
                for (const std::string& setting : o.detector_settings) kz4ap::bench::apply_detector_setting(config, setting);
                config.as_given = true;
            }
            std::unique_ptr<std::ofstream> log;
            if (!o.log.empty()) log = std::make_unique<std::ofstream>(o.log);
            if (log && reader.is_audio()) {
                // What the log's frequencies and levels mean for receiver audio; --replay ignores it.
                nlohmann::json j{{"k", "input"}, {"kind", "receiver audio"}, {"audio_rate", reader.file_rate()},
                                 {"passband_hz", {o.audio.passband_lo_hz, o.audio.passband_hi_hz}},
                                 {"sideband", o.audio.lower_sideband ? "lsb" : "usb"}, {"pitch_hz", o.audio.pitch_hz},
                                 {"note", kz4ap::bench::describe_audio_input(reader, o.audio)}};
                if (center_hz) j["center_hz"] = *center_hz;
                *log << j.dump() << '\n';
            }
            double next_mark = 0.0;
            double logged_second = -1.0;  // s: the whole second of the last frame logged
            EventBus bus;
            bus.subscribe([&](const Event& e) {
                if (const auto* f = std::get_if<SpectrumFrame>(&e)) {
                    stream_s = f->time_s;
                    // s: the log's clock, twice the stage's reading rate, and every frame that starts a whole second, where the stage
                    // reads (CallSearch::advance), so that --replay reads the same text at the same point of the events as the run did.
                    if (stream_s >= next_mark || std::floor(stream_s) > logged_second) {
                        if (stream_s >= next_mark) next_mark = stream_s + 0.5;
                        logged_second = std::floor(stream_s);
                        if (log) *log << nlohmann::json{{"k", "a"}, {"t", stream_s}}.dump() << '\n';
                    }
                    timed([&] { stage.advance(stream_s); });
                } else if (const auto* t = std::get_if<TrackEvent>(&e)) {
                    if (log) {
                        nlohmann::json j{{"k", t->kind == TrackEvent::Kind::Born ? "b" : "d"}, {"id", t->track.id}, {"f", t->track.freq_hz}, {"s", t->track.snr_db}};
                        if (t->kind == TrackEvent::Kind::Died) {
                            j["e"] = track_end_name(t->end);  // why it ended; --replay ignores it
                            j["p"] = t->proven ? 1 : 0;       // whether the track judge had proven it (TrackEvent::proven); likewise
                        }
                        *log << j.dump() << '\n';
                    }
                    timed([&] { stage.apply(*t); });
                } else if (const auto* d = std::get_if<DecodedTextEvent>(&e)) {
                    if (!o.shown.empty()) {
                        ShownTrack& st = shown_text[d->track_id];
                        st.freq_hz = d->freq_hz;
                        apply_shown(st, d->chars, d->corrections);
                    }
                    if (log) {
                        // "w": the event's speed, WPM (--replay ignores it).
                        // The text the stage reads: as the search spaced it where the decoder gives it (word-gap-2), so that --replay
                        // reads what the stage read; an event that changed only the shown text is not logged (the stage skips it).
                        const auto& chars = d->has_search_text ? d->search_chars : d->chars;
                        const auto& corrections = d->has_search_text ? d->search_corrections : d->corrections;
                        if (!d->has_search_text || !chars.empty() || !corrections.empty()) {
                            nlohmann::json j{{"k", "t"}, {"id", d->track_id}, {"f", d->freq_hz}, {"w", d->wpm}, {"c", symbols_json(chars)}};
                            if (!corrections.empty()) {
                                nlohmann::json x = nlohmann::json::array();
                                for (const TextCorrection& k : corrections) x.push_back({k.from_index, symbols_json(k.chars)});
                                j["x"] = x;
                            }
                            *log << j.dump() << '\n';
                        }
                        // The text shown, where it differs from the stage's (the word spaces read again): "sc" and "sx", as "c" and "x"
                        // (--replay ignores them), so that the shown text can be checked against the calls (each call a word in it).
                        if (d->has_search_text && (!d->chars.empty() || !d->corrections.empty())) {
                            nlohmann::json j{{"k", "s"}, {"id", d->track_id}, {"f", d->freq_hz}, {"sc", symbols_json(d->chars)}};
                            if (!d->corrections.empty()) {
                                nlohmann::json x = nlohmann::json::array();
                                for (const TextCorrection& k : d->corrections) x.push_back({k.from_index, symbols_json(k.chars)});
                                j["sx"] = x;
                            }
                            *log << j.dump() << '\n';
                        }
                    }
                    timed([&] { stage.apply(*d); });
                }
            });
            Engine engine(config, bus);
            std::vector<Sample> block(65536);
            for (;;) {
                const std::size_t n = reader.read(block);
                if (n == 0) break;
                engine.process(std::span<const Sample>(block).first(n));
            }
            engine.finish();
            channel_seconds = engine.stats().channel_seconds;
            if (engine.impulse_blanker()) {
                // How often the impulse blanker fired, and what share of the decoders' samples it reached (EngineStats).
                const EngineStats st = engine.stats();
                const double minutes = stream_s / 60.0;
                std::fprintf(stderr, "impulse blanker: %llu firings, %.2f per minute; pulses in %.3f%% of the band's channel samples; %.3f%% of "
                                     "the decoders' widest-filter samples reached\n",
                             static_cast<unsigned long long>(st.impulse_firings), minutes > 0 ? static_cast<double>(st.impulse_firings) / minutes : 0.0,
                             st.impulse_slices > 0 ? 100.0 * static_cast<double>(st.impulse_fired_slices) / static_cast<double>(st.impulse_slices) : 0.0,
                             st.impulse_pushed_samples > 0
                                 ? 100.0 * static_cast<double>(st.impulse_blanked_samples) / static_cast<double>(st.impulse_pushed_samples)
                                 : 0.0);
            }
            if (log) {
                // Each track's decoder CPU, s (the thread's clock): --replay ignores it.
                nlohmann::json cpu = nlohmann::json::object();
                for (const auto& [id, s] : engine.track_decoder_seconds()) cpu[std::to_string(id)] = s;
                *log << nlohmann::json{{"k", "cpu"}, {"decoder_s", cpu}}.dump() << '\n';
                *log << nlohmann::json{{"k", "end"}, {"channel_seconds", channel_seconds}}.dump() << '\n';
            }
        }
        timed([&] { stage.finish(); });
        if (!o.shown.empty()) write_shown(o.shown, shown_text, stage.reported_spans());
        const std::string csv = calls_csv(stage.calls(), center_hz, start_unix_ms);
        if (!o.candidates.empty()) std::ofstream(o.candidates) << calls_csv(stage.candidates(), center_hz, start_unix_ms);
        if (o.out.empty()) {
            std::cout << csv;
        } else {
            std::ofstream(o.out) << csv;
        }
        std::fprintf(stderr, "calls %zu, withdrawn %llu; stream %.1f s, channel-seconds %.0f; the stage's CPU %.3f s wall, %.4f ms per channel-second\n",
                     stage.calls().size(), static_cast<unsigned long long>(stage.withdrawn()), stream_s, channel_seconds, stage_s,
                     channel_seconds > 0 ? 1000.0 * stage_s / channel_seconds : 0.0);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "kz4ap-calls: %s\n", e.what());
        return 1;
    }
}
