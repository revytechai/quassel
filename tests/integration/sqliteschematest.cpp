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

#include <QFile>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>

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
        if (QFile::exists(path))
            EXPECT_TRUE(QFile::remove(path));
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
