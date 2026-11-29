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

#include "mcptokenmanager.h"

#include <QVariantList>

QVariantMap McpTokenInfo::toVariantMap() const
{
    QVariantMap map;
    map["id"] = id;
    map["name"] = name;
    map["prefix"] = prefix;
    map["scopes"] = scopes;
    map["createdAt"] = createdAt;
    map["expiresAt"] = expiresAt;
    map["lastUsedAt"] = lastUsedAt;
    map["revoked"] = revoked;
    return map;
}

McpTokenInfo McpTokenInfo::fromVariantMap(const QVariantMap& map)
{
    McpTokenInfo info;
    info.id = map.value("id").toString();
    info.name = map.value("name").toString();
    info.prefix = map.value("prefix").toString();
    info.scopes = map.value("scopes").toUInt();
    info.createdAt = map.value("createdAt").toDateTime();
    info.expiresAt = map.value("expiresAt").toDateTime();
    info.lastUsedAt = map.value("lastUsedAt").toDateTime();
    info.revoked = map.value("revoked").toBool();
    return info;
}

bool McpTokenInfo::operator==(const McpTokenInfo& other) const
{
    return id == other.id
        && name == other.name
        && prefix == other.prefix
        && scopes == other.scopes
        && createdAt == other.createdAt
        && expiresAt == other.expiresAt
        && lastUsedAt == other.lastUsedAt
        && revoked == other.revoked;
}

bool McpTokenInfo::operator!=(const McpTokenInfo& other) const
{
    return !(*this == other);
}

McpTokenManager::McpTokenManager(QObject* parent)
    : SyncableObject(parent)
{}

void McpTokenManager::setMcpEnabled(bool enabled)
{
    if (_mcpEnabled != enabled) {
        _mcpEnabled = enabled;
        SYNC(ARG(enabled))
        emit mcpEnabledSet(enabled);
    }
}

void McpTokenManager::setMcpEndpointUrl(const QString& url)
{
    if (_mcpEndpointUrl != url) {
        _mcpEndpointUrl = url;
        SYNC(ARG(url))
        emit mcpEndpointUrlSet(url);
    }
}

void McpTokenManager::setUserIsAdmin(bool isAdmin)
{
    if (_userIsAdmin != isAdmin) {
        _userIsAdmin = isAdmin;
        SYNC(ARG(isAdmin))
        emit userIsAdminSet(isAdmin);
    }
}

QVariantMap McpTokenManager::initTokens() const
{
    QVariantMap map;
    map["mcpEnabled"] = _mcpEnabled;
    map["mcpEndpointUrl"] = _mcpEndpointUrl;
    map["userIsAdmin"] = _userIsAdmin;

    QVariantList list;
    for (const auto& token : _tokens) {
        list.append(token.toVariantMap());
    }
    map["tokens"] = list;
    return map;
}

void McpTokenManager::initSetTokens(const QVariantMap& map)
{
    _mcpEnabled = map.value("mcpEnabled").toBool();
    _mcpEndpointUrl = map.value("mcpEndpointUrl").toString();
    _userIsAdmin = map.value("userIsAdmin").toBool();

    QList<McpTokenInfo> tokenList;
    const QVariantList list = map.value("tokens").toList();
    for (const auto& item : list) {
        tokenList.append(McpTokenInfo::fromVariantMap(item.toMap()));
    }
    setTokens(tokenList);
}

void McpTokenManager::setTokens(const QList<McpTokenInfo>& tokens)
{
    _tokens = tokens;
    emit tokensUpdated();
}

void McpTokenManager::requestCreateToken(const QString& name, uint32_t scopes, int expiryDays)
{
    REQUEST(ARG(name), ARG(scopes), ARG(expiryDays))
}

void McpTokenManager::requestRevokeToken(const QString& tokenId)
{
    REQUEST(ARG(tokenId))
}
