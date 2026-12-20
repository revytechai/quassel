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

#include <QLayout>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QSignalSpy>
#include <QTest>

#include "bufferview.h"
#include "bufferviewconfig.h"
#include "client.h"
#include "clientsettings.h"
#include "coreaccount.h"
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

    static CoreAccount remoteAccount(int id, const QUuid& uuid = QUuid::createUuid())
    {
        CoreAccount account(AccountId{id});
        account.setUuid(uuid);
        return account;
    }

    const CoreAccount _first = remoteAccount(1);
    const CoreAccount _second = remoteAccount(2);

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
    dock.setAccount(_first);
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
    dock.setAccount(_first);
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

    dock.setAccount(_second);
    EXPECT_TRUE(displayed(dock).isEmpty());
    dock.setFavourite(BufferId(30), true);
    dock.setAccount({});
    EXPECT_TRUE(displayed(dock).isEmpty());

    FavouriteChannels reopened(&model);
    reopened.setAccount(_first);
    EXPECT_EQ(displayed(reopened), (QList<int>{20, 10, 30}));
    reopened.setAccount(_second);
    EXPECT_EQ(displayed(reopened), QList<int>{30});
}

TEST_F(FavouriteChannelsTest, RetainsTemporarilyMissingChannelsAndIgnoresDuplicateSettings)
{
    QtUiSettings("FavouriteChannels").setValue(_first.uuid().toString(QUuid::WithoutBraces), QVariantList{10, 20, 10, -1, 30});
    NetworkModel model;
    addChannel(model, 10, 1);
    addChannel(model, 30, 2);
    FavouriteChannels dock(&model);
    dock.setAccount(_first);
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

TEST_F(FavouriteChannelsTest, StaleSessionDoesNotRecreateAnAccountOrPopulateItsReplacement)
{
    NetworkModel model;
    addChannel(model, 10, 1);
    const QList<AccountId> originalAccounts = CoreAccountSettings().knownAccounts();
    FavouriteChannels oldSession(&model);
    oldSession.setAccount(_first);
    oldSession.setFavourite(BufferId(10), true);

    FavouriteChannels newSession(&model);
    newSession.setAccount(remoteAccount(_first.accountId().toInt()));
    EXPECT_TRUE(displayed(newSession).isEmpty());
    EXPECT_EQ(CoreAccountSettings().knownAccounts(), originalAccounts);
}

TEST_F(FavouriteChannelsTest, InternalFavouritesSurviveAnUnsavedAccountBeingRecreated)
{
    QtUiSettings("FavouriteChannels").remove("Internal");
    NetworkModel model;
    addChannel(model, 10, 1);
    auto oldInternal = remoteAccount(1);
    oldInternal.setInternal(true);
    FavouriteChannels firstSession(&model);
    firstSession.setAccount(oldInternal);
    firstSession.setFavourite(BufferId(10), true);

    auto newInternal = remoteAccount(2);
    newInternal.setInternal(true);
    FavouriteChannels reopened(&model);
    reopened.setAccount(newInternal);
    EXPECT_EQ(displayed(reopened), QList<int>{10});
    reopened.setAccount(_second);
    EXPECT_TRUE(displayed(reopened).isEmpty());
}

TEST_F(FavouriteChannelsTest, HeaderFollowsTheVisibleChatListAfterRestoringAnOlderLayout)
{
    BufferViewConfig firstConfig(1);
    BufferViewConfig secondConfig(2);
    QMainWindow oldWindow;
    auto* oldFirst = new BufferViewDock(&firstConfig, &oldWindow);
    auto* oldSecond = new BufferViewDock(&secondConfig, &oldWindow);
    oldWindow.addDockWidget(Qt::LeftDockWidgetArea, oldFirst);
    oldWindow.addDockWidget(Qt::RightDockWidgetArea, oldSecond);
    oldFirst->hide();
    const QByteArray previousState = oldWindow.saveState();

    NetworkModel model;
    QMainWindow window;
    auto* first = new BufferViewDock(&firstConfig, &window);
    auto* second = new BufferViewDock(&secondConfig, &window);
    auto* chatView = new BufferView(second);
    auto* favourites = new FavouriteChannels(&model, &window);
    second->setWidget(chatView);
    window.addDockWidget(Qt::LeftDockWidgetArea, first);
    window.addDockWidget(Qt::LeftDockWidgetArea, second);
    ASSERT_TRUE(window.restoreState(previousState));
    window.show();
    ASSERT_TRUE(first->isHidden());
    QTRY_VERIFY(second->isChatListVisible());

    favourites->attachToChatList({first, second});
    EXPECT_EQ(window.dockWidgetArea(second), Qt::RightDockWidgetArea);
    EXPECT_EQ(second->bufferView(), chatView);
    const auto* layout = second->QDockWidget::widget()->layout();
    EXPECT_EQ(layout->indexOf(favourites), 0);
    EXPECT_GT(layout->indexOf(chatView), layout->indexOf(favourites));

    first->show();
    second->hide();
    QTRY_VERIFY(first->isChatListVisible());
    favourites->attachToChatList({first, second});
    EXPECT_EQ(favourites->parentWidget(), first->QDockWidget::widget());
}

TEST_F(FavouriteChannelsTest, HeaderFollowsSelectedDockTab)
{
    BufferViewConfig firstConfig(1);
    BufferViewConfig secondConfig(2);
    firstConfig.setBufferViewName("First Chat List");
    secondConfig.setBufferViewName("Second Chat List");
    NetworkModel model;
    QMainWindow window;
    auto* first = new BufferViewDock(&firstConfig, &window);
    auto* second = new BufferViewDock(&secondConfig, &window);
    auto* favourites = new FavouriteChannels(&model, &window);
    const QList<BufferViewDock*> docks{first, second};
    for (auto* dock : docks) {
        window.addDockWidget(Qt::LeftDockWidgetArea, dock);
        QObject::connect(dock, &QDockWidget::visibilityChanged, favourites, [favourites, docks] {
            favourites->attachToChatList(docks);
        });
    }
    first->setActive(true);
    window.tabifyDockWidget(first, second);
    window.show();
    first->raise();
    QTRY_VERIFY(first->isChatListVisible() && !second->isChatListVisible());
    EXPECT_EQ(favourites->parentWidget(), first->QDockWidget::widget());

    second->raise();
    QTRY_VERIFY(second->isChatListVisible() && !first->isChatListVisible());
    EXPECT_FALSE(first->isHidden());
    EXPECT_EQ(favourites->parentWidget(), second->QDockWidget::widget());
}
