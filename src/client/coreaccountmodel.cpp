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

#include "coreaccountmodel.h"

#include <QDebug>

#include "clientsettings.h"
#include "passwordstore.h"
#include "quassel.h"

CoreAccountModel::CoreAccountModel(QObject* parent)
    : QAbstractListModel(parent)
    , _internalAccount(0)
{}

CoreAccountModel::CoreAccountModel(const CoreAccountModel* other, QObject* parent)
    : QAbstractListModel(parent)
    , _internalAccount(0)
{
    update(other);
}

void CoreAccountModel::update(const CoreAccountModel* other)
{
    clear();
    if (other->_accounts.count() > 0) {
        beginInsertRows(QModelIndex(), 0, other->_accounts.count() - 1);
        _accounts = other->_accounts;
        endInsertRows();
    }
    _internalAccount = other->internalAccount();
    _removedAccounts = other->_removedAccounts;
}

void CoreAccountModel::load()
{
    clear();
    CoreAccountSettings s;
    if (s.knownAccounts().isEmpty()) {
        s.checkAndMigrateFlatpakConfig();
    }
    for (AccountId accId : s.knownAccounts()) {
        QVariantMap map = s.retrieveAccountData(accId);
        CoreAccount acc;
        acc.fromVariantMap(map);  // TODO Hook into kwallet/password saving stuff
        insertAccount(acc);
    }
    if (Quassel::runMode() == Quassel::Monolithic && !internalAccount().isValid()) {
        // Make sure we have an internal account in monolithic mode
        CoreAccount intAcc;
        intAcc.setInternal(true);
        intAcc.setAccountName(tr("Internal Core"));
        _internalAccount = createOrUpdateAccount(intAcc);
    }
}

void CoreAccountModel::save()
{
    // The one rule for keychain accounts: a password leaves the settings only after the keychain has confirmed a
    // write of that exact value for that exact item (or if it came from the keychain in the first place, in which
    // case it never reaches this model). An account that asks for the keychain but still carries a password (a
    // saved plaintext one, one typed at the login prompt or in the edit dialog, a changed one) therefore keeps it in
    // the settings while the write is in flight. Without a usable store, or if the write fails, the account falls
    // back to Remember-in-settings.
    PasswordStore* store = PasswordStore::instance();
    for (int i = 0; i < _accounts.count(); ++i) {
        CoreAccount& acc = _accounts[i];
        if (acc.isInternal() || !acc.storePassword() || !acc.useKeychain() || acc.password().isEmpty())
            continue;
        if (!store || !store->isAvailable() || acc.user().isEmpty()) {
            const CoreAccount before = acc;
            acc.setUseKeychain(false);
            emit dataChanged(index(i, 0), index(i, 0));
            emit passwordStorageSettled(before, acc);
        }
        else if (!_pendingKeychainWrites.contains(acc.accountId())) {
            // One write per account at a time; its callback runs save() again and picks up anything edited meanwhile
            startKeychainWrite(acc);
        }
    }
    saveAccounts();
}

void CoreAccountModel::startKeychainWrite(const CoreAccount& acc)
{
    const AccountId id = acc.accountId();
    const PendingKeychainWrite write{++_keychainWriteSerial, PasswordStore::serviceName(acc), acc.user(), acc.password()};
    _pendingKeychainWrites.insert(id, write);
    PasswordStore::instance()->writePassword(write.service, write.user, write.password, this, [this, id, serial = write.serial](bool ok) {
        keychainWriteFinished(id, serial, ok);
    });
}

void CoreAccountModel::keychainWriteFinished(AccountId id, quint64 serial, bool ok)
{
    auto it = _pendingKeychainWrites.find(id);
    if (it == _pendingKeychainWrites.end() || it->serial != serial)
        return;  // the account was removed meanwhile
    const PendingKeychainWrite write = *it;
    _pendingKeychainWrites.erase(it);

    if (!ok)
        qWarning() << "Keychain migration failed for service" << write.service << "account" << write.user
                   << "- keeping the password in the settings";

    const int idx = findAccountIdx(id);
    if (idx < 0)
        return;
    CoreAccount& acc = _accounts[idx];
    if (acc.storePassword() && acc.useKeychain()) {
        const CoreAccount before = acc;
        const bool sameItem = PasswordStore::serviceName(acc) == write.service && acc.user() == write.user;
        if (ok) {
            // Confirmed. Drop the password only if it is the value, and the item, that was written.
            if (sameItem && acc.password() == write.password)
                acc.setPassword(QString());
        }
        else if (acc.password().isEmpty()) {
            // The account was replaced by a copy without the password while the write was in flight
            acc.setPassword(write.password);
            acc.setUseKeychain(false);
        }
        else if (sameItem && acc.password() == write.password) {
            acc.setUseKeychain(false);
        }
        if (acc != before) {
            emit dataChanged(index(idx, 0), index(idx, 0));
            emit passwordStorageSettled(before, acc);
        }
    }
    // Persists the outcome. If host, user or password were edited meanwhile, this starts the write for them.
    save();
}

void CoreAccountModel::saveAccounts()
{
    CoreAccountSettings s;
    for (AccountId id : _removedAccounts) {
        s.removeAccount(id);
        _pendingKeychainWrites.remove(id);
    }
    _removedAccounts.clear();
    for (const CoreAccount& acc : accounts()) {
        QVariantMap map = acc.toVariantMap(false);  // TODO Hook into kwallet/password saving stuff
        if (acc.storePassword() && acc.useKeychain()) {
            // Not confirmed by the keychain yet: the settings keep the password. That also holds if the account
            // was meanwhile replaced by a copy without it (e.g. the result of a login with a keychain password).
            if (!acc.password().isEmpty())
                map["Password"] = acc.password();
            else if (_pendingKeychainWrites.contains(acc.accountId()))
                map["Password"] = _pendingKeychainWrites.value(acc.accountId()).password;
        }
        s.storeAccountData(acc.accountId(), map);
    }
}

void CoreAccountModel::adoptSettledAccount(const CoreAccount& before, const CoreAccount& after)
{
    // Only an untouched copy follows; one the user has edited since keeps its edits
    const int idx = findAccountIdx(before.accountId());
    if (idx >= 0 && _accounts[idx] == before)
        createOrUpdateAccount(after);
}

void CoreAccountModel::stagePasswordChange(AccountId id, const QString& newPassword)
{
    _stagedPasswordAccount = id;
    _stagedPassword = newPassword;
}

void CoreAccountModel::finishPasswordChange(bool success)
{
    const AccountId id = _stagedPasswordAccount;
    const QString newPassword = _stagedPassword;
    _stagedPasswordAccount = AccountId();
    _stagedPassword.clear();

    const int idx = findAccountIdx(id);
    if (!success || idx < 0)
        return;  // rejected by the core: the account keeps the password that still works
    _accounts[idx].setPassword(newPassword);
    emit dataChanged(index(idx, 0), index(idx, 0));
    save();
}

void CoreAccountModel::clear()
{
    beginResetModel();
    _internalAccount = 0;
    _accounts.clear();
    endResetModel();
}

QVariant CoreAccountModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= rowCount() || index.column() >= 1)
        return QVariant();

    switch (role) {
    case Qt::DisplayRole:
        return accounts().at(index.row()).accountName();
    case AccountIdRole:
        return QVariant::fromValue(accounts().at(index.row()).accountId());
    case UuidRole:
        return accounts().at(index.row()).uuid().toString();

    default:
        return QVariant();
    }
}

CoreAccount CoreAccountModel::account(AccountId id) const
{
    int idx = findAccountIdx(id);
    if (idx >= 0)
        return _accounts.value(idx);
    return CoreAccount();
}

CoreAccount CoreAccountModel::account(const QModelIndex& idx) const
{
    if (idx.isValid() && idx.row() < _accounts.count())
        return _accounts.value(idx.row());
    return CoreAccount();
}

QList<CoreAccount> CoreAccountModel::accounts() const
{
    return _accounts;
}

QList<AccountId> CoreAccountModel::accountIds() const
{
    QList<AccountId> list;
    for (const CoreAccount& acc : accounts())
        list << acc.accountId();
    return list;
}

bool CoreAccountModel::operator==(const CoreAccountModel& other) const
{
    return _accounts == other._accounts;
}

bool CoreAccountModel::operator!=(const CoreAccountModel& other) const
{
    return !(*this == other);
}

// TODO with Qt 4.6, use QAbstractItemModel move semantics to properly do this
AccountId CoreAccountModel::createOrUpdateAccount(const CoreAccount& newAcc)
{
    CoreAccount acc = newAcc;

    if (acc.uuid().isNull())
        acc.setUuid(QUuid::createUuid());

    if (!acc.accountId().isValid()) {
        // find free Id
        AccountId newId = 0;
        const QList<AccountId>& ids = accountIds();
        for (int i = 1;; i++) {
            if (!_removedAccounts.contains(i) && !ids.contains(i)) {
                newId = i;
                break;
            }
        }
        acc.setAccountId(newId);
        insertAccount(acc);
    }
    else {
        int idx = findAccountIdx(acc.accountId());
        if (idx >= 0) {
            if (acc.accountName() == accounts().at(idx).accountName()) {
                _accounts[idx] = acc;
                emit dataChanged(index(idx, 0), index(idx, 0));
            }
            else {
                takeAccount(acc.accountId());
                insertAccount(acc);
            }
        }
        else
            insertAccount(acc);
    }
    return acc.accountId();
}

void CoreAccountModel::insertAccount(const CoreAccount& acc)
{
    if (acc.isInternal()) {
        if (internalAccount().isValid()) {
            qWarning() << "Trying to insert a second internal account in CoreAccountModel, ignoring";
            return;
        }
        _internalAccount = acc.accountId();
    }

    // check for Quuid
    int idx = 0;
    while (idx < _accounts.count() && acc.accountName() > _accounts.at(idx).accountName() && !acc.isInternal())
        ++idx;

    beginInsertRows(QModelIndex(), idx, idx);
    _accounts.insert(idx, acc);
    endInsertRows();
}

CoreAccount CoreAccountModel::takeAccount(AccountId accId)
{
    int idx = findAccountIdx(accId);
    if (idx < 0)
        return CoreAccount();

    beginRemoveRows(QModelIndex(), idx, idx);
    CoreAccount acc = _accounts.takeAt(idx);
    endRemoveRows();

    if (acc.isInternal())
        _internalAccount = 0;

    return acc;
}

void CoreAccountModel::removeAccount(AccountId accId)
{
    takeAccount(accId);
    _removedAccounts.insert(accId);
}

QModelIndex CoreAccountModel::accountIndex(AccountId accId) const
{
    for (int i = 0; i < _accounts.count(); i++) {
        if (_accounts.at(i).accountId() == accId)
            return index(i, 0);
    }
    return {};
}

int CoreAccountModel::findAccountIdx(AccountId id) const
{
    QModelIndex idx = accountIndex(id);
    return idx.isValid() ? idx.row() : -1;
}
