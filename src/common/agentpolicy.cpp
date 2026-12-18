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

#include <algorithm>

#include <QRegularExpression>
#include <QSet>

#include "network.h"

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

bool AgentPolicy::allowsIrcCommand(const Network& network, const QString& command, const QStringList& parameters) const
{
    if (readOnly)
        return false;

    // These known commands do not send to a user or channel or administer
    // a channel. Unclassified IRC extensions and server operator commands
    // have no Agent policy grant.
    static const QSet<QString> networkCommands{"AWAY", "LIST", "NICK", "PING", "PONG", "QUIT", "SETNAME", "WHO", "WHOIS", "WHOWAS"};
    if (networkCommands.contains(command))
        return true;

    const bool messaging = command == "PRIVMSG" || command == "NOTICE" || command == "TAGMSG";
    const bool membership = command == "JOIN" || command == "PART";
    static const QSet<QString> moderationCommands{"INVITE", "KICK", "MODE", "TOPIC"};
    const bool moderation = moderationCommands.contains(command);
    if ((!messaging && !membership && !moderation) || (moderation && !allowChannelAdmin))
        return false;

    const auto targets = parameters.value(command == "INVITE" ? 1 : 0).split(',');
    return std::all_of(targets.cbegin(), targets.cend(), [&](QString target) {
        // Wildcards can be interpreted as host masks rather than channel names.
        if (target.isEmpty() || target.startsWith(':') || target.contains('*') || target.contains('?')
            || std::any_of(target.cbegin(), target.cend(), [](QChar c) { return c.isSpace() || c.isNull(); })) {
            return false;
        }

        bool channelTarget = false;
        for (qsizetype offset = 0; offset < target.size(); ++offset) {
            const QString leading(target.at(offset));
            if (target.size() - offset > 1 && network.isChannelName(leading)) {
                // A status prefix can also be a channel prefix. Require
                // permission for every interpretation of an ambiguous target.
                if (restrictToAllowedChannels && !isChannelAllowed(network.networkName(), target.mid(offset)))
                    return false;
                channelTarget = true;
            }
            if (!messaging || !network.isStatusMsg(leading))
                break;
        }
        if (channelTarget)
            return true;
        if (command == "MODE" && network.isMyNick(target))
            return true;

        // Private-message permission covers individual nicknames. Server
        // masks, wildcard targets and qualified remote recipients are excluded.
        static const QRegularExpression routedTarget(QStringLiteral(R"([$!%@])"));
        return messaging && allowPrivateMessages && !network.isChannelName(target) && !target.contains(routedTarget);
    });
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
