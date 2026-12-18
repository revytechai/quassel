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

#pragma once

#include "core-export.h"

#include <memory>
#include <vector>

#include <QByteArray>
#include <QElapsedTimer>
#include <QFuture>
#include <QHash>
#include <QList>
#include <QMap>
#include <QObject>
#include <QSemaphore>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#include "mcprelaylimits.h"
#include "mcptokenindex.h"

class QSocketNotifier;

class CORE_EXPORT McpServer : public QObject
{
    Q_OBJECT

public:
    explicit McpServer(QObject* parent = nullptr);
    ~McpServer() override;

    bool startListening();
    void stopListening(const QString& msg = QString());

    bool startStdio();
    bool startStdioWithFds(int inFd, int outFd, const QString& rawToken, bool redirectStdout = false);
    void stopStdio();

    // Called on the server thread for an authenticated, encrypted Quassel peer.
    QByteArray relayHttpRequest(UserId user, const QByteArray& request, int peerId = -1);
    struct RelayResponse
    {
        QByteArray bytes;
        // Retain the admission slot until the originating thread consumes this result.
        std::shared_ptr<void> admission;
    };

    QFuture<RelayResponse> queueRelayRequest(UserId user, const QByteArray& request, int peerId = -1);

    bool isListening() const;
    QStringList endpointUrls() const;
    quint16 port() const { return _port; }
    bool isTlsEnabled() const { return _useTls; }
    int activeClientCount() const { return _clients.size(); }

    static constexpr int kDefaultMaxConnections = 64;
    static constexpr int kDefaultRequestTimeoutMs = McpRelayLimits::timeoutMs;
    static constexpr int kMaxHeaderBytes = McpRelayLimits::maxHeaderBytes;
    static constexpr int kMaxBodyBytes = McpRelayLimits::maxBodyBytes;
    static constexpr int kDefaultAuthFailLimit = 10;
    static constexpr int kDefaultAuthFailWindowMs = 60000;
    static constexpr int kMaxTrackedAuthIps = 4096;
    static constexpr int kMaxSessions = 1024;
    static constexpr qint64 kSessionIdleTtlMs = 3600000;

    void setMaxConnections(int maxConnections) { _maxConnections = maxConnections; }
    void setRequestTimeoutMs(int timeoutMs);
    void setAuthRateLimit(int maxFailures, int windowMs)
    {
        _authFailLimit = maxFailures;
        _authFailWindowMs = windowMs;
    }
    void resetAuthRateLimits() { _authFailures.clear(); }

private slots:
    void onNewConnection();
    void onReadyRead();
    void onSocketDisconnected();
    void onSweepTimer();
    void onStdioLineReceived(const QByteArray& line);
    void onStdioLineTooLarge();

private:
    struct ClientConnection
    {
        QTcpSocket* socket{nullptr};
        UserId relayUser;
        int relayPeerId{-1};
        QByteArray relayReply;
        QByteArray readBuffer;
        bool headersParsed{false};
        bool responded{false};
        QString method;
        QString path;
        QString version;
        QMap<QString, QString> headers;
        int contentLength{0};
        QElapsedTimer connectedAt;
        QElapsedTimer lastActivity;
    };

    struct McpSession
    {
        UserId userId;
        QString tokenId;
        qint64 lastUsedMs{0};
    };

    static QString generateSessionId();
    QString createSession(const McpAuthContext& auth, qint64 nowMs);
    bool validateAndTouchSession(const QString& sessionId, const McpAuthContext& auth, qint64 nowMs, bool removeOnMatch = false);
    bool parseHttpHeaders(ClientConnection& conn, const QByteArray& headerBytes);
    bool parseContentLengthHeader(ClientConnection& conn);
    bool requestDeadlineExpired(const ClientConnection& conn) const;
    bool authenticateHttpRequest(ClientConnection& conn, McpAuthContext& outAuth);
    bool rejectAuthFailure(ClientConnection& conn, const QString& peerIp, const QByteArray& wwwAuth, const QByteArray& body);
    void reapIdleConnections();
    void writeStdioFrame(const QByteArray& jsonLine);
    void flushStdioOutput();
    void shutdownStdio(bool restoreStdout);
    void processHttpRequest(ClientConnection& conn);
    void handleHealthzRequest(ClientConnection& conn);
    void handleMcpEndpoint(ClientConnection& conn, const QByteArray& body);
    void handleMcpPost(ClientConnection& conn, const McpAuthContext& auth, const QByteArray& body, const QString& reqSessionId, qint64 nowMs);
    void handleMcpDelete(ClientConnection& conn, const McpAuthContext& auth, const QString& reqSessionId, qint64 nowMs);
    static QString normalizePeerIp(const QHostAddress& addr);
    bool isAuthRateLimited(const QString& peerIp, int* retryAfterSec = nullptr);
    void recordAuthFailure(const QString& peerIp);
    static std::pair<QString, QString> resolveTlsPaths();
    static QByteArray httpResponse(int statusCode, const QString& statusText,
                                   const QByteArray& contentType, const QByteArray& body,
                                   const QMap<QByteArray, QByteArray>& extraHeaders);
    void respond(ClientConnection& conn, int statusCode, const QString& statusText,
                 const QByteArray& contentType, const QByteArray& body,
                 const QMap<QByteArray, QByteArray>& extraHeaders = {});
    void sendHttpResponse(QTcpSocket* socket, int statusCode, const QString& statusText,
                          const QByteArray& contentType, const QByteArray& body,
                          const QMap<QByteArray, QByteArray>& extraHeaders = {});
    bool loadTlsConfiguration(const QString& certPath, const QString& keyPath);

    const std::shared_ptr<QSemaphore> _relaySlots = std::make_shared<QSemaphore>(McpRelayLimits::maxQueuedRequests);
    quint16 _port{4243};
    bool _useTls{false};
    QSslCertificate _cert;
    QSslKey _key;

    int _maxConnections{kDefaultMaxConnections};
    int _requestTimeoutMs{kDefaultRequestTimeoutMs};
    int _authFailLimit{kDefaultAuthFailLimit};
    int _authFailWindowMs{kDefaultAuthFailWindowMs};

    std::vector<std::unique_ptr<QTcpServer>> _servers;
    QHash<QTcpSocket*, ClientConnection> _clients;
    QTimer _sweepTimer;
    QElapsedTimer _monotonicTimer;
    QHash<QString, QList<qint64>> _authFailures;
    QHash<QString, McpSession> _sessions;

    // Stdio support
    class StdioReaderThread;
    StdioReaderThread* _stdioThread{nullptr};
    QString _stdioRawToken;
    int _stdioOutFd{-1};
    int _stdioOutFlags{-1};
    int _savedStdoutFd{-1};
    QSocketNotifier* _stdioWritable{nullptr};
    QByteArray _stdioOutput;
};
