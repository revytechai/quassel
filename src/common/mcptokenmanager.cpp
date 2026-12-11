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

#include <QHostAddress>
#include <QUrl>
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

void McpTokenManager::setMcpEndpointUrls(const QStringList& urls)
{
    if (_mcpEndpointUrls != urls) {
        _mcpEndpointUrls = urls;
        SYNC(ARG(urls))
        emit mcpEndpointUrlsSet(urls);
    }
}

QString McpTokenManager::endpointForClient(const QString& relay, const QString& coreHost, bool internalCore) const
{
    if (!relay.isEmpty())
        return relay;
    if (!_mcpEnabled)
        return {};

    const QHostAddress coreAddress(coreHost);
    const bool localCore = internalCore || coreAddress.isLoopback()
                           || coreHost.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0;
    for (const auto& endpoint : _mcpEndpointUrls) {
        QUrl url(endpoint);
        QHostAddress address(url.host());
        if (address.isNull() || (address.isLoopback() && !localCore))
            continue;

        if (address == QHostAddress::AnyIPv4 || address == QHostAddress::AnyIPv6) {
            if (internalCore) {
                const QHostAddress loopback(address == QHostAddress::AnyIPv6 ? QHostAddress::LocalHostIPv6 : QHostAddress::LocalHost);
                url.setHost(loopback.toString());
            }
            else {
                if (coreHost.isEmpty() || (!coreAddress.isNull() && coreAddress.protocol() != address.protocol()))
                    continue;
                url.setHost(coreHost);
            }
        }
        if (url.isValid())
            return url.toString();
    }
    return {};
}

void McpTokenManager::setUserIsAdmin(bool isAdmin)
{
    if (_userIsAdmin != isAdmin) {
        _userIsAdmin = isAdmin;
        SYNC(ARG(isAdmin))
        emit userIsAdminSet(isAdmin);
    }
}

QVariantList McpTokenManager::initTokens() const
{
    QVariantList list;
    for (const auto& token : _tokens) {
        list.append(token.toVariantMap());
    }
    return list;
}

void McpTokenManager::initSetTokens(const QVariantList& tokens)
{
    setTokenList(tokens);
}

void McpTokenManager::setTokenList(const QVariantList& tokens)
{
    _tokens.clear();
    for (const auto& item : tokens) {
        _tokens.append(McpTokenInfo::fromVariantMap(item.toMap()));
    }
    SYNC(ARG(tokens))
    emit tokensUpdated();
}

QVariantMap McpTokenManager::requestCreateTokenWithReply(const QString& name, uint scopes, int expiryDays)
{
    REQUEST(ARG(name), ARG(scopes), ARG(expiryDays))
    return {};
}

void McpTokenManager::receiveCreateTokenWithReply(const QVariantMap& reply)
{
    const auto error = reply.value("error").toString();
    if (!error.isEmpty()) {
        emit tokenCreateFailed(error);
        return;
    }
    emit tokenCreated(reply.value("id").toString(), reply.value("name").toString(),
                      reply.value("rawToken").toString(), reply.value("prefix").toString(),
                      reply.value("scopes").toUInt(), reply.value("expiresAt").toDateTime());
}

void McpTokenManager::requestCreateToken(const QString& name, uint32_t scopes, int expiryDays)
{
    REQUEST(ARG(name), ARG(scopes), ARG(expiryDays))
}

void McpTokenManager::requestRevokeToken(const QString& tokenId)
{
    REQUEST(ARG(tokenId))
}
