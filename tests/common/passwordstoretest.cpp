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

#include <algorithm>
#include <memory>

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QHash>
#include <QMetaObject>
#include <QSettings>
#include <QStringList>
#include <QTemporaryDir>

#include "clientsettings.h"
#include "coreaccount.h"
#include "coreaccountmodel.h"
#include "corepasswordresolver.h"
#include "quassel.h"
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
        deliver(service, account, context, callback);
    }

    void readPasswordReadOnly(const QString& service, const QString& account, QObject* context, ReadCallback callback) override
    {
        readOnlyServices.append(service);
        deliver(service, account, context, callback);
    }

    void writePassword(const QString& service, const QString& account, const QString& password, QObject* context, WriteCallback callback) override
    {
        writes.append({service, account, password});
        const bool ok = !failWrites;
        if (ok)
            items.insert(service + QLatin1Char('\n') + account, password);
        if (callback && context)
            QMetaObject::invokeMethod(context, [ok, callback]() { callback(ok); }, Qt::QueuedConnection);
    }

    void deliver(const QString& service, const QString& account, QObject* context, ReadCallback callback)
    {
        const QString key = service + QLatin1Char('\n') + account;
        const ReadStatus status = failReads ? ReadStatus::Failed : (items.contains(key) ? ReadStatus::Found : ReadStatus::NotFound);
        const QString password = status == ReadStatus::Found ? items.value(key) : QString();
        QMetaObject::invokeMethod(context, [status, password, callback]() { callback(status, password); }, Qt::QueuedConnection);
    }

    bool available{true};
    QStringList readOnlyServices;
    bool failReads{false};
    bool failWrites{false};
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
        drain();  // miss is followed by the read-only fallbacks (bare and lowercased host)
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

// Fallback to an item the user already has under the bare host name (created outside Quassel)

namespace {

/// Account whose host is stored in mixed case, with only a bare-host item in the store
CoreAccount runQuery(FakePasswordStore& store, CorePasswordResolver& resolver, int* done = nullptr)
{
    CoreAccount account = keychainAccount();
    resolver.setStoreOverride(&store);
    QObject context;
    int count = 0;
    resolver.query(&account, &context, [&]() { ++count; });
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    if (done)
        *done = count;
    return account;
}

}  // namespace

TEST_F(PasswordStoreTest, namespacedHitDoesNotFallBack)
{
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(store, resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_EQ(account.password(), kSentinel);
    EXPECT_EQ(store.reads, 1);
    EXPECT_TRUE(store.readOnlyServices.isEmpty());
}

TEST_F(PasswordStoreTest, namespacedMissBareHitIsKeychainSourcedAndNeverWritten)
{
    store.items.clear();
    store.items.insert(QStringLiteral("Core.Example.ORG\nalice"), kSentinel);
    CorePasswordResolver resolver;
    resolver.setStoreOverride(&store);
    CoreAccount account = keychainAccount();
    QObject context;
    int done = 0;
    resolver.query(&account, &context, [&]() { ++done; });
    drain();
    drain();
    EXPECT_EQ(done, 1);
    EXPECT_EQ(account.password(), kSentinel);
    EXPECT_EQ(store.reads, 1);
    ASSERT_EQ(store.readOnlyServices.size(), 1);
    EXPECT_EQ(store.readOnlyServices[0], "Core.Example.ORG") << "host exactly as stored in the account";

    CoreAccount result = resolver.loginSucceeded(account);
    EXPECT_TRUE(store.writes.isEmpty()) << "a bare-host password must not be copied to the namespaced item";
    EXPECT_TRUE(result.password().isEmpty());
}

TEST_F(PasswordStoreTest, fallbackTriesLowercasedHostWhenItDiffers)
{
    store.items.clear();
    store.items.insert(QStringLiteral("core.example.org\nalice"), kSentinel);
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(store, resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_EQ(account.password(), kSentinel);
    EXPECT_EQ(store.readOnlyServices, QStringList({"Core.Example.ORG", "core.example.org"}));
}

TEST_F(PasswordStoreTest, bothMissPromptsWithEmptyPassword)
{
    store.items.clear();
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(store, resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_TRUE(account.password().isEmpty());
    EXPECT_EQ(store.readOnlyServices.size(), 2);
    EXPECT_TRUE(store.writes.isEmpty());
}

TEST_F(PasswordStoreTest, namespacedErrorDoesNotFallBack)
{
    store.items.insert(QStringLiteral("Core.Example.ORG\nalice"), kSentinel);
    store.failReads = true;
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(store, resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_TRUE(account.password().isEmpty());
    EXPECT_EQ(store.reads, 1);
    EXPECT_TRUE(store.readOnlyServices.isEmpty());
}

TEST_F(PasswordStoreTest, fallbackUsesReadOnlyPathAndNeverWrites)
{
    store.items.clear();
    store.items.insert(QStringLiteral("Core.Example.ORG\nalice"), kSentinel);
    CorePasswordResolver resolver;
    CoreAccount account = runQuery(store, resolver);
    EXPECT_EQ(store.reads, 1) << "only the namespaced read uses the default path";
    EXPECT_EQ(store.readOnlyServices.size(), 1);
    EXPECT_TRUE(store.writes.isEmpty());
}

TEST_F(PasswordStoreTest, generationGuardHoldsAcrossTwoStepRead)
{
    store.items.clear();
    store.items.insert(QStringLiteral("Core.Example.ORG\nalice"), kSentinel);

    // cancel() between the namespaced miss and the fallback read: the fallback never starts
    {
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        QObject context;
        int done = 0;
        resolver.query(&account, &context, [&]() { ++done; });
        resolver.cancel();
        drain();
        drain();
        EXPECT_EQ(done, 0);
        EXPECT_TRUE(account.password().isEmpty());
        EXPECT_TRUE(store.readOnlyServices.isEmpty());
    }
    // cancel() while the fallback read is in flight: its result is dropped
    {
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        QObject context;
        int done = 0;
        resolver.query(&account, &context, [&]() { ++done; });
        drain();  // namespaced miss delivered, fallback read now queued
        ASSERT_EQ(store.readOnlyServices.size(), 1);
        resolver.cancel();
        drain();
        EXPECT_EQ(done, 0);
        EXPECT_TRUE(account.password().isEmpty()) << "a cancelled read must not overwrite what the user typed";
    }
    // context destroyed while the fallback read is in flight
    {
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        auto context = std::make_unique<QObject>();
        int done = 0;
        resolver.query(&account, context.get(), [&]() { ++done; });
        drain();
        context.reset();
        drain();
        EXPECT_EQ(done, 0);
        EXPECT_TRUE(account.password().isEmpty());
    }
}

// Moving a saved password into the keychain: the settings copy goes only after the write is confirmed

namespace {

QString storedPassword()
{
    return CoreAccountSettings().retrieveAccountData(AccountId(1)).value("Password").toString();
}

/// Account 1 as the settings hold it before the migration: a saved plaintext password, no keychain
CoreAccount plaintextAccount()
{
    CoreAccount account = keychainAccount();
    account.setUseKeychain(false);
    account.setPassword(kSentinel);
    return account;
}

}  // namespace

class KeychainMigrationTest : public PasswordStoreTest
{
protected:
    void SetUp() override
    {
        PasswordStoreTest::SetUp();
        store.items.clear();
        CoreAccountSettings().clearAccounts();
    }

    void TearDown() override
    {
        CoreAccountSettings().clearAccounts();
        PasswordStoreTest::TearDown();
    }

    /// Saves the plaintext account, then the user ticks "Store in system keychain" and applies
    void saveSettingsThenTickKeychain(CoreAccountModel& model)
    {
        model.createOrUpdateAccount(plaintextAccount());
        model.save();
        ASSERT_EQ(storedPassword(), kSentinel);
        CoreAccount ticked = plaintextAccount();
        ticked.setUseKeychain(true);
        model.createOrUpdateAccount(ticked);
        model.save();
    }
};

TEST_F(KeychainMigrationTest, confirmedWriteStripsSettingsCopy)
{
    CoreAccountModel model;
    saveSettingsThenTickKeychain(model);

    // Not confirmed yet: the settings still hold the password
    EXPECT_EQ(storedPassword(), kSentinel);
    drain();

    ASSERT_EQ(store.writes.size(), 1);
    EXPECT_EQ(store.writes[0].service, "quassel-core:core.example.org:4242");
    EXPECT_EQ(store.writes[0].account, "alice");
    EXPECT_EQ(store.items.value(store.writes[0].service + QLatin1Char('\n') + "alice"), kSentinel);
    EXPECT_TRUE(storedPassword().isEmpty());
    EXPECT_TRUE(CoreAccountSettings().retrieveAccountData(AccountId(1)).value("UseKeychain").toBool());
    EXPECT_TRUE(model.account(AccountId(1)).password().isEmpty());

    model.save();  // an ordinary later save writes nothing more
    drain();
    EXPECT_EQ(store.writes.size(), 1);
}

TEST_F(KeychainMigrationTest, failedWriteKeepsPasswordInSettings)
{
    store.failWrites = true;
    CoreAccountModel model;
    saveSettingsThenTickKeychain(model);
    drain();

    ASSERT_EQ(store.writes.size(), 1);
    const QVariantMap map = CoreAccountSettings().retrieveAccountData(AccountId(1));
    EXPECT_EQ(map.value("Password").toString(), kSentinel) << "nothing may be lost";
    EXPECT_FALSE(map.value("UseKeychain").toBool());
    EXPECT_TRUE(map.value("StorePassword").toBool());
    EXPECT_EQ(model.account(AccountId(1)).password(), kSentinel);
    EXPECT_FALSE(model.account(AccountId(1)).useKeychain());
    // The warning names service, account and error only
    EXPECT_TRUE(std::any_of(s_messages.cbegin(), s_messages.cend(), [](const QString& m) { return m.contains("Keychain migration failed"); }));
}

TEST_F(KeychainMigrationTest, contextDyingBeforeCompletionChangesNothing)
{
    auto model = std::make_unique<CoreAccountModel>();
    saveSettingsThenTickKeychain(*model);
    model.reset();
    drain();

    EXPECT_EQ(store.writes.size(), 1);
    EXPECT_EQ(storedPassword(), kSentinel);
}

TEST_F(KeychainMigrationTest, noUsableStoreNeverStripsWithoutKeychainCopy)
{
    store.available = false;
    {
        CoreAccountModel model;
        saveSettingsThenTickKeychain(model);
        drain();
        EXPECT_TRUE(store.writes.isEmpty());
        EXPECT_EQ(storedPassword(), kSentinel);
        EXPECT_FALSE(CoreAccountSettings().retrieveAccountData(AccountId(1)).value("UseKeychain").toBool());
    }

    // No store at all (the build without QtKeychain)
    PasswordStore::setInstance(nullptr);
    if (PasswordStore::instance() == nullptr) {
        CoreAccountSettings().clearAccounts();
        CoreAccountModel model;
        saveSettingsThenTickKeychain(model);
        EXPECT_EQ(storedPassword(), kSentinel);
        EXPECT_FALSE(CoreAccountSettings().retrieveAccountData(AccountId(1)).value("UseKeychain").toBool());
    }
    PasswordStore::setInstance(&store);
}
