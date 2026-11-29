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

#include "adminmanager.h"

#include <QVariantList>

QVariantMap AdminUserInfo::toVariantMap() const
{
    QVariantMap map;
    map["userId"] = userId.toInt();
    map["username"] = username;
    map["authenticator"] = authenticator;
    map["accountType"] = static_cast<int>(accountType);
    map["isAdmin"] = isAdmin;
    map["sessionActive"] = sessionActive;
    map["activeMcpTokenCount"] = activeMcpTokenCount;
    map["agentPolicy"] = agentPolicy.toVariantMap();
    return map;
}

/* CPD-OFF -- DTO deserialization and comparison */
AdminUserInfo AdminUserInfo::fromVariantMap(const QVariantMap& map)
{
    AdminUserInfo info;
    info.userId = UserId(map.value("userId").toInt());
    info.username = map.value("username").toString();
    info.authenticator = map.value("authenticator").toString();
    info.accountType = static_cast<AccountType>(map.value("accountType").toInt());
    info.isAdmin = map.value("isAdmin").toBool();
    info.sessionActive = map.value("sessionActive").toBool();
    info.activeMcpTokenCount = map.value("activeMcpTokenCount").toInt();
    info.agentPolicy = AgentPolicy::fromVariantMap(map.value("agentPolicy").toMap());
    return info;
}

bool AdminUserInfo::operator==(const AdminUserInfo& other) const
{
    return userId == other.userId
        && username == other.username
        && authenticator == other.authenticator
        && accountType == other.accountType
        && isAdmin == other.isAdmin
        && sessionActive == other.sessionActive
        && activeMcpTokenCount == other.activeMcpTokenCount
        && agentPolicy == other.agentPolicy;
}
/* CPD-ON */

bool AdminUserInfo::operator!=(const AdminUserInfo& other) const
{
    return !(*this == other);
}

AdminManager::AdminManager(QObject* parent)
    : SyncableObject(parent)
{}

void AdminManager::setIsAdmin(bool admin)
{
    if (_isAdmin != admin) {
        _isAdmin = admin;
        SYNC(ARG(admin))
        emit isAdminSet(admin);
    }
}

QVariantMap AdminManager::initUsers() const
{
    QVariantMap map;
    map["isAdmin"] = _isAdmin;

    QVariantList list;
    for (const auto& user : _users) {
        list.append(user.toVariantMap());
    }
    map["users"] = list;
    return map;
}

void AdminManager::initSetUsers(const QVariantMap& map)
{
    _isAdmin = map.value("isAdmin").toBool();

    QList<AdminUserInfo> userList;
    const QVariantList list = map.value("users").toList();
    for (const auto& item : list) {
        userList.append(AdminUserInfo::fromVariantMap(item.toMap()));
    }
    setUsers(userList);
}

void AdminManager::setUsers(const QList<AdminUserInfo>& users)
{
    _users = users;
    emit usersUpdated();
}

void AdminManager::requestRefreshUsers()
{
    REQUEST(NO_ARG)
}

void AdminManager::requestCreateUser(const QString& username, const QString& password, int accountType, bool isAdmin, const QVariantMap& policyMap)
{
    REQUEST(ARG(username), ARG(password), ARG(accountType), ARG(isAdmin), ARG(policyMap))
}

void AdminManager::requestDeleteUser(UserId userId)
{
    REQUEST(ARG(userId))
}

void AdminManager::requestSetUserAdmin(UserId userId, bool isAdmin)
{
    REQUEST(ARG(userId), ARG(isAdmin))
}

void AdminManager::requestSetAccountType(UserId userId, int accountType)
{
    REQUEST(ARG(userId), ARG(accountType))
}

void AdminManager::requestSetAgentPolicy(UserId userId, const QVariantMap& policyMap)
{
    REQUEST(ARG(userId), ARG(policyMap))
}

void AdminManager::requestRevokeAllUserTokens(UserId userId)
{
    REQUEST(ARG(userId))
}

void AdminManager::requestStopUserSession(UserId userId)
{
    REQUEST(ARG(userId))
}
