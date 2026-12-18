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

#include "storage.h"

#include <array>

#include <argon2.h>

#include <QCryptographicHash>
#include <QRandomGenerator>

namespace {
// Hash version 2 fixes the accepted Argon2id cost and output lengths so
// imported or corrupt rows cannot select an unbounded verification cost.
constexpr uint32_t memoryKiB = 19 * 1024;
constexpr uint32_t iterations = 2;
constexpr uint32_t parallelism = 1;
constexpr uint32_t digestBytes = 32;
using Salt = std::array<quint32, 4>;

bool verifyArgon2id(const QString& password, const QString& hash)
{
    const auto encoded = hash.toLatin1();
    const auto expectedSize = argon2_encodedlen(iterations, memoryKiB, parallelism, sizeof(Salt), digestBytes, Argon2_id);
    if (encoded.size() + 1 != static_cast<qsizetype>(expectedSize)
        || !encoded.startsWith("$argon2id$v=19$m=19456,t=2,p=1$") || encoded.contains('\0')) {
        return false;
    }

    const auto utf8 = password.toUtf8();
    return argon2id_verify(encoded.constData(), utf8.constData(), utf8.size()) == ARGON2_OK;
}
}

Storage::Storage(QObject* parent)
    : QObject(parent)
{}

QString Storage::hashPassword(const QString& password)
{
    Salt salt;
    QRandomGenerator::system()->fillRange(salt.data(), salt.size());
    const auto utf8 = password.toUtf8();
    QByteArray encoded(argon2_encodedlen(iterations, memoryKiB, parallelism, sizeof(Salt), digestBytes, Argon2_id), Qt::Uninitialized);
    const int result = argon2id_hash_encoded(iterations, memoryKiB, parallelism, utf8.constData(), utf8.size(),
                                            salt.data(), sizeof(Salt), digestBytes, encoded.data(), encoded.size());
    if (result != ARGON2_OK) {
        qWarning() << "Could not hash database password:" << argon2_error_message(result);
        return {};
    }
    encoded.chop(1); // The PHC string length returned by libargon2 includes its terminator.
    return QString::fromLatin1(encoded);
}

bool Storage::checkHashedPassword(const UserId user, const QString& password, const QString& hashedPassword, const Storage::HashVersion version)
{
    bool passwordCorrect = false;

    switch (version) {
    case Storage::HashVersion::Sha1:
        passwordCorrect = checkHashedPasswordSha1(password, hashedPassword);
        break;

    case Storage::HashVersion::Sha2_512:
        passwordCorrect = checkHashedPasswordSha2_512(password, hashedPassword);
        break;

    case Storage::HashVersion::Argon2id:
        return verifyArgon2id(password, hashedPassword);

    default:
        qWarning() << "Password hash version" << static_cast<int>(version) << "is not supported, please reset password";
    }

    if (passwordCorrect && version < Storage::HashVersion::Latest) {
        const auto upgraded = hashPassword(password);
        if (!upgraded.isEmpty())
            upgradePasswordHash(user, hashedPassword, version, upgraded);
    }

    return passwordCorrect;
}

QString Storage::hashPasswordSha1(const QString& password)
{
    return QString(QCryptographicHash::hash(password.toUtf8(), QCryptographicHash::Sha1).toHex());
}

bool Storage::checkHashedPasswordSha1(const QString& password, const QString& hashedPassword)
{
    return hashPasswordSha1(password) == hashedPassword;
}

bool Storage::checkHashedPasswordSha2_512(const QString& password, const QString& hashedPassword)
{
    const auto hashedPasswordAndSalt = hashedPassword.split(':');

    if (hashedPasswordAndSalt.size() == 2) {
        return sha2_512(password + hashedPasswordAndSalt[1]) == hashedPasswordAndSalt[0];
    }
    else {
        qWarning() << "Password hash and salt were not in the correct format";
        return false;
    }
}

QString Storage::sha2_512(const QString& input)
{
    return QString(QCryptographicHash::hash(input.toUtf8(), QCryptographicHash::Sha512).toHex());
}
