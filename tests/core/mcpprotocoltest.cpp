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

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QtTest>

#include "mcpdispatcher.h"
#include "mcptokenindex.h"
#include "mcptokenmanager.h"

class McpProtocolTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testInitializeHandshake();
    void testToolsListFiltering();
    void testPlaybookConsistency();
    void testMalformedJsonRpc();
    void testCrlfAndNulRejection();
    void testTargetUserGate();
    void testConfirmationTokenWorkflow();
    void testConfirmationTokenBoundToIssuingToken();
    void testNotificationsAndPing();

private:
    McpAuthContext makeAuthContext(bool isAdmin, McpTokenScopes scopes, AccountType actType = AccountType::Human);
};

void McpProtocolTest::initTestCase()
{
    // Initialize dispatcher instance
    McpDispatcher::instance();
}

McpAuthContext McpProtocolTest::makeAuthContext(bool isAdmin, McpTokenScopes scopes, AccountType actType)
{
    McpAuthContext auth;
    auth.userId = UserId(1);
    auth.username = "testuser";
    auth.tokenId = "tok1";
    auth.tokenPrefix = "qmcp_testprefix";
    auth.scopes = scopes;
    auth.isAdmin = isAdmin;
    auth.accountType = actType;
    return auth;
}

void McpProtocolTest::testInitializeHandshake()
{
    McpDispatcher dispatcher;
    const auto auth = makeAuthContext(true, McpTokenScope::Read | McpTokenScope::Write | McpTokenScope::Admin);

    QJsonObject req;
    req["jsonrpc"] = "2.0";
    req["id"] = 1;
    req["method"] = "initialize";
    req["params"] = QJsonObject();

    const QJsonObject resp = dispatcher.handleRequest(auth, req);
    QCOMPARE(resp["jsonrpc"].toString(), QString("2.0"));
    QCOMPARE(resp["id"].toInt(), 1);

    const QJsonObject result = resp["result"].toObject();
    QCOMPARE(result["protocolVersion"].toString(), QString("2025-03-26"));
    QVERIFY(!result["instructions"].toString().isEmpty());

    const QJsonObject caps = result["capabilities"].toObject();
    QVERIFY(caps.contains("tools"));
    QVERIFY(caps.contains("resources"));
    QVERIFY(caps.contains("prompts"));

    const QJsonObject sInfo = result["serverInfo"].toObject();
    QCOMPARE(sInfo["name"].toString(), QString("quasselcore-mcp"));
}

void McpProtocolTest::testToolsListFiltering()
{
    McpDispatcher dispatcher;

    // 1. Admin context
    const auto adminAuth = makeAuthContext(true, McpTokenScope::Read | McpTokenScope::Write | McpTokenScope::Admin);
    QJsonObject reqAdmin;
    reqAdmin["jsonrpc"] = "2.0";
    reqAdmin["id"] = 2;
    reqAdmin["method"] = "tools/list";

    const QJsonObject respAdmin = dispatcher.handleRequest(adminAuth, reqAdmin);
    const QJsonArray toolsAdmin = respAdmin["result"].toObject()["tools"].toArray();

    // Verify admin sees user_list, agent_policy_set, session_list
    bool hasUserList = false;
    bool hasSessionList = false;
    bool hasAgentPolicySet = false;
    for (const auto& t : toolsAdmin) {
        const QString name = t.toObject()["name"].toString();
        if (name == "user_list") hasUserList = true;
        if (name == "session_list") hasSessionList = true;
        if (name == "agent_policy_set") hasAgentPolicySet = true;
    }
    QVERIFY(hasUserList);
    QVERIFY(hasSessionList);
    QVERIFY(hasAgentPolicySet);
    QCOMPARE(toolsAdmin.size(), 25);

    // 2. Non-admin Read+Write context
    const auto userAuth = makeAuthContext(false, McpTokenScope::Read | McpTokenScope::Write);
    QJsonObject reqUser;
    reqUser["jsonrpc"] = "2.0";
    reqUser["id"] = 3;
    reqUser["method"] = "tools/list";

    const QJsonObject respUser = dispatcher.handleRequest(userAuth, reqUser);
    const QJsonArray toolsUser = respUser["result"].toObject()["tools"].toArray();

    for (const auto& t : toolsUser) {
        const QString name = t.toObject()["name"].toString();
        QVERIFY(name != "user_list");
        QVERIFY(name != "session_list");
        QVERIFY(name != "agent_policy_set");
    }
    QCOMPARE(toolsUser.size(), 22);
}

void McpProtocolTest::testPlaybookConsistency()
{
    McpDispatcher dispatcher;
    const auto auth = makeAuthContext(false, McpTokenScope::Read);

    // Read via resources/read: quassel://playbook
    QJsonObject reqRes;
    reqRes["jsonrpc"] = "2.0";
    reqRes["id"] = 4;
    reqRes["method"] = "resources/read";
    QJsonObject paramsRes;
    paramsRes["uri"] = "quassel://playbook";
    reqRes["params"] = paramsRes;

    const QJsonObject respRes = dispatcher.handleRequest(auth, reqRes);
    const QString playbookFromRes = respRes["result"].toObject()["contents"].toArray().first().toObject()["text"].toString();
    QVERIFY(!playbookFromRes.isEmpty());
    QVERIFY(playbookFromRes.contains("Quassel IRC Model Context Protocol"));

    // Call via tools/call: get_playbook
    QJsonObject reqTool;
    reqTool["jsonrpc"] = "2.0";
    reqTool["id"] = 5;
    reqTool["method"] = "tools/call";
    QJsonObject paramsTool;
    paramsTool["name"] = "get_playbook";
    paramsTool["arguments"] = QJsonObject();
    reqTool["params"] = paramsTool;

    const QJsonObject respTool = dispatcher.handleRequest(auth, reqTool);
    const QString toolOutputText = respTool["result"].toObject()["content"].toArray().first().toObject()["text"].toString();
    QVERIFY(toolOutputText.contains("Quassel IRC Model Context Protocol"));
}

void McpProtocolTest::testMalformedJsonRpc()
{
    McpDispatcher dispatcher;
    const auto auth = makeAuthContext(false, McpTokenScope::Read);

    // 1. Missing jsonrpc version -> -32600
    QJsonObject req1;
    req1["id"] = 10;
    req1["method"] = "ping";
    QJsonObject resp1 = dispatcher.handleRequest(auth, req1);
    QCOMPARE(resp1["error"].toObject()["code"].toInt(), McpDispatcher::ErrInvalidRequest);

    // 2. Unknown method -> -32601
    QJsonObject req2;
    req2["jsonrpc"] = "2.0";
    req2["id"] = 11;
    req2["method"] = "non_existent_method";
    QJsonObject resp2 = dispatcher.handleRequest(auth, req2);
    QCOMPARE(resp2["error"].toObject()["code"].toInt(), McpDispatcher::ErrMethodNotFound);

    // 3. tools/call with missing name -> -32602
    QJsonObject req3;
    req3["jsonrpc"] = "2.0";
    req3["id"] = 12;
    req3["method"] = "tools/call";
    req3["params"] = QJsonObject();
    QJsonObject resp3 = dispatcher.handleRequest(auth, req3);
    QCOMPARE(resp3["error"].toObject()["code"].toInt(), McpDispatcher::ErrInvalidParams);
}

void McpProtocolTest::testCrlfAndNulRejection()
{
    McpDispatcher dispatcher;
    const auto auth = makeAuthContext(true, McpTokenScope::Read | McpTokenScope::Write | McpTokenScope::Admin);

    // Injected \r\n in channel name
    QJsonObject req;
    req["jsonrpc"] = "2.0";
    req["id"] = 20;
    req["method"] = "tools/call";
    QJsonObject params;
    params["name"] = "channel_join";
    QJsonObject args;
    args["network_id"] = 1;
    args["channel"] = "#channel\r\nPRIVMSG #other :injection";
    params["arguments"] = args;
    req["params"] = params;

    QJsonObject resp = dispatcher.handleRequest(auth, req);
    QCOMPARE(resp["error"].toObject()["code"].toInt(), McpDispatcher::ErrInvalidParams);
    QVERIFY(resp["error"].toObject()["message"].toString().contains("newline"));

    // Injected NUL in topic
    args["channel"] = "#valid";
    args["topic"] = QString::fromUtf8("bad\0topic", 9);
    params["name"] = "channel_set_topic";
    params["arguments"] = args;
    req["params"] = params;

    resp = dispatcher.handleRequest(auth, req);
    QCOMPARE(resp["error"].toObject()["code"].toInt(), McpDispatcher::ErrInvalidParams);
}

void McpProtocolTest::testTargetUserGate()
{
    McpDispatcher dispatcher;

    // Non-admin token passing different target_user -> -32001
    const auto nonAdminAuth = makeAuthContext(false, McpTokenScope::Read | McpTokenScope::Write);
    QJsonObject req;
    req["jsonrpc"] = "2.0";
    req["id"] = 30;
    req["method"] = "tools/call";
    QJsonObject params;
    params["name"] = "network_list";
    QJsonObject args;
    args["target_user"] = "otheruser";
    params["arguments"] = args;
    req["params"] = params;

    QJsonObject resp = dispatcher.handleRequest(nonAdminAuth, req);
    QCOMPARE(resp["error"].toObject()["code"].toInt(), McpDispatcher::ErrAuthFailed);
    QVERIFY(resp["error"].toObject()["message"].toString().contains("Admin scope"));
}

void McpProtocolTest::testConfirmationTokenWorkflow()
{
    McpDispatcher dispatcher;
    const auto auth = makeAuthContext(true, McpTokenScope::Read | McpTokenScope::Write | McpTokenScope::Admin);

    // Call session_stop without confirm -> returns -32003 with confirmation_token
    QJsonObject req;
    req["jsonrpc"] = "2.0";
    req["id"] = 40;
    req["method"] = "tools/call";
    QJsonObject params;
    params["name"] = "session_stop";
    QJsonObject args;
    args["confirm"] = false;
    params["arguments"] = args;
    req["params"] = params;

    QJsonObject resp = dispatcher.handleRequest(auth, req);
    QCOMPARE(resp["error"].toObject()["code"].toInt(), McpDispatcher::ErrConfirmationRequired);

    const QJsonObject data = resp["error"].toObject()["data"].toObject();
    const QString confirmToken = data["confirmation_token"].toString();
    QVERIFY(confirmToken.startsWith("qmcp_confirm_"));
    QCOMPARE(data["expires_in_seconds"].toInt(), 60);

    // Calling again with invalid token -> -32003
    args["confirm"] = true;
    args["confirmation_token"] = "bad_token";
    params["arguments"] = args;
    req["params"] = params;
    resp = dispatcher.handleRequest(auth, req);
    QCOMPARE(resp["error"].toObject()["code"].toInt(), McpDispatcher::ErrConfirmationRequired);

    // Calling with valid token consumes it
    args["confirmation_token"] = confirmToken;
    params["arguments"] = args;
    req["params"] = params;
    resp = dispatcher.handleRequest(auth, req);
    // Token was consumed and session_stop was executed (session not active in unit test environment)
    QVERIFY(!resp.contains("error") || resp["error"].toObject()["code"].toInt() != McpDispatcher::ErrConfirmationRequired);

    // Replay attack with same token should fail
    resp = dispatcher.handleRequest(auth, req);
    QCOMPARE(resp["error"].toObject()["code"].toInt(), McpDispatcher::ErrConfirmationRequired);
}

void McpProtocolTest::testConfirmationTokenBoundToIssuingToken()
{
    McpDispatcher dispatcher;
    const auto issuer = makeAuthContext(true, McpTokenScope::Read | McpTokenScope::Write | McpTokenScope::Admin);
    auto other = issuer;
    other.tokenId = "tok2";
    other.tokenPrefix = "qmcp_otherpfx";

    QJsonObject req;
    req["jsonrpc"] = "2.0";
    req["id"] = 45;
    req["method"] = "tools/call";
    QJsonObject params;
    params["name"] = "session_stop";
    params["arguments"] = QJsonObject();
    req["params"] = params;

    QJsonObject resp = dispatcher.handleRequest(issuer, req);
    QCOMPARE(resp["error"].toObject()["code"].toInt(), McpDispatcher::ErrConfirmationRequired);
    const QString confirmToken = resp["error"].toObject()["data"].toObject()["confirmation_token"].toString();

    QJsonObject args;
    args["confirm"] = true;
    args["confirmation_token"] = confirmToken;
    params["arguments"] = args;
    req["params"] = params;

    // A different API token (same user) must not be able to spend it.
    resp = dispatcher.handleRequest(other, req);
    QCOMPARE(resp["error"].toObject()["code"].toInt(), McpDispatcher::ErrConfirmationRequired);
}

void McpProtocolTest::testNotificationsAndPing()
{
    McpDispatcher dispatcher;
    const auto auth = makeAuthContext(false, McpTokenScope::Read);

    // ping
    QJsonObject pingReq;
    pingReq["jsonrpc"] = "2.0";
    pingReq["id"] = 50;
    pingReq["method"] = "ping";
    const QJsonObject pingResp = dispatcher.handleRequest(auth, pingReq);
    QCOMPARE(pingResp["id"].toInt(), 50);
    QVERIFY(pingResp.contains("result"));

    // notifications/initialized (no id)
    QJsonObject notifReq;
    notifReq["jsonrpc"] = "2.0";
    notifReq["method"] = "notifications/initialized";
    bool isNotification = false;
    const QJsonObject notifResp = dispatcher.handleRequest(auth, notifReq, &isNotification);
    QVERIFY(isNotification);
    QVERIFY(notifResp.isEmpty());
}

QTEST_GUILESS_MAIN(McpProtocolTest)
#include "mcpprotocoltest.moc"
