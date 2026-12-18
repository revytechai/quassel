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

#include <QUuid>

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>
#include <QTemporaryDir>

#include "core.h"
#include "buffermetadataownership.h"
#include "integrationtestsupport.h"
#include "networkencodingchecks.h"

namespace {

struct PostgreSqlTestConfig
{
    QString userName;
    QString password;
    QString hostName{QStringLiteral("localhost")};
    int port{5432};
    QString maintenanceDatabase{QStringLiteral("postgres")};
    QString databasePrefix{QStringLiteral("quassel_it_")};

    QVariantMap storageProperties(const QString& databaseName) const
    {
        QVariantMap properties;
        properties["Username"] = userName;
        properties["Password"] = password;
        properties["Hostname"] = hostName;
        properties["Port"] = port;
        properties["Database"] = databaseName;
        return properties;
    }
};

QString sanitizeIdentifier(QString value)
{
    value = value.toLower().replace(QRegularExpression(QStringLiteral("[^a-z0-9_]")), QStringLiteral("_"));
    value.remove(QRegularExpression(QStringLiteral("^[^a-z_]+")));
    if (value.isEmpty()) {
        value = QStringLiteral("quassel_it_");
    }
    if (!value.endsWith(QLatin1Char('_'))) {
        value.append(QLatin1Char('_'));
    }
    return value;
}

bool loadConfig(PostgreSqlTestConfig& config, QString& reason)
{
    const auto environment = QProcessEnvironment::systemEnvironment();
    if (!environment.contains(QStringLiteral("QUASSEL_TEST_PGSQL_USERNAME"))) {
        reason = QStringLiteral("Set QUASSEL_TEST_PGSQL_USERNAME to enable PostgreSQL integration coverage.");
        return false;
    }

    config.userName = environment.value(QStringLiteral("QUASSEL_TEST_PGSQL_USERNAME"));
    config.password = environment.value(QStringLiteral("QUASSEL_TEST_PGSQL_PASSWORD"));
    config.hostName = environment.value(QStringLiteral("QUASSEL_TEST_PGSQL_HOSTNAME"), config.hostName);
    config.port = environment.value(QStringLiteral("QUASSEL_TEST_PGSQL_PORT"), QString::number(config.port)).toInt();
    config.maintenanceDatabase = environment.value(QStringLiteral("QUASSEL_TEST_PGSQL_MAINTENANCE_DATABASE"), config.maintenanceDatabase);
    config.databasePrefix = sanitizeIdentifier(environment.value(QStringLiteral("QUASSEL_TEST_PGSQL_DATABASE_PREFIX"), config.databasePrefix));
    return true;
}

class TemporaryPostgreSqlDatabase
{
public:
    explicit TemporaryPostgreSqlDatabase(const PostgreSqlTestConfig& config)
        : _config(config)
        , _connectionName(QStringLiteral("quassel_test_pg_admin_%1").arg(QUuid::createUuid().toString(QUuid::Id128)))
        , _databaseName(QStringLiteral("%1%2").arg(_config.databasePrefix, QUuid::createUuid().toString(QUuid::Id128)))
    {}

    ~TemporaryPostgreSqlDatabase()
    {
        if (_adminDb.isValid()) {
            if (_adminDb.isOpen()) {
                dropDatabase();
                _adminDb.close();
            }
            const QString connectionName = _connectionName;
            _adminDb = {};
            QSqlDatabase::removeDatabase(connectionName);
        }
    }

    bool create(QString& error)
    {
        _adminDb = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), _connectionName);
        _adminDb.setHostName(_config.hostName);
        _adminDb.setPort(_config.port);
        _adminDb.setDatabaseName(_config.maintenanceDatabase);
        _adminDb.setUserName(_config.userName);
        _adminDb.setPassword(_config.password);

        if (!_adminDb.open()) {
            error = _adminDb.lastError().text();
            return false;
        }

        QSqlQuery createQuery(_adminDb);
        const QString createStatement = QStringLiteral("CREATE DATABASE %1").arg(_databaseName);
        if (!createQuery.exec(createStatement)) {
            error = createQuery.lastError().text();
            return false;
        }

        return true;
    }

    QSqlDatabase fixtureConnection(const QString& name) const
    {
        auto db = QSqlDatabase::cloneDatabase(_adminDb, name);
        db.setDatabaseName(_databaseName);
        return db;
    }

    QString databaseName() const
    {
        return _databaseName;
    }

private:
    void dropDatabase()
    {
        QSqlQuery terminateQuery(_adminDb);
        terminateQuery.prepare(QStringLiteral(
            "SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE datname = :database AND pid <> pg_backend_pid()"));
        terminateQuery.bindValue(QStringLiteral(":database"), _databaseName);
        terminateQuery.exec();

        QSqlQuery dropQuery(_adminDb);
        dropQuery.exec(QStringLiteral("DROP DATABASE IF EXISTS %1").arg(_databaseName));
    }

    PostgreSqlTestConfig _config;
    QString _connectionName;
    QString _databaseName;
    QSqlDatabase _adminDb;
};

void skipPostgreSqlTest(const QString& reason)
{
    qInfo() << "Skipping PostgreSQL integration test:" << reason;
}

}  // namespace

class PostgreSqlStorageTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
#ifdef Q_OS_MACOS
        // Native Qt preferences on macOS can outlive the temporary HOME.
        _originalOrganizationDomain = QCoreApplication::organizationDomain();
        QCoreApplication::setOrganizationDomain(
            QStringLiteral("org.quassel-irc.postgresql-test.%1").arg(QUuid::createUuid().toString(QUuid::Id128)));
#endif
        test::QuasselTestSupport::ensureInitialized(Quassel::Monolithic);
    }

#ifdef Q_OS_MACOS
    void TearDown() override
    {
        QSettings settings(QCoreApplication::organizationDomain(), Quassel::buildInfo().coreApplicationName);
        settings.clear();
        settings.sync();
        QCoreApplication::setOrganizationDomain(_originalOrganizationDomain);
        EXPECT_EQ(settings.status(), QSettings::NoError);
    }

private:
    QString _originalOrganizationDomain;
#endif
};

TEST_F(PostgreSqlStorageTest, setupInitAndValidateUser)
{
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL"))) {
        skipPostgreSqlTest(QStringLiteral("Qt was built without the QPSQL driver plugin."));
        return;
    }

    PostgreSqlTestConfig config;
    QString skipReason;
    if (!loadConfig(config, skipReason)) {
        skipPostgreSqlTest(skipReason);
        return;
    }

    TemporaryPostgreSqlDatabase database(config);
    QString databaseError;
    ASSERT_TRUE(database.create(databaseError)) << qPrintable(databaseError);

    {
        Core core;
        core.init();

        const QString userName = QStringLiteral("integration-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
        const QString password = QStringLiteral("s3cret-password");
        const QString setupError = Core::setup(userName,
                                               password,
                                               QStringLiteral("PostgreSQL"),
                                               config.storageProperties(database.databaseName()),
                                               QStringLiteral("Database"),
                                               {});

        ASSERT_TRUE(setupError.isEmpty()) << qPrintable(setupError);

        const UserId userId = Core::getUserId(userName);
        ASSERT_TRUE(userId.isValid());
        EXPECT_EQ(userId, Core::validateUser(userName, password));

        auto login = core.beginNativeLogin(QHostAddress::LocalHost, userName, password, QDeadlineTimer(5000));
        ASSERT_TRUE(login.isValid());
        login.waitForFinished();
        EXPECT_EQ(userId, login.result());

        Core::setUserSetting(userId, "integration/test-setting", QStringLiteral("stored-value"));
        EXPECT_EQ(QStringLiteral("stored-value"),
                  Core::getUserSetting(userId, "integration/test-setting").toString());

        expectNetworkEncodingRoundTrip(userId);
        expectBufferMetadataOwnership(userId);
    }

    QCoreApplication::processEvents();
}

TEST(PostgreSqlMigrationProcess, openDatabase)
{
    if (!qEnvironmentVariableIsSet("QUASSEL_PG_MIGRATION_WORKER"))
        GTEST_SKIP();

    test::QuasselTestSupport::ensureInitialized(Quassel::Monolithic);
    Core core;
    ASSERT_NO_THROW(core.init());
    EXPECT_TRUE(Core::isConfigured());
}

namespace {

void configureMigrationWorker(QProcess& worker, const PostgreSqlTestConfig& config, const QString& databaseName, const QString& configDir)
{
    auto env = QProcessEnvironment::systemEnvironment();
    for (const char* key : {"GTEST_REPEAT", "GTEST_TOTAL_SHARDS", "GTEST_SHARD_INDEX", "GTEST_SHARD_STATUS_FILE", "GTEST_OUTPUT"})
        env.remove(QString::fromLatin1(key));
    env.insert("QUASSEL_PG_MIGRATION_WORKER", "1");
    env.insert("DB_BACKEND", "PostgreSQL");
    env.insert("DB_PGSQL_USERNAME", config.userName);
    env.insert("DB_PGSQL_PASSWORD", config.password);
    env.insert("DB_PGSQL_HOSTNAME", config.hostName);
    env.insert("DB_PGSQL_PORT", QString::number(config.port));
    env.insert("DB_PGSQL_DATABASE", databaseName);
    env.insert("AUTH_AUTHENTICATOR", "Database");

    worker.setProcessEnvironment(env);
    worker.setProcessChannelMode(QProcess::MergedChannels);
    worker.setProgram(QCoreApplication::applicationFilePath());
    worker.setArguments({"--gtest_filter=PostgreSqlMigrationProcess.openDatabase", "--gtest_color=no",
                         "--configdir", configDir, "--config-from-environment", "--norestore"});
}

void stopMigrationWorker(QProcess& worker)
{
    if (worker.state() != QProcess::NotRunning) {
        worker.kill();
        worker.waitForFinished(5000);
    }
}

::testing::AssertionResult runMigrationWorker(QProcess& worker)
{
    worker.start();
    if (!worker.waitForFinished(30000))
        return ::testing::AssertionFailure() << worker.errorString().toStdString();
    const auto output = worker.readAll();
    if (worker.exitStatus() != QProcess::NormalExit || worker.exitCode() != 0
        || !output.contains("[       OK ] PostgreSqlMigrationProcess.openDatabase"))
        return ::testing::AssertionFailure() << output.constData();
    return ::testing::AssertionSuccess();
}

void interruptBackendAtVersionWrite(QSqlQuery& query, QProcess& worker)
{
    int backendPid = 0;
    QDeadlineTimer deadline(15000);
    while (!deadline.hasExpired() && !backendPid) {
        ASSERT_TRUE(query.exec("SELECT waiting.pid FROM pg_locks waiting JOIN pg_locks held "
                               "USING (locktype, database, classid, objid, objsubid) "
                               "WHERE held.pid=pg_backend_pid() AND held.locktype='advisory' AND held.granted "
                               "AND NOT waiting.granted AND held.classid=31 AND held.objid=1"));
        if (query.next())
            backendPid = query.value(0).toInt();
        else
            QThread::msleep(25);
    }
    ASSERT_GT(backendPid, 0) << "Core never reached the version-write trigger. " << worker.readAll().constData();
    ASSERT_TRUE(query.prepare("SELECT pg_terminate_backend(:pid)"));
    query.bindValue(":pid", backendPid);
    ASSERT_TRUE(query.exec() && query.next() && query.value(0).toBool());
}

}  // namespace

TEST_F(PostgreSqlStorageTest, interruptedMigrationRollsBackBeforeRestart)
{
    PostgreSqlTestConfig config;
    QString reason;
    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QPSQL")) || !loadConfig(config, reason))
        GTEST_SKIP() << "PostgreSQL integration fixture unavailable. " << reason.toStdString();

    TemporaryPostgreSqlDatabase database(config);
    QString error;
    ASSERT_TRUE(database.create(error)) << error.toStdString();
    QTemporaryDir configDir;
    ASSERT_TRUE(configDir.isValid());

    QProcess worker;
    configureMigrationWorker(worker, config, database.databaseName(), configDir.path());
    const auto cleanupWorker = qScopeGuard([&] { stopMigrationWorker(worker); });
    ASSERT_TRUE(runMigrationWorker(worker));  // Create a complete, configured database.

    const auto connection = QStringLiteral("postgres-migration-fixture");
    const auto removeConnection = qScopeGuard([&] { QSqlDatabase::removeDatabase(connection); });
    auto db = database.fixtureConnection(connection);
    ASSERT_TRUE(db.open()) << db.lastError().text().toStdString();
    QSqlQuery query(db);
    ASSERT_TRUE(query.exec("SELECT value FROM coreinfo WHERE key='schemaversion'") && query.next());
    const int currentVersion = query.value(0).toInt();
    ASSERT_GE(currentVersion, 31);
    ASSERT_TRUE(query.exec("ALTER TABLE network DROP COLUMN skipcaps")) << query.lastError().text().toStdString();
    ASSERT_TRUE(query.exec("UPDATE coreinfo SET value='30' WHERE key='schemaversion'"));
    // Pause precisely after the ALTER and before recording version 31. Advisory locks are per database.
    ASSERT_TRUE(query.exec("SELECT pg_advisory_lock(31, 1)"));
    ASSERT_TRUE(query.exec("CREATE FUNCTION pause_version_write() RETURNS trigger LANGUAGE plpgsql AS $$ "
                           "BEGIN PERFORM pg_advisory_xact_lock(31, 1); RETURN NEW; END $$"));
    ASSERT_TRUE(query.exec("CREATE TRIGGER pause_version BEFORE UPDATE ON coreinfo FOR EACH ROW "
                           "WHEN (NEW.key='schemaversion' AND NEW.value='31') EXECUTE PROCEDURE pause_version_write()"));

    worker.start();
    ASSERT_TRUE(worker.waitForStarted());
    ASSERT_NO_FATAL_FAILURE(interruptBackendAtVersionWrite(query, worker));
    // Core may retry initialization. Keep the gate closed until that process has exited.
    stopMigrationWorker(worker);
    ASSERT_TRUE(query.exec("SELECT value FROM coreinfo WHERE key='schemaversion'") && query.next());
    EXPECT_EQ(query.value(0).toInt(), 30);
    const QString columnCount = QStringLiteral("SELECT count(*) FROM information_schema.columns WHERE table_schema=current_schema() "
                                               "AND table_name='network' AND column_name='skipcaps'");
    ASSERT_TRUE(query.exec(columnCount) && query.next());
    EXPECT_EQ(query.value(0).toInt(), 0);

    ASSERT_TRUE(query.exec("SELECT pg_advisory_unlock(31, 1)") && query.next() && query.value(0).toBool());
    ASSERT_TRUE(runMigrationWorker(worker));
    ASSERT_TRUE(query.exec("SELECT value FROM coreinfo WHERE key='schemaversion'") && query.next());
    EXPECT_EQ(query.value(0).toInt(), currentVersion);
    ASSERT_TRUE(query.exec(columnCount) && query.next());
    EXPECT_EQ(query.value(0).toInt(), 1);
}
