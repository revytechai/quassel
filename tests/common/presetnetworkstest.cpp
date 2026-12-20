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

#include "presetnetworks.h"

#include <QDataStream>
#include <QIODevice>

#include "integrationtestsupport.h"
#include "testglobal.h"

#include "serializers/serializers.h"

TEST(PresetNetworksTest, DalnetUsesVerifiedTlsAndSurvivesTheCoreWireFormat)
{
    test::QuasselTestSupport::ensureInitialized(Quassel::ClientOnly);

    ASSERT_TRUE(PresetNetworks::names().contains("DALnet"));
    const auto preset = PresetNetworks::networkInfo("DALnet");
    EXPECT_EQ(preset.networkName, QStringLiteral("DALnet"));
    ASSERT_EQ(preset.serverList.size(), 3);
    EXPECT_EQ(preset.serverList.front().host, QStringLiteral("choopa.nj.us.dal.net"));

    QByteArray wire;
    QDataStream output(&wire, QIODevice::WriteOnly);
    output.setVersion(QDataStream::Qt_4_2);
    output << QVariantList{QVariant::fromValue(preset)};
    ASSERT_EQ(output.status(), QDataStream::Ok);

    QDataStream input(wire);
    input.setVersion(QDataStream::Qt_4_2);
    QVariantList decoded;
    ASSERT_TRUE(Serializers::deserialize(input, Quassel::Features{}, decoded));
    ASSERT_EQ(decoded.size(), 1);
    const auto info = decoded.first().value<NetworkInfo>();
    ASSERT_EQ(info.serverList, preset.serverList);

    for (const auto& server : info.serverList) {
        EXPECT_TRUE(server.host.endsWith(".dal.net"));
        EXPECT_EQ(server.port, 6697U);
        EXPECT_TRUE(server.useSsl);
        EXPECT_TRUE(server.sslVerify);
    }
}

TEST(PresetNetworksTest, OtherPresetsKeepTheirExistingTlsModes)
{
    test::QuasselTestSupport::ensureInitialized(Quassel::ClientOnly);

    ASSERT_TRUE(PresetNetworks::names().contains("euIRCnet"));
    const auto preset = PresetNetworks::networkInfo("euIRCnet");
    ASSERT_EQ(preset.serverList.size(), 2);
    EXPECT_TRUE(preset.serverList.at(0).useSsl);
    EXPECT_FALSE(preset.serverList.at(0).sslVerify);
    EXPECT_FALSE(preset.serverList.at(1).useSsl);
    EXPECT_FALSE(preset.serverList.at(1).sslVerify);
}
