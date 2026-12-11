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

#include "mcptokenmanager.h"
#include "types.h"

class CORE_EXPORT CoreMcpTokenManager : public McpTokenManager
{
    Q_OBJECT

public:
    explicit CoreMcpTokenManager(UserId userId, QObject* parent = nullptr);

    UserId userId() const { return _userId; }

public slots:
    void requestCreateToken(const QString& name, uint32_t scopes, int expiryDays) override;
    QVariantMap requestCreateTokenWithReply(const QString& name, uint scopes, int expiryDays) override;
    void requestRevokeToken(const QString& tokenId) override;

    void refreshSettings();

private:
    QVariantMap createToken(const QString& name, uint32_t scopes, int expiryDays);
    void loadTokens();
    void saveTokens(const QVariantList& rawList);

    UserId _userId;
    QVariantList _persistedTokens;
};
