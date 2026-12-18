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

#include "testglobal.h"

#include <QIODevice>

#include "agentpolicy.h"
#include "network.h"

TEST(AgentPolicyTest, restrictsAllIrcRecipientsAndRecognizesChannelStatusTargets)
{
    Network network(NetworkId{1});
    network.setNetworkName("ExampleNet");
    network.addSupport("STATUSMSG", "@+&");
    AgentPolicy policy;
    policy.allowedChannels = {"ExampleNet:#public", "#general", "&local"};

    EXPECT_TRUE(policy.allowsIrcCommand(network, "PRIVMSG", {"@#public,#general", "hello"}));
    EXPECT_TRUE(policy.allowsIrcCommand(network, "NOTICE", {"@&local", "hello"}));
    EXPECT_FALSE(policy.allowsIrcCommand(network, "PRIVMSG", {"+#public", "hello"}));
    EXPECT_FALSE(policy.allowsIrcCommand(network, "PRIVMSG", {"@+#public", "hello"}));
    EXPECT_FALSE(policy.allowsIrcCommand(network, "NOTICE", {"#public,#staff", "hello"}));
    EXPECT_TRUE(policy.allowsIrcCommand(network, "JOIN", {"#general,#public"}));
    EXPECT_FALSE(policy.allowsIrcCommand(network, "JOIN", {"#general,#staff"}));
    EXPECT_FALSE(policy.allowsIrcCommand(network, "PRIVMSG", {"nickname", "hello"}));

    policy.allowPrivateMessages = true;
    EXPECT_TRUE(policy.allowsIrcCommand(network, "PRIVMSG", {"nickname", "hello"}));
    EXPECT_FALSE(policy.allowsIrcCommand(network, "PRIVMSG", {"nickname@example.net", "hello"}));
}

TEST(AgentPolicyTest, requiresChannelAdministrationForModeration)
{
    Network network(NetworkId{1});
    AgentPolicy policy;
    policy.allowedChannels = {"#general"};
    EXPECT_FALSE(policy.allowsIrcCommand(network, "MODE", {"#general", "+m"}));

    policy.allowChannelAdmin = true;
    EXPECT_TRUE(policy.allowsIrcCommand(network, "MODE", {"#general", "+m"}));
    EXPECT_TRUE(policy.allowsIrcCommand(network, "INVITE", {"nickname", "#general"}));
    EXPECT_FALSE(policy.allowsIrcCommand(network, "INVITE", {"nickname", "#staff"}));
    EXPECT_FALSE(policy.allowsIrcCommand(network, "UNKNOWN", {}));

    policy.readOnly = true;
    EXPECT_FALSE(policy.allowsIrcCommand(network, "MODE", {"#general", "+m"}));
}

TEST(AgentPolicyTest, UnrestrictedAllowsAll)
{
    AgentPolicy policy;
    policy.restrictToAllowedChannels = false;
    policy.allowedChannels = {"#ops"};

    EXPECT_TRUE(policy.isChannelAllowed("Libera", "#ops"));
    EXPECT_TRUE(policy.isChannelAllowed("Libera", "#random"));
    EXPECT_TRUE(policy.isChannelAllowed("OFTC", "#secret"));
}

TEST(AgentPolicyTest, RestrictedChannelMatching)
{
    AgentPolicy policy;
    policy.restrictToAllowedChannels = true;
    policy.allowedChannels = {"#ops", "Libera:#ci", "#security"};

    // Wildcard network rules match case-insensitively
    EXPECT_TRUE(policy.isChannelAllowed("Libera", "#ops"));
    EXPECT_TRUE(policy.isChannelAllowed("OFTC", "#OPS"));
    EXPECT_TRUE(policy.isChannelAllowed("Libera", "#SECURITY"));

    // Network-scoped rules match only on that network
    EXPECT_TRUE(policy.isChannelAllowed("Libera", "#ci"));
    EXPECT_TRUE(policy.isChannelAllowed("libera", "#CI"));
    EXPECT_FALSE(policy.isChannelAllowed("OFTC", "#ci"));

    // Channels not in list are denied
    EXPECT_FALSE(policy.isChannelAllowed("Libera", "#general"));
    EXPECT_FALSE(policy.isChannelAllowed("Libera", ""));
}

TEST(AgentPolicyTest, EmptyAllowlistDeniesAll)
{
    AgentPolicy policy;
    policy.restrictToAllowedChannels = true;
    policy.allowedChannels.clear();

    EXPECT_FALSE(policy.isChannelAllowed("Libera", "#ops"));
    EXPECT_FALSE(policy.isChannelAllowed("Libera", "#general"));
}

TEST(AgentPolicyTest, VariantMapSerializationRoundtrip)
{
    AgentPolicy policy;
    policy.allowedChannels = {"#ops", "Libera:#dev"};
    policy.restrictToAllowedChannels = true;
    policy.allowPrivateMessages = true;
    policy.allowNetworkModification = false;
    policy.allowChannelAdmin = true;
    policy.readOnly = false;
    policy.maxMessagesPerMinute = 42;

    QVariantMap map = policy.toVariantMap();
    AgentPolicy restored = AgentPolicy::fromVariantMap(map);

    EXPECT_EQ(policy, restored);
    EXPECT_EQ(restored.maxMessagesPerMinute, 42);
    EXPECT_TRUE(restored.allowPrivateMessages);
    EXPECT_TRUE(restored.allowChannelAdmin);
    EXPECT_FALSE(restored.allowNetworkModification);
}

TEST(AgentPolicyTest, DataStreamSerializationRoundtrip)
{
    AgentPolicy policy;
    policy.allowedChannels = {"#ops"};
    policy.readOnly = true;

    QByteArray bytes;
    QDataStream out(&bytes, QIODevice::WriteOnly);
    out << policy;

    AgentPolicy restored;
    QDataStream in(&bytes, QIODevice::ReadOnly);
    in >> restored;

    EXPECT_EQ(policy, restored);
    EXPECT_TRUE(restored.readOnly);
}
