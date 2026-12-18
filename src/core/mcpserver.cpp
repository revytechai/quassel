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

#include <algorithm>
#include <cstdio>
#include <cstring>

#ifndef Q_OS_WIN
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#endif

#include <QFile>
#include <QHostAddress>
#include <QPromise>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QPointer>
#include <QRandomGenerator>
#include <QSocketNotifier>
#include <QSslServer>
#include <QUrl>
#include <QWaitCondition>

#include "core.h"
#include "mcpdispatcher.h"
#include "quassel.h"

namespace {

#ifndef Q_OS_WIN
int dupWithCloexec(int fd)
{
    int newFd = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (newFd < 0 && errno == EINVAL) {
        newFd = ::dup(fd);
        if (newFd >= 0) {
            ::fcntl(newFd, F_SETFD, FD_CLOEXEC);
        }
    }
    return newFd;
}

constexpr qsizetype kMaxQueuedStdioOutput{4 * McpServer::kMaxBodyBytes};
constexpr qsizetype kStdioWriteChunk{64 * 1024};

// Return zero when the notifier should wait for another writable event.
ssize_t writeStdioResponse(int fd, const QByteArray& pendingOutput)
{
    sigset_t blocked, previous, pending;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    if (pthread_sigmask(SIG_BLOCK, &blocked, &previous) != 0) {
        return -1;
    }
    if (sigpending(&pending) != 0) {
        pthread_sigmask(SIG_SETMASK, &previous, nullptr);
        return -1;
    }
    const bool alreadyPending = sigismember(&pending, SIGPIPE) == 1;

    const auto bytes = static_cast<size_t>(std::min(pendingOutput.size(), kStdioWriteChunk));
    const ssize_t written = ::write(fd, pendingOutput.constData(), bytes);
    const int error = errno;
    // Consume only the SIGPIPE newly raised by this response.
    if (written < 0 && error == EPIPE && !alreadyPending && sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE) == 1) {
        int signal;
        sigwait(&blocked, &signal);
    }

    pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    if (written < 0 && (error == EINTR || error == EAGAIN || error == EWOULDBLOCK)) {
        return 0;
    }
    return written == 0 ? -1 : written;
}
#endif

int findHeaderEnd(const QByteArray& buf, int* delimLen)
{
    const int crlfEnd = buf.indexOf("\r\n\r\n");
    if (crlfEnd != -1) {
        if (delimLen) {
            *delimLen = 4;
        }
        return crlfEnd;
    }
    const int lfEnd = buf.indexOf("\n\n");
    if (lfEnd != -1 && delimLen) {
        *delimLen = 2;
    }
    return lfEnd;
}

} // namespace

class McpServer::StdioReaderThread : public QThread
{
    Q_OBJECT

public:
    explicit StdioReaderThread(int inFd, QObject* parent = nullptr)
        : QThread(parent)
    {
#ifndef Q_OS_WIN
        _inFd = dupWithCloexec(inFd);
        if (_inFd < 0 || ::pipe(_wakePipe) != 0) {
            return;
        }
        for (const int fd : _wakePipe) {
            const int flags = ::fcntl(fd, F_GETFL, 0);
            if (flags < 0 || ::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
                return;
            }
        }
#else
        Q_UNUSED(inFd);
#endif
        _ready = true;
    }

    ~StdioReaderThread() override
    {
#ifndef Q_OS_WIN
        if (_inFd >= 0) {
            ::close(_inFd);
            _inFd = -1;
        }
        for (int i = 0; i < 2; ++i) {
            if (_wakePipe[i] >= 0) {
                ::close(_wakePipe[i]);
                _wakePipe[i] = -1;
            }
        }
#endif
    }

    bool isReady() const { return _ready; }

    bool stop()
    {
        requestInterruption();
        {
            QMutexLocker lock(&_framesMutex);
            _frameConsumed.wakeAll();
        }
#ifndef Q_OS_WIN
        if (_wakePipe[1] >= 0) {
            const char b = 1;
            ssize_t result;
            do {
                result = ::write(_wakePipe[1], &b, 1);
            } while (result < 0 && errno == EINTR);
        }
#endif
        return wait(3000);
    }

    void acknowledgeFrame()
    {
        QMutexLocker lock(&_framesMutex);
        --_queuedFrames;
        _frameConsumed.wakeOne();
    }

signals:
    void lineReceived(const QByteArray& line);
    void lineTooLarge();

protected:
    void run() override
    {
#ifndef Q_OS_WIN
        if (_inFd < 0 || _wakePipe[0] < 0) {
            return;
        }

        while (!isInterruptionRequested()) {
            struct pollfd fds[2];
            fds[0] = {_inFd, POLLIN, 0};
            fds[1] = {_wakePipe[0], POLLIN, 0};

            const int rc = ::poll(fds, 2, -1);
            if (rc < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (isInterruptionRequested() || (fds[1].revents & POLLIN)) {
                break;
            }
            if (fds[0].revents & POLLIN) {
                if (!handleReadable()) {
                    break;
                }
            }
            else if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                flushPendingBuffer();
                break;
            }
        }
#else
        char buf[65536];
        while (!isInterruptionRequested() && std::fgets(buf, sizeof(buf), stdin)) {
            if (!reserveFrame()) {
                break;
            }
            emit lineReceived(QByteArray(buf));
        }
#endif
    }

private:
    bool reserveFrame()
    {
        QMutexLocker lock(&_framesMutex);
        constexpr int maxQueuedFrames{8};
        while (_queuedFrames >= maxQueuedFrames && !isInterruptionRequested()) {
            _frameConsumed.wait(&_framesMutex);
        }
        if (isInterruptionRequested()) {
            return false;
        }
        ++_queuedFrames;
        return true;
    }

    QMutex _framesMutex;
    QWaitCondition _frameConsumed;
    int _queuedFrames{0};

#ifndef Q_OS_WIN
    bool handleReadable()
    {
        char chunk[8192];
        const ssize_t n = ::read(_inFd, chunk, sizeof(chunk));
        if (n == 0) {
            flushPendingBuffer();
            return false;
        }
        if (n < 0) {
            return (errno == EINTR || errno == EAGAIN);
        }
        processChunk(chunk, static_cast<int>(n));
        return true;
    }

    void flushPendingBuffer()
    {
        if (!_buffer.isEmpty() && !_oversized && reserveFrame()) {
            if (_buffer.endsWith('\r')) {
                _buffer.chop(1);
            }
            emit lineReceived(_buffer);
            _buffer.clear();
        }
    }

    void processChunk(const char* chunk, int total)
    {
        int pos = 0;
        while (pos < total) {
            const void* nlPtr = std::memchr(chunk + pos, '\n', static_cast<size_t>(total - pos));
            if (_oversized) {
                if (!nlPtr) {
                    return;
                }
                pos = static_cast<int>(static_cast<const char*>(nlPtr) - chunk) + 1;
                _oversized = false;
                if (!reserveFrame()) {
                    return;
                }
                emit lineTooLarge();
                continue;
            }

            const int segEnd = nlPtr ? static_cast<int>(static_cast<const char*>(nlPtr) - chunk) : total;
            const int segLen = segEnd - pos;
            if (_buffer.size() + segLen > McpServer::kMaxBodyBytes) {
                _buffer.clear();
                _oversized = !nlPtr;
                if (nlPtr) {
                    if (!reserveFrame()) {
                        return;
                    }
                    emit lineTooLarge();
                    pos = segEnd + 1;
                    continue;
                }
                return;
            }

            _buffer.append(chunk + pos, segLen);
            if (!nlPtr) {
                return;
            }
            if (_buffer.endsWith('\r')) {
                _buffer.chop(1);
            }
            if (!reserveFrame()) {
                return;
            }
            emit lineReceived(_buffer);
            _buffer.clear();
            pos = segEnd + 1;
        }
    }

    int _inFd{-1};
    int _wakePipe[2]{-1, -1};
#endif
    QByteArray _buffer;
    bool _oversized{false};
    bool _ready{false};
};

McpServer::McpServer(QObject* parent)
    : QObject(parent)
{
    _monotonicTimer.start();
    connect(&_sweepTimer, &QTimer::timeout, this, &McpServer::onSweepTimer);
}

McpServer::~McpServer()
{
    stopListening();
    stopStdio();
}

void McpServer::setRequestTimeoutMs(int timeoutMs)
{
    _requestTimeoutMs = timeoutMs;
    if (_sweepTimer.isActive()) {
        _sweepTimer.setInterval(std::clamp(_requestTimeoutMs / 4, 50, 1000));
    }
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

QStringList McpServer::endpointUrls() const
{
    QStringList urls;
    for (const auto& server : _servers) {
        if (!server->isListening())
            continue;
        const auto address = server->serverAddress();
        QUrl url;
        url.setScheme(_useTls ? QStringLiteral("https") : QStringLiteral("http"));
        url.setPort(server->serverPort());
        url.setPath(QStringLiteral("/mcp"));
        if (address == QHostAddress::Any) {
            url.setHost(QHostAddress(QHostAddress::AnyIPv6).toString());
            urls.append(url.toString());
            url.setHost(QHostAddress(QHostAddress::AnyIPv4).toString());
        }
        else {
            url.setHost(address.toString());
        }
        urls.append(url.toString());
    }
    return urls;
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
            stopListening();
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
                // TLS sockets enter the pending queue after their handshake completes.
                connect(sslServer.get(), &QTcpServer::pendingConnectionAvailable, this, &McpServer::onNewConnection);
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
    else {
        _sweepTimer.start(std::clamp(_requestTimeoutMs / 4, 50, 1000));
    }

    return success;
}

void McpServer::stopListening(const QString& msg)
{
    _sweepTimer.stop();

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

    // Clean up active client sockets without mutating _clients during iteration
    const auto sockets = _clients.keys();
    _clients.clear();
    _sessions.clear();
    for (QTcpSocket* socket : sockets) {
        if (socket) {
            socket->disconnectFromHost();
        }
    }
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
            connect(socket, &QAbstractSocket::disconnected, socket, &QObject::deleteLater);
            sendHttpResponse(socket, 403, "Forbidden", "application/json",
                             "{\"error\":\"Forbidden: Plaintext MCP access is restricted to loopback addresses.\"}");
            continue;
        }

        if (_maxConnections > 0 && _clients.size() >= _maxConnections) {
            connect(socket, &QAbstractSocket::disconnected, socket, &QObject::deleteLater);
            sendHttpResponse(socket, 503, "Service Unavailable", "application/json",
                             "{\"error\":\"Service Unavailable: Too many concurrent connections.\"}");
            continue;
        }

        ClientConnection conn;
        conn.socket = socket;
        conn.connectedAt.start();
        conn.lastActivity.start();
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

void McpServer::reapIdleConnections()
{
    if (_requestTimeoutMs <= 0) {
        return;
    }

    QList<QTcpSocket*> timedOut;
    QList<QTcpSocket*> staleAnswered;
    for (auto it = _clients.begin(); it != _clients.end(); ++it) {
        ClientConnection& conn = it.value();
        if (!conn.responded) {
            const auto& idleClock = conn.headersParsed ? conn.lastActivity : conn.connectedAt;
            if (idleClock.hasExpired(_requestTimeoutMs) || requestDeadlineExpired(conn)) {
                conn.responded = true;
                conn.lastActivity.restart();
                timedOut.append(it.key());
            }
        }
        else if (conn.lastActivity.elapsed() >= _requestTimeoutMs) {
            staleAnswered.append(it.key());
        }
    }

    for (QTcpSocket* socket : timedOut) {
        sendHttpResponse(socket, 408, "Request Timeout", "application/json",
                         "{\"error\":\"Request Timeout: Client did not complete request in time.\"}");
    }
    for (QTcpSocket* socket : staleAnswered) {
        if (socket) {
            socket->abort();
        }
    }
}

void McpServer::onSweepTimer()
{
    reapIdleConnections();

    if (_authFailWindowMs > 0 && !_authFailures.isEmpty()) {
        const qint64 cutoff = _monotonicTimer.elapsed() - _authFailWindowMs;
        for (auto it = _authFailures.begin(); it != _authFailures.end(); ) {
            auto& list = it.value();
            while (!list.isEmpty() && list.first() <= cutoff) {
                list.removeFirst();
            }
            if (list.isEmpty()) {
                it = _authFailures.erase(it);
            }
            else {
                ++it;
            }
        }
    }

    if (!_sessions.isEmpty()) {
        const qint64 nowMs = _monotonicTimer.elapsed();
        for (auto it = _sessions.begin(); it != _sessions.end(); ) {
            if ((nowMs - it.value().lastUsedMs) > kSessionIdleTtlMs) {
                it = _sessions.erase(it);
            }
            else {
                ++it;
            }
        }
    }
}

bool McpServer::parseContentLengthHeader(ClientConnection& conn)
{
    if (!conn.headers.contains(QStringLiteral("content-length"))) {
        return true;
    }

    const QString rawCl = conn.headers.value(QStringLiteral("content-length"));
    const bool allDigits = !rawCl.isEmpty() && std::all_of(rawCl.cbegin(), rawCl.cend(), [](const QChar& ch) {
        return ch >= QLatin1Char('0') && ch <= QLatin1Char('9');
    });
    bool ok = false;
    const qint64 len = allDigits ? rawCl.toLongLong(&ok) : -1;
    if (!allDigits || !ok || len < 0) {
        conn.responded = true;
        respond(conn, 400, "Bad Request", "application/json",
                         "{\"error\":\"Bad Request: Invalid Content-Length header.\"}");
        return false;
    }
    if (len > kMaxBodyBytes) {
        conn.responded = true;
        respond(conn, 413, "Payload Too Large", "application/json",
                         "{\"error\":\"Payload Too Large: Maximum allowed body size is 1 MiB.\"}");
        return false;
    }
    conn.contentLength = static_cast<int>(len);
    return true;
}

bool McpServer::parseHttpHeaders(ClientConnection& conn, const QByteArray& headerBytes)
{
    const QList<QByteArray> lines = headerBytes.split('\n');
    if (lines.isEmpty()) {
        conn.responded = true;
        respond(conn, 400, "Bad Request", "text/plain", "Malformed request line");
        return false;
    }

    const QList<QByteArray> parts = lines.first().trimmed().split(' ');
    if (parts.size() < 2) {
        conn.responded = true;
        respond(conn, 400, "Bad Request", "text/plain", "Malformed HTTP request line");
        return false;
    }

    conn.method = QString::fromUtf8(parts[0]).toUpper();
    conn.path = QString::fromUtf8(parts[1]);
    conn.version = (parts.size() >= 3) ? QString::fromUtf8(parts[2]) : QStringLiteral("HTTP/1.1");

    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines[i].trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0) {
            continue;
        }
        const QString name = QString::fromUtf8(line.left(colon).trimmed().toLower());
        const QString val = QString::fromUtf8(line.mid(colon + 1).trimmed());
        if (name == QLatin1String("content-length") && conn.headers.contains(name)) {
            conn.responded = true;
            respond(conn, 400, "Bad Request", "application/json",
                             "{\"error\":\"Bad Request: Duplicate Content-Length header.\"}");
            return false;
        }
        conn.headers.insert(name, val);
    }

    if (conn.headers.contains(QStringLiteral("transfer-encoding"))) {
        conn.responded = true;
        respond(conn, 501, "Not Implemented", "application/json",
                         "{\"error\":\"Not Implemented: Transfer-Encoding is not supported.\"}");
        return false;
    }

    if (!parseContentLengthHeader(conn)) {
        return false;
    }

    conn.headersParsed = true;
    return true;
}

bool McpServer::requestDeadlineExpired(const ClientConnection& conn) const
{
    // Apply the full request deadline independently of the periodic idle
    // check. A ready-read callback may deliver data already in the socket
    // before the idle check gets its turn on the event loop.
    constexpr qint64 maxRequestIntervals = 4;
    return _requestTimeoutMs > 0 && conn.connectedAt.hasExpired(maxRequestIntervals * _requestTimeoutMs);
}

void McpServer::onReadyRead()
{
    auto* socket = qobject_cast<QTcpSocket*>(sender());
    if (!socket) {
        return;
    }
    auto it = _clients.find(socket);
    if (it == _clients.end()) {
        return;
    }

    ClientConnection& conn = it.value();
    if (conn.responded) {
        return;
    }

    if (requestDeadlineExpired(conn)) {
        conn.responded = true;
        conn.lastActivity.restart();
        respond(conn, 408, "Request Timeout", "application/json",
                "{\"error\":\"Request Timeout: Client did not complete request in time.\"}");
        return;
    }

    conn.lastActivity.restart();
    conn.readBuffer.append(socket->readAll());

    if (!conn.headersParsed) {
        int delimLen = 0;
        const int endPos = findHeaderEnd(conn.readBuffer, &delimLen);
        if (endPos == -1) {
            if (conn.readBuffer.size() > kMaxHeaderBytes) {
                conn.responded = true;
                sendHttpResponse(socket, 431, "Request Header Fields Too Large", "text/plain", "Headers Too Large");
            }
            return;
        }
        if (endPos > kMaxHeaderBytes) {
            conn.responded = true;
            sendHttpResponse(socket, 431, "Request Header Fields Too Large", "text/plain", "Headers Too Large");
            return;
        }

        const QByteArray headerBytes = conn.readBuffer.left(endPos);
        conn.readBuffer.remove(0, endPos + delimLen);
        if (!parseHttpHeaders(conn, headerBytes)) {
            return;
        }
    }

    if (conn.readBuffer.size() > kMaxBodyBytes) {
        conn.responded = true;
        sendHttpResponse(socket, 413, "Payload Too Large", "application/json",
                         "{\"error\":\"Payload Too Large: Maximum allowed body size is 1 MiB.\"}");
        return;
    }

    if (conn.headersParsed && conn.readBuffer.size() >= conn.contentLength) {
        conn.responded = true;
        conn.lastActivity.restart();
        processHttpRequest(conn);
    }
}

void McpServer::handleHealthzRequest(ClientConnection& conn)
{
    if (conn.method != "GET" && conn.method != "HEAD") {
        respond(conn, 405, "Method Not Allowed", "text/plain", "Method Not Allowed");
        return;
    }

    if (Core::instanceOrNull() && Core::instanceOrNull()->isConfigured()) {
        respond(conn, 200, "OK", "application/json", "{\"status\":\"ok\",\"version\":\"quassel-mcp/1.0\"}");
    }
    else {
        respond(conn, 503, "Service Unavailable", "application/json", "{\"status\":\"error\",\"message\":\"Core not configured\"}");
    }
}

QString McpServer::normalizePeerIp(const QHostAddress& addr)
{
    bool ok = false;
    const quint32 v4 = addr.toIPv4Address(&ok);
    return ok ? QHostAddress(v4).toString() : addr.toString();
}

bool McpServer::isAuthRateLimited(const QString& peerIp, int* retryAfterSec)
{
    if (_authFailLimit <= 0 || _authFailWindowMs <= 0) {
        return false;
    }

    auto it = _authFailures.find(peerIp);
    if (it == _authFailures.end()) {
        return false;
    }

    const qint64 nowMs = _monotonicTimer.elapsed();
    const qint64 cutoff = nowMs - _authFailWindowMs;
    auto& list = it.value();
    while (!list.isEmpty() && list.first() <= cutoff) {
        list.removeFirst();
    }

    if (list.isEmpty()) {
        _authFailures.erase(it);
        return false;
    }

    if (list.size() >= _authFailLimit) {
        if (retryAfterSec) {
            const qint64 remMs = _authFailWindowMs - (nowMs - list.first());
            *retryAfterSec = static_cast<int>(std::max<qint64>(1, (remMs + 999) / 1000));
        }
        return true;
    }
    return false;
}

void McpServer::recordAuthFailure(const QString& peerIp)
{
    if (_authFailLimit <= 0 || _authFailWindowMs <= 0) {
        return;
    }

    const qint64 nowMs = _monotonicTimer.elapsed();
    const qint64 cutoff = nowMs - _authFailWindowMs;

    if (!_authFailures.contains(peerIp) && _authFailures.size() >= kMaxTrackedAuthIps) {
        // Evict stale entries first; if still full, drop the entry with the oldest activity.
        QString oldestKey;
        qint64 oldestTs = nowMs + 1;
        for (auto it = _authFailures.begin(); it != _authFailures.end(); ) {
            auto& list = it.value();
            while (!list.isEmpty() && list.first() <= cutoff) {
                list.removeFirst();
            }
            if (list.isEmpty()) {
                it = _authFailures.erase(it);
            }
            else {
                if (list.last() < oldestTs) {
                    oldestTs = list.last();
                    oldestKey = it.key();
                }
                ++it;
            }
        }
        if (_authFailures.size() >= kMaxTrackedAuthIps && !oldestKey.isEmpty()) {
            _authFailures.remove(oldestKey);
        }
    }

    auto& list = _authFailures[peerIp];
    while (!list.isEmpty() && list.first() <= cutoff) {
        list.removeFirst();
    }
    list.append(nowMs);
}

QString McpServer::generateSessionId()
{
    quint32 words[4];
    QRandomGenerator::system()->fillRange(words);
    const QByteArray bytes(reinterpret_cast<const char*>(words), sizeof(words));
    return QString::fromLatin1(bytes.toHex());
}

bool McpServer::validateAndTouchSession(const QString& sessionId, const McpAuthContext& auth, qint64 nowMs, bool removeOnMatch)
{
    auto it = _sessions.find(sessionId);
    if (it == _sessions.end()) {
        return false;
    }
    if ((nowMs - it.value().lastUsedMs) > kSessionIdleTtlMs) {
        _sessions.erase(it);
        return false;
    }
    if (it.value().userId != auth.userId || it.value().tokenId != auth.tokenId) {
        return false;
    }
    if (removeOnMatch) {
        _sessions.erase(it);
    }
    else {
        it.value().lastUsedMs = nowMs;
    }
    return true;
}

QString McpServer::createSession(const McpAuthContext& auth, qint64 nowMs)
{
    if (_sessions.size() >= kMaxSessions) {
        QString oldestSid;
        qint64 oldestTs = nowMs + 1;
        for (auto it = _sessions.begin(); it != _sessions.end(); ) {
            if ((nowMs - it.value().lastUsedMs) > kSessionIdleTtlMs) {
                it = _sessions.erase(it);
            }
            else {
                if (it.value().lastUsedMs < oldestTs) {
                    oldestTs = it.value().lastUsedMs;
                    oldestSid = it.key();
                }
                ++it;
            }
        }
        if (_sessions.size() >= kMaxSessions && !oldestSid.isEmpty()) {
            _sessions.remove(oldestSid);
        }
    }
    const QString sid = generateSessionId();
    _sessions.insert(sid, McpSession{auth.userId, auth.tokenId, nowMs});
    return sid;
}

bool McpServer::rejectAuthFailure(ClientConnection& conn, const QString& peerIp, const QByteArray& wwwAuth, const QByteArray& body)
{
    int retryAfterSec = 1;
    if (isAuthRateLimited(peerIp, &retryAfterSec)) {
        QMap<QByteArray, QByteArray> extra;
        extra["Retry-After"] = QByteArray::number(retryAfterSec);
        respond(conn, 429, "Too Many Requests", "application/json",
                         "{\"error\":\"Too Many Requests: Authentication failure rate limit exceeded.\"}", extra);
        return false;
    }

    recordAuthFailure(peerIp);
    QMap<QByteArray, QByteArray> extra;
    extra["WWW-Authenticate"] = wwwAuth;
    respond(conn, 401, "Unauthorized", "application/json", body, extra);
    return false;
}

bool McpServer::authenticateHttpRequest(ClientConnection& conn, McpAuthContext& outAuth)
{
    const QString peerIp = conn.socket ? normalizePeerIp(conn.socket->peerAddress())
                                       : QStringLiteral("relay-user:%1").arg(conn.relayUser.toInt());
    const QString authHeader = conn.headers.value("authorization");

    if (!authHeader.startsWith(QLatin1String("Bearer "), Qt::CaseInsensitive)) {
        return rejectAuthFailure(conn, peerIp, "Bearer realm=\"Quassel MCP\"",
                                 "{\"error\":\"Unauthorized: Missing or invalid Authorization Bearer header\"}");
    }

    if (!Core::instanceOrNull() || !Core::instanceOrNull()->mcpTokenIndex()) {
        respond(conn, 500, "Internal Server Error", "application/json", "{\"error\":\"Core token index unavailable\"}");
        return false;
    }

    const QString rawToken = authHeader.mid(7).trimmed();
    auto authOpt = Core::instanceOrNull()->mcpTokenIndex()->authenticate(rawToken);
    if (authOpt && (!conn.relayUser.isValid() || authOpt->userId == conn.relayUser)) {
        outAuth = authOpt.value();
        outAuth.relayPeerId = conn.relayPeerId;
        return true;
    }

    return rejectAuthFailure(conn, peerIp, "Bearer error=\"invalid_token\"",
                             "{\"error\":\"Unauthorized: Bearer token rejected or expired\"}");
}

void McpServer::handleMcpPost(ClientConnection& conn, const McpAuthContext& auth, const QByteArray& body, const QString& reqSessionId, qint64 nowMs)
{
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        const QJsonObject errObj = McpDispatcher::makeError(QJsonValue::Null, McpDispatcher::ErrParseError, "Parse error: Invalid JSON-RPC payload.");
        respond(conn, 200, "OK", "application/json", QJsonDocument(errObj).toJson(QJsonDocument::Compact));
        return;
    }

    if (!reqSessionId.isEmpty() && !validateAndTouchSession(reqSessionId, auth, nowMs)) {
        respond(conn, 404, "Not Found", "application/json",
                         "{\"error\":\"Not Found: Unknown or terminated MCP session.\"}");
        return;
    }

    const bool isInit = (doc.object().value("method").toString() == QLatin1String("initialize"));
    bool isNotification = false;
    const QJsonObject resObj = McpDispatcher::instance()->handleRequest(auth, doc.object(), &isNotification);

    if (isNotification) {
        QMap<QByteArray, QByteArray> extra;
        if (!reqSessionId.isEmpty()) {
            extra["Mcp-Session-Id"] = reqSessionId.toUtf8();
        }
        respond(conn, 202, "Accepted", "", "", extra);
        return;
    }

    QString respSessionId = reqSessionId;
    if (respSessionId.isEmpty() && isInit && !resObj.contains(QStringLiteral("error"))) {
        respSessionId = createSession(auth, nowMs);
    }

    QMap<QByteArray, QByteArray> extra;
    if (!respSessionId.isEmpty()) {
        extra["Mcp-Session-Id"] = respSessionId.toUtf8();
    }

    respond(conn, 200, "OK", "application/json", QJsonDocument(resObj).toJson(QJsonDocument::Compact), extra);
}

void McpServer::handleMcpDelete(ClientConnection& conn, const McpAuthContext& auth, const QString& reqSessionId, qint64 nowMs)
{
    if (reqSessionId.isEmpty()) {
        respond(conn, 400, "Bad Request", "application/json",
                         "{\"error\":\"Bad Request: Mcp-Session-Id header is required.\"}");
        return;
    }
    if (!validateAndTouchSession(reqSessionId, auth, nowMs, /*removeOnMatch=*/true)) {
        respond(conn, 404, "Not Found", "application/json",
                         "{\"error\":\"Not Found: Unknown or terminated MCP session.\"}");
        return;
    }
    respond(conn, 204, "No Content", "", "");
}

void McpServer::handleMcpEndpoint(ClientConnection& conn, const QByteArray& body)
{
    McpAuthContext auth;
    if (!authenticateHttpRequest(conn, auth)) {
        return;
    }

    const QString reqSessionId = conn.headers.value(QStringLiteral("mcp-session-id")).trimmed();
    const qint64 nowMs = _monotonicTimer.elapsed();

    if (conn.method == "POST") {
        handleMcpPost(conn, auth, body, reqSessionId, nowMs);
        return;
    }

    if (conn.method == "DELETE") {
        handleMcpDelete(conn, auth, reqSessionId, nowMs);
        return;
    }

    QMap<QByteArray, QByteArray> extra;
    extra["Allow"] = "POST, DELETE";
    respond(conn, 405, "Method Not Allowed", "text/plain", "Method Not Allowed", extra);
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

    respond(conn, 404, "Not Found", "text/plain", "Not Found");
}

QFuture<McpServer::RelayResponse> McpServer::queueRelayRequest(UserId user, const QByteArray& request, int peerId)
{
    if (request.size() > McpRelayLimits::maxRequestBytes || !_relaySlots->tryAcquire()) {
        return {};
    }

    auto admission = std::shared_ptr<void>(nullptr, [permits = _relaySlots](void*) { permits->release(); });
    auto promise = std::make_shared<QPromise<RelayResponse>>();
    promise->start();
    const auto future = promise->future();
    if (!QMetaObject::invokeMethod(this, [this, promise, user, peerId, request, admission = std::move(admission)] {
            auto response = relayHttpRequest(user, request, peerId);
            if (response.size() > McpRelayLimits::maxReplyBytes) {
                response.clear();
            }
            promise->addResult(RelayResponse{std::move(response), admission});
            promise->finish();
        }, Qt::QueuedConnection)) {
        return {};
    }
    return future;
}

QByteArray McpServer::relayHttpRequest(UserId user, const QByteArray& request, int peerId)
{
    ClientConnection conn;
    conn.relayUser = user;
    conn.relayPeerId = peerId;
    if (!user.isValid()) {
        respond(conn, 401, "Unauthorized", "text/plain", "Quassel peer is not authenticated");
        return conn.relayReply;
    }
    if (request.size() > McpRelayLimits::maxRequestBytes) {
        respond(conn, 413, "Payload Too Large", "text/plain", "Request too large");
        return conn.relayReply;
    }

    int delimiterSize = 0;
    const int end = findHeaderEnd(request, &delimiterSize);
    if (end < 0 || end > kMaxHeaderBytes) {
        respond(conn, 400, "Bad Request", "text/plain", "Missing or oversized request headers");
        return conn.relayReply;
    }
    if (!parseHttpHeaders(conn, request.left(end))) {
        return conn.relayReply;
    }

    const int bodyOffset = end + delimiterSize;
    if (request.size() - bodyOffset != conn.contentLength) {
        respond(conn, 400, "Bad Request", "text/plain", "Incorrect request body length");
        return conn.relayReply;
    }
    if (!_sweepTimer.isActive()) {
        _sweepTimer.start(std::clamp(_requestTimeoutMs / 4, 50, 1000));
    }

    conn.readBuffer = request.mid(bodyOffset);
    processHttpRequest(conn);
    return conn.relayReply;
}

QByteArray McpServer::httpResponse(int statusCode, const QString& statusText,
                                  const QByteArray& contentType, const QByteArray& body,
                                  const QMap<QByteArray, QByteArray>& extraHeaders)
{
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

    return resp;
}

void McpServer::respond(ClientConnection& conn, int statusCode, const QString& statusText,
                        const QByteArray& contentType, const QByteArray& body,
                        const QMap<QByteArray, QByteArray>& extraHeaders)
{
    if (conn.socket) {
        sendHttpResponse(conn.socket, statusCode, statusText, contentType, body, extraHeaders);
    }
    else {
        conn.relayReply = httpResponse(statusCode, statusText, contentType, body, extraHeaders);
    }
}

void McpServer::sendHttpResponse(QTcpSocket* socket, int statusCode, const QString& statusText,
                                 const QByteArray& contentType, const QByteArray& body,
                                 const QMap<QByteArray, QByteArray>& extraHeaders)
{
    if (!socket || socket->state() != QAbstractSocket::ConnectedState) {
        return;
    }

    socket->write(httpResponse(statusCode, statusText, contentType, body, extraHeaders));
    socket->disconnectFromHost();
}

// Stdio Transport
bool McpServer::startStdio()
{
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
        std::fprintf(stderr, "McpServer stdio: Bearer token must be supplied via QUASSEL_MCP_TOKEN or --mcp-token-file.\n");
        return false;
    }

#ifndef Q_OS_WIN
    return startStdioWithFds(STDIN_FILENO, STDOUT_FILENO, token, /*redirectStdout=*/true);
#else
    return startStdioWithFds(0, 1, token, /*redirectStdout=*/false);
#endif
}

bool McpServer::startStdioWithFds(int inFd, int outFd, const QString& rawToken, bool redirectStdout)
{
    stopStdio();

    const QString cleanToken = rawToken.trimmed();
    if (cleanToken.isEmpty()) {
        std::fprintf(stderr, "McpServer stdio: Bearer token must not be empty.\n");
        return false;
    }

    if (!Core::instanceOrNull() || !Core::instanceOrNull()->mcpTokenIndex()) {
        std::fprintf(stderr, "McpServer stdio: Core token index unavailable.\n");
        return false;
    }

    auto authOpt = Core::instanceOrNull()->mcpTokenIndex()->authenticate(cleanToken);
    if (!authOpt.has_value()) {
        std::fprintf(stderr, "McpServer stdio: Provided bearer token failed authentication.\n");
        return false;
    }

    auto reader = std::make_unique<StdioReaderThread>(inFd);
    if (!reader->isReady()) {
        std::fprintf(stderr, "McpServer stdio: Failed to initialize input descriptors.\n");
        return false;
    }

#ifndef Q_OS_WIN
    _stdioOutFd = dupWithCloexec(outFd);
    if (_stdioOutFd < 0) {
        std::fprintf(stderr, "McpServer stdio: Failed to duplicate output descriptor.\n");
        return false;
    }
    if (redirectStdout) {
        std::fflush(stdout);
        _savedStdoutFd = dupWithCloexec(STDOUT_FILENO);
        if (_savedStdoutFd < 0 || ::dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
            std::fprintf(stderr, "McpServer stdio: Failed to redirect stdout to stderr.\n");
            stopStdio();
            return false;
        }
    }
    _stdioOutFlags = ::fcntl(_stdioOutFd, F_GETFL);
    if (_stdioOutFlags < 0 || ::fcntl(_stdioOutFd, F_SETFL, _stdioOutFlags | O_NONBLOCK) < 0) {
        std::fprintf(stderr, "McpServer stdio: Failed to enable nonblocking output.\n");
        stopStdio();
        return false;
    }
    _stdioWritable = new QSocketNotifier(_stdioOutFd, QSocketNotifier::Write, this);
    _stdioWritable->setEnabled(false);
    connect(_stdioWritable, &QSocketNotifier::activated, this, &McpServer::flushStdioOutput);
#else
    Q_UNUSED(outFd);
    Q_UNUSED(redirectStdout);
#endif

    _stdioRawToken = cleanToken;
    _stdioThread = reader.release();
    const QPointer<StdioReaderThread> activeReader(_stdioThread);
    connect(_stdioThread, &StdioReaderThread::lineReceived, this, [this, activeReader](const QByteArray& line) {
        if (activeReader && activeReader.data() == _stdioThread) {
            onStdioLineReceived(line);
            if (activeReader && activeReader.data() == _stdioThread) {
                activeReader->acknowledgeFrame();
            }
        }
    });
    connect(_stdioThread, &StdioReaderThread::lineTooLarge, this, [this, activeReader] {
        if (activeReader && activeReader.data() == _stdioThread) {
            onStdioLineTooLarge();
            if (activeReader && activeReader.data() == _stdioThread) {
                activeReader->acknowledgeFrame();
            }
        }
    });
    _stdioThread->start();

    qInfo() << "McpServer: Started stdio JSON-RPC transport for user" << authOpt->username;
    return true;
}

void McpServer::stopStdio()
{
    shutdownStdio(/*restoreStdout=*/true);
}

void McpServer::shutdownStdio(bool restoreStdout)
{
    if (_stdioThread) {
        StdioReaderThread* reader = _stdioThread;
        _stdioThread = nullptr;
        reader->disconnect(this);
        connect(reader, &QThread::finished, reader, &QObject::deleteLater);
        if (reader->stop()) {
            delete reader;
        }
        else {
            qWarning() << "McpServer::stopStdio: stdio reader thread did not exit in time; deferring deletion";
        }
    }
#ifndef Q_OS_WIN
    if (_stdioWritable) {
        _stdioWritable->setEnabled(false);
        _stdioWritable->deleteLater();
        _stdioWritable = nullptr;
    }
    _stdioOutput.clear();
    if (_stdioOutFd >= 0 && _stdioOutFlags >= 0) {
        ::fcntl(_stdioOutFd, F_SETFL, _stdioOutFlags);
        _stdioOutFlags = -1;
    }
    if (_savedStdoutFd >= 0) {
        if (restoreStdout) {
            std::fflush(stdout);
            ::dup2(_savedStdoutFd, STDOUT_FILENO);
        }
        ::close(_savedStdoutFd);
        _savedStdoutFd = -1;
    }
    if (_stdioOutFd >= 0) {
        ::close(_stdioOutFd);
        _stdioOutFd = -1;
    }
#else
    Q_UNUSED(restoreStdout);
#endif
    _stdioRawToken.clear();
}

void McpServer::writeStdioFrame(const QByteArray& jsonLine)
{
    const QByteArray frame = jsonLine + '\n';
#ifndef Q_OS_WIN
    if (_stdioWritable) {
        if (frame.size() > kMaxQueuedStdioOutput - _stdioOutput.size()) {
            qWarning() << "McpServer stdio: Output queue is full; closing the transport.";
            shutdownStdio(/*restoreStdout=*/false);
            return;
        }
        _stdioOutput.append(frame);
        _stdioWritable->setEnabled(true);
    }
#else
    std::fwrite(frame.constData(), 1, static_cast<size_t>(frame.size()), stdout);
    std::fflush(stdout);
#endif
}

void McpServer::flushStdioOutput()
{
#ifndef Q_OS_WIN
    if (!_stdioWritable || _stdioOutput.isEmpty()) {
        return;
    }
    const auto written = writeStdioResponse(_stdioOutFd, _stdioOutput);
    if (written < 0) {
        shutdownStdio(/*restoreStdout=*/false);
        return;
    }
    _stdioOutput.remove(0, written);
    if (_stdioOutput.isEmpty()) {
        _stdioWritable->setEnabled(false);
    }
#endif
}

void McpServer::onStdioLineTooLarge()
{
    const QJsonObject errObj = McpDispatcher::makeError(QJsonValue::Null, McpDispatcher::ErrInvalidRequest,
                                                        "Invalid Request: Stdio frame exceeds maximum 1 MiB line size.");
    writeStdioFrame(QJsonDocument(errObj).toJson(QJsonDocument::Compact));
}

void McpServer::onStdioLineReceived(const QByteArray& line)
{
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty() || _stdioRawToken.isEmpty()) {
        return;
    }

    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseErr);
    const QJsonValue reqId = (parseErr.error == QJsonParseError::NoError && doc.isObject())
        ? doc.object().value("id")
        : QJsonValue::Null;

    if (!Core::instanceOrNull() || !Core::instanceOrNull()->mcpTokenIndex()) {
        const QJsonObject errObj = McpDispatcher::makeError(reqId, McpDispatcher::ErrInternalError, "Core token index unavailable.");
        writeStdioFrame(QJsonDocument(errObj).toJson(QJsonDocument::Compact));
        return;
    }

    auto authOpt = Core::instanceOrNull()->mcpTokenIndex()->authenticate(_stdioRawToken);
    if (!authOpt.has_value()) {
        const QJsonObject errObj = McpDispatcher::makeError(reqId, McpDispatcher::ErrAuthFailed,
                                                            "Authentication failed: Bearer token rejected or expired.");
        writeStdioFrame(QJsonDocument(errObj).toJson(QJsonDocument::Compact));
        return;
    }

    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        const QJsonObject errObj = McpDispatcher::makeError(QJsonValue::Null, McpDispatcher::ErrParseError,
                                                            "Parse error: Invalid JSON-RPC payload.");
        writeStdioFrame(QJsonDocument(errObj).toJson(QJsonDocument::Compact));
        return;
    }

    bool isNotification = false;
    const QJsonObject resObj = McpDispatcher::instance()->handleRequest(authOpt.value(), doc.object(), &isNotification);

    if (!isNotification) {
        writeStdioFrame(QJsonDocument(resObj).toJson(QJsonDocument::Compact));
    }
}

#include "mcpserver.moc"
