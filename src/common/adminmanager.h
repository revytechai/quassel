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

#include <QList>
#include <QString>
#include <QVariantMap>

#include "agentpolicy.h"
#include "syncableobject.h"
#include "types.h"

struct COMMON_EXPORT AdminUserInfo
{
    UserId userId;
    QString username;
    QString authenticator;
    AccountType accountType{AccountType::Human};
    bool isAdmin{false};
    bool sessionActive{false};
    int activeMcpTokenCount{0};
    AgentPolicy agentPolicy;

    QVariantMap toVariantMap() const;
    static AdminUserInfo fromVariantMap(const QVariantMap& map);

    bool operator==(const AdminUserInfo& other) const;
    bool operator!=(const AdminUserInfo& other) const;
};

class COMMON_EXPORT AdminManager : public SyncableObject
{
    Q_OBJECT
    SYNCABLE_OBJECT

    Q_PROPERTY(bool isAdmin READ isAdmin WRITE setIsAdmin)

public:
    explicit AdminManager(QObject* parent = nullptr);

    bool isAdmin() const { return _isAdmin; }
    const QList<AdminUserInfo>& users() const { return _users; }

    QVariantMap initUsers() const;
    void initSetUsers(const QVariantMap& map);

public slots:
    void setIsAdmin(bool admin);

    virtual void requestRefreshUsers();
    virtual void requestCreateUser(const QString& username, const QString& password, int accountType, bool isAdmin, const QVariantMap& policyMap);
    virtual void requestDeleteUser(UserId userId);
    virtual void requestSetUserAdmin(UserId userId, bool isAdmin);
    virtual void requestSetAccountType(UserId userId, int accountType);
    virtual void requestSetAgentPolicy(UserId userId, const QVariantMap& policyMap);
    virtual void requestRevokeAllUserTokens(UserId userId);
    virtual void requestStopUserSession(UserId userId);

signals:
    void isAdminSet(bool admin);
    void usersUpdated();
    void adminActionFailed(const QString& errorMessage);

protected:
    void setUsers(const QList<AdminUserInfo>& users);

    bool _isAdmin{false};
    QList<AdminUserInfo> _users;
};

Q_DECLARE_METATYPE(AdminUserInfo)
