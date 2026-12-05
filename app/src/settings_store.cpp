#include "settings_store.hpp"

#include "known_call_download.hpp"
#include "known_call_downloader.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

#include <cmath>
#include <exception>
#include <limits>
#include <utility>

namespace kz4ap::app {

namespace {

// The file's layout; a later version that changes a key's meaning moves this on and reads the old one as it can.
constexpr int kSettingsVersion = 1;

double read_double(const QSettings& s, const QString& key, double fallback) {
    bool ok = false;
    const double v = s.value(key).toDouble(&ok);
    return ok && std::isfinite(v) ? v : fallback;
}

int read_int(const QSettings& s, const QString& key, int fallback) {
    bool ok = false;
    const int v = s.value(key).toInt(&ok);
    return ok ? v : fallback;
}

bool read_bool(const QSettings& s, const QString& key, bool fallback) {
    const QString v = s.value(key).toString();
    if (v == QStringLiteral("true")) return true;
    if (v == QStringLiteral("false")) return false;
    return fallback;
}

}  // namespace

QString user_settings_path() {
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + QStringLiteral("/settings.ini");
}

SettingsStore::SettingsStore(QString path) : path_(std::move(path)) {}

UserChoices SettingsStore::read_choices() const {
    UserChoices c;
    if (!enabled()) return c;
    const QSettings s(path_, QSettings::IniFormat);
    c.decoder_only = s.value(QStringLiteral("calls/mode")).toString() == QStringLiteral("decoder");
    c.signed_only = s.value(QStringLiteral("calls/list")).toString() == QStringLiteral("signed");
    c.strictness = read_double(s, QStringLiteral("calls/strictness"), c.strictness);
    const QString known = s.value(QStringLiteral("calls/known")).toString();
    if (known == QStringLiteral("file")) {
        c.known = {KnownKind::File, s.value(QStringLiteral("calls/known_file")).toString().toStdString()};
    } else if (known == QStringLiteral("downloaded")) {
        c.known = {KnownKind::Downloaded, {}};
    }
    const QString speed = s.value(QStringLiteral("transport/speed")).toString();
    c.speed = speed == QStringLiteral("max") ? std::numeric_limits<double>::infinity() : read_double(s, QStringLiteral("transport/speed"), c.speed);
    c.radio_serial = s.value(QStringLiteral("radio/serial")).toString().trimmed().toStdString();
    c.center_khz = read_double(s, QStringLiteral("radio/center_khz"), c.center_khz);
    c.sample_rate_hz = read_int(s, QStringLiteral("radio/rate_hz"), c.sample_rate_hz);
    c.if_gain_reduction_db = read_int(s, QStringLiteral("radio/if_gain_reduction_db"), c.if_gain_reduction_db);
    c.lna_state = read_int(s, QStringLiteral("radio/lna_state"), c.lna_state);
    c.auto_floor = read_bool(s, QStringLiteral("waterfall/auto_floor"), c.auto_floor);
    c.floor_dbfs = read_double(s, QStringLiteral("waterfall/floor_dbfs"), c.floor_dbfs);
    c.range_db = read_double(s, QStringLiteral("waterfall/range_db"), c.range_db);
    c.recording_folder = s.value(QStringLiteral("files/recording_folder")).toString().toStdString();
    c.listen_on = read_bool(s, QStringLiteral("listen/on"), c.listen_on);
    c.listen_pitch_hz = read_double(s, QStringLiteral("listen/pitch_hz"), c.listen_pitch_hz);
    c.listen_width_hz = read_double(s, QStringLiteral("listen/width_hz"), c.listen_width_hz);
    c.listen_volume_db = read_double(s, QStringLiteral("listen/volume_db"), c.listen_volume_db);
    // The plain decoder's Listen (2026-11-30; a file from before has none of these keys and reads the defaults).
    c.plain_listen_on = read_bool(s, QStringLiteral("plain_listen/on"), c.plain_listen_on);
    c.plain_listen_followed = s.value(QStringLiteral("plain_listen/source")).toString() == QStringLiteral("followed");
    c.plain_listen_volume_db = read_double(s, QStringLiteral("plain_listen/receiver_volume_db"), c.plain_listen_volume_db);
    c.spots_on = read_bool(s, QStringLiteral("spots/on"), c.spots_on);
    c.spot_port = read_int(s, QStringLiteral("spots/port"), c.spot_port);
    // spots/all_interfaces, written before 2026-11-29, is not read: the server listens on every interface (spot_server.hpp).
    c.spot_call = s.value(QStringLiteral("spots/call")).toString().toStdString();
    c.spot_cq_only = read_bool(s, QStringLiteral("spots/cq_only"), c.spot_cq_only);
    c.rx_device = s.value(QStringLiteral("receiver_audio/device")).toString().toStdString();
    c.rx_channel = read_int(s, QStringLiteral("receiver_audio/channel"), c.rx_channel);
    // receiver_audio/passband_lo_hz and passband_hi_hz, written before 2026-11-29, are not read: the engine learns the receiver's
    // filter from the audio (app_settings.hpp).
    c.rx_pitch_hz = read_double(s, QStringLiteral("receiver_audio/pitch_hz"), c.rx_pitch_hz);
    c.rx_lower_sideband = s.value(QStringLiteral("receiver_audio/sideband")).toString() == QStringLiteral("lsb");
    c.rx_dial_khz = read_double(s, QStringLiteral("receiver_audio/dial_khz"), c.rx_dial_khz);
    return sanitized(std::move(c));
}

void SettingsStore::write_choices(const UserChoices& c) const {
    if (!enabled()) return;
    QSettings s(path_, QSettings::IniFormat);
    s.setValue(QStringLiteral("version"), kSettingsVersion);
    s.setValue(QStringLiteral("calls/mode"), c.decoder_only ? QStringLiteral("decoder") : QStringLiteral("skimmer"));
    s.setValue(QStringLiteral("calls/list"), c.signed_only ? QStringLiteral("signed") : QStringLiteral("all"));
    // Strictness is written only once it differs from the program's default, as the listening width is: a user who never set it
    // follows the default as it changes (the owner's choice, strictness-1), and a strictness the user chose stays. So when the default
    // went from 2 to 3 points (2026-12-05), a store that never held the key reads 3; a 2 in a store was chosen and stays.
    if (c.strictness != UserChoices{}.strictness) {
        s.setValue(QStringLiteral("calls/strictness"), QString::number(c.strictness, 'f', 1));
    } else {
        s.remove(QStringLiteral("calls/strictness"));
    }
    switch (c.known.kind) {
        case KnownKind::None: s.setValue(QStringLiteral("calls/known"), QStringLiteral("none")); break;
        case KnownKind::File: s.setValue(QStringLiteral("calls/known"), QStringLiteral("file")); break;
        case KnownKind::Downloaded: s.setValue(QStringLiteral("calls/known"), QStringLiteral("downloaded")); break;
    }
    if (c.known.kind == KnownKind::File) {
        s.setValue(QStringLiteral("calls/known_file"), QString::fromStdString(c.known.path));
    } else {
        s.remove(QStringLiteral("calls/known_file"));
    }
    s.setValue(QStringLiteral("transport/speed"), std::isinf(c.speed) ? QStringLiteral("max") : QString::number(c.speed));
    s.setValue(QStringLiteral("radio/serial"), QString::fromStdString(c.radio_serial));
    s.setValue(QStringLiteral("radio/center_khz"), QString::number(c.center_khz, 'f', 3));
    s.setValue(QStringLiteral("radio/rate_hz"), c.sample_rate_hz);
    s.setValue(QStringLiteral("radio/if_gain_reduction_db"), c.if_gain_reduction_db);
    s.setValue(QStringLiteral("radio/lna_state"), c.lna_state);
    s.setValue(QStringLiteral("waterfall/auto_floor"), c.auto_floor ? QStringLiteral("true") : QStringLiteral("false"));
    s.setValue(QStringLiteral("waterfall/floor_dbfs"), QString::number(c.floor_dbfs, 'f', 1));
    s.setValue(QStringLiteral("waterfall/range_db"), QString::number(c.range_db, 'f', 1));
    s.setValue(QStringLiteral("files/recording_folder"), QString::fromStdString(c.recording_folder));
    s.setValue(QStringLiteral("listen/on"), c.listen_on ? QStringLiteral("true") : QStringLiteral("false"));
    s.setValue(QStringLiteral("listen/pitch_hz"), QString::number(c.listen_pitch_hz, 'f', 0));
    // The width is written only once it differs from the program's default: a user who never set it follows the default, as it
    // changes (500 Hz to 200 Hz on 2026-11-28), and a width the user chose stays.
    if (c.listen_width_hz != UserChoices{}.listen_width_hz) {
        s.setValue(QStringLiteral("listen/width_hz"), QString::number(c.listen_width_hz, 'f', 0));
    } else {
        s.remove(QStringLiteral("listen/width_hz"));
    }
    s.setValue(QStringLiteral("listen/volume_db"), QString::number(c.listen_volume_db, 'f', 0));
    s.setValue(QStringLiteral("plain_listen/on"), c.plain_listen_on ? QStringLiteral("true") : QStringLiteral("false"));
    s.setValue(QStringLiteral("plain_listen/source"), c.plain_listen_followed ? QStringLiteral("followed") : QStringLiteral("receiver"));
    s.setValue(QStringLiteral("plain_listen/receiver_volume_db"), QString::number(c.plain_listen_volume_db, 'f', 0));
    s.setValue(QStringLiteral("spots/on"), c.spots_on ? QStringLiteral("true") : QStringLiteral("false"));
    s.setValue(QStringLiteral("spots/port"), c.spot_port);
    s.remove(QStringLiteral("spots/all_interfaces"));  // an older version's key, no longer a choice
    s.setValue(QStringLiteral("spots/call"), QString::fromStdString(c.spot_call));
    s.setValue(QStringLiteral("spots/cq_only"), c.spot_cq_only ? QStringLiteral("true") : QStringLiteral("false"));
    s.setValue(QStringLiteral("receiver_audio/device"), QString::fromStdString(c.rx_device));
    s.setValue(QStringLiteral("receiver_audio/channel"), c.rx_channel);
    s.remove(QStringLiteral("receiver_audio/passband_lo_hz"));  // an older version's keys, no longer a choice
    s.remove(QStringLiteral("receiver_audio/passband_hi_hz"));
    s.setValue(QStringLiteral("receiver_audio/pitch_hz"), QString::number(c.rx_pitch_hz, 'f', 0));
    s.setValue(QStringLiteral("receiver_audio/sideband"), c.rx_lower_sideband ? QStringLiteral("lsb") : QStringLiteral("usb"));
    s.setValue(QStringLiteral("receiver_audio/dial_khz"), QString::number(c.rx_dial_khz, 'f', 3));
}

QByteArray SettingsStore::read_layout(const QString& name) const {
    if (!enabled()) return {};
    const QSettings s(path_, QSettings::IniFormat);
    return s.value(QStringLiteral("window/") + name).toByteArray();
}

void SettingsStore::write_layout(const QString& name, const QByteArray& state) const {
    if (!enabled()) return;
    QSettings s(path_, QSettings::IniFormat);
    s.setValue(QStringLiteral("window/") + name, state);
}

RestoredKnown restore_known_calls(const KnownChoice& choice, const QString& kept_folder) {
    RestoredKnown out;
    if (choice.kind == KnownKind::None) return out;
    const bool downloaded = choice.kind == KnownKind::Downloaded;
    const QString path = downloaded ? kept_folder + QLatin1Char('/') + QString::fromUtf8(kScpFileName.data(), static_cast<qsizetype>(kScpFileName.size()))
                                    : QString::fromStdString(choice.path);
    const QString shown = QDir::toNativeSeparators(path);
    if (!QFileInfo(path).isFile()) {
        out.status = downloaded ? QCoreApplication::translate("settings", "the downloaded MASTER.SCP kept in %1 is gone: no list").arg(QDir::toNativeSeparators(kept_folder))
                                : QCoreApplication::translate("settings", "the saved list %1 no longer exists: no list").arg(shown);
        out.problem = true;
        return out;
    }
    try {
        out.list = read_known_calls(path);
        out.path = path;
        out.status = downloaded ? QCoreApplication::translate("settings", "%1 calls from the downloaded %2 (kept, not fetched again)")
                                      .arg(out.list->size())
                                      .arg(QFileInfo(path).fileName())
                                : QCoreApplication::translate("settings", "%1 calls from %2").arg(out.list->size()).arg(QFileInfo(path).fileName());
    } catch (const std::exception& e) {
        out.list.reset();
        out.status = QCoreApplication::translate("settings", "the saved list was refused (%1): no list").arg(QString::fromUtf8(e.what()));
        out.problem = true;
    }
    return out;
}

}  // namespace kz4ap::app
