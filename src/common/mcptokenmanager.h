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

#include "common-export.h"

#include <QDateTime>
#include <QFlags>
#include <QList>
#include <QString>
#include <QVariantMap>

#include "syncableobject.h"

enum class McpTokenScope : uint32_t
{
    None  = 0x00,
    Read  = 0x01,  ///< Inspect own session, networks, channels, users, backlog, activity
    Write = 0x02,  ///< Connect/disconnect networks, join/part channels, topic, away, send messages
    Admin = 0x04   ///< Multi-user administration, list all sessions, act on target_user
};
Q_DECLARE_FLAGS(McpTokenScopes, McpTokenScope)
Q_DECLARE_OPERATORS_FOR_FLAGS(McpTokenScopes)

struct COMMON_EXPORT McpTokenInfo
{
    QString id;
    QString name;
    QString prefix;
    uint32_t scopes{0};
    QDateTime createdAt;
    QDateTime expiresAt;
    QDateTime lastUsedAt;
    bool revoked{false};

    QVariantMap toVariantMap() const;
    static McpTokenInfo fromVariantMap(const QVariantMap& map);

    bool operator==(const McpTokenInfo& other) const;
    bool operator!=(const McpTokenInfo& other) const;
};

class COMMON_EXPORT McpTokenManager : public SyncableObject
{
    Q_OBJECT
    SYNCABLE_OBJECT

    Q_PROPERTY(bool mcpEnabled READ mcpEnabled WRITE setMcpEnabled)
    Q_PROPERTY(QString mcpEndpointUrl READ mcpEndpointUrl WRITE setMcpEndpointUrl)
    Q_PROPERTY(bool userIsAdmin READ userIsAdmin WRITE setUserIsAdmin)

public:
    explicit McpTokenManager(QObject* parent = nullptr);

    bool mcpEnabled() const { return _mcpEnabled; }
    QString mcpEndpointUrl() const { return _mcpEndpointUrl; }
    bool userIsAdmin() const { return _userIsAdmin; }

    const QList<McpTokenInfo>& tokens() const { return _tokens; }

    QVariantMap initTokens() const;
    void initSetTokens(const QVariantMap& map);

public slots:
    void setMcpEnabled(bool enabled);
    void setMcpEndpointUrl(const QString& url);
    void setUserIsAdmin(bool isAdmin);

    virtual void requestCreateToken(const QString& name, uint32_t scopes, int expiryDays);
    virtual void requestRevokeToken(const QString& tokenId);

signals:
    void mcpEnabledSet(bool enabled);
    void mcpEndpointUrlSet(const QString& url);
    void userIsAdminSet(bool isAdmin);

    void tokenCreated(const QString& id, const QString& name, const QString& rawToken, const QString& prefix, uint32_t scopes, const QDateTime& expiresAt);
    void tokenCreateFailed(const QString& errorMessage);
    void tokenRevoked(const QString& tokenId);
    void tokensUpdated();

protected:
    void setTokens(const QList<McpTokenInfo>& tokens);

    bool _mcpEnabled{false};
    QString _mcpEndpointUrl;
    bool _userIsAdmin{false};
    QList<McpTokenInfo> _tokens;
};

Q_DECLARE_METATYPE(McpTokenScope)
Q_DECLARE_METATYPE(McpTokenScopes)
Q_DECLARE_METATYPE(McpTokenInfo)
