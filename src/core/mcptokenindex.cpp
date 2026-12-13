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

#include "mcptokenindex.h"

#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QReadLocker>
#include <QVariantList>
#include <QWriteLocker>

#include "core.h"

McpTokenIndex::McpTokenIndex(QObject* parent)
    : QObject(parent)
{}

QString McpTokenIndex::generateRawToken()
{
    quint32 words[8];
    QRandomGenerator::system()->fillRange(words, 8);
    QByteArray bytes(reinterpret_cast<const char*>(words), sizeof(words));
    return QStringLiteral("qmcp_") + QString::fromLatin1(bytes.toHex());
}

QByteArray McpTokenIndex::generateSalt()
{
    quint32 words[4];
    QRandomGenerator::system()->fillRange(words, 4);
    return QByteArray(reinterpret_cast<const char*>(words), sizeof(words));
}

QByteArray McpTokenIndex::hashToken(const QByteArray& salt, const QString& rawToken)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(salt);
    hash.addData(rawToken.toUtf8());
    return hash.result();
}

bool McpTokenIndex::constantTimeEquals(const QByteArray& a, const QByteArray& b)
{
    if (a.size() != b.size() || a.isEmpty()) {
        return false;
    }
    int diff = 0;
    for (int i = 0; i < a.size(); ++i) {
        diff |= (static_cast<unsigned char>(a.at(i)) ^ static_cast<unsigned char>(b.at(i)));
    }
    return diff == 0;
}

McpTokenIndex::IndexRecord McpTokenIndex::parseRecord(UserId uid, const QVariantMap& map) const
{
    IndexRecord rec;
    rec.id = map.value("id").toString();
    rec.userId = uid;
    rec.name = map.value("name").toString();
    rec.prefix = map.value("prefix").toString();
    rec.salt = QByteArray::fromHex(map.value("saltHex").toByteArray());
    rec.digest = QByteArray::fromHex(map.value("digestHex").toByteArray());
    rec.scopes = map.value("scopes").toUInt();
    rec.createdAt = map.value("createdAt").toDateTime();
    rec.expiresAt = map.value("expiresAt").toDateTime();
    rec.lastUsedAt = map.value("lastUsedAt").toDateTime();
    rec.revoked = map.value("revoked").toBool();
    return rec;
}

void McpTokenIndex::reloadFromStorage()
{
    QWriteLocker locker(&_lock);
    _prefixIndex.clear();

    if (!Core::instance()) {
        return;
    }

    const auto allUsers = Core::instance()->storage()->getAllAuthUserNames();
    for (auto it = allUsers.constBegin(); it != allUsers.constEnd(); ++it) {
        const UserId uid = it.key();
        const QVariantList tokenList = Core::getUserSetting(uid, "McpTokens", QVariantList()).toList();
        for (const auto& item : tokenList) {
            const IndexRecord rec = parseRecord(uid, item.toMap());
            if (!rec.prefix.isEmpty() && !rec.digest.isEmpty()) {
                _prefixIndex[rec.prefix].append(rec);
            }
        }
    }
}

void McpTokenIndex::reloadUser(UserId uid)
{
    if (!uid.isValid() || !Core::instance()) {
        return;
    }

    QWriteLocker locker(&_lock);

    // Remove old records for this user
    for (auto it = _prefixIndex.begin(); it != _prefixIndex.end(); ) {
        auto& list = it.value();
        list.removeIf([uid](const IndexRecord& r) { return r.userId == uid; });
        if (list.isEmpty()) {
            it = _prefixIndex.erase(it);
        }
        else {
            ++it;
        }
    }

    // Load fresh records
    const QVariantList tokenList = Core::getUserSetting(uid, "McpTokens", QVariantList()).toList();
    for (const auto& item : tokenList) {
        const IndexRecord rec = parseRecord(uid, item.toMap());
        if (!rec.prefix.isEmpty() && !rec.digest.isEmpty()) {
            _prefixIndex[rec.prefix].append(rec);
        }
    }
}

void McpTokenIndex::removeUser(UserId uid)
{
    QWriteLocker locker(&_lock);
    for (auto it = _prefixIndex.begin(); it != _prefixIndex.end(); ) {
        auto& list = it.value();
        list.removeIf([uid](const IndexRecord& r) { return r.userId == uid; });
        if (list.isEmpty()) {
            it = _prefixIndex.erase(it);
        }
        else {
            ++it;
        }
    }
}

std::optional<McpAuthContext> McpTokenIndex::authenticate(const QString& rawBearerToken)
{
    const QString clean = rawBearerToken.trimmed();
    if (clean.length() < 13 || !clean.startsWith(QLatin1String("qmcp_"))) {
        return std::nullopt;
    }

    const QString prefix = clean.left(13);
    const QDateTime now = QDateTime::currentDateTimeUtc();

    QReadLocker locker(&_lock);
    auto it = _prefixIndex.constFind(prefix);
    if (it == _prefixIndex.constEnd()) {
        return std::nullopt;
    }

    for (const IndexRecord& rec : it.value()) {
        if (rec.revoked) {
            continue;
        }
        if (rec.expiresAt.isValid() && rec.expiresAt <= now) {
            continue;
        }

        const QByteArray candidateDigest = hashToken(rec.salt, clean);
        if (constantTimeEquals(candidateDigest, rec.digest)) {
            McpAuthContext ctx;
            ctx.userId = rec.userId;
            ctx.tokenId = rec.id;
            ctx.tokenPrefix = rec.prefix;
            ctx.scopes = McpTokenScopes(rec.scopes);
            ctx.isAdmin = Core::isUserAdmin(rec.userId);
            ctx.accountType = Core::accountType(rec.userId);

            if (Core::instance() && Core::instance()->storage()) {
                const auto allUsers = Core::instance()->storage()->getAllAuthUserNames();
                ctx.username = allUsers.value(rec.userId, QStringLiteral("user-%1").arg(rec.userId.toInt()));
            }

            return ctx;
        }
    }

    return std::nullopt;
}
