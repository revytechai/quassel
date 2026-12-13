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

#include "coreadminmanager.h"

#include "core.h"
#include "coresession.h"
#include "mcptokenindex.h"
#include "storage.h"

CoreAdminManager::CoreAdminManager(CoreSession* parent)
    : AdminManager(parent)
    , _coreSession{parent}
{
    if (_coreSession) {
        setIsAdmin(Core::isUserAdmin(_coreSession->user()));
        if (isAdmin()) {
            refreshUsers();
        }
    }
}

bool CoreAdminManager::checkAdmin()
{
    if (!_coreSession || !Core::isUserAdmin(_coreSession->user())) {
        emit adminActionFailed(tr("Permission denied: administrator privileges required."));
        return false;
    }
    return true;
}

void CoreAdminManager::refreshUsers()
{
    if (!_coreSession || !Core::isUserAdmin(_coreSession->user())) {
        setIsAdmin(false);
        _users.clear();
        emit usersUpdated();
        return;
    }

    setIsAdmin(true);

    if (!Core::instance() || !Core::instance()->storage()) {
        return;
    }

    const QMap<UserId, QString> allUsers = Core::instance()->storage()->getAllAuthUserNames();
    const QList<UserId> activeList = Core::instance()->activeSessionUsers();
    const QSet<UserId> activeUsers(activeList.begin(), activeList.end());

    QList<AdminUserInfo> userList;
    userList.reserve(allUsers.size());

    for (auto it = allUsers.constBegin(); it != allUsers.constEnd(); ++it) {
        const UserId uid = it.key();
        const QString& uname = it.value();

        AdminUserInfo info;
        info.userId = uid;
        info.username = uname;
        info.authenticator = Core::instance()->storage()->getUserAuthenticator(uid);
        info.accountType = Core::accountType(uid);
        info.isAdmin = Core::isUserAdmin(uid);
        info.sessionActive = activeUsers.contains(uid);

        int tokenCount = 0;
        const QVariantList tokens = Core::getUserSetting(uid, QStringLiteral("McpTokens"), QVariantList()).toList();
        for (const auto& t : tokens) {
            if (!t.toMap().value(QStringLiteral("revoked")).toBool()) {
                tokenCount++;
            }
        }
        info.activeMcpTokenCount = tokenCount;
        info.agentPolicy = Core::agentPolicy(uid);

        userList.append(info);
    }

    setUsers(userList);
}

void CoreAdminManager::requestRefreshUsers()
{
    if (checkAdmin()) {
        refreshUsers();
    }
}

void CoreAdminManager::requestCreateUser(const QString& username, const QString& password, int accountType, bool isAdmin, const QVariantMap& policyMap)
{
    if (!checkAdmin()) {
        return;
    }

    const QString cleanUser = username.trimmed();
    if (cleanUser.isEmpty()) {
        emit adminActionFailed(tr("Username cannot be empty."));
        return;
    }

    if (password.isEmpty()) {
        emit adminActionFailed(tr("Password cannot be empty."));
        return;
    }

    const auto type = static_cast<AccountType>(accountType);
    if (type == AccountType::Agent && isAdmin) {
        emit adminActionFailed(tr("Agent accounts cannot be granted administrator privileges."));
        return;
    }

    const UserId newUid = Core::addUser(cleanUser, password);
    if (!newUid.isValid()) {
        emit adminActionFailed(tr("Failed to create user. The username might already exist."));
        return;
    }

    Core::setAccountType(newUid, type);
    Core::setAgentPolicy(newUid, AgentPolicy::fromVariantMap(policyMap));
    if (isAdmin) {
        Core::setUserAdmin(newUid, true);
    }

    refreshUsers();
}

void CoreAdminManager::requestDeleteUser(UserId userId)
{
    if (!checkAdmin()) {
        return;
    }

    if (userId == _coreSession->user()) {
        emit adminActionFailed(tr("Cannot delete your own user account."));
        return;
    }

    if (Core::isUserAdmin(userId)) {
        if (!Core::setUserAdmin(userId, false)) {
            emit adminActionFailed(tr("Cannot delete the last administrator."));
            return;
        }
    }

    if (Core::instance()) {
        Core::instance()->stopSession(userId);
    }

    if (Core::instance() && Core::instance()->storage()) {
        Core::instance()->storage()->delUser(userId);
    }

    if (Core::instance() && Core::instance()->mcpTokenIndex()) {
        Core::instance()->mcpTokenIndex()->removeUser(userId);
    }

    refreshUsers();
}

void CoreAdminManager::requestSetUserAdmin(UserId userId, bool isAdmin)
{
    if (!checkAdmin()) {
        return;
    }

    if (isAdmin && Core::accountType(userId) == AccountType::Agent) {
        emit adminActionFailed(tr("Agent accounts cannot be granted administrator privileges."));
        return;
    }

    if (!Core::setUserAdmin(userId, isAdmin)) {
        emit adminActionFailed(tr("Cannot remove administrator privileges from the last administrator."));
        return;
    }

    refreshUsers();
}

void CoreAdminManager::requestSetAccountType(UserId userId, int accountType)
{
    if (!checkAdmin()) {
        return;
    }

    const auto type = static_cast<AccountType>(accountType);
    if (type == AccountType::Agent && Core::isUserAdmin(userId)) {
        emit adminActionFailed(tr("Cannot convert an administrator to an agent account. Demote first."));
        return;
    }

    Core::setAccountType(userId, type);
    refreshUsers();
}

void CoreAdminManager::requestSetAgentPolicy(UserId userId, const QVariantMap& policyMap)
{
    if (!checkAdmin()) {
        return;
    }

    Core::setAgentPolicy(userId, AgentPolicy::fromVariantMap(policyMap));
    refreshUsers();
}

void CoreAdminManager::requestRevokeAllUserTokens(UserId userId)
{
    if (!checkAdmin()) {
        return;
    }

    const QVariantList current = Core::getUserSetting(userId, QStringLiteral("McpTokens"), QVariantList()).toList();
    QVariantList updated;
    for (const auto& item : current) {
        QVariantMap map = item.toMap();
        map[QStringLiteral("revoked")] = true;
        updated.append(map);
    }

    Core::setUserSetting(userId, QStringLiteral("McpTokens"), updated);

    if (Core::instance() && Core::instance()->mcpTokenIndex()) {
        Core::instance()->mcpTokenIndex()->reloadUser(userId);
    }

    refreshUsers();
}

void CoreAdminManager::requestStopUserSession(UserId userId)
{
    if (!checkAdmin()) {
        return;
    }

    if (Core::instance()) {
        Core::instance()->stopSession(userId);
    }
    refreshUsers();
}
