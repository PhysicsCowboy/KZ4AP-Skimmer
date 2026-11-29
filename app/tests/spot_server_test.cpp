// The spot server (spot_server.hpp) on an ephemeral port of 127.0.0.1, its clients in this process: the login, spots, sh/dx and bye;
// several clients with a slow one dropped; and the whole chain, a recording replayed through the engine, the call stage and the spot
// source to a client logged in. Every server here listens on the loopback only (Options::loopback_only_for_tests), except one test on
// Linux of the default, every interface: on Windows that would make the firewall ask the user.
// The engine's headers ahead of Qt's: Qt's macro emit breaks classical_decoder.hpp (call_list_model.hpp).
#include "kz4ap/callsign.hpp"
#include "kz4ap/decoder_name.hpp"
#include "kz4ap/file_iq_source.hpp"
#include "kz4ap/stream_runner.hpp"
#include "test_signals.hpp"

#include "spot_server.hpp"

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace kz4ap;
using namespace kz4ap::app;

namespace {

constexpr std::int64_t kNoon = 1795869240000;  // 2026-11-28 12:34:00 UTC, ms since 1970

spots::Spot spot(std::string call, double freq_hz) {
    spots::Spot s;
    s.call = std::move(call);
    s.freq_hz = freq_hz;
    s.snr_db = 12;
    s.wpm = 25;
    s.tag = spots::Tag::Cq;
    s.time_unix_ms = kNoon;
    return s;
}

// Runs the event loop until done() or timeout_ms of wall clock; whether done() came.
bool wait_for(const std::function<bool()>& done, int timeout_ms = 10000) {
    QElapsedTimer clock;
    clock.start();
    while (!done()) {
        if (clock.elapsed() > timeout_ms) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return true;
}

std::size_t count_of(const std::string& text, const std::string& what) {
    std::size_t n = 0;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

// A client: its socket and everything it has received. With read_buffer, Qt reads at most that much from the system and the test
// never takes it: a client that has stopped reading.
struct Client {
    explicit Client(quint16 port, qint64 read_buffer = 0) : stalled(read_buffer > 0) {
        socket.setReadBufferSize(read_buffer);
        QObject::connect(&socket, &QTcpSocket::readyRead, [this] {
            if (!stalled) received += socket.readAll().toStdString();
        });
        QObject::connect(&socket, &QTcpSocket::disconnected, [this] { gone = true; });
        socket.connectToHost(QHostAddress::LocalHost, port);
    }
    bool has(const std::string& text) const { return received.find(text) != std::string::npos; }
    bool login(const std::string& call) {
        if (!stalled && !wait_for([&] { return has("Please enter your call: "); })) return false;
        socket.write((call + "\r\n").c_str());
        return stalled || wait_for([&] { return has(call + " de N0CALL-# "); });
    }
    QTcpSocket socket;
    std::string received;
    bool stalled = false;
    bool gone = false;
};

SpotServer::Options options(std::size_t max_queued = 64 * 1024) {
    SpotServer::Options o;
    o.port = 0;  // any free one
    o.loopback_only_for_tests = true;  // never every interface here: Windows' firewall would ask the user
    o.node_call = "N0CALL";
    o.max_queued_bytes = max_queued;
    return o;
}

}  // namespace

TEST(SpotServer, LogsAClientInAndSendsItSpots) {
    SpotServer server;
    ASSERT_TRUE(server.start(options())) << server.error().toStdString();
    ASSERT_TRUE(server.listening());
    ASSERT_NE(server.port(), 0);
    Client client(server.port());
    ASSERT_TRUE(wait_for([&] { return server.clients() == 1; }));
    EXPECT_EQ(server.logged_in(), 0);
    server.publish({spot("K1ABC", 7025000.0)});  // before the login: not sent, but kept for sh/dx
    ASSERT_TRUE(client.login("W1XYZ"));
    EXPECT_EQ(server.logged_in(), 1);
    EXPECT_FALSE(client.has("DX de"));
    server.publish({spot("DL1XY", 14025000.0)});
    const std::string line = "DX de N0CALL-#:  14025.0  DL1XY          12 dB  25 WPM  CQ            1234Z\r\n";
    ASSERT_TRUE(wait_for([&] { return client.has(line); })) << client.received;
    EXPECT_EQ(server.spots_published(), 2u);
    // sh/dx: both, the older first.
    client.received.clear();
    client.socket.write("sh/dx\r\n");
    ASSERT_TRUE(wait_for([&] { return client.has("W1XYZ de N0CALL-# "); }));
    const std::size_t k1 = client.received.find("K1ABC"), dl1 = client.received.find("DL1XY");
    EXPECT_NE(k1, std::string::npos);
    EXPECT_LT(k1, dl1);
    // bye: the server says so and closes.
    client.socket.write("bye\r\n");
    ASSERT_TRUE(wait_for([&] { return client.gone; }));
    EXPECT_TRUE(client.has("73 de N0CALL-#"));
    EXPECT_TRUE(wait_for([&] { return server.clients() == 0; }));
}

// The owner (2026-11-29): "Leave the telnet server open to any incoming computer, it is the job of the firewall to block external
// access, not this program." By default the server listens on QHostAddress::Any, one listener for IPv4 and IPv6; only the tests' seam
// listens on the loopback. Checked here by the addresses the server would take, never by listening on them (on Windows that would make
// the firewall ask the user); on Linux the test below listens on them too.
TEST(SpotServer, ListensOnEveryInterfaceByDefault) {
    const SpotServer::Options defaults;
    EXPECT_EQ(defaults.port, 7300);
    EXPECT_FALSE(defaults.loopback_only_for_tests);
    const std::vector<QHostAddress> any = SpotServer::addresses_for(defaults);
    ASSERT_EQ(any.size(), 1u);
    EXPECT_EQ(any.front(), QHostAddress(QHostAddress::Any));
    EXPECT_EQ(any.front().protocol(), QAbstractSocket::AnyIPProtocol);
    const std::vector<QHostAddress> tests = SpotServer::addresses_for(options());
    ASSERT_EQ(tests.size(), 2u);
    EXPECT_EQ(tests[0], QHostAddress(QHostAddress::LocalHost));
    EXPECT_EQ(tests[1], QHostAddress(QHostAddress::LocalHostIPv6));
}

#ifndef _WIN32
// Linux only (no firewall dialog there): the default options listen on Any, dual-stack (or IPv4's any address where the system has no
// IPv6), and a client reaches them by IPv4's loopback, and by IPv6's where the system has it.
TEST(SpotServer, ListensOnIpv4AndIpv6AtOnceOnLinux) {
    SpotServer server;
    SpotServer::Options o;
    o.port = 0;
    o.node_call = "N0CALL";
    ASSERT_TRUE(server.start(o)) << server.error().toStdString();
    ASSERT_EQ(server.listen_addresses().size(), 1u);
    const QHostAddress at = server.listen_addresses().front();
    EXPECT_TRUE(at == QHostAddress(QHostAddress::Any) || at == QHostAddress(QHostAddress::AnyIPv4)) << at.toString().toStdString();
    EXPECT_TRUE(server.listening_on().startsWith(QStringLiteral("all network interfaces"))) << server.listening_on().toStdString();
    Client v4(server.port());
    ASSERT_TRUE(v4.login("W1XYZ"));
    if (at == QHostAddress(QHostAddress::Any)) {
        QTcpSocket v6;
        v6.connectToHost(QHostAddress::LocalHostIPv6, server.port());
        if (v6.waitForConnected(2000)) EXPECT_TRUE(wait_for([&] { return server.clients() == 2; }));
    }
}
#endif

TEST(SpotServer, TheTestsSeamListensOnIpv4AndIpv6LoopbackOnly) {
    SpotServer server;
    ASSERT_TRUE(server.start(options()));
    ASSERT_FALSE(server.listen_addresses().empty());
    for (const QHostAddress& a : server.listen_addresses()) EXPECT_TRUE(a.isLoopback()) << a.toString().toStdString();
    EXPECT_EQ(server.listening_on(), QStringLiteral("this computer only"));
    QTcpSocket v6;
    v6.connectToHost(QHostAddress::LocalHostIPv6, server.port());
    // Where the system has IPv6 the server takes it too (a program's "localhost" may be ::1); either way IPv4 works.
    if (v6.waitForConnected(2000)) EXPECT_TRUE(wait_for([&] { return server.clients() == 1; }));
    // A second server cannot take the same port, and says why.
    SpotServer other;
    SpotServer::Options same = options();
    same.port = server.port();
    EXPECT_FALSE(other.start(same));
    EXPECT_FALSE(other.listening());
    EXPECT_FALSE(other.error().isEmpty());
    server.stop();
    EXPECT_FALSE(server.listening());
    EXPECT_EQ(server.port(), 0);
}

TEST(SpotServer, ServesSeveralClientsAndDropsOneThatStopsReading) {
    SpotServer server;
    ASSERT_TRUE(server.start(options(16 * 1024)));
    Client a(server.port()), b(server.port()), slow(server.port(), 1);
    ASSERT_TRUE(a.login("W1XYZ"));
    ASSERT_TRUE(b.login("W2XYZ"));
    ASSERT_TRUE(slow.login("W3XYZ"));
    ASSERT_TRUE(wait_for([&] { return server.logged_in() == 3; }));
    // Batches of 50 spots, the event loop between them, until the client that reads nothing has been dropped: the system's buffers
    // take the first of its spots, then its queue reaches the bound. At most 40 MB.
    int batches = 0;
    const bool dropped = wait_for([&] {
        if (server.dropped_slow() > 0 || batches >= 10000) return true;
        std::vector<spots::Spot> batch;
        for (int i = 0; i < 50; ++i) batch.push_back(spot("K1ABC", 7000000.0 + 100.0 * i));
        server.publish(batch);
        ++batches;
        return false;
    }, 60000);
    ASSERT_TRUE(dropped);
    EXPECT_EQ(server.dropped_slow(), 1u);
    EXPECT_EQ(server.clients(), 2);
    // Reading again, it finds the connection closed behind what it was sent.
    slow.stalled = false;
    slow.socket.setReadBufferSize(0);
    EXPECT_TRUE(wait_for([&] {
        slow.received += slow.socket.readAll().toStdString();
        return slow.gone;
    }));
    // The two that read have every spot.
    const std::size_t sent = server.spots_published();
    ASSERT_TRUE(wait_for([&] { return count_of(a.received, "DX de") == sent && count_of(b.received, "DX de") == sent; }, 30000))
        << count_of(a.received, "DX de") << " " << count_of(b.received, "DX de") << " of " << sent;
}

TEST(SpotServer, RefusesClientsPastItsLimit) {
    SpotServer server;
    SpotServer::Options o = options();
    o.max_clients = 2;
    ASSERT_TRUE(server.start(o));
    Client a(server.port()), b(server.port());
    ASSERT_TRUE(wait_for([&] { return server.clients() == 2; }));
    Client c(server.port());
    ASSERT_TRUE(wait_for([&] { return c.gone; }));
    EXPECT_TRUE(c.has("too many clients"));
    EXPECT_EQ(server.refused(), 1u);
    EXPECT_EQ(server.clients(), 2);
}

// The main window's destruction (the review of telnet-1): its server, a child, goes after the window's members, so it must not tell
// anyone then. Fails if the destructor emits clients_changed with a client connected.
TEST(SpotServer, DestroyedWithAClientConnectedTellsNoOne) {
    auto server = std::make_unique<SpotServer>();
    ASSERT_TRUE(server->start(options()));
    Client client(server->port());
    ASSERT_TRUE(client.login("W1XYZ"));
    int told = 0;
    QObject::connect(server.get(), &SpotServer::clients_changed, [&] { ++told; });
    server.reset();
    EXPECT_EQ(told, 0);
    EXPECT_TRUE(wait_for([&] { return client.gone; }));
}

// The main window turns the server on with whatever call is set: an empty or a refused one leaves nothing listening, whatever listened
// before (the review of telnet-1: clearing the call left the server listening with the box unticked).
TEST(SpotServer, RefusesAMissingOrBadCallAndThenListensOnNothing) {
    SpotServer server;
    ASSERT_TRUE(server.start(options()));
    const quint16 port = server.port();
    Client client(port);
    ASSERT_TRUE(client.login("W1XYZ"));
    for (const char* call : {"", "ABCDEFGHIJK12", "N0CALL-#"}) {
        SpotServer::Options o = options();
        o.node_call = call;
        EXPECT_FALSE(server.start(o)) << call;
        EXPECT_FALSE(server.listening()) << call;
        EXPECT_TRUE(server.error().contains(QStringLiteral("your call"))) << server.error().toStdString();
    }
    EXPECT_EQ(server.clients(), 0);
    EXPECT_TRUE(wait_for([&] { return client.gone; }));
    QTcpSocket again;
    again.connectToHost(QHostAddress::LocalHost, port);
    EXPECT_FALSE(again.waitForConnected(1000));
}

// A client that sends many commands and reads nothing (the review of telnet-1: 64 KiB of sh/dx 100 once built about 50 MB of answers
// in one read): its input is answered a line at a time while its queue is under half the bound, so the queue never passes the bound,
// the client is not dropped, and once it reads it has every answer.
TEST(SpotServer, AnswersABurstOfCommandsWithoutLettingItsQueueGrow) {
    SpotServer server;
    const std::size_t bound = 64 * 1024;
    ASSERT_TRUE(server.start(options(bound)));
    std::vector<spots::Spot> recent;
    for (int i = 0; i < 100; ++i) recent.push_back(spot("K1ABC", 7000000.0 + 100.0 * i));
    server.publish(recent);
    Client client(server.port(), 1);  // reads nothing for now
    ASSERT_TRUE(client.login("W1XYZ"));
    ASSERT_TRUE(wait_for([&] { return server.logged_in() == 1; }));
    constexpr int kCommands = 2000;  // 22 kB of commands, about 15.6 MB of answers
    std::string burst;
    for (int i = 0; i < kCommands; ++i) burst += "sh/dx 100\r\n";
    client.socket.write(burst.c_str(), static_cast<qint64>(burst.size()));
    qint64 most = 0;
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < 2000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        most = std::max(most, server.largest_queue());
    }
    EXPECT_LE(most, static_cast<qint64>(bound));
    EXPECT_EQ(server.dropped_slow(), 0u);
    ASSERT_EQ(server.clients(), 1);
    // Reading now: every answer comes, each ending in the prompt.
    client.stalled = false;
    client.socket.setReadBufferSize(0);
    ASSERT_TRUE(wait_for([&] {
        client.received += client.socket.readAll().toStdString();
        most = std::max(most, server.largest_queue());
        return count_of(client.received, "W1XYZ de N0CALL-# ") >= static_cast<std::size_t>(kCommands) + 1;
    }, 60000)) << count_of(client.received, "W1XYZ de N0CALL-# ");
    EXPECT_LE(most, static_cast<qint64>(bound));
    EXPECT_EQ(server.dropped_slow(), 0u);
    EXPECT_EQ(count_of(client.received, "DX de N0CALL-#"), 100u * kCommands);
}

// No login within login_timeout_ms (60 s by default, the coordinator's ruling; 200 ms here): closed with a line. A client logged in
// stays, however long it is silent.
TEST(SpotServer, ClosesAConnectionThatDoesNotLogIn) {
    SpotServer server;
    SpotServer::Options o = options();
    EXPECT_EQ(o.login_timeout_ms, 60000);
    o.login_timeout_ms = 200;
    ASSERT_TRUE(server.start(o));
    Client silent(server.port()), logged(server.port());
    ASSERT_TRUE(logged.login("W1XYZ"));
    ASSERT_TRUE(wait_for([&] { return silent.gone; }, 5000));
    EXPECT_TRUE(silent.has("Timed out waiting for your call."));
    EXPECT_EQ(server.timed_out(), 1u);
    QElapsedTimer clock;
    clock.start();
    wait_for([&] { return clock.elapsed() > 600; });
    EXPECT_FALSE(logged.gone);
    EXPECT_EQ(server.clients(), 1);
}

namespace {

// A stereo 16-bit WAV of I/Q, I left: the form FileIqSource reads.
void write_iq_wav(const std::filesystem::path& path, const std::vector<Sample>& x, int rate) {
    std::ofstream f(path, std::ios::binary);
    const auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    const auto u16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const auto bytes = static_cast<std::uint32_t>(x.size() * 4);
    f.write("RIFF", 4);
    u32(36 + bytes);
    f.write("WAVEfmt ", 8);
    u32(16);
    u16(1);  // PCM
    u16(2);
    u32(static_cast<std::uint32_t>(rate));
    u32(static_cast<std::uint32_t>(rate) * 4);
    u16(4);
    u16(16);
    f.write("data", 4);
    u32(bytes);
    for (const Sample& s : x) {
        for (const float v : {s.real(), s.imag()}) {
            const auto q = static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 32767.0f / 32768.0f) * 32768.0f));
            f.write(reinterpret_cast<const char*>(&q), 2);
        }
    }
}

}  // namespace

// The whole chain as the app runs it (MainWindow::on_tick): a recording replayed, the engine's events to the call stage and the spot
// source, the spots due to the server, and a client logged in that receives the call's DX line.
TEST(SpotServer, AClientReceivesTheSpotsOfARecordingsReplay) {
    constexpr int kRate = 48000;
    constexpr double kSigma = 0.02;    // FS, complex white noise
    constexpr double kS500Db = 25.0;   // dB SNR in 500 Hz, key-down
    constexpr double kOffsetHz = 1000.0;
    constexpr double kCenterHz = 7030000.0;
    const double a = kSigma * std::sqrt(std::pow(10.0, kS500Db / 10.0) * 500.0 / kRate);
    const std::string message = "CQ CQ DE K1ABC K1ABC K";
    std::vector<std::pair<double, double>> keying;
    for (const double start_s : {0.5, 14.0, 27.5}) {
        const auto k = test::keying(message, 25, start_s);
        keying.insert(keying.end(), k.begin(), k.end());
    }
    const double duration_s = keying.back().second + 3.0;
    std::vector<Sample> x = test::keyed_signal_of(keying, kRate, duration_s, kOffsetHz, a);
    test::add_portable_noise(x, kSigma / std::sqrt(2.0), 3);
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::filesystem::path path = std::filesystem::path(dir.path().toStdWString()) / "replay.wav";
    write_iq_wav(path, x, kRate);

    SpotServer server;
    ASSERT_TRUE(server.start(options()));
    Client client(server.port());
    ASSERT_TRUE(client.login("W1XYZ"));

    auto source = std::make_unique<FileIqSource>(path, 0.0, kCenterHz);
    source->set_speed(kAsFastAsPossible);
    std::mutex mutex;
    std::vector<std::variant<TrackEvent, DecodedTextEvent>> pending;
    StreamRunner runner(std::move(source), engine_config_for_decoder(kDefaultDecoderName), [&](const Event& e) {
        std::lock_guard lock(mutex);
        if (const auto* t = std::get_if<TrackEvent>(&e)) pending.emplace_back(*t);
        if (const auto* d = std::get_if<DecodedTextEvent>(&e)) pending.emplace_back(*d);
    });
    callsign::CallSearch calls;
    spots::SpotSource spots_source;
    bool finished = false;
    const auto step = [&] {
        const StreamStatus status = runner.status();  // first: Finished means every event is in what follows
        std::vector<std::variant<TrackEvent, DecodedTextEvent>> batch;
        {
            std::lock_guard lock(mutex);
            batch.swap(pending);
        }
        for (const auto& e : batch) {
            std::visit([&](const auto& event) { calls.apply(event); }, e);
            std::visit([&](const auto& event) { spots_source.apply(event); }, e);
        }
        calls.advance(status.stream_s);
        finished = status.state == StreamStatus::State::Finished || status.state == StreamStatus::State::Failed;
        if (finished) calls.finish();
        server.publish(spots_source.update(calls.calls(), status.stream_s, kCenterHz, kNoon + std::llround(1000.0 * status.stream_s)));
        return finished;
    };
    ASSERT_TRUE(wait_for(step, 120000));
    ASSERT_EQ(runner.status().state, StreamStatus::State::Finished) << runner.status().error;
    ASSERT_TRUE(wait_for([&] { return client.has("K1ABC"); })) << "calls: " << calls.calls().size() << "\n" << client.received;
    // Its line: 7031.0 kHz, CQ, about 25 WPM, about the key-down 25 dB (SpotConfig::key_down_offset_db's estimate). Spotted once, or twice
    // if first spotted before it was read calling CQ (a rising tag respots at once).
    const std::size_t spotted = count_of(client.received, "K1ABC");
    EXPECT_GE(spotted, 1u);
    EXPECT_LE(spotted, 2u) << client.received;
    const std::size_t at = client.received.rfind("DX de N0CALL-#:   7031.0  K1ABC  ");
    ASSERT_NE(at, std::string::npos) << client.received;
    const std::string line = client.received.substr(at, client.received.find("\r\n", at) - at);
    ASSERT_EQ(line.size(), 75u) << line;
    EXPECT_EQ(line.substr(56, 2), "CQ") << line;
    const int snr = std::stoi(line.substr(39, 4));
    const int wpm = std::stoi(line.substr(46, 4));
    EXPECT_NEAR(snr, 25, 2) << line;
    EXPECT_NEAR(wpm, 25, 2) << line;
}
