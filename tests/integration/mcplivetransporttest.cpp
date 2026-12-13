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

#include "testglobal.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTcpSocket>
#include <QUuid>

#include "core.h"
#include "client.h"
#include "integrationtestsupport.h"
#include "mcpdispatcher.h"
#include "mcpserver.h"
#include "mcptokenindex.h"
#include "mcptokenmanager.h"
#include "quassel.h"
#include "settingspages/adminuserssettingspage.h"
#include "settingspages/mcptokenssettingspage.h"

struct HttpResponse
{
    int statusCode{0};
    QString statusText;
    QMap<QString, QString> headers;
    QByteArray body;
};

static QByteArray buildRawRequest(quint16 port, const QString& method, const QString& path,
                                  const QMap<QString, QString>& headers,
                                  const QByteArray& body)
{
    QByteArray rawReq;
    rawReq.append(method.toUtf8()).append(' ').append(path.toUtf8()).append(" HTTP/1.1\r\n");
    rawReq.append("Host: 127.0.0.1:").append(QByteArray::number(port)).append("\r\n");

    for (auto it = headers.constBegin(); it != headers.constEnd(); ++it) {
        rawReq.append(it.key().toUtf8()).append(": ").append(it.value().toUtf8()).append("\r\n");
    }

    if (!body.isEmpty() && !headers.contains("Content-Length")) {
        rawReq.append("Content-Length: ").append(QByteArray::number(body.size())).append("\r\n");
    }
    rawReq.append("Connection: close\r\n\r\n");
    rawReq.append(body);
    return rawReq;
}

static void parseResponseHeaders(const QByteArray& headerBytes, HttpResponse& resp)
{
    const QList<QByteArray> lines = headerBytes.split('\n');
    if (lines.isEmpty()) {
        return;
    }

    const QString statusLine = QString::fromUtf8(lines.first()).trimmed();
    const QStringList parts = statusLine.split(' ');
    if (parts.size() >= 2) {
        resp.statusCode = parts[1].toInt();
        if (parts.size() >= 3) {
            resp.statusText = parts.mid(2).join(' ');
        }
    }

    for (int i = 1; i < lines.size(); ++i) {
        const QString line = QString::fromUtf8(lines[i]).trimmed();
        const int colon = line.indexOf(':');
        if (colon != -1) {
            resp.headers[line.left(colon).trimmed().toLower()] = line.mid(colon + 1).trimmed();
        }
    }
}

/* #lizard forgives -- test helper socket request pumping */
static HttpResponse sendHttpRequest(quint16 port, const QString& method, const QString& path,
                                    const QMap<QString, QString>& headers = {},
                                    const QByteArray& body = QByteArray())
{
    HttpResponse resp;
    QTcpSocket socket;
    socket.connectToHost("127.0.0.1", port);

    QDeadlineTimer timer(5000);
    while (socket.state() != QAbstractSocket::ConnectedState && !timer.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    if (socket.state() != QAbstractSocket::ConnectedState) {
        return resp;
    }

    socket.write(buildRawRequest(port, method, path, headers, body));
    socket.flush();

    QByteArray rawResp;
    int expectedContentLength = -1;

    while (!timer.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        if (socket.bytesAvailable() > 0) {
            rawResp.append(socket.readAll());
            const int headerEnd = rawResp.indexOf("\r\n\r\n");
            if (headerEnd != -1 && expectedContentLength == -1) {
                const QByteArray headerBytes = rawResp.left(headerEnd);
                for (const auto& line : headerBytes.split('\n')) {
                    const QByteArray lower = line.toLower();
                    if (lower.startsWith("content-length:")) {
                        expectedContentLength = lower.mid(15).trimmed().toInt();
                        break;
                    }
                }
            }

            if (headerEnd != -1 && expectedContentLength >= 0) {
                const int currentBodyLen = rawResp.size() - (headerEnd + 4);
                if (currentBodyLen >= expectedContentLength) {
                    break;
                }
            }
        }
        if (socket.state() == QAbstractSocket::UnconnectedState) {
            break;
        }
    }

    const int headerEnd = rawResp.indexOf("\r\n\r\n");
    if (headerEnd != -1) {
        parseResponseHeaders(rawResp.left(headerEnd), resp);
        resp.body = rawResp.mid(headerEnd + 4);
    }

    return resp;
}

class McpLiveTransportTest : public ::testing::Test
{
protected:
    static QString setupTestToken(UserId uid, const QString& id, const QString& name, uint32_t scopes)
    {
        const QString rawToken = McpTokenIndex::generateRawToken();
        const QByteArray salt = McpTokenIndex::generateSalt();
        const QByteArray digest = McpTokenIndex::hashToken(salt, rawToken);

        QVariantMap tokMap;
        tokMap["id"] = id;
        tokMap["name"] = name;
        tokMap["prefix"] = rawToken.left(13);
        tokMap["saltHex"] = QString::fromLatin1(salt.toHex());
        tokMap["digestHex"] = QString::fromLatin1(digest.toHex());
        tokMap["scopes"] = scopes;
        tokMap["createdAt"] = QDateTime::currentDateTimeUtc();
        tokMap["revoked"] = false;

        QVariantList tokens;
        tokens.append(tokMap);
        Core::setUserSetting(uid, "McpTokens", tokens);
        return rawToken;
    }

    HttpResponse postRpc(int id, const QString& method, const QJsonObject& params = {}, const QString& token = QString())
    {
        QMap<QString, QString> headers;
        if (!token.isEmpty()) {
            headers["Authorization"] = QString("Bearer %1").arg(token);
        }
        headers["Content-Type"] = "application/json";

        QJsonObject req;
        req["jsonrpc"] = "2.0";
        req["id"] = id;
        req["method"] = method;
        req["params"] = params;

        return sendHttpRequest(_port, "POST", "/mcp", headers, QJsonDocument(req).toJson(QJsonDocument::Compact));
    }

    static void SetUpTestSuite()
    {
        test::QuasselTestSupport::ensureInitialized(Quassel::Monolithic);

        _core = new Core();
        _core->init();

        const QString adminUser = QStringLiteral("mcpadmin-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
        const QString setupError = Core::setup(adminUser, "Password123!", "SQLite", {}, "Database", {});
        ASSERT_TRUE(setupError.isEmpty()) << qPrintable(setupError);

        _adminUid = Core::getUserId(adminUser);
        ASSERT_TRUE(_adminUid.isValid());
        Core::setUserAdmin(_adminUid, true);

        // Add an agent user
        const QString agentUser = QStringLiteral("mcpagent-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
        _agentUid = Core::addUser(agentUser, "Password123!");
        ASSERT_TRUE(_agentUid.isValid());
        Core::setAccountType(_agentUid, AccountType::Agent);

        AgentPolicy policy;
        policy.restrictToAllowedChannels = true;
        policy.allowedChannels = {QStringLiteral("#allowed-chan")};
        policy.allowPrivateMessages = false;
        Core::setAgentPolicy(_agentUid, policy);

        // Create network and buffers for agent
        NetworkInfo netInfo;
        netInfo.networkName = "TestNet";
        netInfo.codecForEncoding = "UTF-8";
        netInfo.codecForDecoding = "UTF-8";
        netInfo.codecForServer = "UTF-8";
        _netId = Core::createNetwork(_agentUid, netInfo);
        _forbiddenBuf = Core::bufferInfo(_agentUid, _netId, BufferInfo::ChannelBuffer, "#forbidden-channel");
        _allowedBuf = Core::bufferInfo(_agentUid, _netId, BufferInfo::ChannelBuffer, "#allowed-chan");

        // Generate tokens for both
        _adminToken = setupTestToken(_adminUid, "tok-admin-1", "Admin Token",
            static_cast<uint32_t>(McpTokenScope::Read | McpTokenScope::Write | McpTokenScope::Admin));

        _agentToken = setupTestToken(_agentUid, "tok-agent-1", "Agent Token",
            static_cast<uint32_t>(McpTokenScope::Read | McpTokenScope::Write));

        if (Core::instance() && Core::instance()->mcpTokenIndex()) {
            Core::instance()->mcpTokenIndex()->reloadFromStorage();
        }

        // Start McpServer
        _server = new McpServer();
        ASSERT_TRUE(_server->startListening());
        _port = _server->port();
    }

    static void TearDownTestSuite()
    {
        if (_server) {
            _server->stopListening();
            delete _server;
            _server = nullptr;
        }
        delete _core;
        _core = nullptr;
    }

    static Core* _core;
    static McpServer* _server;
    static quint16 _port;
    static UserId _adminUid;
    static UserId _agentUid;
    static NetworkId _netId;
    static BufferInfo _forbiddenBuf;
    static BufferInfo _allowedBuf;
    static QString _adminToken;
    static QString _agentToken;
};

Core* McpLiveTransportTest::_core{nullptr};
McpServer* McpLiveTransportTest::_server{nullptr};
quint16 McpLiveTransportTest::_port{4243};
UserId McpLiveTransportTest::_adminUid;
UserId McpLiveTransportTest::_agentUid;
NetworkId McpLiveTransportTest::_netId;
BufferInfo McpLiveTransportTest::_forbiddenBuf;
BufferInfo McpLiveTransportTest::_allowedBuf;
QString McpLiveTransportTest::_adminToken;
QString McpLiveTransportTest::_agentToken;

TEST_F(McpLiveTransportTest, healthzReturns200AndJson)
{
    const HttpResponse resp = sendHttpRequest(_port, "GET", "/healthz");
    EXPECT_EQ(resp.statusCode, 200);
    EXPECT_EQ(resp.headers.value("content-type"), QString("application/json"));

    const QJsonDocument doc = QJsonDocument::fromJson(resp.body);
    ASSERT_TRUE(doc.isObject());
    const QJsonObject obj = doc.object();
    EXPECT_EQ(obj.value("status").toString(), QString("ok"));
    EXPECT_TRUE(obj.contains("version"));
}

TEST_F(McpLiveTransportTest, unauthenticatedPostRejectedWith401)
{
    const HttpResponse resp = sendHttpRequest(_port, "POST", "/mcp", {}, "{}");
    EXPECT_EQ(resp.statusCode, 401);
    EXPECT_TRUE(resp.headers.contains("www-authenticate"));
    EXPECT_TRUE(resp.headers.value("www-authenticate").contains("Bearer"));
}

TEST_F(McpLiveTransportTest, invalidTokenRejectedWith401)
{
    QMap<QString, QString> headers;
    headers["Authorization"] = "Bearer qmcp_bogus1234567890abcdef";

    const HttpResponse resp = sendHttpRequest(_port, "POST", "/mcp", headers, "{}");
    EXPECT_EQ(resp.statusCode, 401);
}

TEST_F(McpLiveTransportTest, authenticatedInitializeSuccess)
{
    const HttpResponse resp = postRpc(101, "initialize", QJsonObject(), _adminToken);
    EXPECT_EQ(resp.statusCode, 200);

    const QJsonDocument doc = QJsonDocument::fromJson(resp.body);
    ASSERT_TRUE(doc.isObject());
    const QJsonObject obj = doc.object();
    EXPECT_EQ(obj.value("id").toInt(), 101);

    const QJsonObject result = obj.value("result").toObject();
    EXPECT_EQ(result.value("protocolVersion").toString(), QString("2025-03-26"));
    EXPECT_TRUE(result.value("capabilities").toObject().contains("tools"));
}

TEST_F(McpLiveTransportTest, authenticatedToolsListReturnsCompleteCatalog)
{
    const HttpResponse resp = postRpc(102, "tools/list", QJsonObject(), _adminToken);
    EXPECT_EQ(resp.statusCode, 200);

    const QJsonDocument doc = QJsonDocument::fromJson(resp.body);
    ASSERT_TRUE(doc.isObject());
    const QJsonObject obj = doc.object();
    const QJsonObject result = obj.value("result").toObject();
    const QJsonArray tools = result.value("tools").toArray();

    EXPECT_GE(tools.size(), 20);

    QStringList names;
    for (const auto& t : tools) {
        names << t.toObject().value("name").toString();
    }

    EXPECT_TRUE(names.contains("session_list"));
    EXPECT_TRUE(names.contains("session_info"));
    EXPECT_TRUE(names.contains("network_list"));
    EXPECT_TRUE(names.contains("channel_list"));
    EXPECT_TRUE(names.contains("message_send"));
    EXPECT_TRUE(names.contains("backlog_fetch"));
    EXPECT_TRUE(names.contains("user_list"));
    EXPECT_TRUE(names.contains("agent_policy_set"));
    EXPECT_TRUE(names.contains("get_playbook"));
}

TEST_F(McpLiveTransportTest, agentPolicyChannelLockEnforcedOverHttp)
{
    QJsonObject callParams;
    callParams["name"] = "message_send";
    QJsonObject args;
    args["buffer_id"] = _forbiddenBuf.bufferId().toInt();
    args["text"] = "Attempting to send to forbidden channel";
    callParams["arguments"] = args;

    const HttpResponse resp = postRpc(201, "tools/call", callParams, _agentToken);
    EXPECT_EQ(resp.statusCode, 200);

    const QJsonDocument doc = QJsonDocument::fromJson(resp.body);
    ASSERT_TRUE(doc.isObject());
    const QJsonObject obj = doc.object();
    EXPECT_EQ(obj.value("id").toInt(), 201);

    // Must be rejected by AgentPolicy (Policy Denied: -32002)
    EXPECT_TRUE(obj.contains("error"));
    const QJsonObject err = obj.value("error").toObject();
    EXPECT_EQ(err.value("code").toInt(), -32002);
    EXPECT_TRUE(err.value("message").toString().contains("Policy Denied"));
}

TEST_F(McpLiveTransportTest, legacyServerWithoutFeatureOmittedFromUi)
{
    // Client is not connected to a server with McpTokenManagement feature
    EXPECT_FALSE(Client::isCoreFeatureEnabled(Quassel::Feature::McpTokenManagement));
    EXPECT_EQ(Client::mcpTokenManager(), nullptr);
    EXPECT_EQ(Client::adminManager(), nullptr);

    McpTokensSettingsPage mcpPage;
    AdminUsersSettingsPage adminPage;

    // Both pages must report isSelectable() == false when feature is absent
    EXPECT_FALSE(mcpPage.isSelectable());
    EXPECT_FALSE(adminPage.isSelectable());
    EXPECT_TRUE(mcpPage.needsCoreConnection());
    EXPECT_TRUE(adminPage.needsCoreConnection());
}
