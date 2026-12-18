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

#include "abstractsqlstorage.h"

#include <algorithm>
#include <atomic>

#include <QDir>
#include <QFileInfo>
#include <QMutexLocker>
#include <QScopeGuard>
#include <QSqlError>
#include <QSqlQuery>
#include <QThread>

#include "quassel.h"

AbstractSqlStorage::AbstractSqlStorage(QObject* parent)
    : Storage(parent)
{}

AbstractSqlStorage::~AbstractSqlStorage()
{
    QStringList connectionNames;
    {
        QMutexLocker locker(&_connectionPoolMutex);
        connectionNames = _connectionPool.values();
    }
    for (const QString& name : connectionNames)
        QSqlDatabase::removeDatabase(name);
}

namespace {
thread_local QDeadlineTimer loginDeadline = QDeadlineTimer::Forever;
}

void AbstractSqlStorage::setNativeLoginDeadline(QDeadlineTimer deadline)
{
    loginDeadline = deadline;
}

QDeadlineTimer AbstractSqlStorage::nativeLoginDeadline()
{
    return loginDeadline;
}

QSqlDatabase AbstractSqlStorage::logDb()
{
    QThread* currentThread = QThread::currentThread();
    QString name;
    {
        QMutexLocker locker(&_connectionPoolMutex);
        name = _connectionPool.value(currentThread);
    }

    if (name.isEmpty() || !QSqlDatabase::contains(name))
        return addConnectionToPool(currentThread);

    QSqlDatabase db = QSqlDatabase::database(name, false);
    if (!db.isOpen()) {
        qWarning() << "Database connection" << displayName() << "for thread" << currentThread
                   << "was lost, attempting to reconnect...";
        dbConnect(db);
    }

    return db;
}

QSqlDatabase AbstractSqlStorage::addConnectionToPool(QThread* currentThread)
{
    static std::atomic_uint nextConnectionId{0};
    const auto id = nextConnectionId.fetch_add(1, std::memory_order_relaxed);
    const QString name = QStringLiteral("quassel_%1_con_%2").arg(driverName()).arg(id);
    auto* connection = new Connection(name);
    connect(this, &QObject::destroyed, connection, &QObject::deleteLater);
    connect(currentThread, &QThread::finished, connection, &QObject::deleteLater);
    connect(connection, &QObject::destroyed, this, [this, currentThread, name] {
        QMutexLocker locker(&_connectionPoolMutex);
        // A thread address can be reused before its queued cleanup runs.
        if (_connectionPool.value(currentThread) == name)
            _connectionPool.remove(currentThread);
    });
    {
        QMutexLocker locker(&_connectionPoolMutex);
        _connectionPool.insert(currentThread, name);
    }

    QSqlDatabase db = QSqlDatabase::addDatabase(driverName(), name);
    db.setDatabaseName(databaseName());

    if (!hostName().isEmpty())
        db.setHostName(hostName());

    if (port() != -1)
        db.setPort(port());

    if (!userName().isEmpty()) {
        db.setUserName(userName());
        db.setPassword(password());
    }

    if (!loginDeadline.isForever()) {
        if (db.driverName() == "QPSQL") {
            // Bound connects, server-side queries, and unresponsive TCP
            // peers on the dedicated login connections.
            db.setConnectOptions("connect_timeout=5;options='-c statement_timeout=4000';keepalives_idle=5;"
                                 "keepalives_interval=2;keepalives_count=2;tcp_user_timeout=6000");
        }
        else if (db.driverName() == "QSQLITE") {
            // The application lock carries the login deadline. A second,
            // independent driver wait could outlive the remaining budget.
            db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=0");
        }
    }

    dbConnect(db);
    return db;
}

void AbstractSqlStorage::dbConnect(QSqlDatabase& db)
{
    if (!db.open()) {
        qWarning() << "Unable to open database" << displayName() << "for thread" << QThread::currentThread();
        qWarning() << "SQL error code:" << detail::sqlErrorCode(db.lastError());
    }
    else {
        if (!initDbSession(db)) {
            qWarning() << "Unable to initialize database" << displayName() << "for thread" << QThread::currentThread();
            db.close();
        }
    }
}

Storage::State AbstractSqlStorage::init(const QVariantMap& settings, const QProcessEnvironment& environment, bool loadFromEnvironment)
{
    setConnectionProperties(settings, environment, loadFromEnvironment);

    _debug = Quassel::isOptionSet("debug");

    QSqlDatabase db = logDb();
    if (!db.isValid() || !db.isOpen())
        return NotAvailable;

    const int installedVersion = installedSchemaVersion(db);
    if (installedVersion == SchemaMissing) {
        qCritical() << "Storage Schema is missing!";
        return NeedsSetup;
    }

    if (installedVersion == SchemaInvalid)
        return NotAvailable;

    if (installedVersion > schemaVersion()) {
        qCritical() << "Installed Schema is newer then any known Version.";
        return NotAvailable;
    }

    if (installedVersion < schemaVersion()) {
        qInfo() << qPrintable(tr("Installed database schema (version %1) is not up to date. Upgrading to "
                                  "version %2...  This may take a while for major upgrades.")
                                   .arg(installedVersion)
                                   .arg(schemaVersion()));
        emit dbUpgradeInProgress(true);
        auto upgradeResult = upgradeDb(db, installedVersion);
        emit dbUpgradeInProgress(false);
        if (!upgradeResult) {
            qWarning() << qPrintable(tr("Upgrade failed..."));
            return NotAvailable;
        }
        // Add a message when migration succeeds to avoid confusing folks by implying the schema upgrade failed if
        // later functionality does not work.
        qInfo() << qPrintable(tr("Installed database schema successfully upgraded to version %1.").arg(schemaVersion()));
    }

    qInfo() << qPrintable(displayName()) << "storage backend is ready. Schema version:" << schemaVersion();
    return IsReady;
}

QString AbstractSqlStorage::queryString(const QString& queryName, int version)
{
    QFileInfo queryInfo;

    // The current schema is stored in the root folder, while upgrade queries are stored in the
    // 'versions/##' subfolders.
    if (version == 0) {
        // Use the current SQL schema, not a versioned request
        queryInfo = QFileInfo(QString(":/SQL/%1/%2.sql").arg(displayName()).arg(queryName));
        // If version is needed later, get it via version = schemaVersion();
    }
    else {
        // Use the specified schema version, not the general folder
        queryInfo = QFileInfo(QString(":/SQL/%1/version/%2/%3.sql").arg(displayName()).arg(version).arg(queryName));
    }

    if (!queryInfo.exists() || !queryInfo.isFile() || !queryInfo.isReadable()) {
        qCritical() << "Unable to read SQL-Query" << queryName << "for engine" << displayName();
        return QString();
    }

    QFile queryFile(queryInfo.filePath());
    if (!queryFile.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    QString query = QTextStream(&queryFile).readAll();
    queryFile.close();

    return query.trimmed();
}

std::vector<AbstractSqlStorage::SqlQueryResource> AbstractSqlStorage::setupQueries()
{
    std::vector<SqlQueryResource> queries;
    // The current schema is stored in the root folder, including setup scripts.
    QDir dir = QDir(QString(":/SQL/%1/").arg(displayName()));
    for (const QFileInfo& fileInfo : dir.entryInfoList(QStringList() << "setup*", QDir::NoFilter, QDir::Name)) {
        queries.emplace_back(queryString(fileInfo.baseName()), fileInfo.baseName());
    }
    return queries;
}

bool AbstractSqlStorage::setup(const QVariantMap& settings, const QProcessEnvironment& environment, bool loadFromEnvironment)
{
    setConnectionProperties(settings, environment, loadFromEnvironment);
    QSqlDatabase db = logDb();
    if (!db.isOpen()) {
        qCritical() << "Unable to setup Logging Backend!";
        return false;
    }

    if (!db.transaction()) {
        qCritical() << "Unable to start database setup transaction. SQL error code:" << detail::sqlErrorCode(db.lastError());
        return false;
    }

    for (const auto& queryResource : setupQueries()) {
        QSqlQuery query(db);
        const bool executed = query.exec(queryResource.queryString);
        if (!watchQuery(query) || !executed) {
            qCritical() << qPrintable(QString("Unable to setup Logging Backend!  Setup query failed (step: %1).")
                                      .arg(queryResource.queryFilename));
            db.rollback();
            return false;
        }
    }
    if (!setupSchemaVersion(db, schemaVersion())) {
        db.rollback();
        return false;
    }

    if (!db.commit()) {
        qCritical() << "Unable to commit database setup transaction. SQL error code:" << detail::sqlErrorCode(db.lastError());
        db.rollback();
        return false;
    }
    return true;
}

std::vector<AbstractSqlStorage::SqlQueryResource> AbstractSqlStorage::upgradeQueries(int version)
{
    std::vector<SqlQueryResource> queries;
    // Upgrade queries are stored in the 'version/##' subfolders.
    QDir dir = QDir(QString(":/SQL/%1/version/%2/").arg(displayName()).arg(version));
    for (const QFileInfo& fileInfo : dir.entryInfoList(QStringList() << "upgrade*", QDir::NoFilter, QDir::Name)) {
        queries.emplace_back(queryString(fileInfo.baseName(), version), fileInfo.baseName());
    }
    return queries;
}

bool AbstractSqlStorage::upgradeDb(QSqlDatabase& db, int installedVersion)
{
    for (int version = installedVersion + 1; version <= schemaVersion(); ++version) {
        if (!beginSchemaUpgrade(db)) {
            qCritical() << "Unable to begin schema upgrade for version" << version;
            return false;
        }
        auto rollback = qScopeGuard([&db] { db.rollback(); });

        // Check again after acquiring the write lock. Another Core may have upgraded
        // the database while this instance was waiting.
        if (installedSchemaVersion(db) != version - 1) {
            qCritical() << "The schema version changed before upgrade to version" << version;
            return false;
        }
        if (!applySchemaUpgrade(db, version) || !updateSchemaVersion(db, version))
            return false;
        if (!db.commit()) {
            qCritical() << "Unable to commit schema upgrade for version" << version << detail::sqlErrorCode(db.lastError());
            return false;
        }
        rollback.dismiss();
    }
    return true;
}

bool AbstractSqlStorage::applySchemaUpgrade(const QSqlDatabase& db, int version)
{
    QString checkpoint;
    if (!readSchemaUpgradeCheckpoint(db, version - 1, checkpoint))
        return false;

    const auto queries = upgradeQueries(version);
    auto queryResource = queries.begin();
    if (!checkpoint.isEmpty()) {
        queryResource = std::find_if(queries.begin(), queries.end(), [&checkpoint](const SqlQueryResource& resource) {
            return resource.queryFilename == checkpoint;
        });
        if (queryResource == queries.end()) {
            qCritical() << "The saved checkpoint does not belong to schema version" << version;
            return false;
        }
        ++queryResource;
        qInfo() << "Resuming previously checkpointed schema upgrade to version" << version;
    }

    for (; queryResource != queries.end(); ++queryResource) {
        QSqlQuery query(db);
        const bool executed = query.exec(queryResource->queryString);
        if (!watchQuery(query) || !executed) {
            qCritical() << "Schema upgrade failed at version" << version << "step" << queryResource->queryFilename;
            return false;
        }
    }
    return true;
}

bool AbstractSqlStorage::readSchemaUpgradeCheckpoint(const QSqlDatabase& db, int, QString& checkpoint)
{
    QSqlQuery query(db);
    const bool executed = query.exec("SELECT value FROM coreinfo WHERE key = 'schemaupgradestep'");
    if (!watchQuery(query) || !executed)
        return false;
    if (query.next()) {
        if (query.value(0).isNull()) {
            qCritical() << "The saved schema upgrade checkpoint is invalid.";
            return false;
        }
        checkpoint = query.value(0).toString();
    }
    return watchQuery(query);
}

bool AbstractSqlStorage::setupSchemaVersion(const QSqlDatabase& db, int version)
{
    QSqlQuery query(db);
    if (!query.prepare("INSERT INTO coreinfo (key, value) VALUES ('schemaversion', :version)")) {
        watchQuery(query);
        return false;
    }
    query.bindValue(":version", version);
    const bool executed = executeSchemaQuery(query);
    return watchQuery(query) && executed;
}

bool AbstractSqlStorage::updateSchemaVersion(const QSqlDatabase& db, int newVersion)
{
    QSqlQuery query(db);
    if (!query.prepare("UPDATE coreinfo SET value = :version WHERE key = 'schemaversion'")) {
        watchQuery(query);
        return false;
    }
    query.bindValue(":version", newVersion);
    const bool executed = executeSchemaQuery(query);
    if (!watchQuery(query) || !executed || query.numRowsAffected() != 1) {
        qCritical() << "Unable to update the schema version row.";
        return false;
    }
    const bool cleared = query.exec("DELETE FROM coreinfo WHERE key = 'schemaupgradestep'");
    return watchQuery(query) && cleared;
}

int AbstractSqlStorage::schemaVersion()
{
    // returns the newest Schema Version!
    // not the currently used one! (though it can be the same)
    if (_schemaVersion > 0)
        return _schemaVersion;

    int version;
    bool ok;
    // Schema versions are stored in the 'version/##' subfolders.
    QDir dir = QDir(QString(":/SQL/%1/version/").arg(displayName()));
    for (const QFileInfo& fileInfo : dir.entryInfoList()) {
        if (!fileInfo.isDir())
            continue;

        version = fileInfo.fileName().toInt(&ok);
        if (!ok)
            continue;

        if (version > _schemaVersion)
            _schemaVersion = version;
    }
    return _schemaVersion;
}


QString AbstractSqlStorage::bindableCodec(const QByteArray& codec)
{
    QString name = QString(codec);
    return name.isNull() ? QString("") : name;
}


bool AbstractSqlStorage::watchQuery(const QSqlQuery& query, const char* operation)
{
    const char* label = operation ? operation : "statement";
    const QSqlError error = query.lastError();
    // Statements may contain interpolated parameters, and driver errors may echo row values.
    if (error.isValid()) {
        qCritical() << "SQL query failed:" << label << "SQL error code:" << detail::sqlErrorCode(error) << "type:" << error.type();
        return false;
    }
    if (_debug)
        qDebug() << "SQL query succeeded:" << label;
    return true;
}

// ========================================
//  AbstractSqlStorage::Connection
// ========================================
AbstractSqlStorage::Connection::Connection(const QString& name, QObject* parent)
    : QObject(parent)
    , _name(name)
{}

AbstractSqlStorage::Connection::~Connection()
{
    QSqlDatabase::removeDatabase(_name);
}

// ========================================
//  AbstractSqlMigrator
// ========================================

void AbstractSqlMigrator::newQuery(const QString& query, QSqlDatabase db)
{
    Q_ASSERT(!_query);
    _query = new QSqlQuery(db);
    _query->prepare(query);
}

void AbstractSqlMigrator::resetQuery()
{
    delete _query;
    _query = nullptr;
}

bool AbstractSqlMigrator::exec()
{
    Q_ASSERT(_query);
    _query->exec();
    return !_query->lastError().isValid();
}

QString AbstractSqlMigrator::migrationObject(MigrationObject moType)
{
    switch (moType) {
    case QuasselUser:
        return "QuasselUser";
    case Sender:
        return "Sender";
    case Identity:
        return "Identity";
    case IdentityNick:
        return "IdentityNick";
    case Network:
        return "Network";
    case Buffer:
        return "Buffer";
    case Backlog:
        return "Backlog";
    case IrcServer:
        return "IrcServer";
    case UserSetting:
        return "UserSetting";
    case CoreState:
        return "CoreState";
    };
    return QString();
}

void AbstractSqlMigrator::dumpStatus()
{
    const QSqlError error = lastError();
    qWarning() << "SQL migration query failed. SQL error code:" << detail::sqlErrorCode(error) << "type:" << error.type();
}

// ========================================
//  AbstractSqlMigrationReader
// ========================================
AbstractSqlMigrationReader::AbstractSqlMigrationReader()
    : AbstractSqlMigrator()
{}

bool AbstractSqlMigrationReader::migrateTo(AbstractSqlMigrationWriter* writer)
{
    if (!transaction()) {
        qWarning() << "AbstractSqlMigrationReader::migrateTo(): unable to start reader's transaction!";
        return false;
    }
    if (!writer->transaction()) {
        qWarning() << "AbstractSqlMigrationReader::migrateTo(): unable to start writer's transaction!";
        rollback();  // close the reader transaction;
        return false;
    }

    _writer = writer;

    // due to the incompatibility across Migration objects we can't run this in a loop... :/
    QuasselUserMO quasselUserMo;
    if (!transferMo(QuasselUser, quasselUserMo))
        return false;

    IdentityMO identityMo;
    if (!transferMo(Identity, identityMo))
        return false;

    IdentityNickMO identityNickMo;
    if (!transferMo(IdentityNick, identityNickMo))
        return false;

    NetworkMO networkMo;
    if (!transferMo(Network, networkMo))
        return false;

    BufferMO bufferMo;
    if (!transferMo(Buffer, bufferMo))
        return false;

    SenderMO senderMo;
    if (!transferMo(Sender, senderMo))
        return false;

    BacklogMO backlogMo;
    if (!transferMo(Backlog, backlogMo))
        return false;

    IrcServerMO ircServerMo;
    if (!transferMo(IrcServer, ircServerMo))
        return false;

    UserSettingMO userSettingMo;
    if (!transferMo(UserSetting, userSettingMo))
        return false;

    CoreStateMO coreStateMO;
    if (!transferMo(CoreState, coreStateMO))
        return false;

    if (!_writer->postProcess())
        abortMigration();
    return finalizeMigration();
}

void AbstractSqlMigrationReader::abortMigration(const QString& errorMsg)
{
    qWarning() << "Migration Failed!";
    if (!errorMsg.isNull()) {
        qWarning() << qPrintable(errorMsg);
    }
    if (lastError().isValid()) {
        qWarning() << "ReaderError:";
        dumpStatus();
    }

    if (_writer->lastError().isValid()) {
        qWarning() << "WriterError:";
        _writer->dumpStatus();
    }

    rollback();
    _writer->rollback();
    _writer = nullptr;
}

bool AbstractSqlMigrationReader::finalizeMigration()
{
    resetQuery();
    _writer->resetQuery();

    commit();
    if (!_writer->commit()) {
        _writer = nullptr;
        return false;
    }
    _writer = nullptr;
    return true;
}

template<typename T>
bool AbstractSqlMigrationReader::transferMo(MigrationObject moType, T& mo)
{
    resetQuery();
    _writer->resetQuery();

    if (!prepareQuery(moType)) {
        abortMigration(QString("AbstractSqlMigrationReader::migrateTo(): unable to prepare reader query of type %1!")
                           .arg(AbstractSqlMigrator::migrationObject(moType)));
        return false;
    }
    if (!_writer->prepareQuery(moType)) {
        abortMigration(QString("AbstractSqlMigrationReader::migrateTo(): unable to prepare writer query of type %1!")
                           .arg(AbstractSqlMigrator::migrationObject(moType)));
        return false;
    }

    qDebug() << qPrintable(QString("Transferring %1...").arg(AbstractSqlMigrator::migrationObject(moType)));
    int i = 0;
    QFile file;
    if (!file.open(stdout, QIODevice::WriteOnly))
        return false;

    while (readMo(mo)) {
        if (!_writer->writeMo(mo)) {
            abortMigration(QString("AbstractSqlMigrationReader::transferMo(): unable to transfer Migratable Object of type %1!")
                               .arg(AbstractSqlMigrator::migrationObject(moType)));
            return false;
        }
        i++;
        if (i % 1000 == 0) {
            file.write("*");
            file.flush();
        }
    }
    if (i > 1000) {
        file.write("\n");
        file.flush();
    }

    qDebug() << "Done.";
    return true;
}

uint qHash(const SenderData& key)
{
    return qHash(QString(key.sender + "\n" + key.realname + "\n" + key.avatarurl));
}

bool operator==(const SenderData& a, const SenderData& b)
{
    return a.sender == b.sender && a.realname == b.realname && a.avatarurl == b.avatarurl;
}
