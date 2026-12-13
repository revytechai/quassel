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
#include "mcptokenindex.h"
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
    const bool enabled = Quassel::isOptionSet("mcp") || Quassel::isOptionSet("mcp-stdio");
    setMcpEnabled(enabled);

    const QString port = Quassel::optionValue("mcp-port");
    setMcpEndpointUrl(QStringLiteral("http://127.0.0.1:%1/mcp").arg(port.isEmpty() ? QStringLiteral("4243") : port));

    setUserIsAdmin(Core::isUserAdmin(_userId));
}

void CoreMcpTokenManager::loadTokens()
{
    _tokens.clear();
    _persistedTokens = Core::getUserSetting(_userId, "McpTokens", QVariantList()).toList();

    for (const auto& item : _persistedTokens) {
        _tokens.append(McpTokenInfo::fromVariantMap(item.toMap()));
    }

    emit tokensUpdated();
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
    const QString cleanName = name.trimmed();
    if (cleanName.isEmpty()) {
        emit tokenCreateFailed(tr("Token name cannot be empty."));
        return;
    }

    uint32_t cleanScopes = scopes;
    if (!Core::isUserAdmin(_userId)) {
        cleanScopes &= ~static_cast<uint32_t>(McpTokenScope::Admin);
    }

    if (cleanScopes == 0) {
        emit tokenCreateFailed(tr("Token must have at least one valid scope."));
        return;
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

    emit tokenCreated(id, cleanName, rawToken, prefix, cleanScopes, expires);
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
