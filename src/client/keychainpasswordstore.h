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

#include "passwordstore.h"

/// PasswordStore backed by the system keychain through QtKeychain
class KeychainPasswordStore : public PasswordStore
{
    Q_OBJECT

public:
    explicit KeychainPasswordStore(QObject* parent = nullptr);

    bool isAvailable() const override;
    void readPassword(const QString& service, const QString& account, QObject* context, ReadCallback callback) override;
    void readPasswordReadOnly(const QString& service, const QString& account, QObject* context, ReadCallback callback) override;
    void writePassword(const QString& service, const QString& account, const QString& password, QObject* context = nullptr,
                       WriteCallback callback = {}) override;

private:
    void startRead(const QString& service, const QString& account, QObject* context, ReadCallback callback, bool readOnly);
};
