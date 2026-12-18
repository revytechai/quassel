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

#include <QDataStream>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVariantMap>

class Network;

enum class AccountType : uint8_t
{
    Human = 0,
    Agent = 1
};

struct COMMON_EXPORT AgentPolicy
{
    QStringList allowedChannels;
    bool restrictToAllowedChannels{true};
    bool allowPrivateMessages{false};
    bool allowNetworkModification{false};
    bool allowChannelAdmin{false};
    bool readOnly{false};
    int maxMessagesPerMinute{20};

    bool isChannelAllowed(const QString& networkName, const QString& channelName) const;
    bool allowsIrcCommand(const Network& network, const QString& command, const QStringList& parameters) const;

    QVariantMap toVariantMap() const;
    static AgentPolicy fromVariantMap(const QVariantMap& map);

    bool operator==(const AgentPolicy& other) const;
    bool operator!=(const AgentPolicy& other) const;
};

COMMON_EXPORT QDataStream& operator<<(QDataStream& out, const AgentPolicy& policy);
COMMON_EXPORT QDataStream& operator>>(QDataStream& in, AgentPolicy& policy);

Q_DECLARE_METATYPE(AccountType)
Q_DECLARE_METATYPE(AgentPolicy)
