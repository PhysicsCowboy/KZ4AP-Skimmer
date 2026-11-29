#include "spot_server.hpp"

#include "kz4ap/utc_time.hpp"

#include <QAbstractSocket>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>

#include <algorithm>
#include <utility>

#ifndef KZ4AP_VERSION
#define KZ4AP_VERSION "0"
#endif

namespace kz4ap::app {

SpotServer::SpotServer(QObject* parent) : QObject(parent) {}

SpotServer::~SpotServer() { stop(); }

bool SpotServer::start(const Options& options) {
    stop();
    options_ = options;
    error_.clear();
    // This computer only: IPv4's and IPv6's loopback on one port (a client's "localhost" may be either); IPv6 is skipped where the
    // system has none. All interfaces: one listener on both.
    const std::vector<QHostAddress> addresses =
        options.all_interfaces ? std::vector<QHostAddress>{QHostAddress(QHostAddress::Any)}
                               : std::vector<QHostAddress>{QHostAddress(QHostAddress::LocalHost), QHostAddress(QHostAddress::LocalHostIPv6)};
    quint16 port = options.port;
    for (std::size_t i = 0; i < addresses.size(); ++i) {
        auto server = std::make_unique<QTcpServer>();
        if (!server->listen(addresses[i], port)) {
            if (i == 0) {
                error_ = tr("port %1: %2").arg(options.port).arg(server->errorString());
                servers_.clear();
                return false;
            }
            continue;  // no IPv6 loopback: IPv4's alone
        }
        port = server->serverPort();  // the system's choice for port 0, the same for the second address
        connect(server.get(), &QTcpServer::newConnection, this, &SpotServer::accept_clients);
        servers_.push_back(std::move(server));
    }
    return true;
}

void SpotServer::stop() {
    for (Client& c : clients_) {
        QObject::disconnect(c.socket, nullptr, this, nullptr);
        c.socket->abort();
        c.socket->deleteLater();
    }
    const bool had = !clients_.empty();
    clients_.clear();
    servers_.clear();
    if (had) emit clients_changed();
}

bool SpotServer::listening() const { return !servers_.empty(); }

quint16 SpotServer::port() const { return servers_.empty() ? 0 : servers_.front()->serverPort(); }

int SpotServer::logged_in() const {
    return static_cast<int>(std::count_if(clients_.begin(), clients_.end(), [](const Client& c) { return c.session->logged_in(); }));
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
            socket->setParent(this);  // its own, not the listener's: stop() closes the listeners first
            Client client{socket, std::make_unique<spots::ClusterSession>(options_.node_call, KZ4AP_VERSION)};
            const std::string greeting = client.session->greeting();
            clients_.push_back(std::move(client));
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read_client(socket); });
            connect(socket, &QTcpSocket::disconnected, this, [this, socket] { drop(socket); });
            send(clients_.back(), greeting);
            emit clients_changed();
        }
    }
}

void SpotServer::read_client(QTcpSocket* socket) {
    Client* client = find(socket);
    if (!client) return;
    const bool was_in = client->session->logged_in();
    const QByteArray bytes = socket->readAll();
    const std::vector<spots::Spot> recent(recent_.begin(), recent_.end());
    const std::string answer = client->session->receive(std::string_view(bytes.constData(), static_cast<std::size_t>(bytes.size())), recent,
                                                        system_unix_ms());
    if (!answer.empty()) send(*client, answer);
    client = find(socket);  // send may have dropped it
    if (!client) return;
    if (client->session->closing()) {
        socket->disconnectFromHost();  // after what is queued; disconnected() then drops it
        return;
    }
    if (client->session->logged_in() != was_in) emit clients_changed();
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
