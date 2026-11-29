#include "app_settings.hpp"

#include "receiver_audio.hpp"

#include "kz4ap/live_listen.hpp"
#include "kz4ap/spots.hpp"

#include <cmath>

namespace kz4ap::app {

namespace {

bool is_speed(double speed) { return speed == 1.0 || speed == 2.0 || speed == 5.0 || speed == 10.0 || std::isinf(speed); }
bool is_rate(int rate) { return rate == 96000 || rate == 192000 || rate == 384000 || rate == 768000; }

template <typename T>
void take(T& field, const std::optional<T>& given) {
    if (given) field = *given;
}

// A given choice keeps its saved value, unless the user changed it in the run.
template <typename T>
void keep_given(T& out, const T& saved, const T& start, const T& now, bool given) {
    out = (given && now == start) ? saved : now;
}

}  // namespace

UserChoices sanitized(UserChoices c) {
    const UserChoices d;
    if (c.known.kind == KnownKind::File && c.known.path.empty()) c.known = {};
    if (c.known.kind != KnownKind::File) c.known.path.clear();
    if (!(c.speed > 0) || !is_speed(c.speed)) c.speed = d.speed;
    if (!(c.center_khz >= 1.0 && c.center_khz <= 2000000.0)) c.center_khz = d.center_khz;  // the Center box's range, kHz
    if (!is_rate(c.sample_rate_hz)) c.sample_rate_hz = d.sample_rate_hz;
    if (c.if_gain_reduction_db < 20 || c.if_gain_reduction_db > 59) c.if_gain_reduction_db = d.if_gain_reduction_db;
    if (c.lna_state < 0 || c.lna_state > 9) c.lna_state = d.lna_state;
    if (!(c.floor_dbfs >= -160.0 && c.floor_dbfs <= 0.0)) c.floor_dbfs = d.floor_dbfs;  // the floor slider's range, dBFS
    if (!(c.range_db >= 10.0 && c.range_db <= 120.0)) c.range_db = d.range_db;          // the range slider's, dB
    // The listening controls' ranges (LiveListener's), Hz and dB; a width too wide for the pitch goes back with the pitch.
    if (!(c.listen_pitch_hz >= LiveListener::kMinPitchHz && c.listen_pitch_hz <= LiveListener::kMaxPitchHz)) c.listen_pitch_hz = d.listen_pitch_hz;
    if (!(c.listen_width_hz >= LiveListener::kMinBandwidthHz && c.listen_width_hz <= LiveListener::max_bandwidth_hz(c.listen_pitch_hz))) {
        c.listen_width_hz = d.listen_width_hz;
        if (c.listen_width_hz > LiveListener::max_bandwidth_hz(c.listen_pitch_hz)) c.listen_pitch_hz = d.listen_pitch_hz;
    }
    if (!(c.listen_volume_db >= LiveListener::kMinVolumeDb && c.listen_volume_db <= 0.0)) c.listen_volume_db = d.listen_volume_db;
    if (c.spot_port < 1 || c.spot_port > 65535) c.spot_port = d.spot_port;
    // A saved call the spots cannot carry is dropped, not cut: the server then asks for one.
    c.spot_call = spots::normalized_call(c.spot_call);
    if (spots::call_problem(c.spot_call)) c.spot_call.clear();
    // Receiver audio: the controls' ranges (receiver_audio.hpp), a passband the engine takes (check_receiver_tuning).
    if (c.rx_channel < kAllChannels || c.rx_channel > 7) c.rx_channel = d.rx_channel;
    if (!(c.rx_passband_lo_hz >= 0.0 && c.rx_passband_hi_hz > c.rx_passband_lo_hz && c.rx_passband_hi_hz <= 24000.0)) {
        c.rx_passband_lo_hz = d.rx_passband_lo_hz;
        c.rx_passband_hi_hz = d.rx_passband_hi_hz;
    }
    if (!(c.rx_pitch_hz >= kMinRadioPitchHz && c.rx_pitch_hz <= kMaxRadioPitchHz)) c.rx_pitch_hz = d.rx_pitch_hz;
    if (!(c.rx_dial_khz == 0.0 || (c.rx_dial_khz >= kMinDialKhz && c.rx_dial_khz <= kMaxDialKhz))) c.rx_dial_khz = d.rx_dial_khz;
    return c;
}

UserChoices start_choices(const UserChoices& saved, const GivenChoices& given) {
    UserChoices c = saved;
    take(c.decoder_only, given.decoder_only);
    take(c.signed_only, given.signed_only);
    take(c.known, given.known);
    take(c.speed, given.speed);
    take(c.radio_serial, given.radio_serial);
    take(c.center_khz, given.center_khz);
    take(c.sample_rate_hz, given.sample_rate_hz);
    take(c.if_gain_reduction_db, given.if_gain_reduction_db);
    take(c.lna_state, given.lna_state);
    take(c.listen_on, given.listen_on);
    take(c.listen_pitch_hz, given.listen_pitch_hz);
    take(c.listen_width_hz, given.listen_width_hz);
    take(c.listen_volume_db, given.listen_volume_db);
    take(c.spots_on, given.spots_on);
    take(c.spot_port, given.spot_port);
    take(c.spot_call, given.spot_call);
    take(c.rx_device, given.rx_device);
    take(c.rx_channel, given.rx_channel);
    take(c.rx_passband_lo_hz, given.rx_passband_lo_hz);
    take(c.rx_passband_hi_hz, given.rx_passband_hi_hz);
    take(c.rx_pitch_hz, given.rx_pitch_hz);
    take(c.rx_lower_sideband, given.rx_lower_sideband);
    take(c.rx_dial_khz, given.rx_dial_khz);
    return c;
}

UserChoices choices_to_save(const UserChoices& saved, const UserChoices& start, const UserChoices& now, const GivenChoices& given) {
    UserChoices out = now;
    keep_given(out.decoder_only, saved.decoder_only, start.decoder_only, now.decoder_only, given.decoder_only.has_value());
    keep_given(out.signed_only, saved.signed_only, start.signed_only, now.signed_only, given.signed_only.has_value());
    keep_given(out.known, saved.known, start.known, now.known, given.known.has_value());
    keep_given(out.speed, saved.speed, start.speed, now.speed, given.speed.has_value());
    keep_given(out.radio_serial, saved.radio_serial, start.radio_serial, now.radio_serial, given.radio_serial.has_value());
    keep_given(out.center_khz, saved.center_khz, start.center_khz, now.center_khz, given.center_khz.has_value());
    keep_given(out.sample_rate_hz, saved.sample_rate_hz, start.sample_rate_hz, now.sample_rate_hz, given.sample_rate_hz.has_value());
    keep_given(out.if_gain_reduction_db, saved.if_gain_reduction_db, start.if_gain_reduction_db, now.if_gain_reduction_db,
               given.if_gain_reduction_db.has_value());
    keep_given(out.lna_state, saved.lna_state, start.lna_state, now.lna_state, given.lna_state.has_value());
    keep_given(out.listen_on, saved.listen_on, start.listen_on, now.listen_on, given.listen_on.has_value());
    keep_given(out.listen_pitch_hz, saved.listen_pitch_hz, start.listen_pitch_hz, now.listen_pitch_hz, given.listen_pitch_hz.has_value());
    keep_given(out.listen_width_hz, saved.listen_width_hz, start.listen_width_hz, now.listen_width_hz, given.listen_width_hz.has_value());
    keep_given(out.listen_volume_db, saved.listen_volume_db, start.listen_volume_db, now.listen_volume_db, given.listen_volume_db.has_value());
    keep_given(out.spots_on, saved.spots_on, start.spots_on, now.spots_on, given.spots_on.has_value());
    keep_given(out.spot_port, saved.spot_port, start.spot_port, now.spot_port, given.spot_port.has_value());
    keep_given(out.spot_call, saved.spot_call, start.spot_call, now.spot_call, given.spot_call.has_value());
    keep_given(out.rx_device, saved.rx_device, start.rx_device, now.rx_device, given.rx_device.has_value());
    keep_given(out.rx_channel, saved.rx_channel, start.rx_channel, now.rx_channel, given.rx_channel.has_value());
    keep_given(out.rx_passband_lo_hz, saved.rx_passband_lo_hz, start.rx_passband_lo_hz, now.rx_passband_lo_hz, given.rx_passband_lo_hz.has_value());
    keep_given(out.rx_passband_hi_hz, saved.rx_passband_hi_hz, start.rx_passband_hi_hz, now.rx_passband_hi_hz, given.rx_passband_hi_hz.has_value());
    keep_given(out.rx_pitch_hz, saved.rx_pitch_hz, start.rx_pitch_hz, now.rx_pitch_hz, given.rx_pitch_hz.has_value());
    keep_given(out.rx_lower_sideband, saved.rx_lower_sideband, start.rx_lower_sideband, now.rx_lower_sideband, given.rx_lower_sideband.has_value());
    keep_given(out.rx_dial_khz, saved.rx_dial_khz, start.rx_dial_khz, now.rx_dial_khz, given.rx_dial_khz.has_value());
    return out;
}

}  // namespace kz4ap::app
