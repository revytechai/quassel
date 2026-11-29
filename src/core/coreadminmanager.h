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

#include "adminmanager.h"
#include "types.h"

class CoreSession;

class CoreAdminManager : public AdminManager
{
    Q_OBJECT

public:
    explicit CoreAdminManager(CoreSession* parent);

    void refreshUsers();

public slots:
    void requestRefreshUsers() override;
    void requestCreateUser(const QString& username, const QString& password, int accountType, bool isAdmin, const QVariantMap& policyMap) override;
    void requestDeleteUser(UserId userId) override;
    void requestSetUserAdmin(UserId userId, bool isAdmin) override;
    void requestSetAccountType(UserId userId, int accountType) override;
    void requestSetAgentPolicy(UserId userId, const QVariantMap& policyMap) override;
    void requestRevokeAllUserTokens(UserId userId) override;
    void requestStopUserSession(UserId userId) override;

private:
    CoreSession* _coreSession{nullptr};

    bool checkAdmin();
};
