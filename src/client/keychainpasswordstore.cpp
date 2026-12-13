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

#include "keychainpasswordstore.h"

#include <QDebug>

#include <qt6keychain/keychain.h>

KeychainPasswordStore::KeychainPasswordStore(QObject* parent)
    : PasswordStore(parent)
{}

bool KeychainPasswordStore::isAvailable() const
{
    // QtKeychain has no availability probe; a missing backend shows up as a failed read, which falls back to the prompt
    return true;
}

void KeychainPasswordStore::readPassword(const QString& service, const QString& account, QObject* context, ReadCallback callback)
{
    auto* job = new QKeychain::ReadPasswordJob(service, this);
    job->setKey(account);
    job->setInsecureFallback(false);
#if defined(Q_OS_MACOS) && defined(HAVE_QTKEYCHAIN_MACOS_PREF)
    // QtKeychain's default preference makes a read migrate an item found in the file-based keychain: it writes the
    // item to the data protection keychain and deletes the original. We only ever read, so pin the file-based
    // keychain, which is where the security tool and Keychain Access put an item (and the only one QtKeychain
    // before 0.18 knows).
    job->setMacOSKeychainPreference(QKeychain::MacOSKeychainPreference::LegacyKeychain);
#endif
    // With the context as receiver the callback is dropped if the context dies before the job finishes.
    // The job deletes itself once finished.
    connect(job, &QKeychain::Job::finished, context, [service, account, callback](QKeychain::Job* j) {
        auto* readJob = static_cast<QKeychain::ReadPasswordJob*>(j);
        if (readJob->error() == QKeychain::NoError && !readJob->textData().isEmpty()) {
            callback(ReadStatus::Found, readJob->textData());
            return;
        }
        if (readJob->error() == QKeychain::NoError || readJob->error() == QKeychain::EntryNotFound) {
            callback(ReadStatus::NotFound, QString());
            return;
        }
        qWarning() << "Keychain read failed for service" << service << "account" << account << "error" << int(readJob->error());
        callback(ReadStatus::Failed, QString());
    });
    job->start();
}
