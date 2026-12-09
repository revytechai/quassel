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
#include <QHash>
#include <QList>
#include <QMap>
#include <QObject>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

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

    bool isListening() const;
    quint16 port() const { return _port; }
    bool isTlsEnabled() const { return _useTls; }
    int activeClientCount() const { return _clients.size(); }

    static constexpr int kDefaultMaxConnections = 64;
    static constexpr int kDefaultRequestTimeoutMs = 15000;
    static constexpr int kMaxHeaderBytes = 16384;
    static constexpr int kMaxBodyBytes = 1048576;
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
    bool authenticateHttpRequest(ClientConnection& conn, McpAuthContext& outAuth);
    bool rejectAuthFailure(QTcpSocket* socket, const QString& peerIp, const QByteArray& wwwAuth, const QByteArray& body);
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
    void sendHttpResponse(QTcpSocket* socket, int statusCode, const QString& statusText,
                          const QByteArray& contentType, const QByteArray& body,
                          const QMap<QByteArray, QByteArray>& extraHeaders = {});
    bool loadTlsConfiguration(const QString& certPath, const QString& keyPath);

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
