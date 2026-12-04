// The choices the app keeps between runs, free of Qt: what they are, which the command line overrides, and what is saved at the end.
// The store itself (QSettings, an INI file per user) is app/src/settings_store.hpp; the rules are in the README, "Settings kept between
// runs": an option given on the command line sets its choice for that run only, and the saved value stays as it was unless the user
// changes that control during the run.
#pragma once

#include "kz4ap/callsign.hpp"

#include <optional>
#include <string>

namespace kz4ap::app {

// The known-call list to start with: none, the user's own file, or the copy of MASTER.SCP the Download button keeps.
enum class KnownKind { None, File, Downloaded };

struct KnownChoice {
    KnownKind kind = KnownKind::None;
    std::string path;  // UTF-8, the user's file (KnownKind::File only)

    bool operator==(const KnownChoice&) const = default;
};

// What the user chose in the controls. Each default is the program's value without saved settings (the controls' first values before).
struct UserChoices {
    // Calls toolbar.
    bool decoder_only = false;  // Mode: Decoder only
    bool signed_only = false;   // List: Signed calls only
    // Strictness: the report bar an unlisted call must reach, in points (repeats heard; callsign::apply_strictness), 1.5 to 5 in
    // steps of 0.5. Its default is the program's (callsign::kStrictnessDefault), the owner's choice.
    double strictness = callsign::kStrictnessDefault;
    KnownChoice known;
    // Transport: stream seconds per second of wall clock, 1, 2, 5, 10, or kAsFastAsPossible (Max; infinity).
    double speed = 1.0;
    // Radio toolbar.
    std::string radio_serial;
    double center_khz = 7031.5;    // kHz
    int sample_rate_hz = 192000;   // Hz: 96 000, 192 000, 384 000 or 768 000
    int if_gain_reduction_db = 40; // dB, 20 to 59
    int lna_state = 0;             // 0 to 9
    // The waterfall's color scale (DbScale): automatic floor, the floor when set by hand, dBFS in one FFT bin, and the range, dB above it.
    bool auto_floor = true;
    double floor_dbfs = -80.0;     // dBFS
    double range_db = 50.0;        // dB re the floor
    // The folder a recording was last opened from or saved to, UTF-8; empty for none yet.
    std::string recording_folder;
    // Listening toolbar (listen_feed.hpp, kz4ap/live_listen.hpp): on or off, the pitch, the CW filter's width at -6 dB re the
    // passband, the volume re the AGC's level.
    bool listen_on = false;
    double listen_pitch_hz = 600.0;   // Hz, 200 to 1500
    double listen_width_hz = 200.0;   // Hz, 100 to 1000, at most 2.5 x the pitch
    double listen_volume_db = -10.0;  // dB, -60 to 0
    // The plain decoder's Listen on a WAV file (app/src/plain_window.hpp): on or off, what is heard (the receiver's audio as recorded,
    // or the followed signal through the Listen chain above, with its pitch, filter and volume), and the receiver audio's volume, dB
    // re the recording's own level (AudioPassThrough's range, -40 to +20).
    bool plain_listen_on = false;
    bool plain_listen_followed = false;  // false: Receiver audio (the default); true: Followed signal
    double plain_listen_volume_db = 0.0;
    // Spot server (app/src/spot_server.hpp; the README's and user guide's "Spot server"): on or off, its TCP port, the skimmer's call
    // its spots carry (spots::normalized_call; empty until the user sets it, and the server does not start without it), and only the
    // calls read calling CQ. It always listens on every network interface: no choice.
    bool spots_on = false;
    // 1 to 65535. 7300 a heuristic: DXSpider cluster nodes' and manta's default, which local skimmers' servers use too (the RBN's own
    // feed is on 7000, as recalled; docs/decision-log.md).
    int spot_port = 7300;
    std::string spot_call;
    bool spot_cq_only = false;
    // Receiver audio (core/receiver_audio.hpp; kz4ap/audio_input.hpp's ReceiverTuning): the sound device's name exactly as the
    // system lists it (empty: none chosen, and none is opened), its channel (0 left, 1 right, kAllChannels the mean), the receiver's
    // CW pitch, Hz, the lower sideband, and its dial frequency, kHz (0: not known; frequencies are then audio tones). The receiver's
    // passband is no longer a choice (rx-audio-2, 2026-11-29: the engine learns the filter from the audio); a store's old
    // receiver_audio/passband_* keys are not read, and are removed when the store is next written.
    std::string rx_device;
    int rx_channel = 0;
    double rx_pitch_hz = 600.0;
    bool rx_lower_sideband = false;
    double rx_dial_khz = 0.0;

    bool operator==(const UserChoices&) const = default;
};

// The choices the command line gave for this run; none for each option not given.
struct GivenChoices {
    std::optional<bool> decoder_only;
    std::optional<bool> signed_only;
    std::optional<double> strictness;
    std::optional<KnownChoice> known;
    std::optional<double> speed;
    std::optional<std::string> radio_serial;
    std::optional<double> center_khz;
    std::optional<int> sample_rate_hz;
    std::optional<int> if_gain_reduction_db;
    std::optional<int> lna_state;
    std::optional<bool> listen_on;
    std::optional<double> listen_pitch_hz;
    std::optional<double> listen_width_hz;
    std::optional<double> listen_volume_db;
    std::optional<bool> plain_listen_on;
    std::optional<bool> spots_on;
    std::optional<int> spot_port;
    std::optional<std::string> spot_call;
    std::optional<std::string> rx_device;
    std::optional<int> rx_channel;

    std::optional<double> rx_pitch_hz;
    std::optional<bool> rx_lower_sideband;
    std::optional<double> rx_dial_khz;
};

// Saved values outside what the controls take (a file edited by hand, a store from another version) go back to their defaults.
UserChoices sanitized(UserChoices choices);

// The run's first choices: what the command line gave, and the saved value for the rest.
UserChoices start_choices(const UserChoices& saved, const GivenChoices& given);

// What to save at the end of the run: the choices as they are now, except that a choice the command line gave keeps its saved value
// unless the user changed it during the run (now differs from start).
UserChoices choices_to_save(const UserChoices& saved, const UserChoices& start, const UserChoices& now, const GivenChoices& given);

}  // namespace kz4ap::app
