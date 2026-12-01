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
    // With the context as receiver the callback is dropped if the context dies before the job finishes.
    // The job deletes itself once finished.
    connect(job, &QKeychain::Job::finished, context, [service, account, callback](QKeychain::Job* j) {
        auto* readJob = static_cast<QKeychain::ReadPasswordJob*>(j);
        if (readJob->error() == QKeychain::NoError && !readJob->textData().isEmpty()) {
            callback(true, readJob->textData());
            return;
        }
        if (readJob->error() != QKeychain::NoError && readJob->error() != QKeychain::EntryNotFound)
            qWarning() << "Keychain read failed for service" << service << "account" << account << "error" << int(readJob->error());
        callback(false, QString());
    });
    job->start();
}

void KeychainPasswordStore::writePassword(const QString& service, const QString& account, const QString& password)
{
    auto* job = new QKeychain::WritePasswordJob(service, this);
    job->setKey(account);
    job->setInsecureFallback(false);
    job->setTextData(password);
    connect(job, &QKeychain::Job::finished, this, [service, account](QKeychain::Job* j) {
        if (j->error() != QKeychain::NoError)
            qWarning() << "Keychain write failed for service" << service << "account" << account << "error" << int(j->error());
    });
    job->start();
}
