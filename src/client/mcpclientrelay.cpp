// SPDX-License-Identifier: GPL-2.0-or-later

#include "mcpclientrelay.h"

#include <algorithm>
#include <iterator>

#include <QCryptographicHash>
#include <QDataStream>
#include <QHostAddress>
#include <QSslSocket>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>

#include "coreaccount.h"
#include "mcprelaylimits.h"
#include "protocol.h"
#include "remotepeer.h"
#include "signalproxy.h"

namespace {
using namespace McpRelayLimits;
constexpr int maxClients = 8;

QByteArray httpError(const QByteArray& status, const QByteArray& message)
{
    return "HTTP/1.1 " + status + "\r\nContent-Type: text/plain\r\nConnection: close\r\nContent-Length: "
           + QByteArray::number(message.size()) + "\r\n\r\n" + message;
}
} // namespace

McpClientRelay::McpClientRelay(SignalProxy* proxy, QObject* parent)
    : QObject(parent)
{
    connect(&_server, &QTcpServer::newConnection, this, &McpClientRelay::acceptConnections);
    proxy->attachSlot(SIGNAL(relayMcpResponse(QByteArray,QByteArray)), this, &McpClientRelay::relayResponse);
}

bool McpClientRelay::listen(quint16 port)
{
    _server.setMaxPendingConnections(maxClients);
    return _server.listen(QHostAddress::LocalHost, port);
}

quint16 McpClientRelay::port() const
{
    return _server.serverPort();
}

bool McpClientRelay::hasEncryptedCore() const
{
    return !_corePath.isEmpty() && _peer && _peer->isOpen() && _peer->isEncrypted();
}

QString McpClientRelay::endpoint() const
{
    return hasEncryptedCore() ? QStringLiteral("http://127.0.0.1:%1%2").arg(port()).arg(QString::fromLatin1(_corePath)) : QString();
}

void McpClientRelay::setPeer(RemotePeer* peer, const CoreAccount& account)
{
    _peer = peer;
    _corePath.clear();
    if (peer && peer->isEncrypted() && peer->hasFeature(Quassel::Feature::McpClientPassthrough)) {
        const auto* tls = qobject_cast<QSslSocket*>(peer->socket());
        const auto cert = tls->peerCertificate();
        if (!cert.isNull()) {
            // Reject a saved endpoint if the account or TLS identity changes.
            QByteArray identity;
            QDataStream stream(&identity, QIODevice::WriteOnly);
            stream.setVersion(QDataStream::Qt_6_0);
            stream << account.uuid() << account.hostName() << account.port() << account.user() << cert.digest(QCryptographicHash::Sha256);
            _corePath = "/cores/" + QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex() + "/mcp";
        }
    }
    for (auto* socket : _connections.keys()) {
        finish(socket, httpError("503 Service Unavailable", "Quassel Core connection changed"));
    }
}

void McpClientRelay::acceptConnections()
{
    while (auto* socket = _server.nextPendingConnection()) {
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            _connections.remove(socket);
            socket->deleteLater();
        });
        if (_connections.size() >= maxClients) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        socket->setReadBufferSize(maxRequestBytes + 1);
        _connections.insert(socket, Connection{});
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readRequest(socket); });
        QTimer::singleShot(timeoutMs, socket, [this, socket] {
            if (_connections.contains(socket)) {
                finish(socket, httpError("408 Request Timeout", "MCP request timed out"));
            }
        });
        if (socket->bytesAvailable() > 0) {
            readRequest(socket);
        }
    }
}

bool McpClientRelay::readHeaders(QTcpSocket* socket, Connection& conn)
{
    const auto headerEnd = conn.request.indexOf("\r\n\r\n");
    if (headerEnd > maxHeaderBytes || (headerEnd < 0 && conn.request.size() > maxHeaderBytes + 3)) {
        finish(socket, httpError("431 Request Header Fields Too Large", "MCP request headers are too large"));
        return false;
    }
    if (headerEnd < 0) {
        return false;
    }

    const auto lines = conn.request.left(headerEnd).split('\n');
    const auto firstLine = lines.front().endsWith('\r') ? lines.front().chopped(1) : lines.front();
    const auto requestLine = firstLine.split(' ');
    if (requestLine.size() != 3 || requestLine[0].isEmpty() || requestLine[1].isEmpty()
        || (requestLine[2] != "HTTP/1.1" && requestLine[2] != "HTTP/1.0")) {
        finish(socket, httpError("400 Bad Request", "Malformed MCP request line"));
        return false;
    }
    QHash<QByteArray, QByteArray> headers;
    for (auto it = std::next(lines.cbegin()); it != lines.cend(); ++it) {
        const auto colon = it->indexOf(':');
        const auto name = it->left(colon).trimmed().toLower();
        if (colon < 1 || name.isEmpty() || headers.contains(name)) {
            finish(socket, httpError(name == "host" || name == "origin" ? "403 Forbidden" : "400 Bad Request",
                                     "Invalid or duplicate MCP request header"));
            return false;
        }
        headers.insert(name, it->mid(colon + 1).trimmed());
    }

    // Literal loopback hostnames prevent a browser from reaching the relay via DNS rebinding.
    const auto host = headers.value("host").toLower();
    const auto suffix = ":" + QByteArray::number(port());
    if ((host != "127.0.0.1" + suffix && host != "localhost" + suffix
         && !(port() == 80 && (host == "127.0.0.1" || host == "localhost")))
        || (headers.contains("origin") && headers.value("origin") != "http://" + host)) {
        finish(socket, httpError("403 Forbidden", "MCP requires a loopback host and origin"));
        return false;
    }
    if (headers.contains("transfer-encoding")) {
        finish(socket, httpError("400 Bad Request", "MCP relay does not accept Transfer-Encoding"));
        return false;
    }
    const auto length = headers.value("content-length", "0");
    bool validLength = false;
    const auto size = length.toLongLong(&validLength);
    const bool digits = std::all_of(length.cbegin(), length.cend(), [](char value) { return value >= '0' && value <= '9'; });
    if (!validLength || !digits) {
        finish(socket, httpError("400 Bad Request", "Invalid MCP request body length"));
        return false;
    }
    if (size > maxBodyBytes) {
        finish(socket, httpError("413 Payload Too Large", "MCP request body exceeds 1 MiB"));
        return false;
    }
    conn.method = requestLine[0];
    conn.path = requestLine[1];
    conn.pathOffset = requestLine[0].size() + 1;
    conn.requestSize = headerEnd + 4 + size;
    return true;
}

void McpClientRelay::readRequest(QTcpSocket* socket)
{
    auto it = _connections.find(socket);
    if (it == _connections.end() || it->responded || !it->id.isEmpty()) {
        return;
    }

    auto& conn = it.value();
    conn.request.append(socket->read(maxRequestBytes + 1 - conn.request.size()));
    if (conn.request.size() > maxRequestBytes) {
        finish(socket, httpError("413 Payload Too Large", "MCP request exceeds size limit"));
        return;
    }
    if (!conn.requestSize && !readHeaders(socket, conn)) {
        return;
    }
    if (conn.request.size() < conn.requestSize) {
        return;
    }
    if (conn.request.size() > conn.requestSize) {
        finish(socket, httpError("400 Bad Request", "Only one MCP request per connection is supported"));
        return;
    }
    if (!hasEncryptedCore()) {
        finish(socket, httpError("503 Service Unavailable", "MCP passthrough requires a compatible encrypted Core connection"));
        return;
    }

    if (conn.path == "/healthz") {
        if (conn.method == "GET" || conn.method == "HEAD") {
            finish(socket, httpError("200 OK", conn.method == "GET" ? "Encrypted Quassel Core connection is available" : ""));
        }
        else {
            finish(socket, httpError("405 Method Not Allowed", "Health checks support GET and HEAD"));
        }
        return;
    }
    if (conn.path != _corePath) {
        finish(socket, httpError("404 Not Found", "MCP endpoint does not match the connected Core"));
        return;
    }

    conn.request.replace(conn.pathOffset, conn.path.size(), "/mcp");
    const auto* tls = qobject_cast<QSslSocket*>(_peer->socket());
    if (!canQueueRequest(tls->bytesToWrite() + tls->encryptedBytesToWrite(), conn.request.size())) {
        finish(socket, httpError("503 Service Unavailable", "Quassel Core connection is backlogged"));
        return;
    }
    conn.id = QUuid::createUuid().toRfc4122();
    _peer->dispatch(Protocol::RpcCall(SIGNAL(relayMcpRequest(QByteArray,QByteArray)), {conn.id, std::move(conn.request)}));
}

void McpClientRelay::relayResponse(const QByteArray& id, const QByteArray& response)
{
    if (id.size() != 16 || !hasEncryptedCore()) {
        return;
    }
    const auto socket = std::find_if(_connections.cbegin(), _connections.cend(), [&id](const Connection& conn) {
        return conn.id == id;
    });
    if (socket != _connections.cend()) {
        if (response.isEmpty()) {
            finish(socket.key(), httpError("503 Service Unavailable", "MCP passthrough is unavailable on the Core"));
        }
        else if (response.size() > maxReplyBytes) {
            finish(socket.key(), httpError("502 Bad Gateway", "MCP Core response exceeds size limit"));
        }
        else {
            finish(socket.key(), response);
        }
    }
}

void McpClientRelay::finish(QTcpSocket* socket, const QByteArray& response)
{
    auto entry = _connections.find(socket);
    if (entry == _connections.end() || entry->responded) {
        return;
    }
    entry->responded = true;
    entry->request.clear();
    entry->id.clear();
    socket->write(response);
    socket->disconnectFromHost();
    // Bound queued replies if a loopback connection stops reading.
    QTimer::singleShot(1000, socket, [socket] { socket->abort(); });
}
