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

#include "coremcptokenmanager.h"

#include <QUuid>

#include "core.h"
#include "coresession.h"
#include "mcptokenindex.h"
#include "peer.h"
#include "quassel.h"

CoreMcpTokenManager::CoreMcpTokenManager(UserId userId, QObject* parent)
    : McpTokenManager(parent)
    , _userId{userId}
{
    refreshSettings();
    loadTokens();
}

void CoreMcpTokenManager::refreshSettings()
{
    const auto endpoints = Core::mcpEndpointUrls();
    setMcpEnabled(!endpoints.isEmpty());
    setMcpEndpointUrls(endpoints);

    setUserIsAdmin(Core::isUserAdmin(_userId));
}

void CoreMcpTokenManager::loadTokens()
{
    _persistedTokens = Core::getUserSetting(_userId, "McpTokens", QVariantList()).toList();

    // Only public metadata is synchronized to the user's other clients.
    QVariantList metadata;
    for (const auto& item : _persistedTokens) {
        metadata.append(McpTokenInfo::fromVariantMap(item.toMap()).toVariantMap());
    }
    setTokenList(metadata);
}

void CoreMcpTokenManager::saveTokens(const QVariantList& rawList)
{
    _persistedTokens = rawList;
    Core::setUserSetting(_userId, "McpTokens", _persistedTokens);

    if (Core::instance() && Core::instance()->mcpTokenIndex()) {
        Core::instance()->mcpTokenIndex()->reloadUser(_userId);
    }

    loadTokens();
}

void CoreMcpTokenManager::requestCreateToken(const QString& name, uint32_t scopes, int expiryDays)
{
    // The legacy request has no return channel. Only an in-process caller can use its signals.
    auto* session = qobject_cast<CoreSession*>(parent());
    if (session && session->signalProxy()->sourcePeer())
        return;
    receiveCreateTokenWithReply(createToken(name, scopes, expiryDays));
}

QVariantMap CoreMcpTokenManager::requestCreateTokenWithReply(const QString& name, uint scopes, int expiryDays)
{
    auto* session = qobject_cast<CoreSession*>(parent());
    auto* peer = session ? session->signalProxy()->sourcePeer() : nullptr;
    if (!peer || !peer->isSecure()) {
        return {{"error", tr("A secure Core connection is required to create a token.")}};
    }
    // SignalProxy sends the return value back only to the requesting peer.
    return createToken(name, scopes, expiryDays);
}

QVariantMap CoreMcpTokenManager::createToken(const QString& name, uint32_t scopes, int expiryDays)
{
    const QString cleanName = name.trimmed();
    if (cleanName.isEmpty()) {
        return {{"error", tr("Token name cannot be empty.")}};
    }

    uint32_t cleanScopes = scopes;
    if (!Core::isUserAdmin(_userId)) {
        cleanScopes &= ~static_cast<uint32_t>(McpTokenScope::Admin);
    }

    if (cleanScopes == 0) {
        return {{"error", tr("Token must have at least one valid scope.")}};
    }

    const QString rawToken = McpTokenIndex::generateRawToken();
    const QByteArray salt = McpTokenIndex::generateSalt();
    const QByteArray digest = McpTokenIndex::hashToken(salt, rawToken);
    const QString prefix = rawToken.left(13);
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QDateTime created = QDateTime::currentDateTimeUtc();
    QDateTime expires;
    if (expiryDays > 0) {
        expires = created.addDays(expiryDays);
    }

    QVariantMap record;
    record["id"] = id;
    record["name"] = cleanName;
    record["prefix"] = prefix;
    record["saltHex"] = QString::fromLatin1(salt.toHex());
    record["digestHex"] = QString::fromLatin1(digest.toHex());
    record["scopes"] = cleanScopes;
    record["createdAt"] = created;
    record["expiresAt"] = expires;
    record["lastUsedAt"] = QDateTime();
    record["revoked"] = false;

    QVariantList list = _persistedTokens;
    list.append(record);
    saveTokens(list);

    return {{"id", id}, {"name", cleanName}, {"rawToken", rawToken}, {"prefix", prefix},
            {"scopes", cleanScopes}, {"expiresAt", expires}};
}

void CoreMcpTokenManager::requestRevokeToken(const QString& tokenId)
{
    if (tokenId.trimmed().isEmpty()) {
        return;
    }

    QVariantList list = _persistedTokens;
    bool found = false;

    for (int i = 0; i < list.size(); ++i) {
        QVariantMap map = list.at(i).toMap();
        if (map.value("id").toString() == tokenId) {
            map["revoked"] = true;
            list[i] = map;
            found = true;
            break;
        }
    }

    if (found) {
        saveTokens(list);
        emit tokenRevoked(tokenId);
    }
}
