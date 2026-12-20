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

#include "favouritechannels.h"

#include <memory>

#include <QListWidget>
#include <QMenu>
#include <QSignalSpy>

#include "client.h"
#include "integrationtestsupport.h"
#include "networkmodel.h"
#include "qtuisettings.h"
#include "testglobal.h"

class FavouriteChannelsTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        test::QuasselTestSupport::ensureInitialized(Quassel::ClientOnly);
        _client = std::make_unique<Client>(test::QuasselTestSupport::createTestUi());
    }

    static void TearDownTestSuite() { _client.reset(); }

    void SetUp() override
    {
        QtUiSettings settings("FavouriteChannels");
        settings.remove("1");
        settings.remove("2");
    }

    static void addChannel(NetworkModel& model, int buffer, int network)
    {
        model.bufferUpdated(BufferInfo(BufferId(buffer), NetworkId(network), BufferInfo::ChannelBuffer, 0, QString("#channel%1").arg(buffer)));
    }

    static QList<int> displayed(const FavouriteChannels& dock)
    {
        QList<int> ids;
        const auto* list = dock.findChild<QListWidget*>();
        for (int row = 0; row < list->count(); ++row)
            ids.append(list->item(row)->data(Qt::UserRole).toInt());
        return ids;
    }

    static inline std::unique_ptr<Client> _client;
};

TEST_F(FavouriteChannelsTest, PinsOnlyChannelsThroughContextMenuAndOpensRepeatedClicks)
{
    NetworkModel model;
    addChannel(model, 10, 1);
    model.bufferUpdated(BufferInfo(BufferId(20), NetworkId(1), BufferInfo::QueryBuffer, 0, "nick"));
    FavouriteChannels dock(&model);
    dock.setAccount(1);
    QMenu menu;
    dock.addChannelAction(&menu, BufferId(20));
    dock.addChannelAction(&menu, BufferId(99));
    ASSERT_TRUE(menu.actions().isEmpty());
    dock.addChannelAction(&menu, BufferId(10));
    ASSERT_EQ(menu.actions().size(), 1);
    menu.actions().first()->trigger();
    dock.setFavourite(BufferId(10), true);
    EXPECT_EQ(displayed(dock), QList<int>{10});
    EXPECT_FALSE(dock.isHidden());

    auto* list = dock.findChild<QListWidget*>();
    QSignalSpy selection(&dock, &FavouriteChannels::channelSelected);
    list->itemClicked(list->item(0));
    list->itemClicked(list->item(0));
    ASSERT_EQ(selection.size(), 2);
    EXPECT_EQ(qvariant_cast<BufferId>(selection.last().at(0)), BufferId(10));

    QMenu unpin;
    dock.addChannelAction(&unpin, BufferId(10));
    ASSERT_EQ(unpin.actions().size(), 1);
    unpin.actions().first()->trigger();
    EXPECT_TRUE(displayed(dock).isEmpty());
    EXPECT_TRUE(dock.isHidden());
}

TEST_F(FavouriteChannelsTest, OrdersAcrossNetworksPersistsAndIsolatesAccounts)
{
    NetworkModel model;
    addChannel(model, 10, 1);
    addChannel(model, 20, 2);
    addChannel(model, 30, 2);
    FavouriteChannels dock(&model);
    dock.setAccount(1);
    for (int id : {10, 20, 30})
        dock.setFavourite(BufferId(id), true);

    for (int repeat = 0; repeat < 100; ++repeat) {
        dock.moveFavourite(BufferId(10), -1);
        dock.moveFavourite(BufferId(30), 1);
        dock.moveFavourite(BufferId(99), -1);
        dock.moveFavourite(BufferId(20), 0);
        EXPECT_EQ(displayed(dock), (QList<int>{10, 20, 30}));
        dock.moveFavourite(BufferId(30), -1);
        dock.moveFavourite(BufferId(30), -1);
        EXPECT_EQ(displayed(dock), (QList<int>{30, 10, 20}));
        dock.moveFavourite(BufferId(30), 1);
        dock.moveFavourite(BufferId(30), 1);
    }
    dock.moveFavourite(BufferId(20), -1);

    dock.setAccount(2);
    EXPECT_TRUE(displayed(dock).isEmpty());
    dock.setFavourite(BufferId(30), true);
    dock.setAccount(-1);
    EXPECT_TRUE(displayed(dock).isEmpty());

    FavouriteChannels reopened(&model);
    reopened.setAccount(1);
    EXPECT_EQ(displayed(reopened), (QList<int>{20, 10, 30}));
    reopened.setAccount(2);
    EXPECT_EQ(displayed(reopened), QList<int>{30});
}

TEST_F(FavouriteChannelsTest, RetainsTemporarilyMissingChannelsAndIgnoresDuplicateSettings)
{
    QtUiSettings("FavouriteChannels").setValue("1", QVariantList{10, 20, 10, -1, 30});
    NetworkModel model;
    addChannel(model, 10, 1);
    addChannel(model, 30, 2);
    FavouriteChannels dock(&model);
    dock.setAccount(1);
    EXPECT_EQ(displayed(dock), (QList<int>{10, 30}));
    dock.moveFavourite(BufferId(30), -1);
    EXPECT_EQ(displayed(dock), (QList<int>{30, 10}));

    addChannel(model, 20, 1);
    EXPECT_EQ(displayed(dock), (QList<int>{30, 20, 10}));
    model.removeBuffer(BufferId(20));
    EXPECT_EQ(displayed(dock), (QList<int>{30, 10}));
    addChannel(model, 20, 1);
    EXPECT_EQ(displayed(dock), (QList<int>{30, 20, 10}));
}
