#include "app_settings.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using namespace kz4ap::app;

namespace {

UserChoices saved_choices() {
    UserChoices c;
    c.decoder_only = true;
    c.signed_only = true;
    c.known = {KnownKind::File, "C:/lists/MASTER.SCP"};
    c.speed = 5.0;
    c.radio_serial = "1234ABCD";
    c.center_khz = 14025.0;
    c.sample_rate_hz = 384000;
    c.if_gain_reduction_db = 50;
    c.lna_state = 3;
    c.auto_floor = false;
    c.floor_dbfs = -95.0;
    c.range_db = 40.0;
    c.recording_folder = "C:/recordings";
    c.listen_on = true;
    c.listen_pitch_hz = 700.0;
    c.listen_width_hz = 300.0;
    c.listen_volume_db = -25.0;
    return c;
}

}  // namespace

TEST(AppSettings, WithNothingGivenTheRunStartsFromTheSavedChoices) {
    const UserChoices saved = saved_choices();
    EXPECT_EQ(start_choices(saved, {}), saved);
}

TEST(AppSettings, AnOptionGivenOverridesItsChoiceOnly) {
    const UserChoices saved = saved_choices();
    GivenChoices given;
    given.decoder_only = false;
    given.known = KnownChoice{KnownKind::File, "D:/other.scp"};
    given.center_khz = 7030.0;
    const UserChoices start = start_choices(saved, given);
    EXPECT_FALSE(start.decoder_only);
    EXPECT_EQ(start.known, (KnownChoice{KnownKind::File, "D:/other.scp"}));
    EXPECT_DOUBLE_EQ(start.center_khz, 7030.0);
    // The rest as saved.
    EXPECT_TRUE(start.signed_only);
    EXPECT_DOUBLE_EQ(start.speed, 5.0);
    EXPECT_EQ(start.sample_rate_hz, 384000);
    EXPECT_EQ(start.radio_serial, "1234ABCD");
    EXPECT_FALSE(start.auto_floor);
}

TEST(AppSettings, AGivenChoiceIsNotSavedUnlessTheUserChangesIt) {
    const UserChoices saved = saved_choices();
    GivenChoices given;
    given.center_khz = 7030.0;
    given.speed = std::numeric_limits<double>::infinity();
    given.radio_serial = std::string("ZZZZ");
    const UserChoices start = start_choices(saved, given);
    UserChoices now = start;
    // The user changes the speed and the rate in the run, and leaves the center and the serial as the command line set them.
    now.speed = 2.0;
    now.sample_rate_hz = 768000;
    const UserChoices out = choices_to_save(saved, start, now, given);
    EXPECT_DOUBLE_EQ(out.center_khz, 14025.0);   // given, unchanged: the saved value stays
    EXPECT_EQ(out.radio_serial, "1234ABCD");     // the same
    EXPECT_DOUBLE_EQ(out.speed, 2.0);            // given, then changed in the controls: saved
    EXPECT_EQ(out.sample_rate_hz, 768000);       // not given: saved as it is now
}

TEST(AppSettings, ChoicesNotGivenAreSavedAsTheyAreAtTheEnd) {
    const UserChoices saved;
    UserChoices now = saved;
    now.decoder_only = true;
    now.known = {KnownKind::Downloaded, {}};
    now.recording_folder = "E:/iq";
    EXPECT_EQ(choices_to_save(saved, saved, now, {}), now);
}

TEST(AppSettings, ValuesTheControlsDoNotTakeGoBackToTheirDefaults) {
    UserChoices c;
    c.speed = 3.0;
    c.sample_rate_hz = 250000;
    c.if_gain_reduction_db = 70;
    c.lna_state = -1;
    c.center_khz = 0.0;
    c.floor_dbfs = 20.0;
    c.range_db = 5.0;
    c.known = {KnownKind::File, ""};
    const UserChoices d;
    const UserChoices s = sanitized(c);
    EXPECT_DOUBLE_EQ(s.speed, d.speed);
    EXPECT_EQ(s.sample_rate_hz, d.sample_rate_hz);
    EXPECT_EQ(s.if_gain_reduction_db, d.if_gain_reduction_db);
    EXPECT_EQ(s.lna_state, d.lna_state);
    EXPECT_DOUBLE_EQ(s.center_khz, d.center_khz);
    EXPECT_DOUBLE_EQ(s.floor_dbfs, d.floor_dbfs);
    EXPECT_DOUBLE_EQ(s.range_db, d.range_db);
    EXPECT_EQ(s.known.kind, KnownKind::None);
    // Max is a speed the box takes.
    c = UserChoices{};
    c.speed = std::numeric_limits<double>::infinity();
    EXPECT_TRUE(std::isinf(sanitized(c).speed));
    // A downloaded choice carries no path.
    c.known = {KnownKind::Downloaded, "x"};
    EXPECT_EQ(sanitized(c).known, (KnownChoice{KnownKind::Downloaded, {}}));
}

// The listening controls: given on the command line for a run, saved only if changed in it; outside their ranges back to the defaults.
TEST(AppSettings, ReceiverAudioChoicesFollowTheSameRules) {
    UserChoices saved;
    saved.rx_device = "Line In";
    saved.rx_pitch_hz = 700.0;
    GivenChoices given;
    given.rx_device = "USB Audio CODEC";
    given.rx_dial_khz = 14050.0;
    const UserChoices start = start_choices(saved, given);
    EXPECT_EQ(start.rx_device, "USB Audio CODEC");
    EXPECT_DOUBLE_EQ(start.rx_dial_khz, 14050.0);
    EXPECT_DOUBLE_EQ(start.rx_pitch_hz, 700.0);
    UserChoices now = start;
    now.rx_dial_khz = 7030.0;  // changed in the run: saved as now
    now.rx_lower_sideband = true;
    const UserChoices out = choices_to_save(saved, start, now, given);
    EXPECT_EQ(out.rx_device, "Line In");  // given, unchanged: the saved value
    EXPECT_DOUBLE_EQ(out.rx_dial_khz, 7030.0);
    EXPECT_TRUE(out.rx_lower_sideband);

    UserChoices c;
    c.rx_channel = 9;
    c.rx_pitch_hz = 50.0;
    c.rx_dial_khz = -1.0;
    const UserChoices d;
    const UserChoices s = sanitized(c);
    EXPECT_EQ(s.rx_channel, d.rx_channel);
    EXPECT_DOUBLE_EQ(s.rx_pitch_hz, d.rx_pitch_hz);
    EXPECT_DOUBLE_EQ(s.rx_dial_khz, 0.0);
    c = UserChoices{};
    c.rx_channel = -1;  // both
    EXPECT_EQ(sanitized(c).rx_channel, -1);
}

TEST(AppSettings, ListeningChoicesFollowTheSameRules) {
    const UserChoices saved = saved_choices();
    GivenChoices given;
    given.listen_on = false;
    given.listen_pitch_hz = 800.0;
    const UserChoices start = start_choices(saved, given);
    EXPECT_FALSE(start.listen_on);
    EXPECT_DOUBLE_EQ(start.listen_pitch_hz, 800.0);
    EXPECT_DOUBLE_EQ(start.listen_width_hz, 300.0);
    UserChoices now = start;
    now.listen_volume_db = -5.0;
    const UserChoices out = choices_to_save(saved, start, now, given);
    EXPECT_TRUE(out.listen_on);                      // given, unchanged: the saved value
    EXPECT_DOUBLE_EQ(out.listen_pitch_hz, 700.0);    // the same
    EXPECT_DOUBLE_EQ(out.listen_volume_db, -5.0);    // not given: as now

    UserChoices c;
    c.listen_pitch_hz = 100.0;
    c.listen_width_hz = 2000.0;
    c.listen_volume_db = 3.0;
    const UserChoices d;
    const UserChoices s = sanitized(c);
    EXPECT_DOUBLE_EQ(s.listen_pitch_hz, d.listen_pitch_hz);
    EXPECT_DOUBLE_EQ(s.listen_width_hz, d.listen_width_hz);
    EXPECT_DOUBLE_EQ(s.listen_volume_db, d.listen_volume_db);
    // A width too wide for its pitch (2.5 x 300 Hz = 750 Hz) goes back to the default width.
    c = UserChoices{};
    c.listen_pitch_hz = 300.0;
    c.listen_width_hz = 900.0;
    EXPECT_DOUBLE_EQ(sanitized(c).listen_width_hz, d.listen_width_hz);
    EXPECT_DOUBLE_EQ(sanitized(c).listen_pitch_hz, 300.0);
}

// Strictness (strictness-1): given for a run, saved only if changed in it; out of range or off the 0.5-point steps, the nearest step
// in range.
TEST(AppSettings, StrictnessFollowsTheSameRules) {
    UserChoices saved;
    saved.strictness = 3.0;
    GivenChoices given;
    given.strictness = 4.0;
    const UserChoices start = start_choices(saved, given);
    EXPECT_DOUBLE_EQ(start.strictness, 4.0);
    UserChoices now = start;
    EXPECT_DOUBLE_EQ(choices_to_save(saved, start, now, given).strictness, 3.0);  // given, unchanged: the saved value
    now.strictness = 2.5;
    EXPECT_DOUBLE_EQ(choices_to_save(saved, start, now, given).strictness, 2.5);  // changed in the run
    UserChoices c;
    c.strictness = 9.0;
    EXPECT_DOUBLE_EQ(sanitized(c).strictness, kz4ap::callsign::kStrictnessMax);
    c.strictness = 0.0;
    EXPECT_DOUBLE_EQ(sanitized(c).strictness, kz4ap::callsign::kStrictnessMin);
    c.strictness = 2.7;
    EXPECT_DOUBLE_EQ(sanitized(c).strictness, 2.5);
    c.strictness = std::numeric_limits<double>::quiet_NaN();
    EXPECT_DOUBLE_EQ(sanitized(c).strictness, kz4ap::callsign::kStrictnessDefault);
}

// The spot server's choices: off, port 7300 and no call by default; given on the command line for a run, saved only if changed in it;
// a port outside 1 to 65535 back to the default, the call as its lines carry it.
TEST(AppSettings, SpotServerChoicesFollowTheSameRules) {
    const UserChoices d;
    EXPECT_FALSE(d.spots_on);
    EXPECT_EQ(d.spot_port, 7300);
    EXPECT_EQ(d.spot_call, "");
    EXPECT_FALSE(d.spot_cq_only);
    UserChoices saved = saved_choices();
    saved.spots_on = true;
    saved.spot_port = 7373;
    saved.spot_call = "N0CALL";
    GivenChoices given;
    given.spots_on = false;
    given.spot_port = 7399;
    const UserChoices start = start_choices(saved, given);
    EXPECT_FALSE(start.spots_on);
    EXPECT_EQ(start.spot_port, 7399);
    EXPECT_EQ(start.spot_call, "N0CALL");
    UserChoices now = start;
    now.spot_call = "N0CALL/P";
    const UserChoices out = choices_to_save(saved, start, now, given);
    EXPECT_TRUE(out.spots_on);         // given, unchanged: the saved value
    EXPECT_EQ(out.spot_port, 7373);    // the same
    EXPECT_EQ(out.spot_call, "N0CALL/P");  // not given: as now

    UserChoices c;
    c.spot_port = 0;
    c.spot_call = " n0call-2 ";
    EXPECT_EQ(sanitized(c).spot_port, 7300);
    EXPECT_EQ(sanitized(c).spot_call, "N0CALL-2");  // trimmed, upper case, the SSID kept
    c.spot_call = "N0CALL-#";
    EXPECT_EQ(sanitized(c).spot_call, "");  // refused, not cut
    c.spot_call = "ABCDEFGHIJK12";
    EXPECT_EQ(sanitized(c).spot_call, "");
    c.spot_port = 65536;
    EXPECT_EQ(sanitized(c).spot_port, 7300);
    c.spot_port = 65535;
    EXPECT_EQ(sanitized(c).spot_port, 65535);
}
