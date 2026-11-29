// The DX-cluster telnet spot server (design section 3, feature D): logging and contest programs connect to it and receive the call
// list's spots as DX lines. A TCP server on the GUI's thread (Qt Network): each client's protocol is kz4ap/cluster_session.hpp, its
// sending queue the socket's own buffer, bounded (max_queued_bytes): a client that falls that far behind is disconnected, a client's
// input is answered a line at a time only while its queue has room, and no client ever waits for another or holds up the engine,
// which runs on its own thread. It listens on every network interface, IPv4 and IPv6 (owner, 2026-11-29: "it is the job of the
// firewall to block external access, not this program"). docs/user-guide.md, "Spot server".
#pragma once

#include "kz4ap/cluster_session.hpp"
#include "kz4ap/spots.hpp"

#include <QHostAddress>
#include <QObject>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

class QTcpServer;
class QTcpSocket;

namespace kz4ap::app {

class SpotServer : public QObject {
    Q_OBJECT

public:
    struct Options {
        quint16 port = 7300;  // 0: any free port (tests)
        // Tests only: 127.0.0.1 and ::1 instead of every interface. No control, setting or command-line option sets it. It exists
        // because a test that listened on every interface would make Windows' firewall ask the user about the test program.
        bool loopback_only_for_tests = false;
        std::string node_call;  // the skimmer's call (spots::normalized_call); start() refuses one spots::call_problem refuses
        // bytes: a client whose unsent lines would pass this is disconnected (heuristic: about 3 400 lines of 77 bytes, far more than
        // a busy band's spots in the few seconds a live client may lag, beyond what the system's own socket buffers have taken).
        std::size_t max_queued_bytes = 256 * 1024;
        int max_clients = 32;  // more are refused (heuristic: far more than one station's logging programs)
        // ms: a connection that has not logged in by then is closed (the coordinator's ruling, a heuristic). Logged-in clients have no
        // idle limit: logging programs sit silent for hours.
        int login_timeout_ms = 60000;
    };
    // Spots kept for sh/dx (ClusterSession::kMaxShowSpots).
    static constexpr std::size_t kRecentSpots = spots::ClusterSession::kMaxShowSpots;

    explicit SpotServer(QObject* parent = nullptr);
    // Closes everything without clients_changed.
    ~SpotServer() override;

    // Listens with these options, closing any clients and listening before; false, with the reason in error(), if the call is refused
    // or the port cannot be had (then nothing listens).
    bool start(const Options& options);
    // Closes every client and stops listening.
    void stop();
    bool listening() const;
    // The port listened on (the one the system chose for port 0); 0 when not listening.
    quint16 port() const;
    std::vector<QHostAddress> listen_addresses() const;
    // What start() listens on with these options: QHostAddress::Any, one listener for IPv4 and IPv6 at once (IPv4's any address
    // instead where the system has no IPv6), or, for tests, 127.0.0.1 and then ::1 (where it has IPv6).
    static std::vector<QHostAddress> addresses_for(const Options& options);
    // Where it listens now, for the status line; empty when not listening.
    QString listening_on() const;
    const Options& options() const { return options_; }
    QString error() const { return error_; }

    // To every client logged in, and kept for sh/dx.
    void publish(const std::vector<spots::Spot>& spots);

    int clients() const { return static_cast<int>(clients_.size()); }
    int logged_in() const;
    std::uint64_t spots_published() const { return published_; }
    // Clients disconnected for falling behind (max_queued_bytes), refused for too many (max_clients), closed for not logging in.
    std::uint64_t dropped_slow() const { return dropped_slow_; }
    std::uint64_t refused() const { return refused_; }
    std::uint64_t timed_out() const { return timed_out_; }
    // bytes: the most any client has queued now (tests).
    qint64 largest_queue() const;

signals:
    // A client came or went, or logged in.
    void clients_changed();

private:
    struct Client {
        QTcpSocket* socket = nullptr;
        std::unique_ptr<spots::ClusterSession> session;
        std::string input;  // read from the socket, not yet taken by the session: at most a chunk
    };
    void accept_clients();
    // The client's input, a line at a time, while its queue is under half its bound.
    void serve(QTcpSocket* socket);
    void drop(QTcpSocket* socket);
    // Sends, or disconnects the client when its queue would pass max_queued_bytes.
    void send(Client& client, const std::string& bytes);
    Client* find(QTcpSocket* socket);
    void close_all(bool tell);

    Options options_;
    std::vector<std::unique_ptr<QTcpServer>> servers_;  // one per address: any, or (tests) IPv4's and IPv6's loopback
    std::vector<Client> clients_;
    std::deque<spots::Spot> recent_;
    QString error_;
    std::uint64_t published_ = 0;
    std::uint64_t dropped_slow_ = 0;
    std::uint64_t refused_ = 0;
    std::uint64_t timed_out_ = 0;
};

}  // namespace kz4ap::app
