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

class CoreAccount;

/**
 * Abstract access to a secret store that holds core account passwords.
 *
 * The default implementation (KeychainPasswordStore) talks to the system keychain through QtKeychain and only
 * exists when Quassel is built with it; without it, instance() returns nullptr and behavior is exactly the
 * pre-keychain one.
 */
class CLIENT_EXPORT PasswordStore : public QObject
{
    Q_OBJECT

public:
    /// Outcome of a read: a miss (no such item) is told apart from a failure (denied, no backend, ...)
    enum class ReadStatus
    {
        Found,
        NotFound,
        Failed
    };

    using ReadCallback = std::function<void(ReadStatus status, const QString& password)>;

    explicit PasswordStore(QObject* parent = nullptr);

    /// Whether this store can be offered to the user at all
    virtual bool isAvailable() const = 0;

    /**
     * Looks up the password stored for service/account.
     *
     * The callback fires at most once, never synchronously, and never after @a context has been destroyed.
     */
    virtual void readPassword(const QString& service, const QString& account, QObject* context, ReadCallback callback) = 0;

    /**
     * Like readPassword(), for an item that belongs to the user and not to Quassel (e.g. one created by another
     * tool). It must never modify, migrate or delete the item. On macOS this reads the legacy keychain only,
     * because QtKeychain's default read migrates a legacy item into the data protection keychain and deletes the
     * original.
     */
    virtual void readPasswordReadOnly(const QString& service, const QString& account, QObject* context, ReadCallback callback) = 0;

    /// Result of a write: true once the store has confirmed it persisted the item
    using WriteCallback = std::function<void(bool ok)>;

    /**
     * Stores @a password for service/account.
     *
     * If @a callback is set it fires at most once, never synchronously, and never after @a context has been
     * destroyed; @a context is then required.
     */
    virtual void writePassword(const QString& service, const QString& account, const QString& password, QObject* context = nullptr,
                               WriteCallback callback = {}) = 0;

    /// The store in use, or nullptr if there is none. Not owned by the caller.
    static PasswordStore* instance();

    /// Replaces the store in use (non-owning). Passing nullptr restores the default.
    static void setInstance(PasswordStore* store);

    /// Keychain service name for a core account: "quassel-core:<host lowercased>:<port>"
    static QString serviceName(const CoreAccount& account);
};
