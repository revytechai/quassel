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

#include <QDateTime>
#include <QObject>
#include <QtTest>

#include "adminmanager.h"
#include "mcptokenindex.h"
#include "mcptokenmanager.h"

class McpTokenManagerTest : public QObject
{
    Q_OBJECT

private slots:
    void testTokenGeneration();
    void testConstantTimeComparison();
    void testMcpTokenInfoSerialization();
    void testAdminUserInfoSerialization();
    void testTokenHashingAndAuth();
    void testEndpointForClient_data();
    void testEndpointForClient();
};

void McpTokenManagerTest::testEndpointForClient_data()
{
    QTest::addColumn<bool>("enabled");
    QTest::addColumn<QStringList>("listeners");
    QTest::addColumn<QString>("relay");
    QTest::addColumn<QString>("coreHost");
    QTest::addColumn<bool>("internalCore");
    QTest::addColumn<QString>("expected");

    const QString relay = QStringLiteral("http://127.0.0.1:52631/mcp/account");
    const QString loopback = QStringLiteral("http://127.0.0.1:46551/mcp");
    const QString ipv6Wildcard = QStringLiteral("https://[::]:46552/mcp");
    const QString ipv4Wildcard = QStringLiteral("https://0.0.0.0:46553/mcp");
    const QString boundAddress = QStringLiteral("https://192.0.2.4:46554/mcp");
    const QString remoteCore = QStringLiteral("irc.example.test");
    QTest::newRow("relay takes precedence")
        << true << QStringList{boundAddress} << relay << remoteCore << false << relay;
    QTest::newRow("relay without direct HTTP")
        << false << QStringList{} << relay << remoteCore << false << relay;
    QTest::newRow("disabled server")
        << false << QStringList{boundAddress} << QString{} << remoteCore << false << QString{};
    QTest::newRow("no listener")
        << true << QStringList{} << QString{} << remoteCore << false << QString{};
    QTest::newRow("remote loopback unreachable")
        << true << QStringList{loopback} << QString{} << remoteCore << false << QString{};
    QTest::newRow("local loopback")
        << true << QStringList{loopback} << QString{} << QStringLiteral("localhost") << false << loopback;
    QTest::newRow("later reachable listener")
        << true << QStringList{loopback, boundAddress} << QString{} << remoteCore << false << boundAddress;
    QTest::newRow("wildcard uses configured Core name")
        << true << QStringList{loopback, ipv6Wildcard} << QString{} << remoteCore << false
        << QStringLiteral("https://irc.example.test:46552/mcp");
    QTest::newRow("wildcard matches address family")
        << true << QStringList{ipv6Wildcard, ipv4Wildcard} << QString{} << QStringLiteral("192.0.2.5") << false
        << QStringLiteral("https://192.0.2.5:46553/mcp");
    QTest::newRow("internal wildcard")
        << true << QStringList{ipv6Wildcard} << QString{} << QString{} << true
        << QStringLiteral("https://[::1]:46552/mcp");
}

void McpTokenManagerTest::testEndpointForClient()
{
    QFETCH(bool, enabled);
    QFETCH(QStringList, listeners);
    QFETCH(QString, relay);
    QFETCH(QString, coreHost);
    QFETCH(bool, internalCore);
    QFETCH(QString, expected);

    McpTokenManager manager;
    manager.setMcpEnabled(enabled);
    manager.setMcpEndpointUrls(listeners);
    QCOMPARE(manager.endpointForClient(relay, coreHost, internalCore), expected);
}

void McpTokenManagerTest::testTokenGeneration()
{
    const QString token1 = McpTokenIndex::generateRawToken();
    const QString token2 = McpTokenIndex::generateRawToken();

    QVERIFY(token1.startsWith(QLatin1String("qmcp_")));
    QVERIFY(token2.startsWith(QLatin1String("qmcp_")));
    QVERIFY(token1 != token2);
    QCOMPARE(token1.length(), 5 + 64); // "qmcp_" + 64 hex chars
}

void McpTokenManagerTest::testConstantTimeComparison()
{
    const QByteArray a = "supersecretdata123456";
    const QByteArray b = "supersecretdata123456";
    const QByteArray c = "supersecretdata123457";
    const QByteArray d = "short";

    QVERIFY(McpTokenIndex::constantTimeEquals(a, b));
    QVERIFY(!McpTokenIndex::constantTimeEquals(a, c));
    QVERIFY(!McpTokenIndex::constantTimeEquals(a, d));
    QVERIFY(!McpTokenIndex::constantTimeEquals(QByteArray(), QByteArray()));
}

/* CPD-OFF -- unit test serialization roundtrip assertions */
void McpTokenManagerTest::testMcpTokenInfoSerialization()
{
    McpTokenInfo info;
    info.id = QStringLiteral("tok-123");
    info.name = QStringLiteral("CI Agent");
    info.prefix = QStringLiteral("qmcp_abcdef12");
    info.scopes = static_cast<uint32_t>(McpTokenScope::Read | McpTokenScope::Write);
    info.createdAt = QDateTime::currentDateTimeUtc();
    info.expiresAt = info.createdAt.addDays(30);
    info.lastUsedAt = info.createdAt.addSecs(3600);
    info.revoked = false;

    const QVariantMap map = info.toVariantMap();
    const McpTokenInfo roundtrip = McpTokenInfo::fromVariantMap(map);

    QCOMPARE(roundtrip.id, info.id);
    QCOMPARE(roundtrip.name, info.name);
    QCOMPARE(roundtrip.prefix, info.prefix);
    QCOMPARE(roundtrip.scopes, info.scopes);
    QCOMPARE(roundtrip.createdAt, info.createdAt);
    QCOMPARE(roundtrip.expiresAt, info.expiresAt);
    QCOMPARE(roundtrip.lastUsedAt, info.lastUsedAt);
    QCOMPARE(roundtrip.revoked, info.revoked);
    QVERIFY(roundtrip == info);
}

void McpTokenManagerTest::testAdminUserInfoSerialization()
{
    AdminUserInfo user;
    user.userId = UserId(42);
    user.username = QStringLiteral("bot_alpha");
    user.authenticator = QStringLiteral("Database");
    user.accountType = AccountType::Agent;
    user.isAdmin = false;
    user.sessionActive = true;
    user.activeMcpTokenCount = 2;
    user.agentPolicy.restrictToAllowedChannels = true;
    user.agentPolicy.allowedChannels = {QStringLiteral("#test"), QStringLiteral("#dev")};
    user.agentPolicy.maxMessagesPerMinute = 15;

    const QVariantMap map = user.toVariantMap();
    const AdminUserInfo roundtrip = AdminUserInfo::fromVariantMap(map);

    QCOMPARE(roundtrip.userId, user.userId);
    QCOMPARE(roundtrip.username, user.username);
    QCOMPARE(roundtrip.authenticator, user.authenticator);
    QCOMPARE(roundtrip.accountType, user.accountType);
    QCOMPARE(roundtrip.isAdmin, user.isAdmin);
    QCOMPARE(roundtrip.sessionActive, user.sessionActive);
    QCOMPARE(roundtrip.activeMcpTokenCount, user.activeMcpTokenCount);
    QCOMPARE(roundtrip.agentPolicy.restrictToAllowedChannels, true);
    QCOMPARE(roundtrip.agentPolicy.allowedChannels, user.agentPolicy.allowedChannels);
    QCOMPARE(roundtrip.agentPolicy.maxMessagesPerMinute, 15);
    QVERIFY(roundtrip == user);
}
/* CPD-ON */

void McpTokenManagerTest::testTokenHashingAndAuth()
{
    const QString rawToken = McpTokenIndex::generateRawToken();
    const QByteArray salt = McpTokenIndex::generateSalt();
    const QByteArray digest = McpTokenIndex::hashToken(salt, rawToken);

    QVERIFY(!salt.isEmpty());
    QVERIFY(!digest.isEmpty());
    QCOMPARE(digest.size(), 32); // SHA-256 is 32 bytes

    const QByteArray digest2 = McpTokenIndex::hashToken(salt, rawToken);
    QCOMPARE(digest, digest2);

    const QByteArray digestWrong = McpTokenIndex::hashToken(salt, rawToken + QStringLiteral("wrong"));
    QVERIFY(digest != digestWrong);
}

QTEST_GUILESS_MAIN(McpTokenManagerTest)
#include "mcptokenmanagertest.moc"
