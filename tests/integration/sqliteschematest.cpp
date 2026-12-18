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

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>

#include "core.h"
#include "integrationtestsupport.h"

TEST(SqliteSchemaTest, malformedVersionDoesNotReplaceExistingMetadata)
{
    test::QuasselTestSupport::ensureInitialized(Quassel::Monolithic);

    // The integration harness uses a disposable Quassel data directory.
    const QString path = test::QuasselTestSupport::configDirPath() + QStringLiteral("quassel-storage.sqlite");
    const QString connection = QStringLiteral("malformed-schema-fixture");
    const auto cleanup = qScopeGuard([&] {
        QSqlDatabase::removeDatabase(connection);
        if (QFile::exists(path)) {
            EXPECT_TRUE(QFile::remove(path));
        }
    });
    {
        auto db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        db.setDatabaseName(path);
        ASSERT_TRUE(db.open()) << qPrintable(db.lastError().text());
        QSqlQuery query(db);
        ASSERT_TRUE(query.exec("CREATE TABLE coreinfo (key TEXT NOT NULL PRIMARY KEY, value TEXT)")) << qPrintable(query.lastError().text());
        ASSERT_TRUE(query.exec("INSERT INTO coreinfo VALUES ('schemaversion', 'invalid'), ('test-marker', 'preserve')"))
            << qPrintable(query.lastError().text());
    }

    Core core;
    core.init();
    EXPECT_FALSE(Core::setup("sqlite-schema-test", "test-password", "SQLite", {}, "Database", {}).isEmpty());
    {
        QSqlQuery query(QSqlDatabase::database(connection));
        EXPECT_TRUE(query.exec("SELECT value FROM coreinfo WHERE key = 'test-marker'")) << qPrintable(query.lastError().text());
        EXPECT_TRUE(query.next());
        EXPECT_EQ(query.value(0).toString(), QStringLiteral("preserve"));
    }
}

namespace {

::testing::AssertionResult startMigrationCore(const QString& configDir, bool expectReady)
{
    auto env = QProcessEnvironment::systemEnvironment();
    for (const char* variable : {"GTEST_REPEAT", "GTEST_TOTAL_SHARDS", "GTEST_SHARD_INDEX", "GTEST_SHARD_STATUS_FILE", "GTEST_COLOR", "GTEST_OUTPUT"})
        env.remove(QString::fromLatin1(variable));
    env.insert("QUASSEL_SQLITE_MIGRATION_WORKER", expectReady ? "ready" : "failure");
    env.insert("DB_BACKEND", "SQLite");
    env.insert("AUTH_AUTHENTICATOR", "Database");
    QProcess process;
    process.setProcessEnvironment(env);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(QCoreApplication::applicationFilePath(),
                  {"--gtest_filter=SqliteMigrationProcess.openDatabase", "--gtest_color=no", "--config-from-environment",
                   "--configdir", configDir, "--norestore"});
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished();
        return ::testing::AssertionFailure() << "Migration worker failed to finish: " << process.readAll().constData();
    }
    const auto output = process.readAll();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0
        || !output.contains("[       OK ] SqliteMigrationProcess.openDatabase"))
        return ::testing::AssertionFailure() << output.constData();
    return ::testing::AssertionSuccess();
}

} // namespace

TEST(SqliteMigrationProcess, openDatabase)
{
    const auto expectation = qEnvironmentVariable("QUASSEL_SQLITE_MIGRATION_WORKER");
    if (expectation.isEmpty())
        GTEST_SKIP();
    test::QuasselTestSupport::ensureInitialized(Quassel::Monolithic);
    Core core;
    if (expectation == QStringLiteral("ready")) {
        ASSERT_NO_THROW(core.init());
        EXPECT_TRUE(Core::isConfigured());
    }
    else {
        ASSERT_ANY_THROW(core.init());
        EXPECT_FALSE(Core::isConfigured());
    }
}

class SqliteMigrationTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(directory.isValid());
        ASSERT_TRUE(startMigrationCore(directory.path(), true));
        db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("sqlite-migration-fixture"));
        db.setDatabaseName(directory.filePath(QStringLiteral("quassel-storage.sqlite")));
        ASSERT_TRUE(db.open()) << db.lastError().text().toStdString();
        currentVersion = scalar("SELECT value FROM coreinfo WHERE key='schemaversion'").toInt();
        ASSERT_GE(currentVersion, 32);
        // Recreate the version 30 state immediately before timestamp conversion and skipcaps.
        ASSERT_TRUE(execute("ALTER TABLE network DROP COLUMN skipcaps"));
        ASSERT_TRUE(execute("UPDATE coreinfo SET value='30' WHERE key='schemaversion'"));
        ASSERT_TRUE(execute("INSERT OR REPLACE INTO coreinfo VALUES ('schemaupgradestep','')"));
        ASSERT_TRUE(execute("INSERT INTO backlog (time,bufferid,type,flags,senderid) VALUES (23,1,1,0,1)"));
    }

    void TearDown() override
    {
        if (db.isValid()) {
            const auto name = db.connectionName();
            db = QSqlDatabase();
            QSqlDatabase::removeDatabase(name);
        }
    }

    ::testing::AssertionResult execute(const QString& sql)
    {
        QSqlQuery query(db);
        if (!query.exec(sql))
            return ::testing::AssertionFailure() << query.lastError().text().toStdString();
        return ::testing::AssertionSuccess();
    }

    QVariant scalar(const QString& sql)
    {
        QSqlQuery query(db);
        if (query.exec(sql) && query.next())
            return query.value(0);
        ADD_FAILURE() << sql.toStdString() << ": " << query.lastError().text().toStdString();
        return {};
    }

    QTemporaryDir directory;
    QSqlDatabase db;
    int currentVersion{};
};

TEST_F(SqliteMigrationTest, rollsBackTimestampConversionBeforeRetry)
{
    ASSERT_TRUE(execute("CREATE TRIGGER reject_version BEFORE UPDATE ON coreinfo "
                        "WHEN NEW.key='schemaversion' AND NEW.value='31' "
                        "BEGIN SELECT RAISE(ABORT,'simulated checkpoint write failure'); END"));
    ASSERT_TRUE(startMigrationCore(directory.path(), false));
    EXPECT_EQ(scalar("SELECT time FROM backlog").toLongLong(), 23);
    EXPECT_EQ(scalar("SELECT value FROM coreinfo WHERE key='schemaversion'").toInt(), 30);
    EXPECT_EQ(scalar("SELECT value FROM coreinfo WHERE key='schemaupgradestep'").toString(), QString());

    ASSERT_TRUE(execute("DROP TRIGGER reject_version"));
    ASSERT_TRUE(startMigrationCore(directory.path(), true));
    EXPECT_EQ(scalar("SELECT time FROM backlog").toLongLong(), 23000);
    EXPECT_EQ(scalar("SELECT value FROM coreinfo WHERE key='schemaversion'").toInt(), currentVersion);
}

TEST_F(SqliteMigrationTest, resumesOnlyFromAKnownLegacyCheckpoint)
{
    ASSERT_TRUE(execute("UPDATE backlog SET time=23000"));
    ASSERT_TRUE(execute("UPDATE coreinfo SET value='unknown_step' WHERE key='schemaupgradestep'"));
    ASSERT_TRUE(startMigrationCore(directory.path(), false));
    EXPECT_EQ(scalar("SELECT value FROM coreinfo WHERE key='schemaversion'").toInt(), 30);
    EXPECT_EQ(scalar("SELECT value FROM coreinfo WHERE key='schemaupgradestep'").toString(), QStringLiteral("unknown_step"));
    EXPECT_EQ(scalar("SELECT time FROM backlog").toLongLong(), 23000);

    ASSERT_TRUE(execute("UPDATE coreinfo SET value='upgrade_000_update_buffer_set_time_extended' WHERE key='schemaupgradestep'"));
    ASSERT_TRUE(startMigrationCore(directory.path(), true));
    EXPECT_EQ(scalar("SELECT time FROM backlog").toLongLong(), 23000);
    EXPECT_EQ(scalar("SELECT value FROM coreinfo WHERE key='schemaversion'").toInt(), currentVersion);
    EXPECT_EQ(scalar("SELECT COUNT(*) FROM coreinfo WHERE key='schemaupgradestep'").toInt(), 0);
}

TEST_F(SqliteMigrationTest, completedVersionTwoCheckpointStillRunsVersionThree)
{
    ASSERT_TRUE(execute("UPDATE coreinfo SET value='2' WHERE key='schemaversion'"));
    ASSERT_TRUE(execute("UPDATE coreinfo SET value='upgrade_010_update_schemaversion' WHERE key='schemaupgradestep'"));
    ASSERT_TRUE(execute("UPDATE backlog SET flags=7"));
    // Stop at version 4's first ALTER so the committed version 3 state is observable.
    ASSERT_TRUE(execute("CREATE TABLE bufferold (marker TEXT)"));

    ASSERT_TRUE(startMigrationCore(directory.path(), false));
    EXPECT_EQ(scalar("SELECT value FROM coreinfo WHERE key='schemaversion'").toInt(), 3);
    EXPECT_EQ(scalar("SELECT flags FROM backlog").toInt(), 1);
    EXPECT_EQ(scalar("SELECT count(*) FROM coreinfo WHERE key='schemaupgradestep'").toInt(), 0);
}

TEST_F(SqliteMigrationTest, resumesVersionOneAfterLegacyCoreinfoReplacement)
{
    // Historical v1 had recreated coreinfo and recorded that step, but had yet to insert schemaversion.
    ASSERT_TRUE(execute("DROP TABLE coreinfo"));
    ASSERT_TRUE(execute("CREATE TABLE coreinfo (key TEXT NOT NULL PRIMARY KEY, value TEXT)"));
    ASSERT_TRUE(execute("INSERT INTO coreinfo VALUES ('schemaupgradestep','upgrade_010_create_coreinfo')"));
    // Version 2 starts by dropping buffergroup, which is absent in this fixture.
    ASSERT_EQ(scalar("SELECT count(*) FROM sqlite_master WHERE name='buffergroup'").toInt(), 0);

    ASSERT_TRUE(startMigrationCore(directory.path(), false));
    EXPECT_EQ(scalar("SELECT value FROM coreinfo WHERE key='schemaversion'").toInt(), 1);
    EXPECT_EQ(scalar("SELECT count(*) FROM coreinfo WHERE key='schemaupgradestep'").toInt(), 0);
}
