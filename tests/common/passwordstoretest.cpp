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
#include <type_traits>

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

// The keychain is a read-only source. A store that could write, replace or delete an item does not compile here.
template<typename T, typename = void>
struct HasWritePassword : std::false_type
{};
template<typename T>
struct HasWritePassword<T, std::void_t<decltype(&T::writePassword)>> : std::true_type
{};
template<typename T, typename = void>
struct HasDeletePassword : std::false_type
{};
template<typename T>
struct HasDeletePassword<T, std::void_t<decltype(&T::deletePassword)>> : std::true_type
{};
static_assert(!HasWritePassword<PasswordStore>::value, "PasswordStore must not be able to write to the keychain");
static_assert(!HasDeletePassword<PasswordStore>::value, "PasswordStore must not be able to delete from the keychain");

const QString kSentinel = QStringLiteral("KC-SENTINEL-7f3a");
const QString kNamespaced = QStringLiteral("quassel-core:core.example.org:4242");

QStringList s_messages;
QtMessageHandler s_previousHandler{nullptr};

void collectingHandler(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    Q_UNUSED(type)
    Q_UNUSED(context)
    s_messages << message;
}

/// In-memory store with queued delivery. Never touches a real keychain. Like the real one, it can only be read.
class FakePasswordStore : public PasswordStore
{
public:
    bool isAvailable() const override { return true; }

    void readPassword(const QString& service, const QString& account, QObject* context, ReadCallback callback) override
    {
        services.append(service);
        const QString key = service + QLatin1Char('\n') + account;
        const ReadStatus status = (failReads || failServices.contains(service)) ? ReadStatus::Failed : (items.contains(key) ? ReadStatus::Found : ReadStatus::NotFound);
        const QString password = status == ReadStatus::Found ? items.value(key) : QString();
        QMetaObject::invokeMethod(context, [status, password, callback]() { callback(status, password); }, Qt::QueuedConnection);
    }

    bool failReads{false};
    QStringList failServices;  ///< reads of these services fail even if failReads is off
    QStringList services;  ///< service of every read, in order
    QHash<QString, QString> items;
};

/// An account that asks for the keychain and has no stored password, the way the settings hand it out
CoreAccount keychainAccount()
{
    CoreAccount account(AccountId(1));
    account.setHostName("Core.Example.ORG");
    account.setPort(4242);
    account.setUser("alice");
    account.setStorePassword(false);
    account.setUseKeychain(true);
    return account;
}

/// The bytes of an ini file holding @a values, as QSettings writes them
QByteArray iniBytes(const QVariantMap& values)
{
    QTemporaryDir dir;
    EXPECT_TRUE(dir.isValid());
    const QString path = dir.filePath("account.ini");
    {
        QSettings settings(path, QSettings::IniFormat);
        for (auto it = values.constBegin(); it != values.constEnd(); ++it)
            settings.setValue(it.key(), it.value());
        settings.sync();
    }
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::ReadOnly));
    return file.readAll();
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
        store.items.insert(kNamespaced + QLatin1Char('\n') + "alice", kSentinel);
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

    /// Runs a whole lookup (namespaced read plus up to two fallback reads) for a fresh keychain account
    CoreAccount runQuery(CorePasswordResolver& resolver, int* done = nullptr)
    {
        CoreAccount account = keychainAccount();
        resolver.setStoreOverride(&store);
        QObject context;
        int count = 0;
        resolver.query(&account, &context, [&]() { ++count; });
        drain();
        drain();
        drain();
        if (done)
            *done = count;
        return account;
    }

    FakePasswordStore store;
};

TEST_F(PasswordStoreTest, serviceNameLowercasesHostAndIncludesPort)
{
    EXPECT_EQ(PasswordStore::serviceName(keychainAccount()), kNamespaced);
}

// The settings follow the rules they always had: the keychain flag changes nothing about what is saved

TEST_F(PasswordStoreTest, toVariantMapKeepsItsRulesWithTheKeychainFlag)
{
    for (bool remember : {false, true}) {
        for (bool force : {false, true}) {
            CoreAccount flagged = keychainAccount();
            flagged.setPassword(kSentinel);
            flagged.setStorePassword(remember);
            CoreAccount plain = flagged;
            plain.setUseKeychain(false);

            const QVariantMap flaggedMap = flagged.toVariantMap(force);
            EXPECT_EQ(flaggedMap.value("Password").toString(), (remember || force) ? kSentinel : QString())
                << "remember " << remember << " force " << force;
            EXPECT_EQ(flaggedMap.value("StorePassword").toBool(), remember);
            EXPECT_TRUE(flaggedMap.value("UseKeychain").toBool());

            // Apart from the flag itself, the map is the one an account without the flag gets
            QVariantMap expected = plain.toVariantMap(force);
            EXPECT_FALSE(expected.value("UseKeychain").toBool());
            expected["UseKeychain"] = true;
            EXPECT_EQ(flaggedMap, expected) << "remember " << remember << " force " << force;
        }
    }
}

TEST_F(PasswordStoreTest, fromVariantMapKeepsItsRulesWithTheKeychainFlag)
{
    // A stored password is kept, and "store" is derived from it as it always was
    CoreAccount remembered = keychainAccount();
    remembered.setPassword(kSentinel);
    remembered.setStorePassword(true);
    CoreAccount restored;
    restored.fromVariantMap(remembered.toVariantMap(false));
    EXPECT_TRUE(restored.useKeychain());
    EXPECT_TRUE(restored.storePassword());
    EXPECT_EQ(restored.password(), kSentinel);
    EXPECT_EQ(restored.user(), "alice");

    // No stored password: "store" is off, whatever StorePassword says, exactly as without the flag
    QVariantMap empty = keychainAccount().toVariantMap(false);
    empty["StorePassword"] = true;
    CoreAccount lookedUp;
    lookedUp.fromVariantMap(empty);
    EXPECT_TRUE(lookedUp.useKeychain());
    EXPECT_FALSE(lookedUp.storePassword());
    EXPECT_TRUE(lookedUp.password().isEmpty());

    // The bytes that reach the settings file: a remembered password is in them, one that is not remembered is not
    EXPECT_NE(iniBytes(remembered.toVariantMap(false)).indexOf(kSentinel.toUtf8()), -1);
    CoreAccount inMemoryOnly = keychainAccount();
    inMemoryOnly.setPassword(kSentinel);
    const QByteArray bytes = iniBytes(inMemoryOnly.toVariantMap(false));
    EXPECT_FALSE(bytes.isEmpty());
    EXPECT_EQ(bytes.indexOf(kSentinel.toUtf8()), -1);
}

TEST_F(PasswordStoreTest, legacyMapHasNoKeychainFlag)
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

// Lookup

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
    EXPECT_EQ(store.services, QStringList({kNamespaced}));
    EXPECT_EQ(account.password(), kSentinel);
}

TEST_F(PasswordStoreTest, missOrErrorLeavesPasswordEmpty)
{
    {
        store.items.clear();
        CorePasswordResolver resolver;
        int done = 0;
        CoreAccount account = runQuery(resolver, &done);
        EXPECT_EQ(done, 1);
        EXPECT_TRUE(account.password().isEmpty());
    }
    {
        store.failReads = true;
        CorePasswordResolver resolver;
        int done = 0;
        CoreAccount account = runQuery(resolver, &done);
        EXPECT_EQ(done, 1);
        EXPECT_TRUE(account.password().isEmpty());
    }
}

TEST_F(PasswordStoreTest, shouldQueryGates)
{
    CorePasswordResolver resolver;
    resolver.setStoreOverride(&store);

    CoreAccount notAsked = keychainAccount();
    notAsked.setUseKeychain(false);
    EXPECT_FALSE(resolver.shouldQuery(notAsked, QString(), true)) << "account does not ask for the keychain";

    CoreAccount keychain = keychainAccount();
    EXPECT_FALSE(resolver.shouldQuery(keychain, "Invalid username or password", true)) << "previous error";
    EXPECT_FALSE(resolver.shouldQuery(keychain, QString(), false)) << "insecure transport";

    // A password the account already has (stored in the settings, or typed) always wins over the keychain
    CoreAccount stored = keychainAccount();
    stored.setStorePassword(true);
    stored.setPassword("stored");
    EXPECT_FALSE(resolver.shouldQuery(stored, QString(), true)) << "stored password";
    CoreAccount typed = keychainAccount();
    typed.setPassword("typed");
    EXPECT_FALSE(resolver.shouldQuery(typed, QString(), true)) << "typed password";

    CoreAccount internal = keychainAccount();
    internal.setInternal(true);
    EXPECT_FALSE(resolver.shouldQuery(internal, QString(), true)) << "internal core";

    CoreAccount noUser = keychainAccount();
    noUser.setUser(QString());
    EXPECT_FALSE(resolver.shouldQuery(noUser, QString(), true)) << "no user";

    CorePasswordResolver noStore;
    noStore.setStoreOverride(nullptr);
    EXPECT_FALSE(noStore.shouldQuery(keychain, QString(), true)) << "no store";

    // "Remember" plays no part: with or without it, an account without a password is looked up
    CoreAccount remember = keychainAccount();
    remember.setStorePassword(true);
    EXPECT_TRUE(resolver.shouldQuery(remember, QString(), true));

    // ... once
    EXPECT_TRUE(resolver.shouldQuery(keychain, QString(), true));
    QObject context;
    resolver.query(&keychain, &context, []() {});
    drain();
    CoreAccount again = keychainAccount();
    EXPECT_FALSE(resolver.shouldQuery(again, QString(), true)) << "second call";
}

TEST_F(PasswordStoreTest, loginFailedClearsKeychainPasswordWithoutSecondRead)
{
    CorePasswordResolver resolver;
    CoreAccount account = runQuery(resolver);
    ASSERT_EQ(account.password(), kSentinel);

    resolver.loginFailed(&account);
    EXPECT_TRUE(account.password().isEmpty()) << "the prompt must not be prefilled with the rejected keychain password";
    EXPECT_FALSE(resolver.shouldQuery(account, "Invalid username or password", true));
    EXPECT_FALSE(resolver.shouldQuery(account, QString(), true));
    EXPECT_EQ(store.services.size(), 1);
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

TEST_F(PasswordStoreTest, loginSucceededStripsOnlyKeychainSourcedPassword)
{
    // Typed password: handed on unchanged
    {
        CoreAccount account = keychainAccount();
        account.setPassword(kSentinel);
        account.setStorePassword(true);
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        resolver.passwordEntered();

        EXPECT_EQ(resolver.loginSucceeded(account), account);
    }

    // Password stored in the settings: handed on unchanged, with or without the flag
    for (bool flag : {false, true}) {
        CoreAccount account = keychainAccount();
        account.setUseKeychain(flag);
        account.setPassword(kSentinel);
        account.setStorePassword(true);
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);

        const CoreAccount result = resolver.loginSucceeded(account);
        EXPECT_EQ(result, account);
        EXPECT_EQ(result.password(), kSentinel);
    }

    // Keychain-sourced password: the copy does not carry it, whether or not "Remember" is set
    for (bool remember : {false, true}) {
        CoreAccount account = keychainAccount();
        account.setStorePassword(remember);
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        QObject context;
        resolver.query(&account, &context, []() {});
        drain();
        ASSERT_EQ(account.password(), kSentinel);

        const CoreAccount result = resolver.loginSucceeded(account);
        EXPECT_TRUE(result.password().isEmpty());
        EXPECT_EQ(result.storePassword(), remember);
        EXPECT_TRUE(result.useKeychain());
        EXPECT_EQ(account.password(), kSentinel) << "the input must not be modified";
    }

    // Keychain-sourced, then replaced by a typed one after a failed login: kept
    {
        CorePasswordResolver resolver;
        CoreAccount account = runQuery(resolver);
        resolver.loginFailed(&account);
        account.setPassword("typed");
        resolver.passwordEntered();

        EXPECT_EQ(resolver.loginSucceeded(account).password(), "typed");
    }

    // Keychain-sourced, then credentials are supplied explicitly without a failed login in between: kept
    {
        CorePasswordResolver resolver;
        CoreAccount account = runQuery(resolver);
        ASSERT_EQ(account.password(), kSentinel);
        account.setPassword("typed");
        account.setStorePassword(true);
        resolver.cancel();
        resolver.passwordEntered();

        EXPECT_EQ(resolver.loginSucceeded(account).password(), "typed");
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

// Fallback to an item filed under the bare host name

TEST_F(PasswordStoreTest, namespacedHitDoesNotFallBack)
{
    store.items.insert(QStringLiteral("Core.Example.ORG\nalice"), QStringLiteral("bare-host-item"));
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_EQ(account.password(), kSentinel) << "the namespaced item wins";
    EXPECT_EQ(store.services, QStringList({kNamespaced}));
}

TEST_F(PasswordStoreTest, namespacedMissBareHitIsKeychainSourced)
{
    store.items.clear();
    store.items.insert(QStringLiteral("Core.Example.ORG\nalice"), kSentinel);
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_EQ(account.password(), kSentinel);
    EXPECT_EQ(store.services, QStringList({kNamespaced, "Core.Example.ORG"})) << "namespaced first, then the host exactly as stored";

    EXPECT_TRUE(resolver.loginSucceeded(account).password().isEmpty());
}

TEST_F(PasswordStoreTest, fallbackTriesLowercasedHostWhenItDiffers)
{
    store.items.clear();
    store.items.insert(QStringLiteral("core.example.org\nalice"), kSentinel);
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_EQ(account.password(), kSentinel);
    EXPECT_EQ(store.services, QStringList({kNamespaced, "Core.Example.ORG", "core.example.org"}));
}

TEST_F(PasswordStoreTest, bothMissPromptsWithEmptyPassword)
{
    store.items.clear();
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_TRUE(account.password().isEmpty());
    EXPECT_EQ(store.services.size(), 3);
}

TEST_F(PasswordStoreTest, namespacedErrorDoesNotFallBack)
{
    store.items.insert(QStringLiteral("Core.Example.ORG\nalice"), kSentinel);
    store.failReads = true;
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_TRUE(account.password().isEmpty());
    EXPECT_EQ(store.services, QStringList({kNamespaced}));
}

TEST_F(PasswordStoreTest, fallbackErrorStopsTheChain)
{
    store.items.clear();
    store.items.insert(QStringLiteral("core.example.org\nalice"), kSentinel);
    store.failServices << "Core.Example.ORG";
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(resolver, &done);
    EXPECT_EQ(done, 1);
    EXPECT_TRUE(account.password().isEmpty());
    EXPECT_EQ(store.services, QStringList({kNamespaced, "Core.Example.ORG"}));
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
        EXPECT_EQ(store.services, QStringList({kNamespaced}));
    }
    // cancel() while the fallback read is in flight: its result is dropped
    {
        store.services.clear();
        CoreAccount account = keychainAccount();
        CorePasswordResolver resolver;
        resolver.setStoreOverride(&store);
        QObject context;
        int done = 0;
        resolver.query(&account, &context, [&]() { ++done; });
        drain();  // namespaced miss delivered, fallback read now queued
        ASSERT_EQ(store.services.size(), 2);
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

// What reaches the settings. The keychain is never written (it cannot be), and nothing read from it is saved.

namespace {

QVariantMap storedAccount()
{
    return CoreAccountSettings().retrieveAccountData(AccountId(1));
}

QString storedPassword()
{
    return storedAccount().value("Password").toString();
}

/// What CoreConnection::onLoginSuccessful() does with the account the auth handler hands over
void loginSucceeded(CoreAccountModel& model, const CorePasswordResolver& resolver, const CoreAccount& account)
{
    model.createOrUpdateAccount(resolver.loginSucceeded(account));
    model.save();
}

/// The account as a newly started client finds it in the settings
CoreAccount reloadedAccount()
{
    CoreAccountModel model;
    model.load();
    return model.account(AccountId(1));
}

}  // namespace

class KeychainSettingsTest : public PasswordStoreTest
{
protected:
    void SetUp() override
    {
        PasswordStoreTest::SetUp();
        CoreAccountSettings().clearAccounts();
    }

    void TearDown() override
    {
        CoreAccountSettings().clearAccounts();
        PasswordStoreTest::TearDown();
    }

    /// Looks the password up for @a account the way a connection does
    void lookUp(CorePasswordResolver& resolver, CoreAccount& account)
    {
        resolver.setStoreOverride(&store);
        ASSERT_TRUE(resolver.shouldQuery(account, QString(), true));
        QObject context;
        resolver.query(&account, &context, []() {});
        drain();
        ASSERT_EQ(account.password(), kSentinel);
    }
};

TEST_F(KeychainSettingsTest, keychainHitIsNeverWrittenToSettings)
{
    CoreAccountModel model;
    model.createOrUpdateAccount(keychainAccount());
    model.save();

    CoreAccount account = reloadedAccount();
    ASSERT_TRUE(account.useKeychain());
    ASSERT_FALSE(account.storePassword());
    ASSERT_TRUE(account.password().isEmpty());

    CorePasswordResolver resolver;
    lookUp(resolver, account);
    loginSucceeded(model, resolver, account);

    EXPECT_TRUE(storedPassword().isEmpty());
    EXPECT_TRUE(storedAccount().value("UseKeychain").toBool());
    EXPECT_FALSE(storedAccount().value("StorePassword").toBool());
    EXPECT_TRUE(model.account(AccountId(1)).password().isEmpty()) << "a later save must have nothing to write either";
    EXPECT_EQ(iniBytes(storedAccount()).indexOf(kSentinel.toUtf8()), -1);
    EXPECT_EQ(iniBytes(model.account(AccountId(1)).toVariantMap(false)).indexOf(kSentinel.toUtf8()), -1);

    // The next start looks it up again
    CoreAccount next = reloadedAccount();
    EXPECT_TRUE(next.password().isEmpty());
    EXPECT_TRUE(CorePasswordResolver().shouldQuery(next, QString(), true));
}

TEST_F(KeychainSettingsTest, keychainHitIsNotWrittenEvenWithRememberSet)
{
    // "Remember" ticked in the account dialog with the password field left empty
    CoreAccount account = keychainAccount();
    account.setStorePassword(true);
    CoreAccountModel model;
    model.createOrUpdateAccount(account);
    model.save();

    CorePasswordResolver resolver;
    lookUp(resolver, account);
    loginSucceeded(model, resolver, account);

    EXPECT_TRUE(storedPassword().isEmpty());
    EXPECT_TRUE(model.account(AccountId(1)).password().isEmpty());
    EXPECT_EQ(iniBytes(storedAccount()).indexOf(kSentinel.toUtf8()), -1);

    model.save();
    EXPECT_TRUE(storedPassword().isEmpty());
}

TEST_F(KeychainSettingsTest, typedPasswordWithRememberIsSavedToSettings)
{
    store.items.clear();
    CoreAccountModel model;
    model.createOrUpdateAccount(keychainAccount());
    model.save();

    // Nothing in the keychain: the prompt comes up, the user types a password and ticks "Remember"
    CorePasswordResolver resolver;
    int done = 0;
    CoreAccount account = runQuery(resolver, &done);
    ASSERT_EQ(done, 1);
    ASSERT_TRUE(account.password().isEmpty());
    const QStringList readsBeforeLogin = store.services;
    account.setPassword(kSentinel);
    account.setStorePassword(true);
    resolver.passwordEntered();
    loginSucceeded(model, resolver, account);

    EXPECT_EQ(storedPassword(), kSentinel);
    EXPECT_TRUE(storedAccount().value("StorePassword").toBool());
    EXPECT_TRUE(storedAccount().value("UseKeychain").toBool());
    EXPECT_EQ(model.account(AccountId(1)).password(), kSentinel);
    EXPECT_TRUE(store.items.isEmpty()) << "the keychain holds nothing it did not hold before";
    EXPECT_EQ(store.services, readsBeforeLogin) << "saving does not go near the keychain";

    // From now on the stored password is used and the keychain is not asked
    const CoreAccount next = reloadedAccount();
    EXPECT_EQ(next.password(), kSentinel);
    EXPECT_TRUE(next.storePassword());
    EXPECT_FALSE(CorePasswordResolver().shouldQuery(next, QString(), true));
}

TEST_F(KeychainSettingsTest, typedPasswordWithoutRememberStaysInMemory)
{
    CoreAccountModel model;
    CoreAccount account = keychainAccount();
    account.setPassword(kSentinel);
    CorePasswordResolver resolver;
    resolver.passwordEntered();
    loginSucceeded(model, resolver, account);

    EXPECT_TRUE(storedPassword().isEmpty());
    EXPECT_EQ(model.account(AccountId(1)).password(), kSentinel) << "kept for this session, as without the keychain";
}

TEST_F(KeychainSettingsTest, storedPasswordSurvivesTickingTheBox)
{
    // An account with a remembered password ...
    CoreAccount account = keychainAccount();
    account.setUseKeychain(false);
    account.setStorePassword(true);
    account.setPassword(kSentinel);
    CoreAccountModel model;
    model.createOrUpdateAccount(account);
    model.save();
    ASSERT_EQ(storedPassword(), kSentinel);

    // ... gets the box ticked. The keychain holds nothing for it.
    store.items.clear();
    account.setUseKeychain(true);
    model.createOrUpdateAccount(account);
    model.save();
    drain();
    EXPECT_EQ(storedPassword(), kSentinel);
    EXPECT_TRUE(storedAccount().value("UseKeychain").toBool());

    // Restart, connect, log in: the stored password is used and stays where it is
    CoreAccount next = reloadedAccount();
    ASSERT_EQ(next.password(), kSentinel);
    CorePasswordResolver resolver;
    resolver.setStoreOverride(&store);
    EXPECT_FALSE(resolver.shouldQuery(next, QString(), true));
    CoreAccountModel restarted;
    restarted.load();
    loginSucceeded(restarted, resolver, next);
    drain();

    EXPECT_EQ(storedPassword(), kSentinel);
    EXPECT_EQ(reloadedAccount().password(), kSentinel);
    EXPECT_TRUE(store.services.isEmpty());
}

TEST_F(KeychainSettingsTest, rejectedKeychainPasswordThenTypedOne)
{
    CoreAccountModel model;
    model.createOrUpdateAccount(keychainAccount());
    model.save();

    // The keychain item is out of date: the core rejects it and the prompt comes up empty
    CoreAccount account = keychainAccount();
    CorePasswordResolver resolver;
    lookUp(resolver, account);
    resolver.loginFailed(&account);
    ASSERT_TRUE(account.password().isEmpty());
    EXPECT_TRUE(storedPassword().isEmpty());

    account.setPassword("typed");
    account.setStorePassword(true);
    resolver.passwordEntered();
    loginSucceeded(model, resolver, account);

    EXPECT_EQ(storedPassword(), "typed");
    EXPECT_EQ(store.items.value(kNamespaced + QLatin1Char('\n') + "alice"), kSentinel) << "the keychain item is left as it was";
}
