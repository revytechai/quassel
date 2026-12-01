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

#include "corepasswordresolver.h"

#include <utility>

#include "passwordstore.h"

PasswordStore* CorePasswordResolver::store() const
{
    return _hasOverride ? _override : PasswordStore::instance();
}

void CorePasswordResolver::setStoreOverride(PasswordStore* store)
{
    _hasOverride = true;
    _override = store;
}

bool CorePasswordResolver::shouldQuery(const CoreAccount& account, const QString& previousError, bool transportSecure) const
{
    return store() && !_queried && previousError.isEmpty() && transportSecure && account.useKeychain()
           && !account.user().isEmpty() && account.password().isEmpty() && !account.isInternal();
}

void CorePasswordResolver::query(CoreAccount* account, QObject* context, std::function<void()> done)
{
    PasswordStore* s = store();
    _queried = true;
    ++_generation;
    if (!s) {
        done();
        return;
    }
    const quint64 generation = _generation;
    s->readPassword(PasswordStore::serviceName(*account), account->user(), context,
                    [this, account, context, generation, done = std::move(done)](PasswordStore::ReadStatus status, const QString& password) mutable {
        if (generation != _generation)
            return;  // superseded by cancel() or a newer query
        if (status == PasswordStore::ReadStatus::Found) {
            account->setPassword(password);
            _fromKeychain = true;
            done();
            return;
        }
        if (status == PasswordStore::ReadStatus::Failed) {
            done();  // an error is not a miss: no fallback, straight to the prompt
            return;
        }
        // Miss: the user may have filed the item under the bare host name
        QStringList services;
        const QString host = account->hostName();
        if (!host.isEmpty()) {
            services << host;
            if (host.toLower() != host)
                services << host.toLower();
        }
        queryFallback(account, context, generation, services, std::move(done));
    });
}

void CorePasswordResolver::queryFallback(CoreAccount* account, QObject* context, quint64 generation, QStringList services, std::function<void()> done)
{
    PasswordStore* s = store();
    if (services.isEmpty() || !s) {
        done();
        return;
    }
    const QString service = services.takeFirst();
    s->readPassword(service, account->user(), context,
                            [this, account, context, generation, services, done = std::move(done)](PasswordStore::ReadStatus status, const QString& password) mutable {
        if (generation != _generation)
            return;
        if (status == PasswordStore::ReadStatus::Found) {
            account->setPassword(password);
            _fromKeychain = true;
            done();
            return;
        }
        if (status == PasswordStore::ReadStatus::Failed) {
            done();
            return;
        }
        queryFallback(account, context, generation, services, std::move(done));
    });
}

void CorePasswordResolver::cancel()
{
    ++_generation;
}

void CorePasswordResolver::passwordEntered()
{
    _fromKeychain = false;
}

void CorePasswordResolver::loginFailed(CoreAccount* account)
{
    if (_fromKeychain) {
        account->setPassword(QString());
        _fromKeychain = false;
    }
}

CoreAccount CorePasswordResolver::loginSucceeded(const CoreAccount& account) const
{
    // A password read from the keychain stays in the keychain: the copy that gets saved does not carry it.
    // The account had no password when the keychain was asked (see shouldQuery()), so nothing stored is dropped.
    if (!_fromKeychain)
        return account;

    CoreAccount stripped = account;
    stripped.setPassword(QString());
    return stripped;
}
