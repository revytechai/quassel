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

#include "passwordstore.h"

#include <QCoreApplication>

#include "coreaccount.h"

#ifdef HAVE_KEYCHAIN
#    include "keychainpasswordstore.h"
#endif

namespace {

PasswordStore* s_override{nullptr};

}  // namespace

PasswordStore::PasswordStore(QObject* parent)
    : QObject(parent)
{}

PasswordStore* PasswordStore::instance()
{
    if (s_override)
        return s_override;
#ifdef HAVE_KEYCHAIN
    static PasswordStore* defaultStore = nullptr;
    if (!defaultStore && qApp)
        defaultStore = new KeychainPasswordStore(qApp);
    return defaultStore;
#else
    return nullptr;
#endif
}

void PasswordStore::setInstance(PasswordStore* store)
{
    s_override = store;
}

QString PasswordStore::serviceName(const CoreAccount& account)
{
    return QStringLiteral("quassel-core:") + account.hostName().toLower() + QLatin1Char(':') + QString::number(account.port());
}
