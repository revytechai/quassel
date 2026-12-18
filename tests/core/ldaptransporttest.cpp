// SPDX-License-Identifier: GPL-2.0-or-later

#include "testglobal.h"

#include <future>
#include <memory>

#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QUuid>

#include "ldapauthenticator.h"

namespace {

constexpr int waitMs = 4000;

QVariantMap endpoint(const QString& url, quint16 port)
{
    return {{"Hostname", url}, {"Port", port}, {"UidAttribute", "uid"}};
}

}  // namespace

TEST(LdapTransportTest, rejectsUnsupportedTransports)
{
    LdapAuthenticator authenticator;
    EXPECT_FALSE(authenticator.setup(endpoint("ldapi://localhost", 389), {}, false));
    EXPECT_FALSE(authenticator.setup(endpoint("ldap://localhost ldap://localhost", 389), {}, false));
}

TEST(LdapTransportTest, ldapRequiresStartTlsBeforeSetupSucceeds)
{
    QTcpServer directory;
    ASSERT_TRUE(directory.listen(QHostAddress::LocalHost));
    const auto settings = endpoint("ldap://127.0.0.1", directory.serverPort());
    auto setup = std::async(std::launch::async, [settings] {
        LdapAuthenticator authenticator;
        return authenticator.setup(settings, {}, false);
    });

    ASSERT_TRUE(QTest::qWaitFor([&] { return directory.hasPendingConnections(); }, waitMs));
    std::unique_ptr<QTcpSocket> client(directory.nextPendingConnection());
    ASSERT_NE(client, nullptr);
    const QByteArray startTlsOid("1.3.6.1.4.1.1466.20037");
    QByteArray request;
    EXPECT_TRUE(QTest::qWaitFor([&] {
        request.append(client->readAll());
        return request.contains(startTlsOid);
    }, waitMs));

    // Closing without negotiating TLS must fail setup.
    client->abort();
    EXPECT_FALSE(setup.get());
}

TEST(LdapTransportTest, ldapsStartsWithTlsBeforeSendingDirectoryCredentials)
{
    QTcpServer directory;
    ASSERT_TRUE(directory.listen(QHostAddress::LocalHost));
    const auto settings = endpoint("ldaps://127.0.0.1", directory.serverPort());
    auto login = std::async(std::launch::async, [settings] {
        LdapAuthenticator authenticator;
        if (!authenticator.setup(settings, {}, false))
            return false;
        return authenticator.validateUser("fixture-user", QUuid::createUuid().toString(QUuid::Id128)).isValid();
    });

    ASSERT_TRUE(QTest::qWaitFor([&] { return directory.hasPendingConnections(); }, waitMs));
    std::unique_ptr<QTcpSocket> client(directory.nextPendingConnection());
    ASSERT_NE(client, nullptr);
    ASSERT_TRUE(QTest::qWaitFor([&] { return client->bytesAvailable() > 0; }, waitMs));
    const auto firstByte = client->peek(1);
    ASSERT_EQ(firstByte.size(), 1);
    EXPECT_EQ(static_cast<unsigned char>(firstByte.front()), 0x16);  // TLS handshake record

    // An endpoint that cannot complete TLS never receives a bind request.
    client->abort();
    EXPECT_FALSE(login.get());
}
