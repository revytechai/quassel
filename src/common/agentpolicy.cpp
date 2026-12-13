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

#include "agentpolicy.h"

bool AgentPolicy::isChannelAllowed(const QString& networkName, const QString& channelName) const
{
    if (!restrictToAllowedChannels) {
        return true;
    }

    if (allowedChannels.isEmpty() || channelName.trimmed().isEmpty()) {
        return false;
    }

    const QString cleanChan = channelName.trimmed().toLower();
    const QString cleanNet = networkName.trimmed().toLower();

    for (const QString& rule : allowedChannels) {
        const QString trimmedRule = rule.trimmed().toLower();
        if (trimmedRule.isEmpty()) {
            continue;
        }

        int colonIndex = trimmedRule.indexOf(':');
        if (colonIndex != -1) {
            QString ruleNet = trimmedRule.left(colonIndex).trimmed();
            QString ruleChan = trimmedRule.mid(colonIndex + 1).trimmed();
            if (ruleNet == cleanNet && ruleChan == cleanChan) {
                return true;
            }
        }
        else {
            if (trimmedRule == cleanChan) {
                return true;
            }
        }
    }

    return false;
}

QVariantMap AgentPolicy::toVariantMap() const
{
    QVariantMap map;
    map["allowedChannels"] = allowedChannels;
    map["restrictToAllowedChannels"] = restrictToAllowedChannels;
    map["allowPrivateMessages"] = allowPrivateMessages;
    map["allowNetworkModification"] = allowNetworkModification;
    map["allowChannelAdmin"] = allowChannelAdmin;
    map["readOnly"] = readOnly;
    map["maxMessagesPerMinute"] = maxMessagesPerMinute;
    return map;
}

AgentPolicy AgentPolicy::fromVariantMap(const QVariantMap& map)
{
    AgentPolicy policy;
    if (map.contains("allowedChannels")) {
        policy.allowedChannels = map.value("allowedChannels").toStringList();
    }
    if (map.contains("restrictToAllowedChannels")) {
        policy.restrictToAllowedChannels = map.value("restrictToAllowedChannels").toBool();
    }
    if (map.contains("allowPrivateMessages")) {
        policy.allowPrivateMessages = map.value("allowPrivateMessages").toBool();
    }
    if (map.contains("allowNetworkModification")) {
        policy.allowNetworkModification = map.value("allowNetworkModification").toBool();
    }
    if (map.contains("allowChannelAdmin")) {
        policy.allowChannelAdmin = map.value("allowChannelAdmin").toBool();
    }
    if (map.contains("readOnly")) {
        policy.readOnly = map.value("readOnly").toBool();
    }
    if (map.contains("maxMessagesPerMinute")) {
        policy.maxMessagesPerMinute = map.value("maxMessagesPerMinute").toInt();
    }
    return policy;
}

bool AgentPolicy::operator==(const AgentPolicy& other) const
{
    return allowedChannels == other.allowedChannels
        && restrictToAllowedChannels == other.restrictToAllowedChannels
        && allowPrivateMessages == other.allowPrivateMessages
        && allowNetworkModification == other.allowNetworkModification
        && allowChannelAdmin == other.allowChannelAdmin
        && readOnly == other.readOnly
        && maxMessagesPerMinute == other.maxMessagesPerMinute;
}

bool AgentPolicy::operator!=(const AgentPolicy& other) const
{
    return !(*this == other);
}

QDataStream& operator<<(QDataStream& out, const AgentPolicy& policy)
{
    out << policy.toVariantMap();
    return out;
}

QDataStream& operator>>(QDataStream& in, AgentPolicy& policy)
{
    QVariantMap map;
    in >> map;
    policy = AgentPolicy::fromVariantMap(map);
    return in;
}
