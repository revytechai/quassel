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

#include <QCryptographicHash>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>

#include "core.h"
#include "buffermetadataownership.h"
#include "networkencodingchecks.h"
#include "integrationtestsupport.h"

namespace {

thread_local QStringList* capturedSqlMessages = nullptr;

void captureSqlMessages(QtMsgType, const QMessageLogContext&, const QString& message)
{
    if (capturedSqlMessages)
        capturedSqlMessages->append(message);
}

}  // namespace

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

TEST_F(SqliteStorageTest, upgradesLegacyDatabasePasswordsOnSuccessfulLogin)
{
    const auto connections = QSqlDatabase::connectionNames().filter(QStringLiteral("quassel_QSQLITE_con_"));
    ASSERT_EQ(connections.size(), 1);
    const auto db = QSqlDatabase::database(connections.first());
    const auto name = QStringLiteral("legacy-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const auto password = QUuid::createUuid().toString(QUuid::Id128) + QStringLiteral("世界");
    const auto salt = QUuid::createUuid().toString(QUuid::Id128);
    const auto uid = Core::addUser(name, password);
    ASSERT_TRUE(uid.isValid());

    for (const auto version : {Storage::Sha1, Storage::Sha2_512}) {
        const auto legacyHash = version == Storage::Sha1
            ? QString::fromLatin1(QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha1).toHex())
            : QString::fromLatin1(QCryptographicHash::hash((password + salt).toUtf8(), QCryptographicHash::Sha512).toHex()) + ':' + salt;
        QSqlQuery replace(db);
        ASSERT_TRUE(replace.prepare("UPDATE quasseluser SET password = :hash, hashversion = :version WHERE userid = :id"));
        replace.bindValue(":id", uid.toInt());
        replace.bindValue(":hash", legacyHash);
        replace.bindValue(":version", version);
        ASSERT_TRUE(replace.exec());

        EXPECT_FALSE(Core::validateUser(name, QUuid::createUuid().toString(QUuid::Id128)).isValid());
        EXPECT_EQ(uid, Core::validateUser(name, password));
        EXPECT_EQ(uid, Core::validateUser(name, password));

        QSqlQuery select(db);
        ASSERT_TRUE(select.prepare("SELECT password, hashversion FROM quasseluser WHERE userid = :id"));
        select.bindValue(":id", uid.toInt());
        ASSERT_TRUE(select.exec());
        ASSERT_TRUE(select.next());
        EXPECT_TRUE(select.value(0).toString().startsWith("$argon2id$"));
        EXPECT_EQ(select.value(1).toInt(), Storage::Argon2id);
    }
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

TEST_F(SqliteStorageTest, restrictsBufferMetadataToTheOwner)
{
    const auto owner = Core::addUser("metadata-owner-" + QUuid::createUuid().toString(QUuid::Id128),
                                     QUuid::createUuid().toString(QUuid::Id128));
    ASSERT_TRUE(owner.isValid());
    expectBufferMetadataOwnership(owner);
}

TEST_F(SqliteStorageTest, failureLogsKeepQueryTagAndCodeWithoutValues)
{
    const UserId userId = Core::getUserId(_userName);
    ASSERT_TRUE(userId.isValid());

    const auto connections = QSqlDatabase::connectionNames().filter(QStringLiteral("quassel_QSQLITE_con_"));
    ASSERT_EQ(connections.size(), 1);
    QSqlQuery trigger(QSqlDatabase::database(connections.first()));
    ASSERT_TRUE(trigger.exec("CREATE TEMP TRIGGER reject_network_for_log_test BEFORE INSERT ON main.network "
                            "BEGIN SELECT RAISE(ABORT, 'driver-detail-marker'); END"))
        << qPrintable(trigger.lastError().text());
    const auto removeTrigger = qScopeGuard([&trigger] { trigger.exec("DROP TRIGGER temp.reject_network_for_log_test"); });

    NetworkInfo network;
    network.networkName = QStringLiteral("bound-value-marker");
    QStringList messages;
    {
        capturedSqlMessages = &messages;
        const auto previousHandler = qInstallMessageHandler(captureSqlMessages);
        const auto restoreHandler = qScopeGuard([previousHandler] {
            qInstallMessageHandler(previousHandler);
            capturedSqlMessages = nullptr;
        });
        EXPECT_FALSE(Core::createNetwork(userId, network));
    }

    const QString output = messages.join(QLatin1Char{'\n'});
    EXPECT_TRUE(output.contains(QStringLiteral("SQL query failed: insert_network")));
    EXPECT_TRUE(output.contains(QRegularExpression(QStringLiteral("SQL error code: \"(?:19|1811)\""))));
    EXPECT_FALSE(output.contains(QStringLiteral("bound-value-marker")));
    EXPECT_FALSE(output.contains(QStringLiteral("driver-detail-marker")));
    EXPECT_FALSE(output.contains(QStringLiteral("INSERT INTO")));
}
