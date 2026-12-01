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

#include <functional>

#include <QObject>
#include <QString>
#include <QStringList>

#include "coreaccount.h"

class PasswordStore;

/**
 * Decides when to look a core account password up in the password store, applies it, and keeps track of
 * whether the password in use came from there.
 *
 * The store is a read-only source: nothing here ever writes to it, and a password that came from it is never
 * handed on to be saved in the settings.
 *
 * One resolver belongs to one connection attempt. It never blocks and never runs an event loop.
 */
class CLIENT_EXPORT CorePasswordResolver
{
public:
    /// True if the keychain should be consulted before prompting: the account asks for it and has no password
    bool shouldQuery(const CoreAccount& account, const QString& previousError, bool transportSecure) const;

    /**
     * Reads "quassel-core:<host>:<port>". Only on a plain miss (not on an error) it then reads the item under the
     * bare host name as stored in the account, then under its lowercased form if that differs.
     * Calls @a done (once) when the result has been applied.
     * @a done is not called if cancel() was called meanwhile or @a context was destroyed.
     */
    void query(CoreAccount* account, QObject* context, std::function<void()> done);

    /// Ignores the result of any read still in flight
    void cancel();

    /// The user typed credentials: they are no longer keychain-sourced
    void passwordEntered();

    /// The core rejected the login: forget a password that came from the keychain
    void loginFailed(CoreAccount* account);

    /**
     * The core confirmed the login. Returns the account to hand on for saving: a copy without the password if
     * (and only if) that password was read from the keychain, so that it can never end up in the settings; any
     * other account is returned unchanged.
     */
    CoreAccount loginSucceeded(const CoreAccount& account) const;

    /// Uses @a store (possibly nullptr, meaning "no store") instead of PasswordStore::instance(); for tests
    void setStoreOverride(PasswordStore* store);

private:
    PasswordStore* store() const;
    void queryFallback(CoreAccount* account, QObject* context, quint64 generation, QStringList services, std::function<void()> done);

    bool _queried{false};
    bool _fromKeychain{false};
    quint64 _generation{0};
    bool _hasOverride{false};
    PasswordStore* _override{nullptr};
};
