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

#include <QTimer>

#include "client.h"
#include "integrationtestsupport.h"
#include "network.h"
#include "savenetworksdlg.h"
#include "testglobal.h"

TEST(NetworkSettingsTest, ConfirmsOnlyMatchingNetworkChanges)
{
    test::QuasselTestSupport::ensureInitialized(Quassel::ClientOnly);
    Client client(test::QuasselTestSupport::createTestUi());

    NetworkInfo creation;
    creation.networkName = "Unconfirmed Test Network";
    {
        SaveNetworksDlg waiting({}, {}, {NetworkId(2)});
        QTimer::singleShot(0, &client, [&waiting, &client] {
            emit client.networkRemoved(NetworkId(1));
            EXPECT_TRUE(waiting.isVisible());
            emit client.disconnected();
            emit client.networkRemoved(NetworkId(2));
        });
        EXPECT_EQ(waiting.exec(), SaveNetworksDlg::Disconnected);
    }

    {
        SaveNetworksDlg noReply({creation}, {}, {});
        // Keep the test bounded even if the dialog loses its own timeout.
        QTimer::singleShot(18000, &noReply, &QDialog::reject);
        EXPECT_EQ(noReply.exec(), SaveNetworksDlg::TimedOut);
    }

    auto* network = new Network(NetworkId(3), &client);
    NetworkInfo original;
    original.networkName = "Original Test Network";
    network->setNetworkInfo(Client::networkInfoForCore(original));
    Client::addNetwork(network);
    auto requested = network->networkInfo();
    requested.networkName = "Updated Test Network";
    requested.useRandomServer = true;
    requested.skipCaps = {"sts", "server-time"};
    SaveNetworksDlg updating({}, {requested}, {});

    QTimer::singleShot(10, &updating, [&updating, network, requested] {
        emit network->updatedRemotely();
        EXPECT_TRUE(updating.isVisible());
        network->setNetworkName(requested.networkName);
        emit network->updatedRemotely();
        EXPECT_TRUE(updating.isVisible());
        network->setUseRandomServer(requested.useRandomServer);
        emit network->updatedRemotely();
        EXPECT_TRUE(updating.isVisible());
        network->setSkipCaps(requested.skipCaps);
        emit network->updatedRemotely();
    });
    QTimer::singleShot(1000, &updating, &QDialog::reject);
    EXPECT_EQ(updating.exec(), QDialog::Accepted);

    creation.networkId = NetworkId(-1);
    creation.serverList << Network::Server("irc.example.org", 6697, QString(), true, true);
    SaveNetworksDlg creating({creation}, {}, {});
    QTimer::singleShot(10, &creating, [&client, &creating, creation] {
        auto* unrelated = new Network(NetworkId(4), &client);
        const auto expected = Client::networkInfoForCore(creation);
        auto other = expected;
        other.serverList.front().host = "other.example.org";
        unrelated->setNetworkInfo(other);
        unrelated->setInitialized();
        Client::addNetwork(unrelated);
        EXPECT_TRUE(creating.isVisible());

        auto* matching = new Network(NetworkId(5), &client);
        Client::addNetwork(matching);
        matching->setNetworkInfo(expected);
        EXPECT_TRUE(creating.isVisible());
        matching->setInitialized();
    });
    QTimer::singleShot(1000, &creating, &QDialog::reject);
    EXPECT_EQ(creating.exec(), QDialog::Accepted);
}
