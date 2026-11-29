/***************************************************************************
 *   Copyright (C) 2005-2026 by the Quassel Project                        *
 *   devel@quassel-irc.org                                                 *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) version 3.                                           *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.         *
 ***************************************************************************/

#include "mcpserver.h"

#include <cstdio>

#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSslServer>
#include <QUuid>

#include "core.h"
#include "mcpdispatcher.h"
#include "quassel.h"

class McpServer::StdioReaderThread : public QThread
{
    Q_OBJECT

public:
    explicit StdioReaderThread(QObject* parent = nullptr)
        : QThread(parent)
    {}

    void stop()
    {
        requestInterruption();
        wait();
    }

signals:
    void lineReceived(const QByteArray& line);

protected:
    void run() override
    {
        char buf[65536];
        while (!isInterruptionRequested() && fgets(buf, sizeof(buf), stdin)) {
            emit lineReceived(QByteArray(buf));
        }
    }
};

McpServer::McpServer(QObject* parent)
    : QObject(parent)
{}

McpServer::~McpServer()
{
    stopListening();
    stopStdio();
}

bool McpServer::isListening() const
{
    for (const auto& s : _servers) {
        if (s && s->isListening()) {
            return true;
        }
    }
    return false;
}

bool McpServer::loadTlsConfiguration(const QString& certPath, const QString& keyPath)
{
    if (certPath.isEmpty() || !QFile::exists(certPath)) {
        return false;
    }

    QFile certFile(certPath);
    if (!certFile.open(QIODevice::ReadOnly)) {
        qWarning() << "McpServer: Unable to open TLS certificate file" << certPath;
        return false;
    }
    _cert = QSslCertificate(&certFile, QSsl::Pem);
    certFile.close();

    if (_cert.isNull()) {
        qWarning() << "McpServer: Failed to parse TLS certificate from" << certPath;
        return false;
    }

    QString actualKeyPath = keyPath;
    if (actualKeyPath.isEmpty() || !QFile::exists(actualKeyPath)) {
        actualKeyPath = certPath; // Private key may be embedded in cert file
    }

    QFile keyFile(actualKeyPath);
    if (!keyFile.open(QIODevice::ReadOnly)) {
        qWarning() << "McpServer: Unable to open TLS private key file" << actualKeyPath;
        return false;
    }
    _key = QSslKey(&keyFile, QSsl::Rsa, QSsl::Pem);
    if (_key.isNull()) {
        keyFile.seek(0);
        _key = QSslKey(&keyFile, QSsl::Ec, QSsl::Pem);
    }
    keyFile.close();

    if (_key.isNull()) {
        qWarning() << "McpServer: Failed to parse TLS private key from" << actualKeyPath;
        return false;
    }

    return true;
}

std::pair<QString, QString> McpServer::resolveTlsPaths()
{
    QString certPath = Quassel::optionValue("mcp-tls-cert");
    if (certPath.isEmpty() || !QFile::exists(certPath)) {
        certPath = Quassel::optionValue("tls-cert");
    }
    if (certPath.isEmpty() || !QFile::exists(certPath)) {
        certPath = Quassel::optionValue("ssl-cert");
    }
    if (certPath.isEmpty() || !QFile::exists(certPath)) {
        certPath = Quassel::configDirPath() + "quasselCert.pem";
    }

    QString keyPath = Quassel::optionValue("mcp-tls-key");
    if (keyPath.isEmpty() || !QFile::exists(keyPath)) {
        keyPath = Quassel::optionValue("tls-key");
    }
    if (keyPath.isEmpty() || !QFile::exists(keyPath)) {
        keyPath = Quassel::optionValue("ssl-key");
    }

    return {certPath, keyPath};
}

bool McpServer::startListening()
{
    stopListening();

    const QString portStr = Quassel::optionValue("mcp-port");
    _port = portStr.isEmpty() ? 4243 : portStr.toUShort();

    // Check TLS configuration
    const auto [certPath, keyPath] = resolveTlsPaths();
    _useTls = loadTlsConfiguration(certPath, keyPath);

    // Parse listen addresses
    QString listenStr = Quassel::optionValue("mcp-listen");
    if (listenStr.isEmpty()) {
        listenStr = QStringLiteral("::1,127.0.0.1");
    }
    const QStringList listenTerms = listenStr.split(',', Qt::SkipEmptyParts);

    bool success = false;
    for (const QString& term : listenTerms) {
        const QString cleanTerm = term.trimmed();
        QHostAddress addr;
        if (!addr.setAddress(cleanTerm)) {
            qCritical() << "McpServer: Invalid listen address" << cleanTerm;
            continue;
        }

        // Mandatory TLS enforcement off loopback:
        if (!addr.isLoopback() && !_useTls) {
            qCritical() << "McpServer: Security restriction: Non-loopback listen address" << cleanTerm
                        << "requires valid TLS certificate and key! Refusing to start MCP server without TLS.";
            return false;
        }

        if (_useTls) {
            auto sslServer = std::make_unique<QSslServer>(this);
            QSslConfiguration sslConfig = sslServer->sslConfiguration();
            sslConfig.setLocalCertificate(_cert);
            sslConfig.setPrivateKey(_key);
            sslServer->setSslConfiguration(sslConfig);

            if (sslServer->listen(addr, _port)) {
                qInfo() << "McpServer: Listening with TLS on" << addr.toString() << "port" << _port;
                connect(sslServer.get(), &QTcpServer::newConnection, this, &McpServer::onNewConnection);
                _servers.push_back(std::move(sslServer));
                success = true;
            }
            else {
                qWarning() << "McpServer: Could not open TLS interface" << addr.toString() << "port" << _port << ":" << sslServer->errorString();
            }
        }
        else {
            auto tcpServer = std::make_unique<QTcpServer>(this);
            if (tcpServer->listen(addr, _port)) {
                qInfo() << "McpServer: Listening (loopback plaintext) on" << addr.toString() << "port" << _port;
                connect(tcpServer.get(), &QTcpServer::newConnection, this, &McpServer::onNewConnection);
                _servers.push_back(std::move(tcpServer));
                success = true;
            }
            else {
                qWarning() << "McpServer: Could not open interface" << addr.toString() << "port" << _port << ":" << tcpServer->errorString();
            }
        }
    }

    if (!success) {
        qCritical() << "McpServer: Failed to bind to any configured listen interfaces.";
    }

    return success;
}

void McpServer::stopListening(const QString& msg)
{
    if (!_servers.empty()) {
        for (auto& s : _servers) {
            if (s && s->isListening()) {
                s->close();
            }
        }
        _servers.clear();
        if (msg.isEmpty()) {
            qInfo() << "McpServer: Stopped listening for incoming connections.";
        }
        else {
            qInfo() << qPrintable(msg);
        }
    }

    // Clean up active client sockets
    for (auto it = _clients.begin(); it != _clients.end(); ++it) {
        if (it.key()) {
            it.key()->disconnectFromHost();
        }
    }
    _clients.clear();
}

void McpServer::onNewConnection()
{
    auto* server = qobject_cast<QTcpServer*>(sender());
    if (!server) {
        return;
    }

    while (server->hasPendingConnections()) {
        QTcpSocket* socket = server->nextPendingConnection();
        if (!socket) {
            continue;
        }

        // Verify non-loopback connections are not plaintext
        if (!_useTls && !socket->peerAddress().isLoopback()) {
            qWarning() << "McpServer: Rejecting non-loopback connection from" << socket->peerAddress().toString() << "on plaintext listener.";
            sendHttpResponse(socket, 403, "Forbidden", "application/json",
                             "{\"error\":\"Forbidden: Plaintext MCP access is restricted to loopback addresses.\"}");
            continue;
        }

        ClientConnection conn;
        conn.socket = socket;
        _clients.insert(socket, conn);

        connect(socket, &QIODevice::readyRead, this, &McpServer::onReadyRead);
        connect(socket, &QAbstractSocket::disconnected, this, &McpServer::onSocketDisconnected);
    }
}

void McpServer::onSocketDisconnected()
{
    auto* socket = qobject_cast<QTcpSocket*>(sender());
    if (socket) {
        _clients.remove(socket);
        socket->deleteLater();
    }
}

void McpServer::onReadyRead()
{
    auto* socket = qobject_cast<QTcpSocket*>(sender());
    if (!socket || !_clients.contains(socket)) {
        return;
    }

    ClientConnection& conn = _clients[socket];
    conn.readBuffer.append(socket->readAll());

    // Enforce 1 MiB payload limit
    if (conn.readBuffer.size() > 1048576) {
        sendHttpResponse(socket, 413, "Payload Too Large", "application/json",
                         "{\"error\":\"Payload Too Large: Maximum allowed body size is 1 MiB.\"}");
        return;
    }

    // Parse HTTP headers if not already done
    if (!conn.headersParsed) {
        const int headerEnd = conn.readBuffer.indexOf("\r\n\r\n");
        if (headerEnd == -1) {
            // Check for \n\n fallback
            const int lfEnd = conn.readBuffer.indexOf("\n\n");
            if (lfEnd == -1) {
                if (conn.readBuffer.size() > 16384) {
                    sendHttpResponse(socket, 431, "Request Header Fields Too Large", "text/plain", "Headers Too Large");
                }
                return; // Wait for full headers
            }
        }

        const int endPos = (conn.readBuffer.indexOf("\r\n\r\n") != -1) ? conn.readBuffer.indexOf("\r\n\r\n") : conn.readBuffer.indexOf("\n\n");
        const int delimLen = (conn.readBuffer.indexOf("\r\n\r\n") != -1) ? 4 : 2;

        const QByteArray headerBytes = conn.readBuffer.left(endPos);
        conn.readBuffer.remove(0, endPos + delimLen);

        const QList<QByteArray> lines = headerBytes.split('\n');
        if (lines.isEmpty()) {
            sendHttpResponse(socket, 400, "Bad Request", "text/plain", "Malformed request line");
            return;
        }

        // Parse Request-Line: METHOD PATH VERSION
        const QByteArray reqLine = lines.first().trimmed();
        const QList<QByteArray> parts = reqLine.split(' ');
        if (parts.size() < 2) {
            sendHttpResponse(socket, 400, "Bad Request", "text/plain", "Malformed HTTP request line");
            return;
        }

        conn.method = QString::fromUtf8(parts[0]).toUpper();
        conn.path = QString::fromUtf8(parts[1]);
        conn.version = (parts.size() >= 3) ? QString::fromUtf8(parts[2]) : QStringLiteral("HTTP/1.1");

        // Parse Headers
        for (int i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines[i].trimmed();
            if (line.isEmpty()) continue;
            const int colon = line.indexOf(':');
            if (colon > 0) {
                const QString name = QString::fromUtf8(line.left(colon).trimmed().toLower());
                const QString val = QString::fromUtf8(line.mid(colon + 1).trimmed());
                conn.headers.insert(name, val);
            }
        }

        conn.contentLength = conn.headers.value("content-length").toInt();
        conn.headersParsed = true;
    }

    // Check if full body is received
    if (conn.headersParsed) {
        if (conn.readBuffer.size() >= conn.contentLength) {
            processHttpRequest(conn);
        }
    }
}

void McpServer::handleHealthzRequest(ClientConnection& conn)
{
    QTcpSocket* socket = conn.socket;
    if (conn.method != "GET" && conn.method != "HEAD") {
        sendHttpResponse(socket, 405, "Method Not Allowed", "text/plain", "Method Not Allowed");
        return;
    }

    if (Core::instanceOrNull() && Core::instanceOrNull()->isConfigured()) {
        sendHttpResponse(socket, 200, "OK", "application/json", "{\"status\":\"ok\",\"version\":\"quassel-mcp/1.0\"}");
    }
    else {
        sendHttpResponse(socket, 503, "Service Unavailable", "application/json", "{\"status\":\"error\",\"message\":\"Core not configured\"}");
    }
}

void McpServer::handleMcpEndpoint(ClientConnection& conn, const QByteArray& body)
{
    QTcpSocket* socket = conn.socket;
    const QString authHeader = conn.headers.value("authorization");
    if (!authHeader.startsWith(QLatin1String("Bearer "), Qt::CaseInsensitive)) {
        QMap<QByteArray, QByteArray> extra;
        extra["WWW-Authenticate"] = "Bearer realm=\"Quassel MCP\"";
        sendHttpResponse(socket, 401, "Unauthorized", "application/json",
                         "{\"error\":\"Unauthorized: Missing or invalid Authorization Bearer header\"}", extra);
        return;
    }

    const QString rawToken = authHeader.mid(7).trimmed();
    if (!Core::instanceOrNull() || !Core::instanceOrNull()->mcpTokenIndex()) {
        sendHttpResponse(socket, 500, "Internal Server Error", "application/json", "{\"error\":\"Core token index unavailable\"}");
        return;
    }

    auto authOpt = Core::instanceOrNull()->mcpTokenIndex()->authenticate(rawToken);
    if (!authOpt.has_value()) {
        QMap<QByteArray, QByteArray> extra;
        extra["WWW-Authenticate"] = "Bearer error=\"invalid_token\"";
        sendHttpResponse(socket, 401, "Unauthorized", "application/json",
                         "{\"error\":\"Unauthorized: Bearer token rejected or expired\"}", extra);
        return;
    }

    const McpAuthContext auth = authOpt.value();

    if (conn.method == "POST") {
        QJsonParseError parseErr;
        const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
        if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
            const QJsonObject errObj = McpDispatcher::makeError(QJsonValue::Null, McpDispatcher::ErrParseError, "Parse error: Invalid JSON-RPC payload.");
            const QByteArray resBytes = QJsonDocument(errObj).toJson(QJsonDocument::Compact);
            sendHttpResponse(socket, 200, "OK", "application/json", resBytes);
            return;
        }

        bool isNotification = false;
        const QJsonObject resObj = McpDispatcher::instance()->handleRequest(auth, doc.object(), &isNotification);

        if (isNotification) {
            sendHttpResponse(socket, 202, "Accepted", "", "");
            return;
        }

        const QByteArray resBytes = QJsonDocument(resObj).toJson(QJsonDocument::Compact);
        QString sessionId = conn.headers.value("mcp-session-id");
        if (sessionId.isEmpty() && doc.object().value("method").toString() == "initialize") {
            sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }

        QMap<QByteArray, QByteArray> extra;
        if (!sessionId.isEmpty()) {
            extra["Mcp-Session-Id"] = sessionId.toUtf8();
        }

        sendHttpResponse(socket, 200, "OK", "application/json", resBytes, extra);
        return;
    }

    if (conn.method == "GET") {
        const QString acceptHeader = conn.headers.value("accept");
        if (acceptHeader.contains(QLatin1String("text/event-stream"), Qt::CaseInsensitive)) {
            // Server-Sent Events (SSE) mode
            const QByteArray sseHead = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\n\r\n";
            socket->write(sseHead);
            return; // Keep connection open
        }
        QMap<QByteArray, QByteArray> extra;
        extra["Allow"] = "POST, GET, DELETE";
        sendHttpResponse(socket, 405, "Method Not Allowed", "text/plain", "Method Not Allowed", extra);
        return;
    }

    if (conn.method == "DELETE") {
        sendHttpResponse(socket, 204, "No Content", "", "");
        return;
    }

    QMap<QByteArray, QByteArray> extra;
    extra["Allow"] = "POST, GET, DELETE";
    sendHttpResponse(socket, 405, "Method Not Allowed", "text/plain", "Method Not Allowed", extra);
}

void McpServer::processHttpRequest(ClientConnection& conn)
{
    const QByteArray body = conn.readBuffer.left(conn.contentLength);

    if (conn.path == "/healthz") {
        handleHealthzRequest(conn);
        return;
    }

    if (conn.path == "/mcp") {
        handleMcpEndpoint(conn, body);
        return;
    }

    sendHttpResponse(conn.socket, 404, "Not Found", "text/plain", "Not Found");
}

void McpServer::sendHttpResponse(QTcpSocket* socket, int statusCode, const QString& statusText,
                                 const QByteArray& contentType, const QByteArray& body,
                                 const QMap<QByteArray, QByteArray>& extraHeaders)
{
    if (!socket || socket->state() != QAbstractSocket::ConnectedState) {
        return;
    }

    QByteArray resp;
    resp += QStringLiteral("HTTP/1.1 %1 %2\r\n").arg(statusCode).arg(statusText).toUtf8();
    if (!contentType.isEmpty()) {
        resp += "Content-Type: " + contentType + "\r\n";
    }
    resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    resp += "Connection: close\r\n";
    for (auto it = extraHeaders.constBegin(); it != extraHeaders.constEnd(); ++it) {
        resp += it.key() + ": " + it.value() + "\r\n";
    }
    resp += "\r\n";
    if (!body.isEmpty()) {
        resp += body;
    }

    socket->write(resp);
    socket->disconnectFromHost();
}

// Stdio Transport
bool McpServer::startStdio()
{
    stopStdio();

    QString token;
    const QString tokenFile = Quassel::optionValue("mcp-token-file");
    if (!tokenFile.isEmpty() && QFile::exists(tokenFile)) {
        QFile f(tokenFile);
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            token = QString::fromUtf8(f.readAll()).trimmed();
            f.close();
        }
    }

    if (token.isEmpty()) {
        token = QString::fromUtf8(qgetenv("QUASSEL_MCP_TOKEN")).trimmed();
    }

    if (token.isEmpty()) {
        fprintf(stderr, "McpServer stdio: Bearer token must be supplied via QUASSEL_MCP_TOKEN or --mcp-token-file.\n");
        return false;
    }

    if (!Core::instanceOrNull() || !Core::instanceOrNull()->mcpTokenIndex()) {
        fprintf(stderr, "McpServer stdio: Core token index unavailable.\n");
        return false;
    }

    auto authOpt = Core::instanceOrNull()->mcpTokenIndex()->authenticate(token);
    if (!authOpt.has_value()) {
        fprintf(stderr, "McpServer stdio: Provided bearer token failed authentication.\n");
        return false;
    }

    _stdioAuth = authOpt.value();
    _stdioThread = new StdioReaderThread(this);
    connect(_stdioThread, &StdioReaderThread::lineReceived, this, &McpServer::onStdioLineReceived);
    _stdioThread->start();

    qInfo() << "McpServer: Started stdio JSON-RPC transport for user" << _stdioAuth->username;
    return true;
}

void McpServer::stopStdio()
{
    if (_stdioThread) {
        _stdioThread->stop();
        delete _stdioThread;
        _stdioThread = nullptr;
    }
    _stdioAuth.reset();
}

void McpServer::onStdioLineReceived(const QByteArray& line)
{
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty() || !_stdioAuth.has_value()) {
        return;
    }

    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        const QJsonObject errObj = McpDispatcher::makeError(QJsonValue::Null, McpDispatcher::ErrParseError, "Parse error: Invalid JSON-RPC payload.");
        const QByteArray resBytes = QJsonDocument(errObj).toJson(QJsonDocument::Compact) + "\n";
        fwrite(resBytes.constData(), 1, resBytes.size(), stdout);
        fflush(stdout);
        return;
    }

    bool isNotification = false;
    const QJsonObject resObj = McpDispatcher::instance()->handleRequest(_stdioAuth.value(), doc.object(), &isNotification);

    if (!isNotification) {
        const QByteArray resBytes = QJsonDocument(resObj).toJson(QJsonDocument::Compact) + "\n";
        fwrite(resBytes.constData(), 1, resBytes.size(), stdout);
        fflush(stdout);
    }
}

#include "mcpserver.moc"
