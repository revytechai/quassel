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

#include "core.h"
#include "coreidentity.h"
#include "network.h"
#include "testglobal.h"

inline void expectNetworkEncodingRoundTrip(UserId userId)
{
    CoreIdentity identity{IdentityId{}};
    identity.setIdentityName("Default Encoding");
    NetworkInfo network;
    network.identity = Core::createIdentity(userId, identity);
    ASSERT_TRUE(network.identity.isValid());
    network.networkName = "Default Encoding";

    const auto expectStoredCodecs = [&] {
        const auto stored = Core::networks(userId);
        ASSERT_EQ(1u, stored.size());
        EXPECT_EQ(network.codecForEncoding, stored.front().codecForEncoding);
        EXPECT_EQ(network.codecForDecoding, stored.front().codecForDecoding);
        EXPECT_EQ(network.codecForServer, stored.front().codecForServer);
    };

    ASSERT_TRUE(Core::createNetwork(userId, network));
    expectStoredCodecs();

    network.codecForEncoding = "UTF-8";
    network.codecForDecoding = "ISO-8859-1";
    network.codecForServer = "ISO-8859-15";
    ASSERT_TRUE(Core::updateNetwork(userId, network));
    expectStoredCodecs();

    network.codecForDecoding.clear();
    ASSERT_TRUE(Core::updateNetwork(userId, network));
    expectStoredCodecs();

    network.codecForServer.clear();
    ASSERT_TRUE(Core::updateNetwork(userId, network));
    expectStoredCodecs();

    network.codecForEncoding.clear();
    ASSERT_TRUE(Core::updateNetwork(userId, network));
    expectStoredCodecs();
}
