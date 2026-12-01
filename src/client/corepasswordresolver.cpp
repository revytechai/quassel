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
    return store() && !_queried && previousError.isEmpty() && transportSecure && account.storePassword() && account.useKeychain()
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
    s->readPassword(PasswordStore::serviceName(*account), account->user(), context, [this, account, generation, done = std::move(done)](bool found, const QString& password) {
        if (generation != _generation)
            return;  // superseded by cancel() or a newer query
        if (found) {
            account->setPassword(password);
            _fromKeychain = true;
        }
        done();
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

CoreAccount CorePasswordResolver::loginSucceeded(const CoreAccount& account)
{
    if (!(account.storePassword() && account.useKeychain()))
        return account;

    PasswordStore* s = store();
    if (!_fromKeychain && s && !account.password().isEmpty())
        s->writePassword(PasswordStore::serviceName(account), account.user(), account.password());

    CoreAccount stripped = account;
    stripped.setPassword(QString());
    return stripped;
}
