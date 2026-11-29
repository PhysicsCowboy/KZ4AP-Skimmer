#include "spot_server.hpp"

#include "kz4ap/utc_time.hpp"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <optional>
#include <utility>

#ifndef KZ4AP_VERSION
#define KZ4AP_VERSION "0"
#endif

namespace kz4ap::app {

namespace {

// bytes: what Qt reads from the system for a client ahead of the session (QAbstractSocket::setReadBufferSize). Past it the system's
// buffer fills and TCP holds the client back, so a client that sends faster than it reads its answers holds no more than this here.
constexpr qint64 kReadBufferBytes = 4096;
// bytes taken from that buffer at a time; the session answers one line of them at a time (ClusterSession::receive_line).
constexpr qint64 kReadChunkBytes = 1024;

}  // namespace

SpotServer::SpotServer(QObject* parent) : QObject(parent) {}

// Quietly: whoever listens to clients_changed may be going too (the main window's members, as the window is destroyed).
SpotServer::~SpotServer() { close_all(false); }

bool SpotServer::start(const Options& options) {
    stop();
    options_ = options;
    error_.clear();
    if (const std::optional<std::string> problem = spots::call_problem(options.node_call)) {
        error_ = tr("your call: %1 (Settings...)").arg(QString::fromStdString(*problem));
        return false;
    }
    const std::vector<QHostAddress> addresses = addresses_for(options);
    quint16 port = options.port;
    for (std::size_t i = 0; i < addresses.size(); ++i) {
        auto server = std::make_unique<QTcpServer>();
        bool listening = server->listen(addresses[i], port);
        // Any is one socket for IPv4 and IPv6 (Qt 6.8.3: an AF_INET6 socket with IPV6_V6ONLY cleared, bound to ::). Where the system
        // has no IPv6, Qt falls back to IPv4 by itself on Unix (EAFNOSUPPORT when the socket is made, qnativesocketengine_unix.cpp)
        // but not on Windows, where WSAEAFNOSUPPORT comes back as UnsupportedSocketOperationError (qnativesocketengine_win.cpp): IPv4's
        // any address is listened on then. A port taken is AddressInUseError, no reason to retry.
        if (!listening && addresses[i] == QHostAddress(QHostAddress::Any)) {
            const auto err = server->serverError();
            if (err == QAbstractSocket::UnsupportedSocketOperationError || err == QAbstractSocket::SocketAddressNotAvailableError) {
                server = std::make_unique<QTcpServer>();
                listening = server->listen(QHostAddress::AnyIPv4, port);
            }
        }
        if (!listening) {
            if (i == 0) {
                error_ = tr("port %1: %2").arg(options.port).arg(server->errorString());
                servers_.clear();
                return false;
            }
            continue;  // the tests' ::1: no IPv6 loopback here, or its port taken; IPv4's loopback serves
        }
        port = server->serverPort();  // the system's choice for port 0, the same for the second address
        connect(server.get(), &QTcpServer::newConnection, this, &SpotServer::accept_clients);
        servers_.push_back(std::move(server));
    }
    return true;
}

std::vector<QHostAddress> SpotServer::addresses_for(const Options& options) {
    if (options.loopback_only_for_tests) return {QHostAddress(QHostAddress::LocalHost), QHostAddress(QHostAddress::LocalHostIPv6)};
    return {QHostAddress(QHostAddress::Any)};
}

QString SpotServer::listening_on() const {
    if (servers_.empty()) return {};
    const QHostAddress first = servers_.front()->serverAddress();
    if (first.isLoopback()) return tr("this computer only");
    if (first == QHostAddress(QHostAddress::AnyIPv4)) return tr("all network interfaces, IPv4 only (the system has no IPv6)");
    return tr("all network interfaces");
}

void SpotServer::stop() { close_all(true); }

void SpotServer::close_all(bool tell) {
    for (Client& c : clients_) {
        QObject::disconnect(c.socket, nullptr, this, nullptr);
        c.socket->abort();
        c.socket->deleteLater();
    }
    const bool had = !clients_.empty();
    clients_.clear();
    servers_.clear();
    if (had && tell) emit clients_changed();
}

bool SpotServer::listening() const { return !servers_.empty(); }

quint16 SpotServer::port() const { return servers_.empty() ? 0 : servers_.front()->serverPort(); }

std::vector<QHostAddress> SpotServer::listen_addresses() const {
    std::vector<QHostAddress> out;
    for (const std::unique_ptr<QTcpServer>& s : servers_) out.push_back(s->serverAddress());
    return out;
}

int SpotServer::logged_in() const {
    return static_cast<int>(std::count_if(clients_.begin(), clients_.end(), [](const Client& c) { return c.session->logged_in(); }));
}

qint64 SpotServer::largest_queue() const {
    qint64 most = 0;
    for (const Client& c : clients_) most = std::max(most, c.socket->bytesToWrite());
    return most;
}

SpotServer::Client* SpotServer::find(QTcpSocket* socket) {
    for (Client& c : clients_)
        if (c.socket == socket) return &c;
    return nullptr;
}

void SpotServer::accept_clients() {
    for (const std::unique_ptr<QTcpServer>& server : servers_) {
        while (QTcpSocket* socket = server->nextPendingConnection()) {
            if (static_cast<int>(clients_.size()) >= options_.max_clients) {
                ++refused_;
                socket->write("Sorry, too many clients.\r\n");
                socket->disconnectFromHost();
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                continue;
            }
            socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
            socket->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
            socket->setReadBufferSize(kReadBufferBytes);
            socket->setParent(this);  // its own, not the listener's: stop() closes the listeners first
            Client client{socket, std::make_unique<spots::ClusterSession>(options_.node_call, KZ4AP_VERSION), {}};
            const std::string greeting = client.session->greeting();
            clients_.push_back(std::move(client));
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { serve(socket); });
            connect(socket, &QTcpSocket::bytesWritten, this, [this, socket] { serve(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] { drop(socket); });
            // A connection that has not logged in within login_timeout_ms is closed (the timer is the socket's, and goes with it).
            auto* timer = new QTimer(socket);
            timer->setSingleShot(true);
            connect(timer, &QTimer::timeout, this, [this, socket] {
                Client* c = find(socket);
                if (!c || c->session->logged_in()) return;
                ++timed_out_;
                socket->write("Timed out waiting for your call.\r\n");
                socket->flush();
                socket->disconnectFromHost();  // disconnected() then drops it
            });
            timer->start(options_.login_timeout_ms);
            send(clients_.back(), greeting);
            emit clients_changed();
        }
    }
}

void SpotServer::serve(QTcpSocket* socket) {
    const std::vector<spots::Spot> recent(recent_.begin(), recent_.end());
    while (Client* client = find(socket)) {
        if (client->session->closing()) return;
        // A line is taken only while the client's queue is under half its bound: one line's answer is at most about 8 kB
        // (ClusterSession::receive_line), so answers never take the queue to the bound; the rest waits in the buffers until the client
        // reads (bytesWritten brings us back).
        if (socket->bytesToWrite() >= static_cast<qint64>(options_.max_queued_bytes / 2)) return;
        if (client->input.empty()) {
            const QByteArray bytes = socket->read(kReadChunkBytes);
            if (bytes.isEmpty()) return;
            client->input.assign(bytes.constData(), static_cast<std::size_t>(bytes.size()));
        }
        const bool was_in = client->session->logged_in();
        std::size_t consumed = 0;
        const std::string answer = client->session->receive_line(client->input, recent, system_unix_ms(), consumed);
        client->input.erase(0, consumed);
        const bool closing = client->session->closing();
        const bool now_in = client->session->logged_in();
        if (!answer.empty()) send(*client, answer);
        if (!find(socket)) return;  // send dropped it
        if (closing) {
            socket->disconnectFromHost();  // after what is queued; disconnected() then drops it
            return;
        }
        if (now_in != was_in) emit clients_changed();
    }
}

void SpotServer::send(Client& client, const std::string& bytes) {
    QTcpSocket* socket = client.socket;
    if (socket->bytesToWrite() + static_cast<qint64>(bytes.size()) > static_cast<qint64>(options_.max_queued_bytes)) {
        // Too far behind, or gone without a word: disconnected rather than buffered without bound (design section 7).
        ++dropped_slow_;
        QTcpSocket* gone = socket;
        drop(gone);
        gone->abort();
        return;
    }
    socket->write(bytes.data(), static_cast<qint64>(bytes.size()));
    // To the system's socket buffer now, as much as it takes without waiting: the queue holds only what the client has not taken.
    socket->flush();
}

void SpotServer::drop(QTcpSocket* socket) {
    const auto it = std::find_if(clients_.begin(), clients_.end(), [socket](const Client& c) { return c.socket == socket; });
    if (it == clients_.end()) return;
    QObject::disconnect(socket, nullptr, this, nullptr);
    socket->deleteLater();
    clients_.erase(it);
    emit clients_changed();
}

void SpotServer::publish(const std::vector<spots::Spot>& spots) {
    for (const spots::Spot& spot : spots) {
        ++published_;
        recent_.push_back(spot);
        if (recent_.size() > kRecentSpots) recent_.pop_front();
        // A client dropped while sending leaves the vector: walk it by a copy of its sockets.
        std::vector<QTcpSocket*> sockets;
        sockets.reserve(clients_.size());
        for (const Client& c : clients_) sockets.push_back(c.socket);
        for (QTcpSocket* socket : sockets) {
            Client* client = find(socket);
            if (!client) continue;
            const std::string line = client->session->spot_line(spot);
            if (!line.empty()) send(*client, line);
        }
    }
}

}  // namespace kz4ap::app
