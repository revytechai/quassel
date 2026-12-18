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

#include <atomic>
#include <thread>

#ifndef Q_OS_WIN
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QThread>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpSocket>
#include <QTest>
#include <QUuid>

#include "core.h"
#include "coresession.h"
#include "mcpclientrelay.h"
#include "signalproxy.h"
#include "client.h"
#include "integrationtestsupport.h"
#include "mcpdispatcher.h"
#include "mcpserver.h"
#include "mcptokenindex.h"
#include "mcptokenmanager.h"
#include "quassel.h"
#include "sessionthread.h"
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

static HttpResponse parseHttpResponse(const QByteArray& response)
{
    HttpResponse parsed;
    const qsizetype headerEnd = response.indexOf("\r\n\r\n");
    if (headerEnd != -1) {
        parseResponseHeaders(response.left(headerEnd), parsed);
        parsed.body = response.mid(headerEnd + 4);
    }
    return parsed;
}

static HttpResponse readUntilDisconnect(QTcpSocket& socket, const QDeadlineTimer& deadline)
{
    QByteArray response;
    while (!deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        response.append(socket.readAll());
        if (socket.state() == QAbstractSocket::UnconnectedState) {
            break;
        }
    }
    return parseHttpResponse(response);
}

static bool connectToTestServer(QTcpSocket& socket, quint16 port, const QDeadlineTimer& deadline)
{
    socket.connectToHost("127.0.0.1", port);
    while (socket.state() != QAbstractSocket::ConnectedState && !deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return socket.state() == QAbstractSocket::ConnectedState;
}

class RequestTimeoutGuard
{
public:
    RequestTimeoutGuard(McpServer& server, int timeoutMs)
        : _server(server)
    {
        _server.setRequestTimeoutMs(timeoutMs);
    }

    ~RequestTimeoutGuard() { _server.setRequestTimeoutMs(McpServer::kDefaultRequestTimeoutMs); }

private:
    McpServer& _server;
};

/* #lizard forgives -- test helper socket request pumping */
static HttpResponse sendHttpRequest(quint16 port, const QString& method, const QString& path,
                                    const QMap<QString, QString>& headers = {},
                                    const QByteArray& body = QByteArray())
{
    HttpResponse resp;
    QTcpSocket socket;
    bool everConnected = false;
    QObject::connect(&socket, &QAbstractSocket::connected, [&everConnected]() { everConnected = true; });
    socket.connectToHost("127.0.0.1", port);

    QDeadlineTimer timer(5000);
    while (!everConnected && socket.state() != QAbstractSocket::ConnectedState && socket.state() != QAbstractSocket::UnconnectedState && !timer.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    if (!everConnected && socket.state() != QAbstractSocket::ConnectedState) {
        return resp;
    }

    if (socket.state() == QAbstractSocket::ConnectedState) {
        socket.write(buildRawRequest(port, method, path, headers, body));
        socket.flush();
    }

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
            if (socket.bytesAvailable() > 0) {
                rawResp.append(socket.readAll());
            }
            break;
        }
    }

    return parseHttpResponse(rawResp);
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

        auto tokens = Core::getUserSetting(uid, "McpTokens", QVariantList()).toList();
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
        ASSERT_TRUE(Core::createNetwork(_agentUid, netInfo));
        _netId = netInfo.networkId;
        ASSERT_TRUE(_netId.isValid());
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

TEST_F(McpLiveTransportTest, relayUsesCoreAuthorizationAndScopesWithoutAListener)
{
    const auto readToken = setupTestToken(_agentUid, "tok-relay-read", "Relay Read", static_cast<uint32_t>(McpTokenScope::Read));
    _core->mcpTokenIndex()->reloadUser(_agentUid);
    McpServer relay;
    ASSERT_FALSE(relay.isListening());

    const auto call = [&](UserId user, const QString& token, const QString& tool, const QVariantMap& arguments = {}, int peerId = -1) {
        const QJsonObject request{{"jsonrpc", "2.0"}, {"id", 42}, {"method", "tools/call"},
                                  {"params", QJsonObject{{"name", tool}, {"arguments", QJsonObject::fromVariantMap(arguments)}}}};
        const auto bytes = buildRawRequest(4243, "POST", "/mcp",
                                           {{"Authorization", QStringLiteral("Bearer ") + token}, {"Content-Type", "application/json"}},
                                           QJsonDocument(request).toJson(QJsonDocument::Compact));
        return parseHttpResponse(relay.relayHttpRequest(user, bytes, peerId));
    };

    const auto read = call(_agentUid, readToken, "network_list");
    ASSERT_EQ(read.statusCode, 200);
    const auto result = QJsonDocument::fromJson(read.body).object();
    EXPECT_TRUE(result.contains("result"));
    EXPECT_TRUE(read.body.contains("TestNet"));

    const auto write = call(_agentUid, readToken, "set_away", {{"message", "Rejected"}});
    ASSERT_EQ(write.statusCode, 200);
    EXPECT_TRUE(QJsonDocument::fromJson(write.body).object().contains("error"));

    const auto selfKick = call(_agentUid, _agentToken, "session_kick_peer", {{"peer_id", 7}}, 7);
    EXPECT_TRUE(selfKick.body.contains("disconnect the peer serving this relay"));
    const auto selfStop = call(_agentUid, _agentToken, "session_stop", {}, 7);
    EXPECT_TRUE(selfStop.body.contains("stop the session serving this relay"));

    EXPECT_EQ(call(_adminUid, readToken, "network_list").statusCode, 401);
    EXPECT_EQ(call(_agentUid, QString(), "network_list").statusCode, 401);
}

TEST_F(McpLiveTransportTest, relayRejectsIncompleteAndPipelinedRequests)
{
    McpServer relay;
    const QByteArray header("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 2\r\n\r\n");
    EXPECT_EQ(parseHttpResponse(relay.relayHttpRequest(_agentUid, header + "{")).statusCode, 400);
    EXPECT_EQ(parseHttpResponse(relay.relayHttpRequest(_agentUid, header + "{}extra")).statusCode, 400);
}

TEST_F(McpLiveTransportTest, relayBoundsQueuedCoreWorkAndOutput)
{
    McpServer relay;
    QList<QFuture<McpServer::RelayResponse>> pending;
    for (int i = 0; i < McpRelayLimits::maxQueuedRequests; ++i) {
        auto result = relay.queueRelayRequest(_agentUid, {});
        ASSERT_TRUE(result.isValid());
        pending.push_back(std::move(result));
    }
    EXPECT_FALSE(relay.queueRelayRequest(_agentUid, {}).isValid());

    QCoreApplication::processEvents();
    for (const auto& result : pending) {
        ASSERT_TRUE(result.isFinished());
        EXPECT_EQ(parseHttpResponse(result.result().bytes).statusCode, 400);
    }
    EXPECT_FALSE(relay.queueRelayRequest(_agentUid, {}).isValid());
    pending.clear();
    EXPECT_TRUE(relay.queueRelayRequest(_agentUid, {}).isValid());

    const auto roomForLargestReply = McpRelayLimits::maxCoreQueuedOutput - McpRelayLimits::maxReplyBytes - McpRelayLimits::frameAllowance;
    EXPECT_TRUE(McpRelayLimits::canQueueReply(roomForLargestReply, McpRelayLimits::maxReplyBytes));
    EXPECT_FALSE(McpRelayLimits::canQueueReply(roomForLargestReply + 1, McpRelayLimits::maxReplyBytes));
    EXPECT_FALSE(McpRelayLimits::canQueueReply(McpRelayLimits::maxCoreQueuedOutput, 1));
    const auto roomForLargestRequest = McpRelayLimits::maxClientQueuedOutput - McpRelayLimits::maxRequestBytes - McpRelayLimits::frameAllowance;
    EXPECT_TRUE(McpRelayLimits::canQueueRequest(roomForLargestRequest, McpRelayLimits::maxRequestBytes));
    EXPECT_FALSE(McpRelayLimits::canQueueRequest(roomForLargestRequest + 1, McpRelayLimits::maxRequestBytes));
    EXPECT_FALSE(McpRelayLimits::canQueueRequest(McpRelayLimits::maxClientQueuedOutput, 1));
}

TEST_F(McpLiveTransportTest, clientRelayIsOptInAndRejectsUntrustedLocalRequests)
{
    SignalProxy proxy(SignalProxy::Client, nullptr);
    McpClientRelay relay(&proxy);
    EXPECT_EQ(relay.port(), 0);
    ASSERT_TRUE(relay.listen(0));

    const auto offline = sendHttpRequest(relay.port(), "GET", "/healthz", {}, "");
    EXPECT_EQ(offline.statusCode, 503);
    const auto badHost = sendHttpRequest(relay.port(), "POST", "/mcp", {{"Host", "anywhere.invalid"}}, "{}");
    EXPECT_EQ(badHost.statusCode, 403);
    const auto badOrigin = sendHttpRequest(relay.port(), "POST", "/mcp", {{"Origin", "https://anywhere.invalid"}}, "{}");
    EXPECT_EQ(badOrigin.statusCode, 403);
    const auto badFrame = sendHttpRequest(relay.port(), "POST", "/mcp", {{"Transfer-Encoding", "chunked"}}, "{}");
    EXPECT_EQ(badFrame.statusCode, 400);
}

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

TEST_F(McpLiveTransportTest, readOnlyAgentCanReadButCannotRunWriteTools)
{
    const auto original = Core::agentPolicy(_agentUid);
    auto policy = original;
    policy.readOnly = true;
    Core::setAgentPolicy(_agentUid, policy);
    const auto restore = qScopeGuard([&] { Core::setAgentPolicy(_agentUid, original); });

    const auto call = [&](const QString& tool, const QString& token, const QJsonObject& args = {}) {
        const auto response = postRpc(301, "tools/call", {{"name", tool}, {"arguments", args}}, token);
        EXPECT_EQ(response.statusCode, 200);
        return QJsonDocument::fromJson(response.body).object();
    };

    EXPECT_TRUE(call("network_list", _agentToken).contains("result"));
    for (const auto* tool : {"session_start", "session_stop", "network_connect", "network_disconnect", "network_create",
                             "channel_set_topic", "buffer_hide", "buffer_mark_read", "set_away"}) {
        SCOPED_TRACE(tool);
        EXPECT_EQ(call(QString::fromLatin1(tool), _agentToken).value("error").toObject().value("code").toInt(),
                  McpDispatcher::ErrPolicyDenied);
    }
    const auto agentName = Core::instance()->storage()->getAllAuthUserNames().value(_agentUid);
    EXPECT_EQ(call("network_connect", _adminToken, {{"target_user", agentName}, {"network_id", _netId.toInt()}})
                  .value("error").toObject().value("code").toInt(),
              McpDispatcher::ErrPolicyDenied);
}

TEST_F(McpLiveTransportTest, nativeAgentChecksUseExpandedCommandsAndLiveNetworkPolicy)
{
    const auto uid = Core::addUser("native-policy-" + QUuid::createUuid().toString(QUuid::Id128),
                                   QUuid::createUuid().toString(QUuid::Id128));
    ASSERT_TRUE(uid.isValid());
    Core::setAccountType(uid, AccountType::Agent);
    AgentPolicy policy;
    policy.allowedChannels = {"#general"};
    Core::setAgentPolicy(uid, policy);
    NetworkInfo info;
    info.networkName = "Native policy";
    ASSERT_TRUE(Core::createNetwork(uid, info));
    const auto buffer = Core::bufferInfo(uid, info.networkId, BufferInfo::ChannelBuffer, "#general");
    ASSERT_TRUE(buffer.isValid());

    auto* thread = _core->ensureSession(uid, false);
    ASSERT_NE(thread, nullptr);
    ASSERT_TRUE(thread->invokeOnSession([&](CoreSession* session) {
        auto* network = session->findChild<Network*>(QString::number(info.networkId.toInt()));
        ASSERT_NE(network, nullptr);
        QSignalSpy rejected(network, SIGNAL(displayStatusMsg(QString)));
        ASSERT_TRUE(rejected.isValid());
        AliasManager& aliases = session->aliasManager();
        aliases.addAlias("greet", "/NOTICE $1 hello");
        const auto send = [&](const QString& text) {
            return QMetaObject::invokeMethod(session, "msgFromClient", Qt::DirectConnection,
                                             Q_ARG(BufferInfo, buffer), Q_ARG(QString, text));
        };

        ASSERT_TRUE(send("/greet #general"));
        EXPECT_TRUE(rejected.isEmpty());
        ASSERT_TRUE(send("/greet #staff"));
        EXPECT_EQ(rejected.size(), 1);
        ASSERT_TRUE(send("/join #general,#staff"));
        EXPECT_EQ(rejected.size(), 2);

        auto edited = network->networkInfo();
        edited.networkName = "Renamed";
        network->requestSetNetworkInfo(edited);
        EXPECT_EQ(network->networkName(), info.networkName);

        policy.allowNetworkModification = true;
        Core::setAgentPolicy(uid, policy);
        network->requestSetNetworkInfo(edited);
        EXPECT_EQ(network->networkName(), edited.networkName);
    }));
    const auto stored = Core::networks(uid);
    ASSERT_EQ(stored.size(), 1);
    EXPECT_EQ(stored.front().networkName, "Renamed");

    policy.maxMessagesPerMinute = 1;
    Core::setAgentPolicy(uid, policy);
    const auto token = setupTestToken(uid, "tok-native-policy", "Native policy test", static_cast<uint32_t>(McpTokenScope::Write));
    _core->mcpTokenIndex()->reloadUser(uid);
    const QJsonObject args{{"buffer_id", buffer.bufferId().toInt()}, {"text", "hello"}};
    const auto response = postRpc(303, "tools/call", {{"name", "message_send"}, {"arguments", args}}, token);
    ASSERT_EQ(response.statusCode, 200);
    const auto error = QJsonDocument::fromJson(response.body).object().value("error").toObject();
    EXPECT_EQ(error.value("code").toInt(), McpDispatcher::ErrPolicyDenied);
}

TEST_F(McpLiveTransportTest, reportsLiveAgentPolicyDenialsForChannelWrites)
{
    const auto original = Core::agentPolicy(_agentUid);
    auto policy = original;
    policy.allowChannelAdmin = true;
    Core::setAgentPolicy(_agentUid, policy);
    const auto restore = qScopeGuard([&] { Core::setAgentPolicy(_agentUid, original); });
    auto* thread = _core->ensureSession(_agentUid, false);
    ASSERT_NE(thread, nullptr);
    ASSERT_TRUE(thread->invokeOnSession([](CoreSession*) {}));

    const QJsonObject args{{"network_id", _netId.toInt()}, {"channel", _forbiddenBuf.bufferName()},
                           {"topic", "New topic"}, {"reason", "Leaving"}};
    for (const auto* tool : {"channel_part", "channel_set_topic"}) {
        SCOPED_TRACE(tool);
        const auto response = postRpc(302, "tools/call", {{"name", QString::fromLatin1(tool)}, {"arguments", args}}, _agentToken);
        ASSERT_EQ(response.statusCode, 200);
        const auto error = QJsonDocument::fromJson(response.body).object().value("error").toObject();
        EXPECT_EQ(error.value("code").toInt(), McpDispatcher::ErrPolicyDenied);
    }
}

static QJsonObject callTool(const McpAuthContext& auth, const QString& name, const QJsonObject& args, int id = 900)
{
    QJsonObject params;
    params["name"] = name;
    params["arguments"] = args;
    QJsonObject req;
    req["jsonrpc"] = "2.0";
    req["id"] = id;
    req["method"] = "tools/call";
    req["params"] = params;
    return McpDispatcher::instance()->handleRequest(auth, req);
}

// Regression: the anonymous-namespace session helpers recursed into themselves
// instead of calling Core, overflowing the stack whenever a live Core existed.
TEST_F(McpLiveTransportTest, networkListWithLiveCoreReturnsNetworks)
{
    QJsonObject callParams;
    callParams["name"] = "network_list";
    callParams["arguments"] = QJsonObject();

    const HttpResponse resp = postRpc(301, "tools/call", callParams, _agentToken);
    ASSERT_EQ(resp.statusCode, 200);

    const QJsonObject obj = QJsonDocument::fromJson(resp.body).object();
    ASSERT_FALSE(obj.contains("error")) << resp.body.constData();
    const QString text = obj.value("result").toObject().value("content").toArray().first().toObject().value("text").toString();
    EXPECT_TRUE(text.contains("TestNet")) << qPrintable(text);
}

// Regression: Admin scope was honoured purely from the token, so a demoted
// admin's previously-minted tokens kept full admin powers.
TEST_F(McpLiveTransportTest, demotedAdminTokenLosesAdminPowers)
{
    const QString user = QStringLiteral("mcpdemote-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const UserId uid = Core::addUser(user, "Password123!");
    ASSERT_TRUE(uid.isValid());
    ASSERT_TRUE(Core::setUserAdmin(uid, true));

    const QString token = setupTestToken(uid, "tok-demote-1", "Demote Token",
        static_cast<uint32_t>(McpTokenScope::Read | McpTokenScope::Write | McpTokenScope::Admin));
    Core::instance()->mcpTokenIndex()->reloadUser(uid);

    QJsonObject callParams;
    callParams["name"] = "user_list";
    callParams["arguments"] = QJsonObject();

    // Sanity: while admin, user_list works.
    HttpResponse resp = postRpc(310, "tools/call", callParams, token);
    ASSERT_EQ(resp.statusCode, 200);
    ASSERT_FALSE(QJsonDocument::fromJson(resp.body).object().contains("error")) << resp.body.constData();

    // Demote; same token must now be refused.
    ASSERT_TRUE(Core::setUserAdmin(uid, false));
    resp = postRpc(311, "tools/call", callParams, token);
    ASSERT_EQ(resp.statusCode, 200);
    const QJsonObject obj = QJsonDocument::fromJson(resp.body).object();
    ASSERT_TRUE(obj.contains("error")) << resp.body.constData();
    EXPECT_EQ(obj.value("error").toObject().value("code").toInt(), McpDispatcher::ErrAuthFailed);

    // target_user impersonation must also be refused.
    QJsonObject impersonate;
    impersonate["name"] = "network_list";
    QJsonObject args;
    args["target_user"] = Core::instance()->storage()->getAllAuthUserNames().value(_agentUid);
    impersonate["arguments"] = args;
    resp = postRpc(312, "tools/call", impersonate, token);
    EXPECT_EQ(QJsonDocument::fromJson(resp.body).object().value("error").toObject().value("code").toInt(),
              McpDispatcher::ErrAuthFailed);

    // Hand the hidden (e.g. stdio-cached) auth context a stale isAdmin=true:
    // the dispatcher must consult live Core state rather than trusting it.
    McpAuthContext stale;
    stale.userId = uid;
    stale.username = user;
    stale.tokenId = "tok-demote-1";
    stale.scopes = McpTokenScope::Read | McpTokenScope::Write | McpTokenScope::Admin;
    stale.isAdmin = true;
    const QJsonObject staleResp = callTool(stale, "user_list", {});
    EXPECT_EQ(staleResp.value("error").toObject().value("code").toInt(), McpDispatcher::ErrAuthFailed);

    // tools/list must not advertise admin tools either.
    QJsonObject listReq;
    listReq["jsonrpc"] = "2.0";
    listReq["id"] = 313;
    listReq["method"] = "tools/list";
    const QJsonArray tools = McpDispatcher::instance()->handleRequest(stale, listReq).value("result").toObject().value("tools").toArray();
    for (const auto& t : tools) {
        EXPECT_NE(t.toObject().value("name").toString(), QString("user_list"));
    }
}

// Regression: confirmation tokens were not bound to the arguments they were
// issued for, so confirming a harmless request could authorise a different one.
TEST_F(McpLiveTransportTest, confirmationTokenBoundToArguments)
{
    NetworkInfo a;
    a.networkName = "ConfirmNetA";
    a.codecForEncoding = a.codecForDecoding = a.codecForServer = "UTF-8";
    NetworkInfo b = a;
    b.networkName = "ConfirmNetB";
    ASSERT_TRUE(Core::createNetwork(_adminUid, a));
    ASSERT_TRUE(Core::createNetwork(_adminUid, b));
    const NetworkId netA = a.networkId;
    const NetworkId netB = b.networkId;
    ASSERT_TRUE(netA.isValid());
    ASSERT_TRUE(netB.isValid());
    ASSERT_NE(netA, netB);

    auto adminAuth = Core::instance()->mcpTokenIndex()->authenticate(_adminToken);
    ASSERT_TRUE(adminAuth.has_value());

    QJsonObject args;
    args["network_id"] = netA.toInt();
    const QJsonObject first = callTool(*adminAuth, "network_delete", args);
    ASSERT_EQ(first.value("error").toObject().value("code").toInt(), McpDispatcher::ErrConfirmationRequired);
    const QString confirmToken = first.value("error").toObject().value("data").toObject().value("confirmation_token").toString();
    ASSERT_FALSE(confirmToken.isEmpty());

    // Swap in network B while presenting the token issued for A.
    QJsonObject swapped;
    swapped["network_id"] = netB.toInt();
    swapped["confirm"] = true;
    swapped["confirmation_token"] = confirmToken;
    const QJsonObject second = callTool(*adminAuth, "network_delete", swapped);
    EXPECT_EQ(second.value("error").toObject().value("code").toInt(), McpDispatcher::ErrConfirmationRequired)
        << QJsonDocument(second).toJson().constData();

    bool netBStillExists = false;
    for (const auto& n : Core::networks(_adminUid)) {
        if (n.networkId == netB) {
            netBStillExists = true;
        }
    }
    EXPECT_TRUE(netBStillExists);
}

TEST_F(McpLiveTransportTest, confirmedNetworkRemovalUsesTheActiveSession)
{
    const auto name = QStringLiteral("mcp-remove-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const auto uid = Core::addUser(name, "Password123!");
    ASSERT_TRUE(uid.isValid());

    NetworkInfo info;
    info.networkName = "RemoveFromSession";
    info.codecForEncoding = info.codecForDecoding = info.codecForServer = "UTF-8";
    ASSERT_TRUE(Core::createNetwork(uid, info));
    const NetworkId netId = info.networkId;
    auto* session = Core::instance()->ensureSession(uid, false);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->invokeOnSession([](CoreSession*) {}));

    const auto token = setupTestToken(uid, "tok-remove-net", "Network Removal Token",
        static_cast<uint32_t>(McpTokenScope::Read | McpTokenScope::Write));
    Core::instance()->mcpTokenIndex()->reloadUser(uid);
    const auto auth = Core::instance()->mcpTokenIndex()->authenticate(token);
    ASSERT_TRUE(auth.has_value());
    QJsonObject args{{"network_id", netId.toInt()}};
    const auto challenge = callTool(*auth, "network_delete", args).value("error").toObject();
    ASSERT_EQ(challenge.value("code").toInt(), McpDispatcher::ErrConfirmationRequired);
    args["confirm"] = true;
    args["confirmation_token"] = challenge.value("data").toObject().value("confirmation_token");
    const auto response = callTool(*auth, "network_delete", args);
    const auto toolResult = response.value("result").toObject();
    const auto content = toolResult.value("content").toArray();
    ASSERT_FALSE(content.isEmpty()) << QJsonDocument(response).toJson().constData();
    const auto item = content.at(0).toObject();
    const auto result = QJsonDocument::fromJson(item.value("text").toString().toUtf8()).object();
    EXPECT_EQ(result.value("status").toString(), QString("deleted")) << QJsonDocument(response).toJson().constData();
    for (const auto& network : Core::networks(uid)) {
        EXPECT_NE(network.networkId, netId);
    }
}

TEST_F(McpLiveTransportTest, setAwayWithNoMessageUsesDefault)
{
    const auto auth = Core::instance()->mcpTokenIndex()->authenticate(_agentToken);
    ASSERT_TRUE(auth.has_value());
    const auto reply = callTool(*auth, "set_away", {{"away", true}});
    const auto content = reply.value("result").toObject().value("content").toArray();
    ASSERT_FALSE(content.isEmpty()) << QJsonDocument(reply).toJson().constData();

    const auto result = QJsonDocument::fromJson(content.first().toObject().value("text").toString().toUtf8()).object();
    EXPECT_TRUE(result.value("away").toBool());
    EXPECT_FALSE(result.value("message").toString().isEmpty());
}

// Regression: SessionThread only flagged itself initialised via a queued slot
// on the owning (main) thread and deferred thread start through the main event
// loop, so a main-thread caller doing ensureSession()+invokeOnSession() (as the
// MCP dispatcher does) always stalled for the whole timeout and failed.
TEST_F(McpLiveTransportTest, invokeOnFreshSessionFromMainThreadSucceedsPromptly)
{
    const QString user = QStringLiteral("mcpsess-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const UserId uid = Core::addUser(user, "Password123!");
    ASSERT_TRUE(uid.isValid());

    SessionThread* st = Core::instance()->ensureSession(uid, false);
    ASSERT_NE(st, nullptr);

    QElapsedTimer timer;
    timer.start();
    bool ran = false;
    const bool ok = st->invokeOnSession([&ran](CoreSession* sess) { ran = (sess != nullptr); }, 3000);
    EXPECT_TRUE(ok);
    EXPECT_TRUE(ran);
    EXPECT_LT(timer.elapsed(), 2000);
}

TEST_F(McpLiveTransportTest, repeatedSessionStopCompletesOnce)
{
    const QString user = QStringLiteral("mcpstop-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const UserId uid = Core::addUser(user, "Password123!");
    ASSERT_TRUE(uid.isValid());

    Core* core = Core::instance();
    SessionThread* session = core->ensureSession(uid, false);
    ASSERT_NE(session, nullptr);
    ASSERT_TRUE(session->invokeOnSession([](CoreSession*) {}, 3000));

    EXPECT_TRUE(core->stopSession(uid));
    EXPECT_TRUE(core->stopSession(uid));
    const QDeadlineTimer deadline(3000);
    while (core->activeSession(uid) && !deadline.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    EXPECT_EQ(core->activeSession(uid), nullptr);
    EXPECT_FALSE(core->stopSession(uid));
}

// Regression: invokeOnSession ignored its timeout once the session existed and
// blocked the caller (the core's main thread) indefinitely.
TEST_F(McpLiveTransportTest, invokeOnSessionHonoursTimeoutWhenSessionBusy)
{
    const QString user = QStringLiteral("mcpbusy-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const UserId uid = Core::addUser(user, "Password123!");
    ASSERT_TRUE(uid.isValid());

    SessionThread* st = Core::instance()->ensureSession(uid, false);
    ASSERT_NE(st, nullptr);
    ASSERT_TRUE(st->invokeOnSession([](CoreSession*) {}, 3000));

    // Occupy the session thread from a helper thread.
    std::atomic<bool> busyStarted{false};
    std::thread blocker([st, &busyStarted]() {
        st->invokeOnSession([&busyStarted](CoreSession*) {
            busyStarted = true;
            QThread::msleep(1500);
        }, 5000);
    });
    QDeadlineTimer wait(3000);
    while (!busyStarted && !wait.hasExpired()) {
        QThread::msleep(5);
    }
    if (!busyStarted) {
        blocker.join();
        FAIL() << "The session worker did not start the blocking callback in time";
    }

    QElapsedTimer timer;
    timer.start();
    bool ran = false;
    const bool ok = st->invokeOnSession([&ran](CoreSession*) { ran = true; }, 200);
    const qint64 elapsed = timer.elapsed();
    blocker.join();

    EXPECT_FALSE(ok);
    EXPECT_LT(elapsed, 1000);

    // The cancelled call must never run later (it captures stack references).
    QThread::msleep(100);
    QCoreApplication::processEvents();
    EXPECT_FALSE(ran);
}

TEST_F(McpLiveTransportTest, getMcpWithEventStreamReturns405AndCloses)
{
    QMap<QString, QString> headers;
    headers["Authorization"] = QString("Bearer %1").arg(_adminToken);
    headers["Accept"] = "text/event-stream";

    const HttpResponse resp = sendHttpRequest(_port, "GET", "/mcp", headers);
    EXPECT_EQ(resp.statusCode, 405);
    EXPECT_TRUE(resp.headers.contains("allow"));
    EXPECT_FALSE(resp.headers.value("allow").contains("GET"));
}

TEST_F(McpLiveTransportTest, malformedContentLengthAndTransferEncodingRejected)
{
    auto sendRaw = [&](const QByteArray& raw) {
        HttpResponse resp;
        QTcpSocket socket;
        socket.connectToHost("127.0.0.1", _port);
        QDeadlineTimer timer(3000);
        while (socket.state() != QAbstractSocket::ConnectedState && !timer.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        if (socket.state() != QAbstractSocket::ConnectedState) {
            return resp;
        }
        socket.write(raw);
        socket.flush();
        QByteArray rawResp;
        while (!timer.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            if (socket.bytesAvailable() > 0) {
                rawResp.append(socket.readAll());
            }
            if (socket.state() == QAbstractSocket::UnconnectedState) {
                if (socket.bytesAvailable() > 0) {
                    rawResp.append(socket.readAll());
                }
                break;
            }
        }
        const int headerEnd = rawResp.indexOf("\r\n\r\n");
        if (headerEnd != -1) {
            parseResponseHeaders(rawResp.left(headerEnd), resp);
            resp.body = rawResp.mid(headerEnd + 4);
        }
        return resp;
    };

    const QByteArray authLine = QString("Authorization: Bearer %1\r\n").arg(_adminToken).toUtf8();

    // Negative Content-Length -> 400
    EXPECT_EQ(sendRaw("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n" + authLine + "Content-Length: -5\r\n\r\n").statusCode, 400);

    // Non-numeric Content-Length -> 400
    EXPECT_EQ(sendRaw("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n" + authLine + "Content-Length: notanumber\r\n\r\n").statusCode, 400);

    // Duplicate Content-Length -> 400
    EXPECT_EQ(sendRaw("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n" + authLine + "Content-Length: 10\r\nContent-Length: 20\r\n\r\n").statusCode, 400);

    // Declared Content-Length > 1 MiB -> 413 immediately without waiting for body
    EXPECT_EQ(sendRaw("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n" + authLine + "Content-Length: 2000000\r\n\r\n").statusCode, 413);

    // Transfer-Encoding: chunked -> 501
    EXPECT_EQ(sendRaw("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n" + authLine + "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n").statusCode, 501);
}

TEST_F(McpLiveTransportTest, maxConnectionsEnforcedWith503)
{
    struct Guard {
        McpServer* srv;
        ~Guard() { srv->setMaxConnections(McpServer::kDefaultMaxConnections); }
    } guard{_server};

    _server->setMaxConnections(2);

    QTcpSocket s1, s2;
    s1.connectToHost("127.0.0.1", _port);
    s2.connectToHost("127.0.0.1", _port);
    QDeadlineTimer connTimer(2000);
    while ((s1.state() != QAbstractSocket::ConnectedState || s2.state() != QAbstractSocket::ConnectedState || _server->activeClientCount() < 2) && !connTimer.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    ASSERT_EQ(s1.state(), QAbstractSocket::ConnectedState);
    ASSERT_EQ(s2.state(), QAbstractSocket::ConnectedState);
    ASSERT_EQ(_server->activeClientCount(), 2);

    const HttpResponse rejected = sendHttpRequest(_port, "GET", "/healthz");
    EXPECT_EQ(rejected.statusCode, 503);

    s1.close();
    s2.close();
    QDeadlineTimer closeTimer(2000);
    while (_server->activeClientCount() > 0 && !closeTimer.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }

    const HttpResponse ok = sendHttpRequest(_port, "GET", "/healthz");
    EXPECT_EQ(ok.statusCode, 200);
}

TEST_F(McpLiveTransportTest, slowlorisIdleRequestTimedOutWith408)
{
    const RequestTimeoutGuard guard(*_server, 250);
    QTcpSocket socket;
    const QDeadlineTimer timer(1500);
    ASSERT_TRUE(connectToTestServer(socket, _port, timer));

    // Send incomplete headers and trickle 1 byte after 100ms
    socket.write("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\n");
    socket.flush();

    QThread::msleep(100);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    if (socket.state() == QAbstractSocket::ConnectedState) {
        socket.write("X");
        socket.flush();
    }

    const HttpResponse resp = readUntilDisconnect(socket, timer);
    EXPECT_EQ(resp.statusCode, 408);
    EXPECT_EQ(socket.state(), QAbstractSocket::UnconnectedState);
}

TEST_F(McpLiveTransportTest, authFailuresRateLimitedWith429)
{
    struct Guard {
        McpServer* srv;
        ~Guard()
        {
            srv->setAuthRateLimit(McpServer::kDefaultAuthFailLimit, McpServer::kDefaultAuthFailWindowMs);
            srv->resetAuthRateLimits();
        }
    } guard{_server};

    _server->resetAuthRateLimits();
    _server->setAuthRateLimit(3, 60000);

    QMap<QString, QString> badHeaders;
    badHeaders["Authorization"] = "Bearer qmcp_invalidtokenvalue00000";

    for (int i = 0; i < 3; ++i) {
        const HttpResponse r = sendHttpRequest(_port, "POST", "/mcp", badHeaders, "{}");
        EXPECT_EQ(r.statusCode, 401);
    }

    // 4th bad-token attempt from same IP must be rate-limited (429)
    const HttpResponse limited = sendHttpRequest(_port, "POST", "/mcp", badHeaders, "{}");
    EXPECT_EQ(limited.statusCode, 429);
    EXPECT_TRUE(limited.headers.contains("retry-after"));

    // A valid token from the same IP must NOT be locked out
    const HttpResponse validStillWorks = postRpc(401, "ping", QJsonObject(), _adminToken);
    EXPECT_EQ(validStillWorks.statusCode, 200);

    _server->resetAuthRateLimits();
    const HttpResponse recovered = sendHttpRequest(_port, "POST", "/mcp", badHeaders, "{}");
    EXPECT_EQ(recovered.statusCode, 401);
}

TEST_F(McpLiveTransportTest, adminUserReadOnlyTokenCannotAccessAdminTools)
{
    const QString roToken = setupTestToken(_adminUid, "tok-admin-ro-1", "Admin Read-Only Token",
        static_cast<uint32_t>(McpTokenScope::Read));
    Core::instance()->mcpTokenIndex()->reloadUser(_adminUid);

    auto authOpt = Core::instance()->mcpTokenIndex()->authenticate(roToken);
    ASSERT_TRUE(authOpt.has_value());
    EXPECT_FALSE(authOpt->scopes.testFlag(McpTokenScope::Admin));

    // user_list must be rejected
    const QJsonObject userListResp = callTool(*authOpt, "user_list", {}, 801);
    EXPECT_EQ(userListResp.value("error").toObject().value("code").toInt(), McpDispatcher::ErrAuthFailed);

    // target_user impersonation must be rejected
    QJsonObject args;
    args["target_user"] = Core::instance()->storage()->getAllAuthUserNames().value(_agentUid);
    const QJsonObject impResp = callTool(*authOpt, "network_list", args, 802);
    EXPECT_EQ(impResp.value("error").toObject().value("code").toInt(), McpDispatcher::ErrAuthFailed);

    // tools/list must omit user_list
    QJsonObject listReq;
    listReq["jsonrpc"] = "2.0";
    listReq["id"] = 803;
    listReq["method"] = "tools/list";
    const QJsonArray tools = McpDispatcher::instance()->handleRequest(*authOpt, listReq)
        .value("result").toObject().value("tools").toArray();
    for (const auto& t : tools) {
        EXPECT_NE(t.toObject().value("name").toString(), QString("user_list"));
    }
}

TEST_F(McpLiveTransportTest, slowChunkedBodyWithinIdleTimeoutSucceeds)
{
    const RequestTimeoutGuard guard(*_server, 300);
    QTcpSocket socket;
    ASSERT_TRUE(connectToTestServer(socket, _port, QDeadlineTimer(2000)));

    const QByteArray body = "{\"jsonrpc\":\"2.0\",\"id\":810,\"method\":\"ping\",\"params\":{}}";
    const QByteArray headers = QString("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:%1\r\n"
                                       "Authorization: Bearer %2\r\n"
                                       "Content-Type: application/json\r\n"
                                       "Content-Length: %3\r\n\r\n")
                                   .arg(_port)
                                   .arg(_adminToken)
                                   .arg(body.size())
                                   .toUtf8();
    socket.write(headers);
    socket.flush();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 10);

    const int third = body.size() / 3;
    const QByteArray chunks[3] = {body.left(third), body.mid(third, third), body.mid(2 * third)};
    for (const QByteArray& chunk : chunks) {
        QThread::msleep(150); // Total > 300ms connection age, but each gap < 300ms idle
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        ASSERT_EQ(socket.state(), QAbstractSocket::ConnectedState);
        socket.write(chunk);
        socket.flush();
    }

    const HttpResponse resp = readUntilDisconnect(socket, QDeadlineTimer(2000));
    EXPECT_EQ(resp.statusCode, 200);
}

TEST_F(McpLiveTransportTest, invokeOnSessionNegativeTimeoutWaitsForInit)
{
    const QString user = QStringLiteral("mcpinf-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const UserId uid = Core::addUser(user, "Password123!");
    ASSERT_TRUE(uid.isValid());

    SessionThread* st = Core::instance()->ensureSession(uid, false);
    ASSERT_NE(st, nullptr);

    bool ran = false;
    EXPECT_TRUE(st->invokeOnSession([&ran](CoreSession* sess) { ran = (sess != nullptr); }, -1));
    EXPECT_TRUE(ran);
}

TEST_F(McpLiveTransportTest, confirmationTokenBoundToIssuingTokenEndToEnd)
{
    const QString user = QStringLiteral("mcpbind-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const UserId uid = Core::addUser(user, "Password123!");
    ASSERT_TRUE(uid.isValid());

    const QString tokA = McpTokenIndex::generateRawToken();
    const QString tokB = McpTokenIndex::generateRawToken();
    QVariantList tokenList;
    for (int idx = 0; idx < 2; ++idx) {
        const QString& raw = (idx == 0 ? tokA : tokB);
        const QByteArray salt = McpTokenIndex::generateSalt();
        const QByteArray digest = McpTokenIndex::hashToken(salt, raw);
        QVariantMap m;
        m["id"] = QString("tok-bind-%1").arg(idx);
        m["name"] = QString("Bind Token %1").arg(idx);
        m["prefix"] = raw.left(13);
        m["saltHex"] = QString::fromLatin1(salt.toHex());
        m["digestHex"] = QString::fromLatin1(digest.toHex());
        m["scopes"] = static_cast<uint32_t>(McpTokenScope::Read | McpTokenScope::Write);
        m["createdAt"] = QDateTime::currentDateTimeUtc();
        m["revoked"] = false;
        tokenList.append(m);
    }
    Core::setUserSetting(uid, "McpTokens", tokenList);
    Core::instance()->mcpTokenIndex()->reloadUser(uid);

    const auto authA = Core::instance()->mcpTokenIndex()->authenticate(tokA);
    const auto authB = Core::instance()->mcpTokenIndex()->authenticate(tokB);
    ASSERT_TRUE(authA.has_value());
    ASSERT_TRUE(authB.has_value());
    EXPECT_FALSE(authA->tokenId.isEmpty());
    EXPECT_NE(authA->tokenId, authB->tokenId);

    const QJsonObject first = callTool(*authA, "session_stop", {});
    ASSERT_EQ(first.value("error").toObject().value("code").toInt(), McpDispatcher::ErrConfirmationRequired);
    const QString ctok = first.value("error").toObject().value("data").toObject().value("confirmation_token").toString();

    QJsonObject confirmArgs;
    confirmArgs["confirm"] = true;
    confirmArgs["confirmation_token"] = ctok;
    const QJsonObject wrongTok = callTool(*authB, "session_stop", confirmArgs);
    EXPECT_EQ(wrongTok.value("error").toObject().value("code").toInt(), McpDispatcher::ErrConfirmationRequired);

    const QJsonObject second = callTool(*authA, "session_stop", {});
    const QString ctok2 = second.value("error").toObject().value("data").toObject().value("confirmation_token").toString();
    confirmArgs["confirmation_token"] = ctok2;
    const QJsonObject rightTok = callTool(*authA, "session_stop", confirmArgs);
    EXPECT_NE(rightTok.value("error").toObject().value("code").toInt(), McpDispatcher::ErrConfirmationRequired);
}

TEST_F(McpLiveTransportTest, mcpSessionIdLifecycleAndDelete)
{
    auto sendRpcWithHeaders = [&](int id, const QString& method, const QString& token, const QMap<QString, QString>& extraHeaders) {
        QMap<QString, QString> headers = extraHeaders;
        headers["Authorization"] = QString("Bearer %1").arg(token);
        headers["Content-Type"] = "application/json";

        QJsonObject req;
        req["jsonrpc"] = "2.0";
        req["id"] = id;
        req["method"] = method;
        req["params"] = QJsonObject();
        return sendHttpRequest(_port, "POST", "/mcp", headers, QJsonDocument(req).toJson(QJsonDocument::Compact));
    };

    // 1. initialize creates and returns an Mcp-Session-Id
    const HttpResponse initResp = sendRpcWithHeaders(501, "initialize", _adminToken, {});
    ASSERT_EQ(initResp.statusCode, 200);
    const QString sid = initResp.headers.value("mcp-session-id");
    ASSERT_FALSE(sid.isEmpty());

    // 2. Subsequent POST with same token & Mcp-Session-Id succeeds and echoes same sid
    const HttpResponse pingOk = sendRpcWithHeaders(502, "ping", _adminToken, {{"Mcp-Session-Id", sid}});
    EXPECT_EQ(pingOk.statusCode, 200);
    EXPECT_EQ(pingOk.headers.value("mcp-session-id"), sid);

    // 3. Another user/token using that sid is rejected with 404
    const HttpResponse wrongOwner = sendRpcWithHeaders(503, "ping", _agentToken, {{"Mcp-Session-Id", sid}});
    EXPECT_EQ(wrongOwner.statusCode, 404);

    // 4. Bogus session id is rejected with 404
    const HttpResponse bogusSid = sendRpcWithHeaders(504, "ping", _adminToken, {{"Mcp-Session-Id", "bogus-session-id"}});
    EXPECT_EQ(bogusSid.statusCode, 404);

    // 5. Stateless POST without Mcp-Session-Id still succeeds and does NOT invent a session id
    const HttpResponse stateless = sendRpcWithHeaders(505, "tools/list", _adminToken, {});
    EXPECT_EQ(stateless.statusCode, 200);
    EXPECT_FALSE(stateless.headers.contains("mcp-session-id"));

    // 6. DELETE /mcp without Mcp-Session-Id -> 400
    QMap<QString, QString> adminAuthHdrs{{"Authorization", QString("Bearer %1").arg(_adminToken)}};
    const HttpResponse delNoSid = sendHttpRequest(_port, "DELETE", "/mcp", adminAuthHdrs);
    EXPECT_EQ(delNoSid.statusCode, 400);

    // 7. DELETE /mcp by wrong owner -> 404
    QMap<QString, QString> agentSidHdrs{
        {"Authorization", QString("Bearer %1").arg(_agentToken)},
        {"Mcp-Session-Id", sid}
    };
    const HttpResponse delWrongOwner = sendHttpRequest(_port, "DELETE", "/mcp", agentSidHdrs);
    EXPECT_EQ(delWrongOwner.statusCode, 404);

    // 8. DELETE /mcp by owner -> 204
    QMap<QString, QString> adminSidHdrs{
        {"Authorization", QString("Bearer %1").arg(_adminToken)},
        {"Mcp-Session-Id", sid}
    };
    const HttpResponse delOk = sendHttpRequest(_port, "DELETE", "/mcp", adminSidHdrs);
    EXPECT_EQ(delOk.statusCode, 204);

    // 9. Using or deleting terminated sid -> 404
    const HttpResponse pingAfterDel = sendRpcWithHeaders(506, "ping", _adminToken, {{"Mcp-Session-Id", sid}});
    EXPECT_EQ(pingAfterDel.statusCode, 404);

    const HttpResponse delAgain = sendHttpRequest(_port, "DELETE", "/mcp", adminSidHdrs);
    EXPECT_EQ(delAgain.statusCode, 404);
}

#ifndef Q_OS_WIN
namespace {

struct PipePair
{
    int fds[2]{-1, -1};
    PipePair()
    {
        if (::pipe(fds) != 0) {
            fds[0] = fds[1] = -1;
        }
    }
    ~PipePair()
    {
        closeRead();
        closeWrite();
    }
    void closeRead()
    {
        if (fds[0] >= 0) {
            ::close(fds[0]);
            fds[0] = -1;
        }
    }
    void closeWrite()
    {
        if (fds[1] >= 0) {
            ::close(fds[1]);
            fds[1] = -1;
        }
    }
};

QByteArray readLineFromFd(int fd, int timeoutMs = 3000)
{
    QByteArray line;
    QDeadlineTimer timer(timeoutMs);
    while (!timer.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        struct pollfd pfd{fd, POLLIN, 0};
        const int rc = ::poll(&pfd, 1, 10);
        if (rc > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
            char ch = 0;
            const ssize_t n = ::read(fd, &ch, 1);
            if (n == 1) {
                if (ch == '\n') {
                    return line;
                }
                line.append(ch);
            }
            else if (n == 0) {
                break;
            }
        }
    }
    return line;
}

bool writeAllToFd(int fd, const QByteArray& data)
{
    qint64 offset = 0;
    while (offset < data.size()) {
        const ssize_t n = ::write(fd, data.constData() + offset, static_cast<size_t>(data.size() - offset));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        offset += n;
    }
    return true;
}

struct StdFdGuard
{
    int savedOut{-1};
    int savedErr{-1};
    StdFdGuard()
        : savedOut(::dup(STDOUT_FILENO))
        , savedErr(::dup(STDERR_FILENO))
    {}
    void restore()
    {
        if (savedOut >= 0) {
            ::fflush(stdout);
            ::dup2(savedOut, STDOUT_FILENO);
            ::close(savedOut);
            savedOut = -1;
        }
        if (savedErr >= 0) {
            ::fflush(stderr);
            ::dup2(savedErr, STDERR_FILENO);
            ::close(savedErr);
            savedErr = -1;
        }
    }
    ~StdFdGuard() { restore(); }
};

QByteArray drainUntilContains(int fd, const QByteArray& needle, int timeoutMs = 500)
{
    QByteArray captured;
    QDeadlineTimer t(timeoutMs);
    while (!t.hasExpired()) {
        struct pollfd pfd{fd, POLLIN, 0};
        if (::poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN)) {
            char buf[256];
            const ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n > 0) {
                captured.append(buf, static_cast<int>(n));
                if (captured.contains(needle)) {
                    break;
                }
            }
        }
    }
    return captured;
}

} // namespace

TEST_F(McpLiveTransportTest, stdioHandlesMessagesLargerThan64KiB)
{
    PipePair inPipe;
    PipePair outPipe;
    ASSERT_GE(inPipe.fds[0], 0);
    ASSERT_GE(outPipe.fds[0], 0);

    McpServer stdioServer;
    ASSERT_TRUE(stdioServer.startStdioWithFds(inPipe.fds[0], outPipe.fds[1], _agentToken));

    // 75 KiB JSON-RPC ping (exceeds old 64 KiB fgets buffer)
    QJsonObject bigParams;
    bigParams["padding"] = QString(75 * 1024, QLatin1Char('A'));
    QJsonObject bigReq;
    bigReq["jsonrpc"] = "2.0";
    bigReq["id"] = 701;
    bigReq["method"] = "ping";
    bigReq["params"] = bigParams;
    const QByteArray bigFrame = QJsonDocument(bigReq).toJson(QJsonDocument::Compact) + "\n";

    std::thread writer1([&]() {
        writeAllToFd(inPipe.fds[1], bigFrame);
    });
    const QByteArray resp1Bytes = readLineFromFd(outPipe.fds[0], 5000);
    writer1.join();

    const QJsonDocument doc1 = QJsonDocument::fromJson(resp1Bytes);
    ASSERT_TRUE(doc1.isObject()) << resp1Bytes.constData();
    EXPECT_EQ(doc1.object().value("id").toInt(), 701);
    EXPECT_TRUE(doc1.object().contains("result"));

    // Oversized (> 1 MiB) line followed by valid ping
    const QByteArray hugeFrame = QByteArray("{\"jsonrpc\":\"2.0\",\"id\":702,\"method\":\"ping\",\"params\":{\"p\":\"")
        + QByteArray(McpServer::kMaxBodyBytes + 4096, 'B') + QByteArray("\"}}\n");
    QJsonObject nextReq;
    nextReq["jsonrpc"] = "2.0";
    nextReq["id"] = 703;
    nextReq["method"] = "ping";
    const QByteArray nextFrame = QJsonDocument(nextReq).toJson(QJsonDocument::Compact) + "\n";

    std::thread writer2([&]() {
        writeAllToFd(inPipe.fds[1], hugeFrame + nextFrame);
    });
    const QByteArray errBytes = readLineFromFd(outPipe.fds[0], 5000);
    const QByteArray resp2Bytes = readLineFromFd(outPipe.fds[0], 5000);
    writer2.join();

    const QJsonDocument errDoc = QJsonDocument::fromJson(errBytes);
    ASSERT_TRUE(errDoc.isObject()) << errBytes.constData();
    EXPECT_TRUE(errDoc.object().contains("error"));

    const QJsonDocument doc2 = QJsonDocument::fromJson(resp2Bytes);
    ASSERT_TRUE(doc2.isObject()) << resp2Bytes.constData();
    EXPECT_EQ(doc2.object().value("id").toInt(), 703);
    EXPECT_TRUE(doc2.object().contains("result"));

    stdioServer.stopStdio();
}

TEST_F(McpLiveTransportTest, stdioStopDoesNotHangWhenInputStillOpen)
{
    PipePair inPipe;
    PipePair outPipe;
    ASSERT_GE(inPipe.fds[0], 0);
    ASSERT_GE(outPipe.fds[0], 0);

    McpServer stdioServer;
    ASSERT_TRUE(stdioServer.startStdioWithFds(inPipe.fds[0], outPipe.fds[1], _agentToken));

    QElapsedTimer timer;
    timer.start();
    // Keep inPipe.fds[1] open with zero bytes written
    stdioServer.stopStdio();
    EXPECT_LT(timer.elapsed(), 1000);
}

TEST_F(McpLiveTransportTest, stdioFlushesAfterOutputBecomesWritable)
{
    PipePair input;
    PipePair output;
    ASSERT_GE(input.fds[0], 0);
    ASSERT_GE(output.fds[0], 0);
    const int originalFlags = ::fcntl(output.fds[1], F_GETFL);
    ASSERT_GE(originalFlags, 0);

    McpServer stdioServer;
    ASSERT_TRUE(stdioServer.startStdioWithFds(input.fds[0], output.fds[1], _agentToken));
    ASSERT_NE(::fcntl(output.fds[1], F_GETFL) & O_NONBLOCK, 0);

    // Temporarily fill the consumer's pipe before sending a normal request.
    const QByteArray padding(4096, ' ');
    qsizetype paddingBytes = 0;
    ssize_t written;
    while ((written = ::write(output.fds[1], padding.constData(), padding.size())) > 0) {
        paddingBytes += written;
    }
    ASSERT_TRUE(errno == EAGAIN || errno == EWOULDBLOCK);
    ASSERT_GT(paddingBytes, 0);
    ASSERT_TRUE(writeAllToFd(input.fds[1], R"({"jsonrpc":"2.0","method":"ping","id":720})" "\n"));
    QTest::qWait(30);

    QByteArray drain(padding.size(), '\0');
    while (paddingBytes > 0) {
        const auto count = ::read(output.fds[0], drain.data(), static_cast<size_t>(std::min(drain.size(), paddingBytes)));
        ASSERT_GT(count, 0);
        paddingBytes -= count;
    }
    const auto reply = QJsonDocument::fromJson(readLineFromFd(output.fds[0])).object();
    EXPECT_EQ(reply.value("id").toInt(), 720);

    stdioServer.stopStdio();
    const int restoredFlags = ::fcntl(output.fds[1], F_GETFL);
    ASSERT_GE(restoredFlags, 0);
    EXPECT_EQ(restoredFlags & O_NONBLOCK, originalFlags & O_NONBLOCK);
}

TEST_F(McpLiveTransportTest, stdioIsolatesStdout)
{
    PipePair inPipe;
    PipePair outPipe;
    PipePair errPipe;
    ASSERT_GE(inPipe.fds[0], 0);
    ASSERT_GE(outPipe.fds[0], 0);
    ASSERT_GE(errPipe.fds[0], 0);

    StdFdGuard fdGuard;
    ASSERT_GE(fdGuard.savedOut, 0);
    ASSERT_GE(fdGuard.savedErr, 0);

    ::fflush(stdout);
    ::fflush(stderr);
    ASSERT_EQ(::dup2(outPipe.fds[1], STDOUT_FILENO), STDOUT_FILENO);
    ASSERT_EQ(::dup2(errPipe.fds[1], STDERR_FILENO), STDERR_FILENO);

    McpServer stdioServer;
    const bool started = stdioServer.startStdioWithFds(inPipe.fds[0], STDOUT_FILENO, _agentToken, /*redirectStdout=*/true);

    if (started) {
        const char stray[] = "stray log\n";
        const ssize_t written = ::write(STDOUT_FILENO, stray, sizeof(stray) - 1);
        Q_UNUSED(written);
        writeAllToFd(inPipe.fds[1], "{\"jsonrpc\":\"2.0\",\"id\":710,\"method\":\"ping\"}\n");
    }

    const QByteArray mcpLine = started ? readLineFromFd(outPipe.fds[0], 3000) : QByteArray();
    const QByteArray errCaptured = started ? drainUntilContains(errPipe.fds[0], "stray log") : QByteArray();

    stdioServer.stopStdio();
    fdGuard.restore();

    ASSERT_TRUE(started);
    EXPECT_FALSE(mcpLine.contains("stray log")) << mcpLine.constData();
    const QJsonDocument doc = QJsonDocument::fromJson(mcpLine);
    ASSERT_TRUE(doc.isObject()) << mcpLine.constData();
    EXPECT_EQ(doc.object().value("id").toInt(), 710);
    EXPECT_TRUE(errCaptured.contains("stray log")) << errCaptured.constData();
}

TEST_F(McpLiveTransportTest, stdioRevalidatesRevokedToken)
{
    const QString tempUser = QStringLiteral("mcpstdrev-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    const UserId uid = Core::addUser(tempUser, "Password123!");
    ASSERT_TRUE(uid.isValid());
    const QString tempToken = setupTestToken(uid, "tok-stdrev-1", "Stdio Revoke Token",
        static_cast<uint32_t>(McpTokenScope::Read));
    Core::instance()->mcpTokenIndex()->reloadUser(uid);

    PipePair inPipe;
    PipePair outPipe;
    ASSERT_GE(inPipe.fds[0], 0);
    ASSERT_GE(outPipe.fds[0], 0);

    McpServer stdioServer;
    ASSERT_TRUE(stdioServer.startStdioWithFds(inPipe.fds[0], outPipe.fds[1], tempToken));

    ASSERT_TRUE(writeAllToFd(inPipe.fds[1], "{\"jsonrpc\":\"2.0\",\"id\":720,\"method\":\"ping\"}\n"));
    const QByteArray okLine = readLineFromFd(outPipe.fds[0], 3000);
    const QJsonDocument okDoc = QJsonDocument::fromJson(okLine);
    ASSERT_TRUE(okDoc.isObject()) << okLine.constData();
    EXPECT_EQ(okDoc.object().value("id").toInt(), 720);
    EXPECT_TRUE(okDoc.object().contains("result"));

    // Revoke token in storage and reload index
    QVariantList tokens = Core::getUserSetting(uid, "McpTokens", QVariantList()).toList();
    ASSERT_EQ(tokens.size(), 1);
    QVariantMap tokMap = tokens[0].toMap();
    tokMap["revoked"] = true;
    tokens[0] = tokMap;
    Core::setUserSetting(uid, "McpTokens", tokens);
    Core::instance()->mcpTokenIndex()->reloadUser(uid);

    ASSERT_TRUE(writeAllToFd(inPipe.fds[1], "{\"jsonrpc\":\"2.0\",\"id\":721,\"method\":\"ping\"}\n"));
    const QByteArray rejLine = readLineFromFd(outPipe.fds[0], 3000);
    const QJsonDocument rejDoc = QJsonDocument::fromJson(rejLine);
    ASSERT_TRUE(rejDoc.isObject()) << rejLine.constData();
    EXPECT_EQ(rejDoc.object().value("id").toInt(), 721);
    EXPECT_EQ(rejDoc.object().value("error").toObject().value("code").toInt(), McpDispatcher::ErrAuthFailed);

    stdioServer.stopStdio();
}
#endif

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
