// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "client-export.h"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTcpServer>

class CoreAccount;
class RemotePeer;
class SignalProxy;
class QTcpSocket;

class CLIENT_EXPORT McpClientRelay : public QObject
{
public:
    explicit McpClientRelay(SignalProxy* proxy, QObject* parent = nullptr);

    bool listen(quint16 port);
    quint16 port() const;
    bool hasEncryptedCore() const;
    QString endpoint() const;
    void setPeer(RemotePeer* peer, const CoreAccount& account);

private:
    struct Connection
    {
        QByteArray request;
        QByteArray id;
        QByteArray method;
        QByteArray path;
        qsizetype pathOffset{0};
        qsizetype requestSize{0};
        bool responded{false};
    };

    void acceptConnections();
    void readRequest(QTcpSocket* socket);
    bool readHeaders(QTcpSocket* socket, Connection& connection);
    void relayResponse(const QByteArray& id, const QByteArray& response);
    void finish(QTcpSocket* socket, const QByteArray& response);

    QByteArray _corePath;
    QPointer<RemotePeer> _peer;
    QHash<QTcpSocket*, Connection> _connections;
    QTcpServer _server;
};
