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

#include <memory>

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QHash>
#include <QMetaObject>
#include <QSettings>
#include <QStringList>
#include <QTemporaryDir>

#include "corepasswordresolver.h"
#include "coreaccount.h"
#include "integrationtestsupport.h"
#include "passwordstore.h"
#include "testglobal.h"

using namespace ::testing;

namespace {

const QString kSentinel = QStringLiteral("KC-SENTINEL-7f3a");

QStringList s_messages;
QtMessageHandler s_previousHandler{nullptr};

void collectingHandler(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    Q_UNUSED(type)
    Q_UNUSED(context)
    s_messages << message;
}

/// In-memory store with queued delivery. Never touches a real keychain.
class FakePasswordStore : public PasswordStore
{
public:
    struct Write
    {
        QString service;
        QString account;
        QString password;
    };

    bool isAvailable() const override { return available; }

    void readPassword(const QString& service, const QString& account, QObject* context, ReadCallback callback) override
    {
        ++reads;
        const bool hit = !failReads && items.contains(service + QLatin1Char('\n') + account);
        const QString password = hit ? items.value(service + QLatin1Char('\n') + account) : QString();
        QMetaObject::invokeMethod(context, [hit, password, callback]() { callback(hit, password); }, Qt::QueuedConnection);
    }

    void writePassword(const QString& service, const QString& account, const QString& password) override
    {
        writes.append({service, account, password});
    }

    bool available{true};
    bool failReads{false};
    int reads{0};
    QList<Write> writes;
    QHash<QString, QString> items;
};

CoreAccount keychainAccount()
{
    CoreAccount account(AccountId(1));
    account.setHostName("Core.Example.ORG");
    account.setPort(4242);
    account.setUser("alice");
    account.setStorePassword(true);
    account.setUseKeychain(true);
    return account;
}

}  // namespace

class PasswordStoreTest : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { test::QuasselTestSupport::ensureInitialized(Quassel::ClientOnly); }

    void SetUp() override
    {
        s_messages.clear();
        s_previousHandler = qInstallMessageHandler(collectingHandler);
        PasswordStore::setInstance(&store);
        store.items.insert(PasswordStore::serviceName(keychainAccount()) + QLatin1Char('\n') + "alice", kSentinel);
    }

    void TearDown() override
    {
        PasswordStore::setInstance(nullptr);
        qInstallMessageHandler(s_previousHandler);
        for (const QString& message : s_messages)
            EXPECT_FALSE(message.contains(kSentinel)) << "a log line carried the password";
    }

    /// Runs the queued deliveries
    static void drain() { QCoreApplication::processEvents(); }

    FakePasswordStore store;
};

TEST_F(PasswordStoreTest, serviceNameLowercasesHostAndIncludesPort)
{
    EXPECT_EQ(PasswordStore::serviceName(keychainAccount()), "quassel-core:core.example.org:4242");
}

TEST_F(PasswordStoreTest, keychainAccountNeverSerializesPassword)
{
    CoreAccount account = keychainAccount();
    account.setPassword(kSentinel);

    QVariantMap map = account.toVariantMap(false);
    EXPECT_TRUE(map.value("Password").toString().isEmpty());
    EXPECT_TRUE(map.value("UseKeychain").toBool());
    EXPECT_TRUE(map.value("StorePassword").toBool());

    CoreAccount restored;
    restored.fromVariantMap(map);
    EXPECT_TRUE(restored.useKeychain());
    EXPECT_TRUE(restored.storePassword());
    EXPECT_TRUE(restored.password().isEmpty());
    EXPECT_EQ(restored.user(), "alice");

    // The settings file written from the map must not contain the password
    auto writeIni = [](const QString& path, const QVariantMap& values) {
        {
            QSettings settings(path, QSettings::IniFormat);
            for (auto it = values.constBegin(); it != values.constEnd(); ++it)
                settings.setValue(it.key(), it.value());
            settings.sync();
        }
        QFile file(path);
        EXPECT_TRUE(file.open(QIODevice::ReadOnly));
        return file.readAll();
    };

    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    QByteArray keychainBytes = writeIni(dir.filePath("keychain.ini"), map);
    EXPECT_FALSE(keychainBytes.isEmpty());
    EXPECT_EQ(keychainBytes.indexOf(kSentinel.toUtf8()), -1);

    // Control: the same writer does carry a settings-mode password, so the check above can fail
    CoreAccount plain = keychainAccount();
    plain.setUseKeychain(false);
    plain.setPassword(kSentinel);
    QByteArray plainBytes = writeIni(dir.filePath("plain.ini"), plain.toVariantMap(false));
    EXPECT_NE(plainBytes.indexOf(kSentinel.toUtf8()), -1);
}

TEST_F(PasswordStoreTest, legacyMapIsSettingsMode)
{
    QVariantMap legacy = keychainAccount().toVariantMap(false);
    legacy.remove("UseKeychain");
    legacy["Password"] = kSentinel;
    legacy["StorePassword"] = true;

    CoreAccount account;
    account.fromVariantMap(legacy);
    EXPECT_FALSE(account.useKeychain());
    EXPECT_TRUE(account.storePassword());
    EXPECT_EQ(account.password(), kSentinel);
}

TEST_F(PasswordStoreTest, hitSetsPasswordAndCallsDoneOnce)
{
    CoreAccount account = keychainAccount();
    CorePasswordResolver resolver;
    resolver.setStoreOverride(&store);
    QObject context;

    ASSERT_TRUE(resolver.shouldQuery(account, QString(), true));
    int done = 0;
    resolver.query(&account, &context, [&]() { ++done; });
    EXPECT_EQ(done, 0) << "the callback must not run synchronously";
    drain();

    EXPECT_EQ(done, 1);
    EXPECT_EQ(store.reads, 1);
    EXPECT_EQ(account.password(), kSentinel);
}

TEST_F(PasswordStoreTest, missOrErrorLeavesPasswordEmpty)
{
    {
        store.items.clear();
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        QObject context;
        int done = 0;
        resolver.query(&account, &context, [&]() { ++done; });
        drain();
        EXPECT_EQ(done, 1);
        EXPECT_TRUE(account.password().isEmpty());
    }
    {
        store.failReads = true;
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        QObject context;
        int done = 0;
        resolver.query(&account, &context, [&]() { ++done; });
        drain();
        EXPECT_EQ(done, 1);
        EXPECT_TRUE(account.password().isEmpty());
    }
}

TEST_F(PasswordStoreTest, shouldQueryGates)
{
    CorePasswordResolver resolver;
    resolver.setStoreOverride(&store);

    CoreAccount ask = keychainAccount();
    ask.setStorePassword(false);
    EXPECT_FALSE(resolver.shouldQuery(ask, QString(), true)) << "Ask mode";

    CoreAccount settings = keychainAccount();
    settings.setUseKeychain(false);
    EXPECT_FALSE(resolver.shouldQuery(settings, QString(), true)) << "Settings mode";

    CoreAccount keychain = keychainAccount();
    EXPECT_FALSE(resolver.shouldQuery(keychain, "Invalid username or password", true)) << "previous error";
    EXPECT_FALSE(resolver.shouldQuery(keychain, QString(), false)) << "insecure transport";

    CoreAccount preset = keychainAccount();
    preset.setPassword("typed");
    EXPECT_FALSE(resolver.shouldQuery(preset, QString(), true)) << "preset password";

    CoreAccount internal = keychainAccount();
    internal.setInternal(true);
    EXPECT_FALSE(resolver.shouldQuery(internal, QString(), true)) << "internal core";

    CoreAccount noUser = keychainAccount();
    noUser.setUser(QString());
    EXPECT_FALSE(resolver.shouldQuery(noUser, QString(), true)) << "no user";

    CorePasswordResolver noStore;
    noStore.setStoreOverride(nullptr);
    EXPECT_FALSE(noStore.shouldQuery(keychain, QString(), true)) << "no store";

    // Sanity: the unmodified keychain account does qualify, once
    EXPECT_TRUE(resolver.shouldQuery(keychain, QString(), true));
    QObject context;
    resolver.query(&keychain, &context, []() {});
    drain();
    CoreAccount again = keychainAccount();
    EXPECT_FALSE(resolver.shouldQuery(again, QString(), true)) << "second call";
}

TEST_F(PasswordStoreTest, loginFailedClearsKeychainPasswordWithoutSecondRead)
{
    CoreAccount account = keychainAccount();
    CorePasswordResolver resolver;
    resolver.setStoreOverride(&store);
    QObject context;
    resolver.query(&account, &context, []() {});
    drain();
    ASSERT_EQ(account.password(), kSentinel);

    resolver.loginFailed(&account);
    EXPECT_TRUE(account.password().isEmpty());
    EXPECT_FALSE(resolver.shouldQuery(account, "Invalid username or password", true));
    EXPECT_FALSE(resolver.shouldQuery(account, QString(), true));
    EXPECT_EQ(store.reads, 1);
}

TEST_F(PasswordStoreTest, loginFailedKeepsTypedPassword)
{
    CoreAccount account = keychainAccount();
    account.setPassword("typed");
    CorePasswordResolver resolver;
    resolver.setStoreOverride(&store);
    resolver.loginFailed(&account);
    EXPECT_EQ(account.password(), "typed");
}

TEST_F(PasswordStoreTest, loginSucceededWritesTypedPasswordOnly)
{
    // Typed password: one write, exact key, stripped copy
    {
        CoreAccount account = keychainAccount();
        account.setPassword(kSentinel);
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        resolver.passwordEntered();

        CoreAccount result = resolver.loginSucceeded(account);
        ASSERT_EQ(store.writes.size(), 1);
        EXPECT_EQ(store.writes[0].service, "quassel-core:core.example.org:4242");
        EXPECT_EQ(store.writes[0].account, "alice");
        EXPECT_EQ(store.writes[0].password, kSentinel);
        EXPECT_TRUE(result.password().isEmpty());
        EXPECT_TRUE(result.useKeychain());
        EXPECT_EQ(account.password(), kSentinel) << "the input must not be modified";
    }

    // Keychain-sourced password: no write
    {
        store.writes.clear();
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        QObject context;
        resolver.query(&account, &context, []() {});
        drain();
        ASSERT_EQ(account.password(), kSentinel);

        CoreAccount result = resolver.loginSucceeded(account);
        EXPECT_TRUE(store.writes.isEmpty());
        EXPECT_TRUE(result.password().isEmpty());
    }

    // Settings account: no write, password kept
    {
        store.writes.clear();
        CoreAccount account = keychainAccount();
        account.setUseKeychain(false);
        account.setPassword(kSentinel);
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);

        CoreAccount result = resolver.loginSucceeded(account);
        EXPECT_TRUE(store.writes.isEmpty());
        EXPECT_EQ(result.password(), kSentinel);
    }
}

TEST_F(PasswordStoreTest, doneNeverRunsAfterContextDestroyedOrCancel)
{
    {
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        auto context = std::make_unique<QObject>();
        int done = 0;
        resolver.query(&account, context.get(), [&]() { ++done; });
        context.reset();
        drain();
        EXPECT_EQ(done, 0);
        EXPECT_TRUE(account.password().isEmpty());
    }
    {
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        QObject context;
        int done = 0;
        resolver.query(&account, &context, [&]() { ++done; });
        resolver.cancel();
        drain();
        EXPECT_EQ(done, 0);
        EXPECT_TRUE(account.password().isEmpty()) << "a cancelled read must not overwrite what the user typed";
    }
}

TEST_F(PasswordStoreTest, debugOutputRedactsPassword)
{
    CoreAccount account = keychainAccount();
    account.setPassword(kSentinel);
    qDebug() << account;
    ASSERT_FALSE(s_messages.isEmpty());
    EXPECT_TRUE(s_messages.last().contains("UseKeychain"));
}
