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

#include <QSqlDatabase>
#include <QThread>
#include <QUuid>

#include "core.h"
#include "networkencodingchecks.h"
#include "integrationtestsupport.h"

class SqliteStorageTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite()
    {
        test::QuasselTestSupport::ensureInitialized(Quassel::Monolithic);
        _core = std::make_unique<Core>();
        _core->init();

        _userName = QStringLiteral("integration-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
        const QString setupError = Core::setup(_userName, _password, "SQLite", {}, "Database", {});
        ASSERT_TRUE(setupError.isEmpty()) << qPrintable(setupError);
    }

    static void TearDownTestSuite() { _core.reset(); }

    static inline QString _userName;
    static inline const QString _password = QStringLiteral("s3cret-password");

private:
    static inline std::unique_ptr<Core> _core;
};

TEST_F(SqliteStorageTest, setupInitAndValidateUser)
{
    const UserId userId = Core::getUserId(_userName);
    ASSERT_TRUE(userId.isValid());
    EXPECT_EQ(userId, Core::validateUser(_userName, _password));

    Core::setUserSetting(userId, "integration/test-setting", QStringLiteral("stored-value"));
    EXPECT_EQ(QStringLiteral("stored-value"),
              Core::getUserSetting(userId, "integration/test-setting").toString());

    expectNetworkEncodingRoundTrip(userId);
}

TEST_F(SqliteStorageTest, removesConnectionWhenWorkerFinishes)
{
    const QStringList initialConnections = QSqlDatabase::connectionNames();
    QStringList workerConnections;
    UserId userId;
    std::unique_ptr<QThread> worker(QThread::create([&] {
        userId = Core::getUserId(_userName);
        workerConnections = QSqlDatabase::connectionNames();
        for (const QString& name : initialConnections)
            workerConnections.removeAll(name);
    }));
    worker->start();
    worker->wait();

    ASSERT_TRUE(userId.isValid());
    ASSERT_EQ(workerConnections.size(), 1);
    EXPECT_FALSE(QSqlDatabase::contains(workerConnections.first()));
}
