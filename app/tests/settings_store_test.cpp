// SettingsStore and restore_known_calls on files in a temporary folder: the user's own settings are never read or written.
#include "settings_store.hpp"

#include <gtest/gtest.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>

#include <cmath>
#include <limits>

using namespace kz4ap::app;

namespace {

void write_file(const QString& path, const QByteArray& bytes) {
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}

}  // namespace

TEST(SettingsStore, ChoicesAndLayoutComeBackAsWritten) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const SettingsStore store(dir.filePath(QStringLiteral("settings.ini")));
    UserChoices c;
    c.decoder_only = true;
    c.signed_only = true;
    c.strictness = 3.5;
    c.known = {KnownKind::File, QDir(dir.path()).filePath(QStringLiteral("my calls é.scp")).toStdString()};
    c.speed = std::numeric_limits<double>::infinity();
    c.radio_serial = "224002AB12";
    c.center_khz = 14031.5;
    c.sample_rate_hz = 768000;
    c.if_gain_reduction_db = 33;
    c.lna_state = 4;
    c.auto_floor = false;
    c.floor_dbfs = -101.0;
    c.range_db = 64.0;
    c.recording_folder = dir.path().toStdString();
    c.listen_on = true;
    c.listen_pitch_hz = 450.0;
    c.listen_width_hz = 1000.0;
    c.listen_volume_db = -33.0;
    c.plain_listen_on = true;
    c.plain_listen_followed = true;
    c.plain_listen_volume_db = 12.0;
    c.spots_on = true;
    c.spot_port = 7373;
    c.spot_call = "N0CALL/P";
    c.spot_cq_only = true;
    c.rx_device = "Line In (USB Audio CODEC) é";
    c.rx_channel = -1;
    c.rx_pitch_hz = 500.0;
    c.rx_lower_sideband = true;
    c.rx_dial_khz = 7030.125;
    store.write_choices(c);
    store.write_layout(QStringLiteral("geometry"), QByteArray("\x01\x02\x00\xff", 4));
    const SettingsStore again(store.path());
    EXPECT_EQ(again.read_choices(), c);
    EXPECT_EQ(again.read_layout(QStringLiteral("geometry")), QByteArray("\x01\x02\x00\xff", 4));
    EXPECT_TRUE(again.read_layout(QStringLiteral("nothing")).isEmpty());
    // Downloaded carries no path, and a later write of None drops the file's.
    c.known = {KnownKind::Downloaded, {}};
    store.write_choices(c);
    EXPECT_EQ(again.read_choices().known, c.known);
    EXPECT_FALSE(QSettings(store.path(), QSettings::IniFormat).contains(QStringLiteral("calls/known_file")));
}

// A store an older version wrote, with the receiver's passband (a choice until 2026-11-29), still loads: the passband keys are not
// read, the other choices are, and the next write removes the old keys.
TEST(SettingsStore, AnOlderStoreWithAPassbandStillLoads) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    {
        QSettings old(path, QSettings::IniFormat);
        old.setValue(QStringLiteral("receiver_audio/passband_lo_hz"), QStringLiteral("300"));
        old.setValue(QStringLiteral("receiver_audio/passband_hi_hz"), QStringLiteral("3000"));
        old.setValue(QStringLiteral("receiver_audio/pitch_hz"), QStringLiteral("650"));
        old.setValue(QStringLiteral("receiver_audio/device"), QStringLiteral("Line In"));
    }
    const SettingsStore store(path);
    const UserChoices c = store.read_choices();
    EXPECT_DOUBLE_EQ(c.rx_pitch_hz, 650.0);
    EXPECT_EQ(c.rx_device, "Line In");
    // No plain_listen keys before 2026-11-30: the plain decoder's Listen at its defaults (off, Receiver audio, 0 dB re the file).
    EXPECT_FALSE(c.plain_listen_on);
    EXPECT_FALSE(c.plain_listen_followed);
    EXPECT_DOUBLE_EQ(c.plain_listen_volume_db, 0.0);
    store.write_choices(c);
    const QSettings after(path, QSettings::IniFormat);
    EXPECT_FALSE(after.contains(QStringLiteral("receiver_audio/passband_lo_hz")));
    EXPECT_FALSE(after.contains(QStringLiteral("receiver_audio/passband_hi_hz")));
    EXPECT_EQ(after.value(QStringLiteral("receiver_audio/pitch_hz")).toString(), QStringLiteral("650"));
}

// The listening filter's width is kept only once the user chose one: left at the default it writes no key, so a run reads the
// program's default (200 Hz) whatever an older default was; a file without the key reads 200 Hz, one with 500 keeps 500.
TEST(SettingsStore, AListeningWidthLeftAtTheDefaultFollowsTheDefault) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const SettingsStore store(dir.filePath(QStringLiteral("settings.ini")));
    UserChoices c;
    EXPECT_DOUBLE_EQ(c.listen_width_hz, 200.0);
    c.listen_on = true;
    store.write_choices(c);
    EXPECT_FALSE(QSettings(store.path(), QSettings::IniFormat).contains(QStringLiteral("listen/width_hz")));
    EXPECT_DOUBLE_EQ(store.read_choices().listen_width_hz, 200.0);
    c.listen_width_hz = 500.0;  // chosen
    store.write_choices(c);
    EXPECT_DOUBLE_EQ(store.read_choices().listen_width_hz, 500.0);
    c.listen_width_hz = 200.0;  // back to the default: the key goes
    store.write_choices(c);
    EXPECT_FALSE(QSettings(store.path(), QSettings::IniFormat).contains(QStringLiteral("listen/width_hz")));
}

// Strictness likewise (strictness-1): left at the program's default it writes no key, so the run follows the default as the owner
// sets it; a strictness the user chose stays, and one edited by hand off the steps of 0.5 points reads as the nearest step.
TEST(SettingsStore, AStrictnessLeftAtTheDefaultFollowsTheDefault) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const SettingsStore store(dir.filePath(QStringLiteral("settings.ini")));
    UserChoices c;
    EXPECT_DOUBLE_EQ(c.strictness, kz4ap::callsign::kStrictnessDefault);
    EXPECT_DOUBLE_EQ(kz4ap::callsign::kStrictnessDefault, 3.0);  // the owner's choice, 2026-12-05
    store.write_choices(c);
    EXPECT_FALSE(QSettings(store.path(), QSettings::IniFormat).contains(QStringLiteral("calls/strictness")));
    EXPECT_DOUBLE_EQ(store.read_choices().strictness, kz4ap::callsign::kStrictnessDefault);
    c.strictness = 2.0;  // chosen: the default before 2026-12-05, now a choice like any other
    store.write_choices(c);
    EXPECT_EQ(QSettings(store.path(), QSettings::IniFormat).value(QStringLiteral("calls/strictness")).toString(), QStringLiteral("2.0"));
    EXPECT_DOUBLE_EQ(store.read_choices().strictness, 2.0);
    c.strictness = kz4ap::callsign::kStrictnessDefault;  // back to the default: the key goes
    store.write_choices(c);
    EXPECT_FALSE(QSettings(store.path(), QSettings::IniFormat).contains(QStringLiteral("calls/strictness")));
    QSettings(store.path(), QSettings::IniFormat).setValue(QStringLiteral("calls/strictness"), QStringLiteral("3.3"));
    EXPECT_DOUBLE_EQ(store.read_choices().strictness, 3.5);
    QSettings(store.path(), QSettings::IniFormat).setValue(QStringLiteral("calls/strictness"), QStringLiteral("strict"));
    EXPECT_DOUBLE_EQ(store.read_choices().strictness, kz4ap::callsign::kStrictnessDefault);
}

// A store written while the default was 2 (strictness-1 to 2026-12-05) never holds 2: the default was not written. Its user, who
// never chose, now reads 3, the new default. A 2 in a store was chosen (by hand or by a build with the default 3) and stays 2.
TEST(SettingsStore, AStoreFromTheDefaultOfTwoReadsTheNewDefault) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    {
        QSettings old(path, QSettings::IniFormat);
        old.setValue(QStringLiteral("version"), 1);
        old.setValue(QStringLiteral("calls/mode"), QStringLiteral("skimmer"));
        old.setValue(QStringLiteral("calls/list"), QStringLiteral("all"));
    }
    const SettingsStore store(path);
    EXPECT_DOUBLE_EQ(store.read_choices().strictness, 3.0);
    QSettings(path, QSettings::IniFormat).setValue(QStringLiteral("calls/strictness"), QStringLiteral("2.0"));
    EXPECT_DOUBLE_EQ(store.read_choices().strictness, 2.0);
}

TEST(SettingsStore, NoPathReadsTheDefaultsAndWritesNothing) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const SettingsStore none;
    EXPECT_FALSE(none.enabled());
    UserChoices c;
    c.decoder_only = true;
    none.write_choices(c);
    none.write_layout(QStringLiteral("geometry"), QByteArray("x"));
    EXPECT_EQ(none.read_choices(), UserChoices{});
    EXPECT_TRUE(none.read_layout(QStringLiteral("geometry")).isEmpty());
    EXPECT_TRUE(QDir(dir.path()).isEmpty());
}

TEST(SettingsStore, AFileEditedBadlyGivesTheDefaults) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    write_file(path, "[calls]\nmode=sideways\nknown=file\n[transport]\nspeed=3\n[radio]\nrate_hz=250000\nif_gain_reduction_db=x\n"
                     "[waterfall]\nauto_floor=maybe\nrange_db=500\n[spots]\non=yes\nport=99999\ncall=-#\n"
                     "[plain_listen]\non=sure\nsource=both\nreceiver_volume_db=45\n");
    const UserChoices c = SettingsStore(path).read_choices();
    EXPECT_EQ(c, UserChoices{});
}

// A file from before 2026-11-29 holds spots/all_interfaces (the choice the server no longer has: it listens on every interface): it
// reads as if the key were not there, either value, and the next write drops it.
TEST(SettingsStore, TheOldAllInterfacesKeyIsIgnoredAndDropped) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.ini"));
    UserChoices expected;
    expected.spots_on = true;
    expected.spot_port = 7373;
    expected.spot_call = "N0CALL";
    for (const char* value : {"false", "true"}) {
        write_file(path, QByteArray("[spots]\non=true\nport=7373\nall_interfaces=") + value + "\ncall=N0CALL\n");
        const SettingsStore store(path);
        EXPECT_EQ(store.read_choices(), expected) << value;
    }
    const SettingsStore store(path);
    store.write_choices(store.read_choices());
    EXPECT_FALSE(QSettings(path, QSettings::IniFormat).contains(QStringLiteral("spots/all_interfaces")));
    EXPECT_EQ(store.read_choices(), expected);
}

TEST(SettingsStore, ASavedListThatIsGoneGivesNoListAndSaysSo) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString gone = dir.filePath(QStringLiteral("gone.scp"));
    const RestoredKnown r = restore_known_calls({KnownKind::File, gone.toStdString()}, dir.path());
    EXPECT_EQ(r.list, nullptr);
    EXPECT_TRUE(r.problem);
    EXPECT_TRUE(r.status.contains(QStringLiteral("no longer exists"))) << r.status.toStdString();
    EXPECT_TRUE(r.status.contains(QDir::toNativeSeparators(gone))) << r.status.toStdString();
    // A file that is refused (no call in it): no list either, and no throw.
    const QString empty = dir.filePath(QStringLiteral("empty.scp"));
    write_file(empty, "!!Order,1,1\n");
    const RestoredKnown refused = restore_known_calls({KnownKind::File, empty.toStdString()}, dir.path());
    EXPECT_EQ(refused.list, nullptr);
    EXPECT_TRUE(refused.problem);
}

TEST(SettingsStore, ASavedFileOrDownloadedCopyIsReadFromDisk) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString mine = dir.filePath(QStringLiteral("mine.scp"));
    write_file(mine, "K1ABC\nW1AW\n");
    const RestoredKnown own = restore_known_calls({KnownKind::File, mine.toStdString()}, dir.path());
    ASSERT_NE(own.list, nullptr);
    EXPECT_EQ(own.list->size(), 2u);
    EXPECT_FALSE(own.problem);
    EXPECT_EQ(QFileInfo(own.path), QFileInfo(mine));
    // Downloaded: the copy the button keeps, MASTER.SCP in the kept folder; with none there, no list and a status.
    const RestoredKnown missing = restore_known_calls({KnownKind::Downloaded, {}}, dir.path());
    EXPECT_EQ(missing.list, nullptr);
    EXPECT_TRUE(missing.problem);
    write_file(dir.filePath(QStringLiteral("MASTER.SCP")), "!!Order,1,1\nDL1ABC\nJA1XYZ\nVK2DEF\n");
    const RestoredKnown kept = restore_known_calls({KnownKind::Downloaded, {}}, dir.path());
    ASSERT_NE(kept.list, nullptr);
    EXPECT_EQ(kept.list->size(), 3u);
    EXPECT_TRUE(kept.status.contains(QStringLiteral("downloaded"))) << kept.status.toStdString();
    // None: nothing read, nothing said.
    const RestoredKnown none = restore_known_calls({}, dir.path());
    EXPECT_EQ(none.list, nullptr);
    EXPECT_FALSE(none.problem);
    EXPECT_TRUE(none.status.isEmpty());
}
