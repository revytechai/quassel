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

#include <optional>

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QReadWriteLock>
#include <QString>

#include "agentpolicy.h"
#include "mcptokenmanager.h"
#include "types.h"

struct McpAuthContext
{
    UserId userId;
    QString username;
    QString tokenId;
    QString tokenPrefix;
    McpTokenScopes scopes{McpTokenScope::None};
    bool isAdmin{false};
    AccountType accountType{AccountType::Human};
    int relayPeerId{-1};
};

class CORE_EXPORT McpTokenIndex : public QObject
{
    Q_OBJECT

public:
    explicit McpTokenIndex(QObject* parent = nullptr);

    void reloadFromStorage();
    void reloadUser(UserId uid);
    void removeUser(UserId uid);

    std::optional<McpAuthContext> authenticate(const QString& rawBearerToken);

    static QString generateRawToken();
    static QByteArray generateSalt();
    static QByteArray hashToken(const QByteArray& salt, const QString& rawToken);
    static bool constantTimeEquals(const QByteArray& a, const QByteArray& b);

private:
    struct IndexRecord
    {
        QString id;
        UserId userId;
        QString name;
        QString prefix;
        QByteArray salt;
        QByteArray digest;
        uint32_t scopes{0};
        QDateTime createdAt;
        QDateTime expiresAt;
        QDateTime lastUsedAt;
        bool revoked{false};
    };

    mutable QReadWriteLock _lock;
    QHash<QString, QList<IndexRecord>> _prefixIndex;

    IndexRecord parseRecord(UserId uid, const QVariantMap& map) const;
};
