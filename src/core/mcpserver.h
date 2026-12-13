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
#include <optional>
#include <vector>

#include <QByteArray>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QSslCertificate>
#include <QSslKey>
#include <QString>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>

#include "mcptokenindex.h"

class CORE_EXPORT McpServer : public QObject
{
    Q_OBJECT

public:
    explicit McpServer(QObject* parent = nullptr);
    ~McpServer() override;

    bool startListening();
    void stopListening(const QString& msg = QString());

    bool startStdio();
    void stopStdio();

    bool isListening() const;
    quint16 port() const { return _port; }
    bool isTlsEnabled() const { return _useTls; }

private slots:
    void onNewConnection();
    void onReadyRead();
    void onSocketDisconnected();
    void onStdioLineReceived(const QByteArray& line);

private:
    struct ClientConnection
    {
        QTcpSocket* socket{nullptr};
        QByteArray readBuffer;
        bool headersParsed{false};
        QString method;
        QString path;
        QString version;
        QMap<QString, QString> headers;
        int contentLength{0};
    };

    void processHttpRequest(ClientConnection& conn);
    void handleHealthzRequest(ClientConnection& conn);
    void handleMcpEndpoint(ClientConnection& conn, const QByteArray& body);
    static std::pair<QString, QString> resolveTlsPaths();
    void sendHttpResponse(QTcpSocket* socket, int statusCode, const QString& statusText,
                          const QByteArray& contentType, const QByteArray& body,
                          const QMap<QByteArray, QByteArray>& extraHeaders = {});
    bool loadTlsConfiguration(const QString& certPath, const QString& keyPath);

    quint16 _port{4243};
    bool _useTls{false};
    QSslCertificate _cert;
    QSslKey _key;

    std::vector<std::unique_ptr<QTcpServer>> _servers;
    QHash<QTcpSocket*, ClientConnection> _clients;

    // Stdio support
    class StdioReaderThread;
    StdioReaderThread* _stdioThread{nullptr};
    std::optional<McpAuthContext> _stdioAuth;
};
