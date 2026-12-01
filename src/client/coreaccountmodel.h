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

#pragma once

#include "client-export.h"

#include <QAbstractListModel>
#include <QHash>
#include <QUuid>

#include "coreaccount.h"

class CLIENT_EXPORT CoreAccountModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum
    {
        AccountIdRole = Qt::UserRole,
        UuidRole
    };

    CoreAccountModel(QObject* parent = nullptr);
    CoreAccountModel(const CoreAccountModel* other, QObject* parent = nullptr);

    inline int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;

    CoreAccount account(const QModelIndex&) const;
    CoreAccount account(AccountId) const;
    QList<CoreAccount> accounts() const;
    QList<AccountId> accountIds() const;
    QModelIndex accountIndex(AccountId id) const;

    inline AccountId internalAccount() const;

    AccountId createOrUpdateAccount(const CoreAccount& newAccountData);
    CoreAccount takeAccount(AccountId);
    void removeAccount(AccountId);

    void update(const CoreAccountModel* other);

    /**
     * Remembers the password the core has been asked to change this account to. Nothing changes until
     * finishPasswordChange() reports that the core accepted it.
     */
    void stagePasswordChange(AccountId id, const QString& newPassword);

    /// Applies (and saves) the staged password if the core accepted the change; forgets it otherwise
    void finishPasswordChange(bool success);

    bool operator==(const CoreAccountModel& other) const;
    bool operator!=(const CoreAccountModel& other) const;

public slots:
    void save();
    void load();
    void clear();

    /**
     * Follows a passwordStorageSettled() of another model: if this model's copy of the account is still identical
     * to @a before, it becomes @a after. For a model that is an editable copy of the one being saved.
     */
    void adoptSettledAccount(const CoreAccount& before, const CoreAccount& after);

signals:
    /**
     * save() or a finished keychain write changed how an account's password is stored: the password was dropped
     * after the keychain confirmed holding it, or the account fell back to keeping it in the settings.
     */
    void passwordStorageSettled(const CoreAccount& before, const CoreAccount& after);

protected:
    void insertAccount(const CoreAccount&);
    int findAccountIdx(AccountId) const;

private:
    int listIndex(AccountId);
    void saveAccounts();
    void startKeychainWrite(const CoreAccount& acc);
    void keychainWriteFinished(AccountId id, quint64 serial, bool ok);

    struct PendingKeychainWrite
    {
        quint64 serial;
        QString service;
        QString user;
        QString password;
    };

    QList<CoreAccount> _accounts;
    QSet<AccountId> _removedAccounts;
    AccountId _internalAccount;
    QHash<AccountId, PendingKeychainWrite> _pendingKeychainWrites;  // the one write in flight per account
    quint64 _keychainWriteSerial{0};
    AccountId _stagedPasswordAccount;
    QString _stagedPassword;
};

// Inlines
int CoreAccountModel::rowCount(const QModelIndex&) const
{
    return _accounts.count();
}

AccountId CoreAccountModel::internalAccount() const
{
    return _internalAccount;
}
