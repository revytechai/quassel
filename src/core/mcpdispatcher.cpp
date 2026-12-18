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

#include "mcpdispatcher.h"

#include <optional>

#include <QJsonDocument>
#include <QMutexLocker>
#include <QSet>
#include <QUuid>

#include "core.h"
#include "corebuffersyncer.h"
#include "corebufferviewconfig.h"
#include "corebufferviewmanager.h"
#include "coreidentity.h"
#include "coreircchannel.h"
#include "coreircuser.h"
#include "corenetwork.h"
#include "coresession.h"
#include "quassel.h"
#include "sessionthread.h"
#include "signalproxy.h"
#include "storage.h"

McpDispatcher* McpDispatcher::_instance = nullptr;

namespace {

bool hasCrlfOrNul(const QJsonValue& val)
{
    if (val.isString()) {
        const QString s = val.toString();
        for (const QChar& c : s) {
            if (c == QLatin1Char('\r') || c == QLatin1Char('\n') || c == QLatin1Char('\0')) {
                return true;
            }
        }
    }
    else if (val.isArray()) {
        const QJsonArray arr = val.toArray();
        for (const auto& item : arr) {
            if (hasCrlfOrNul(item)) {
                return true;
            }
        }
    }
    else if (val.isObject()) {
        const QJsonObject obj = val.toObject();
        for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
            if (hasCrlfOrNul(it.value())) {
                return true;
            }
        }
    }
    return false;
}

QJsonObject toolTextResult(const QJsonObject& data)
{
    QJsonObject wrapper;
    QJsonArray contentArr;
    QJsonObject textItem;
    textItem["type"] = "text";
    textItem["text"] = QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Indented));
    contentArr.append(textItem);
    wrapper["content"] = contentArr;
    wrapper["isError"] = false;
    return wrapper;
}

[[maybe_unused]] QJsonObject toolStringResult(const QString& text)
{
    QJsonObject wrapper;
    QJsonArray contentArr;
    QJsonObject textItem;
    textItem["type"] = "text";
    textItem["text"] = text;
    contentArr.append(textItem);
    wrapper["content"] = contentArr;
    wrapper["isError"] = false;
    return wrapper;
}

SessionThread* activeSession(UserId uid)
{
    Core* core = Core::instanceOrNull();
    return core ? core->activeSession(uid) : nullptr;
}

SessionThread* ensureSession(UserId uid, bool restore = true)
{
    Core* core = Core::instanceOrNull();
    return core ? core->ensureSession(uid, restore) : nullptr;
}

bool stopSession(UserId uid)
{
    Core* core = Core::instanceOrNull();
    return core ? core->stopSession(uid) : false;
}

McpAuthContext resolveLiveAuth(const McpAuthContext& callerAuth)
{
    McpAuthContext auth = callerAuth;
    const bool liveAdmin = Core::instanceOrNull() ? Core::isUserAdmin(auth.userId) : auth.isAdmin;
    if (Core::instanceOrNull()) {
        auth.accountType = Core::accountType(auth.userId);
    }
    if (!liveAdmin) {
        auth.scopes.setFlag(McpTokenScope::Admin, false);
    }
    auth.isAdmin = liveAdmin && auth.scopes.testFlag(McpTokenScope::Admin);
    return auth;
}

} // namespace

McpDispatcher::McpDispatcher(QObject* parent)
    : QObject(parent)
{
    if (!_instance) {
        _instance = this;
    }
}

McpDispatcher::~McpDispatcher()
{
    if (_instance == this) {
        _instance = nullptr;
    }
}

McpDispatcher* McpDispatcher::instance()
{
    if (!_instance) {
        _instance = new McpDispatcher(Core::instanceOrNull());
    }
    return _instance;
}

QJsonObject McpDispatcher::makeResponse(const QJsonValue& id, const QJsonObject& result)
{
    QJsonObject res;
    res["jsonrpc"] = "2.0";
    res["id"] = id.isNull() ? QJsonValue(QJsonValue::Null) : id;
    res["result"] = result;
    return res;
}

QJsonObject McpDispatcher::makeError(const QJsonValue& id, int code, const QString& message, const QJsonValue& data)
{
    QJsonObject res;
    res["jsonrpc"] = "2.0";
    res["id"] = id.isNull() ? QJsonValue(QJsonValue::Null) : id;
    QJsonObject err;
    err["code"] = code;
    err["message"] = message;
    if (!data.isUndefined() && !data.isNull()) {
        err["data"] = data;
    }
    res["error"] = err;
    return res;
}

QByteArray McpDispatcher::processRawMessage(const QString& rawBearerToken, const QByteArray& jsonInput, bool* isNotification)
{
    if (isNotification) {
        *isNotification = false;
    }

    if (!Core::instanceOrNull() || !Core::instanceOrNull()->mcpTokenIndex()) {
        QJsonObject err = makeError(QJsonValue::Null, ErrInternalError, "Core or McpTokenIndex unavailable.");
        return QJsonDocument(err).toJson(QJsonDocument::Compact);
    }

    auto authOpt = Core::instanceOrNull()->mcpTokenIndex()->authenticate(rawBearerToken);
    if (!authOpt.has_value()) {
        QJsonObject err = makeError(QJsonValue::Null, ErrAuthFailed, "Authentication failed: Invalid or expired Bearer token.");
        return QJsonDocument(err).toJson(QJsonDocument::Compact);
    }

    QJsonParseError parseErr;
    QJsonDocument doc = QJsonDocument::fromJson(jsonInput, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        QJsonObject err = makeError(QJsonValue::Null, ErrParseError, "Parse error: Malformed JSON-RPC 2.0 payload.");
        return QJsonDocument(err).toJson(QJsonDocument::Compact);
    }

    QJsonObject resp = handleRequest(authOpt.value(), doc.object(), isNotification);
    if (isNotification && *isNotification) {
        return QByteArray();
    }
    return QJsonDocument(resp).toJson(QJsonDocument::Compact);
}

QJsonObject McpDispatcher::handleRequest(const McpAuthContext& callerAuth, const QJsonObject& request, bool* isNotification)
{
    if (isNotification) {
        *isNotification = false;
    }

    // Re-derive privilege bits from live Core state on every request.
    const McpAuthContext auth = resolveLiveAuth(callerAuth);

    const QJsonValue id = request.value("id");
    const QString version = request.value("jsonrpc").toString();
    const QString method = request.value("method").toString();

    // Check JSON-RPC 2.0 compliance
    if (version != "2.0" || method.isEmpty()) {
        return makeError(id, ErrInvalidRequest, "Invalid Request: 'jsonrpc' must be '2.0' and 'method' is required.");
    }

    // Handle notifications (no id member)
    if (!request.contains("id")) {
        if (isNotification) {
            *isNotification = true;
        }
        if (method == "notifications/initialized") {
            return QJsonObject();
        }
        // Notification for unknown method - ignore per JSON-RPC
        return QJsonObject();
    }

    const QJsonObject params = request.value("params").toObject();

    // Protocol Routing
    if (method == "initialize") {
        return handleInitialize(auth, id, params);
    }
    if (method == "ping") {
        return makeResponse(id, QJsonObject());
    }
    if (method == "tools/list") {
        return handleToolsList(auth, id, params);
    }
    if (method == "tools/call") {
        return handleToolsCall(auth, id, params);
    }
    if (method == "resources/list") {
        return handleResourcesList(auth, id, params);
    }
    if (method == "resources/read") {
        return handleResourcesRead(auth, id, params);
    }
    if (method == "prompts/list") {
        return handlePromptsList(auth, id, params);
    }
    if (method == "prompts/get") {
        return handlePromptsGet(auth, id, params);
    }

    return makeError(id, ErrMethodNotFound, QString("Method not found: '%1'").arg(method));
}

// Layer 1 Cold-Start Discovery: Handshake
QJsonObject McpDispatcher::handleInitialize(const McpAuthContext& /*auth*/, const QJsonValue& id, const QJsonObject& /*params*/)
{
    QJsonObject result;
    result["protocolVersion"] = "2025-03-26";

    QJsonObject capabilities;
    QJsonObject toolsCap;
    toolsCap["listChanged"] = false;
    capabilities["tools"] = toolsCap;

    QJsonObject resCap;
    resCap["subscribe"] = false;
    resCap["listChanged"] = false;
    capabilities["resources"] = resCap;

    QJsonObject promptCap;
    promptCap["listChanged"] = false;
    capabilities["prompts"] = promptCap;
    result["capabilities"] = capabilities;

    QJsonObject serverInfo;
    serverInfo["name"] = "quasselcore-mcp";
    serverInfo["version"] = "quassel-mcp/1.0";
    result["serverInfo"] = serverInfo;

    // Layer 1 Instructions
    result["instructions"] = QStringLiteral(
        "Welcome to Quassel IRC Model Context Protocol (MCP) Server. "
        "Recommended workflow: "
        "1. Discovery: Call 'network_list' to discover configured IRC networks and 'channel_list' for joined channels. "
        "2. Joining & Setup: Use 'channel_join' to enter channels and 'channel_set_topic' for topics. "
        "3. Messaging: Use 'message_send' to post chat text (plain chat text only; IRC commands cannot be smuggled via leading slashes). "
        "4. History: Use 'backlog_fetch' to inspect recent message history. "
        "5. Safety: Destructive actions ('network_delete', 'session_stop', 'agent_policy_set') require a 2-step confirmation "
        "(call first with confirm: false to get a short-lived confirmation_token, then call with confirm: true and the token). "
        "Admin tokens may specify 'target_user' to manage or inspect other user sessions. "
        "Read 'quassel://playbook' or call 'get_playbook' for comprehensive architectural and operational guidance."
    );

    return makeResponse(id, result);
}

// Layer 2 Cold-Start Discovery: Tool Enumeration
QJsonObject McpDispatcher::handleToolsList(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& /*params*/)
{
    QJsonObject result;
    result["tools"] = buildToolsSchema(auth);
    return makeResponse(id, result);
}

// Layer 3 Cold-Start Discovery: Resources & Interactive Playbook
QJsonObject McpDispatcher::handleResourcesList(const McpAuthContext& /*auth*/, const QJsonValue& id, const QJsonObject& /*params*/)
{
    QJsonObject result;
    QJsonArray resArr;

    QJsonObject playbookRes;
    playbookRes["uri"] = "quassel://playbook";
    playbookRes["name"] = "Quassel MCP Playbook";
    playbookRes["description"] = "Comprehensive operator and AI agent playbook for Quassel IRC MCP workflows.";
    playbookRes["mimeType"] = "text/markdown";
    resArr.append(playbookRes);

    QJsonObject stateRes;
    stateRes["uri"] = "quassel://session/state";
    stateRes["name"] = "Quassel Session State";
    stateRes["description"] = "Live JSON snapshot of current user session, networks, and channels.";
    stateRes["mimeType"] = "application/json";
    resArr.append(stateRes);

    result["resources"] = resArr;
    return makeResponse(id, result);
}

QJsonObject McpDispatcher::handleResourcesRead(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params)
{
    const QString uri = params.value("uri").toString();
    if (uri == "quassel://playbook") {
        QJsonObject result;
        QJsonArray contents;
        QJsonObject item;
        item["uri"] = uri;
        item["mimeType"] = "text/markdown";
        item["text"] = playbookMarkdown();
        contents.append(item);
        result["contents"] = contents;
        return makeResponse(id, result);
    }

    if (uri == "quassel://session/state") {
        if (!auth.scopes.testFlag(McpTokenScope::Read) && !auth.scopes.testFlag(McpTokenScope::Admin)) {
            return makeError(id, ErrAuthFailed, "Forbidden: Reading session state requires Read or Admin scope.");
        }
        QJsonObject stateObj = executeTool(auth, id, "session_info", QJsonObject(), auth.userId, auth.username);
        if (stateObj.contains("error")) {
            return stateObj;
        }
        QJsonObject result;
        QJsonArray contents;
        QJsonObject item;
        item["uri"] = uri;
        item["mimeType"] = "application/json";
        item["text"] = QString::fromUtf8(QJsonDocument(stateObj).toJson(QJsonDocument::Indented));
        contents.append(item);
        result["contents"] = contents;
        return makeResponse(id, result);
    }

    return makeError(id, ErrInvalidParams, QString("Resource not found: '%1'").arg(uri));
}

// Prompts
QJsonObject McpDispatcher::handlePromptsList(const McpAuthContext& /*auth*/, const QJsonValue& id, const QJsonObject& /*params*/)
{
    QJsonObject result;
    QJsonArray promptsArr;

    QJsonObject triagePrompt;
    triagePrompt["name"] = "triage_unread";
    triagePrompt["description"] = "Inspect unread buffer activity, retrieve recent backlog, and summarize highlights.";
    triagePrompt["arguments"] = QJsonArray();
    promptsArr.append(triagePrompt);

    QJsonObject announcePrompt;
    announcePrompt["name"] = "join_and_announce";
    announcePrompt["description"] = "Join an IRC channel and send an initial greeting or presence announcement.";
    QJsonArray announceArgs;
    QJsonObject chanArg;
    chanArg["name"] = "channel";
    chanArg["description"] = "IRC channel name (e.g. #quassel)";
    chanArg["required"] = true;
    announceArgs.append(chanArg);
    announcePrompt["arguments"] = announceArgs;
    promptsArr.append(announcePrompt);

    result["prompts"] = promptsArr;
    return makeResponse(id, result);
}

QJsonObject McpDispatcher::handlePromptsGet(const McpAuthContext& /*auth*/, const QJsonValue& id, const QJsonObject& params)
{
    const QString name = params.value("name").toString();
    QJsonObject result;
    QJsonArray messages;

    if (name == "triage_unread") {
        QJsonObject msg;
        msg["role"] = "user";
        QJsonObject content;
        content["type"] = "text";
        content["text"] = "Please call buffer_activity to find all buffers with unread messages or highlights. "
                          "For each active buffer, call backlog_fetch to inspect the newest messages and provide a concise summary.";
        msg["content"] = content;
        messages.append(msg);
        result["messages"] = messages;
        return makeResponse(id, result);
    }

    if (name == "join_and_announce") {
        const QJsonObject args = params.value("arguments").toObject();
        const QString channel = args.value("channel").toString("#quassel");
        QJsonObject msg;
        msg["role"] = "user";
        QJsonObject content;
        content["type"] = "text";
        content["text"] = QString("Please check network_list to find the connected network, call channel_join for '%1', "
                                  "and once joined, send a brief greeting via message_send.")
                              .arg(channel);
        msg["content"] = content;
        messages.append(msg);
        result["messages"] = messages;
        return makeResponse(id, result);
    }

    return makeError(id, ErrInvalidParams, QString("Prompt not found: '%1'").arg(name));
}

// Tool Execution Dispatch
QJsonObject McpDispatcher::handleToolsCall(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params)
{
    const QString toolName = params.value("name").toString().trimmed();
    if (toolName.isEmpty()) {
        return makeError(id, ErrInvalidParams, "Invalid params: 'name' is required for tools/call.");
    }

    const QJsonObject args = params.value("arguments").toObject();

    // Layer 4 Contextual Guidance: Validate against CRLF and NUL injection in all arguments
    if (hasCrlfOrNul(args)) {
        return makeError(id, ErrInvalidParams, "Invalid params: Arguments must not contain newline (\\r, \\n) or NUL (\\0) characters.");
    }

    // Determine effective user (handling target_user for Admin)
    UserId effectiveUserId = auth.userId;
    QString effectiveUsername = auth.username;

    if (args.contains("target_user")) {
        const QString targetUser = args.value("target_user").toString().trimmed();
        if (!targetUser.isEmpty() && targetUser != auth.username) {
            if (!auth.scopes.testFlag(McpTokenScope::Admin)) {
                return makeError(id, ErrAuthFailed, "Forbidden: Specifying 'target_user' requires Admin scope.");
            }
            if (!Core::instanceOrNull() || !Core::instanceOrNull()->storage()) {
                return makeError(id, ErrInternalError, "Internal error: Storage backend unavailable.");
            }
            UserId targetUid = Core::getUserId(targetUser);
            if (!targetUid.isValid()) {
                return makeError(id, ErrInvalidParams, QString("Invalid params: target_user '%1' does not exist.").arg(targetUser));
            }
            effectiveUserId = targetUid;
            effectiveUsername = targetUser;
        }
    }

    // Execute tool
    QJsonObject rawResult = executeTool(auth, id, toolName, args, effectiveUserId, effectiveUsername);
    if (rawResult.contains("error")) {
        return rawResult; // Already a JSON-RPC error response
    }

    // Wrap success in MCP tool result format
    return makeResponse(id, toolTextResult(rawResult));
}

// Confirmation Token Generation & Consumption
QJsonObject McpDispatcher::canonicalConfirmationArguments(const QJsonObject& arguments)
{
    QJsonObject canonical = arguments;
    canonical.remove(QStringLiteral("confirm"));
    canonical.remove(QStringLiteral("confirmation_token"));
    return canonical;
}

QString McpDispatcher::generateConfirmationToken(const McpAuthContext& auth, const QString& toolName, UserId userId, const QJsonObject& arguments)
{
    QMutexLocker locker(&_confirmMutex);
    const QString token = QStringLiteral("qmcp_confirm_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    ConfirmationToken info;
    info.token = token;
    info.toolName = toolName;
    info.userId = userId;
    info.issuingTokenId = auth.tokenId;
    info.arguments = canonicalConfirmationArguments(arguments);
    info.expiresAt = QDateTime::currentDateTimeUtc().addSecs(60);
    _confirmTokens.insert(token, info);

    // Clean up expired tokens
    const QDateTime now = QDateTime::currentDateTimeUtc();
    auto it = _confirmTokens.begin();
    while (it != _confirmTokens.end()) {
        if (it.value().expiresAt < now) {
            it = _confirmTokens.erase(it);
        }
        else {
            ++it;
        }
    }

    return token;
}

bool McpDispatcher::validateAndConsumeConfirmationToken(const McpAuthContext& auth, const QString& token, const QString& toolName, UserId userId, const QJsonObject& arguments)
{
    QMutexLocker locker(&_confirmMutex);
    if (!_confirmTokens.contains(token)) {
        return false;
    }

    // Consume unconditionally: a mismatched attempt burns the token.
    const ConfirmationToken info = _confirmTokens.take(token);
    if (QDateTime::currentDateTimeUtc() > info.expiresAt) {
        return false;
    }
    if (info.toolName != toolName || info.userId != userId) {
        return false;
    }
    if (info.issuingTokenId != auth.tokenId) {
        return false;
    }
    if (info.arguments != canonicalConfirmationArguments(arguments)) {
        return false;
    }
    return true;
}

// Outbound Message Rate Limiting for Agents
bool McpDispatcher::checkAgentRateLimit(UserId userId, int maxPerMinute)
{
    if (maxPerMinute <= 0) {
        return true;
    }
    QMutexLocker locker(&_rateLimitMutex);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<qint64>& timestamps = _agentMessageTimestamps[userId];

    while (!timestamps.isEmpty() && (now - timestamps.first()) > 60000) {
        timestamps.removeFirst();
    }

    if (timestamps.size() >= maxPerMinute) {
        return false;
    }

    timestamps.append(now);
    return true;
}

// Tool Implementation Engine
/* CPD-OFF -- repetitive JSON schemas, argument checking, and dispatch blocks across 25 MCP tools */
/* #lizard forgives -- central JSON-RPC 2.0 tool dispatcher covering 25 MCP tools */
QJsonObject McpDispatcher::executeTool(const McpAuthContext& auth,
                                       const QJsonValue& id,
                                       const QString& toolName,
                                       const QJsonObject& args,
                                       UserId effectiveUserId,
                                       const QString& effectiveUsername)
{
    const bool isAdminToken = auth.scopes.testFlag(McpTokenScope::Admin);
    const bool isWriteToken = auth.scopes.testFlag(McpTokenScope::Write) || isAdminToken;
    const bool isReadToken = auth.scopes.testFlag(McpTokenScope::Read) || isAdminToken;

    const bool isAgent = (Core::accountType(effectiveUserId) == AccountType::Agent);
    const AgentPolicy policy = Core::agentPolicy(effectiveUserId);

    // Read-only Agents can call only the known read tools, including their
    // compatibility aliases. New tools need an explicit read classification.
    static const QSet<QString> readTools{
        "session_list", "session_info", "session_get_state", "network_list", "network_info",
        "channel_list", "channel_info", "channel_users", "backlog_fetch", "backlog_get",
        "buffer_list", "buffer_activity", "buffer_activity_get", "user_list",
        "agent_policy_get", "get_playbook", "identity_list",
    };
    if (!readTools.contains(toolName)
        && ((isAgent && policy.readOnly)
            || (auth.userId != effectiveUserId && Core::accountType(auth.userId) == AccountType::Agent
                && Core::agentPolicy(auth.userId).readOnly))) {
        return makeError(id, ErrPolicyDenied, "Policy Denied: Account is configured in read-only mode.");
    }

    // ==========================================
    // 1. session_list (Admin)
    // ==========================================
    if (toolName == "session_list") {
        if (!isAdminToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'session_list' requires Admin scope.");
        }
        if (!Core::instanceOrNull() || !Core::instanceOrNull()->storage()) {
            return makeError(id, ErrInternalError, "Storage backend unavailable.");
        }

        const QMap<UserId, QString> allUsers = Core::instanceOrNull()->storage()->getAllAuthUserNames();
        const QList<UserId> activeUsers = Core::instanceOrNull()->activeSessionUsers();
        const QSet<UserId> activeSet(activeUsers.begin(), activeUsers.end());

        QJsonArray usersArr;
        for (auto it = allUsers.constBegin(); it != allUsers.constEnd(); ++it) {
            const UserId uid = it.key();
            const QString& uname = it.value();
            const bool isActive = activeSet.contains(uid);

            int peerCount = 0;
            if (isActive) {
                SessionThread* st = activeSession(uid);
                if (st) {
                    st->invokeOnSession([&peerCount](CoreSession* sess) {
                        if (sess && sess->signalProxy()) {
                            peerCount = sess->signalProxy()->peerCount();
                        }
                    });
                }
            }

            QJsonObject uObj;
            uObj["userId"] = uid.toInt();
            uObj["username"] = uname;
            uObj["accountType"] = (Core::accountType(uid) == AccountType::Agent ? "agent" : "human");
            uObj["isAdmin"] = Core::isUserAdmin(uid);
            uObj["sessionActive"] = isActive;
            uObj["connectedNetworks"] = static_cast<int>(Core::connectedNetworks(uid).size());
            uObj["peerCount"] = peerCount;
            usersArr.append(uObj);
        }

        QJsonObject res;
        res["users"] = usersArr;
        return res;
    }

    // ==========================================
    // 2. session_info / session_get_state (Read)
    // ==========================================
    if (toolName == "session_info" || toolName == "session_get_state") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'session_info' requires Read or Admin scope.");
        }

        const bool isActive = (activeSession(effectiveUserId) != nullptr);
        QJsonObject res;
        res["userId"] = effectiveUserId.toInt();
        res["username"] = effectiveUsername;
        res["accountType"] = (isAgent ? "agent" : "human");
        res["isAdmin"] = Core::isUserAdmin(effectiveUserId);
        res["sessionActive"] = isActive;

        QJsonArray netsArr;
        const auto nets = Core::networks(effectiveUserId);
        for (const auto& net : nets) {
            QJsonObject nObj;
            nObj["networkId"] = net.networkId.toInt();
            nObj["networkName"] = net.networkName;
            nObj["identityId"] = net.identity.toInt();
            netsArr.append(nObj);
        }
        res["networks"] = netsArr;

        QJsonArray bufsArr;
        const auto bufs = Core::requestBuffers(effectiveUserId);
        for (const auto& buf : bufs) {
            QJsonObject bObj;
            bObj["bufferId"] = buf.bufferId().toInt();
            bObj["networkId"] = buf.networkId().toInt();
            bObj["name"] = buf.bufferName();
            bObj["type"] = (buf.type() == BufferInfo::ChannelBuffer ? "channel" : (buf.type() == BufferInfo::QueryBuffer ? "query" : "status"));
            bufsArr.append(bObj);
        }
        res["buffers"] = bufsArr;

        QJsonArray peersArr;
        if (isActive) {
            SessionThread* st = activeSession(effectiveUserId);
            if (st) {
                st->invokeOnSession([&peersArr](CoreSession* sess) {
                    if (sess && sess->signalProxy()) {
                        const auto pList = sess->signalProxy()->peerData();
                        for (const auto& p : pList) {
                            const auto m = p.toMap();
                            QJsonObject pObj;
                            pObj["id"] = m["id"].toInt();
                            pObj["clientVersion"] = m["clientVersion"].toString();
                            pObj["clientVersionDate"] = m["clientVersionDate"].toString();
                            pObj["remoteAddress"] = m["remoteAddress"].toString();
                            peersArr.append(pObj);
                        }
                    }
                });
            }
        }
        res["peers"] = peersArr;
        return res;
    }

    // ==========================================
    // 3. session_kick_peer (Write)
    // ==========================================
    if (toolName == "session_kick_peer") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'session_kick_peer' requires Write or Admin scope.");
        }
        if (!args.contains("peer_id")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'peer_id' is required.");
        }
        const int peerId = args.value("peer_id").toInt();
        if (auth.relayPeerId >= 0 && auth.userId == effectiveUserId && auth.relayPeerId == peerId) {
            return makeError(id, ErrInvalidRequest, "Use direct MCP or Quassel to disconnect the peer serving this relay.");
        }

        SessionThread* st = activeSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInvalidRequest, "Session is not active.");
        }

        bool kicked = false;
        st->invokeOnSession([peerId, &kicked](CoreSession* sess) {
            if (sess) {
                sess->kickClient(peerId);
                kicked = true;
            }
        });

        QJsonObject res;
        res["status"] = kicked ? "kicked" : "failed";
        res["peerId"] = peerId;
        return res;
    }

    // ==========================================
    // 4. session_stop (Write, Destructive Confirmation)
    // ==========================================
    if (toolName == "session_stop") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'session_stop' requires Write or Admin scope.");
        }

        if (auth.relayPeerId >= 0 && auth.userId == effectiveUserId) {
            return makeError(id, ErrInvalidRequest, "Use direct MCP or Quassel to stop the session serving this relay.");
        }
        const bool confirm = args.value("confirm").toBool(false);
        const QString confirmToken = args.value("confirmation_token").toString().trimmed();

        if (!confirm || confirmToken.isEmpty()) {
            const QString token = generateConfirmationToken(auth, "session_stop", effectiveUserId, args);
            QJsonObject data;
            data["confirmation_token"] = token;
            data["expires_in_seconds"] = 60;
            data["action"] = "session_stop";
            return makeError(id, ErrConfirmationRequired,
                QString("Confirmation Required: 'session_stop' will terminate the active session thread for user '%1'. "
                        "Call this tool again with confirm: true and confirmation_token: '%2'. Token expires in 60 seconds.")
                    .arg(effectiveUsername, token),
                data);
        }

        if (!validateAndConsumeConfirmationToken(auth, confirmToken, "session_stop", effectiveUserId, args)) {
            return makeError(id, ErrConfirmationRequired, "Confirmation token is invalid, has expired, or does not match the original request (same API token and identical arguments required).");
        }

        const bool stopped = stopSession(effectiveUserId);
        QJsonObject res;
        res["status"] = stopped ? "stopped" : "not_running";
        res["userId"] = effectiveUserId.toInt();
        res["username"] = effectiveUsername;
        return res;
    }

    // ==========================================
    // 5. session_start (Write)
    // ==========================================
    if (toolName == "session_start") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'session_start' requires Write or Admin scope.");
        }
        SessionThread* st = ensureSession(effectiveUserId, true);
        if (!st) {
            return makeError(id, ErrInternalError, "Failed to start or restore session thread.");
        }
        QJsonObject res;
        res["status"] = "started";
        res["userId"] = effectiveUserId.toInt();
        res["username"] = effectiveUsername;
        return res;
    }

    // ==========================================
    // 6. network_list (Read)
    // ==========================================
    if (toolName == "network_list") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'network_list' requires Read or Admin scope.");
        }

        const auto nets = Core::networks(effectiveUserId);
        const auto connIds = Core::connectedNetworks(effectiveUserId);
        const QSet<NetworkId> connSet(connIds.begin(), connIds.end());

        QJsonArray arr;
        for (const auto& n : nets) {
            QJsonObject obj;
            obj["networkId"] = n.networkId.toInt();
            obj["networkName"] = n.networkName;
            obj["identityId"] = n.identity.toInt();
            obj["isConnected"] = connSet.contains(n.networkId);
            if (!n.serverList.isEmpty()) {
                obj["server"] = n.serverList.first().host;
                obj["port"] = static_cast<int>(n.serverList.first().port);
                obj["ssl"] = n.serverList.first().useSsl;
            }

            SessionThread* st = activeSession(effectiveUserId);
            if (st) {
                st->invokeOnSession([&obj, n](CoreSession* sess) {
                    CoreNetwork* cn = sess ? sess->network(n.networkId) : nullptr;
                    if (cn) {
                        obj["myNick"] = cn->myNick();
                        obj["connectionState"] = static_cast<int>(cn->connectionState());
                    }
                });
            }
            arr.append(obj);
        }

        QJsonObject res;
        res["networks"] = arr;
        return res;
    }

    // ==========================================
    // 7. network_info (Read)
    // ==========================================
    if (toolName == "network_info") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'network_info' requires Read or Admin scope.");
        }
        if (!args.contains("network_id")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id' is required.");
        }
        const NetworkId netId(args.value("network_id").toInt());

        const auto nets = Core::networks(effectiveUserId);
        NetworkInfo netInfo;
        bool found = false;
        for (const auto& n : nets) {
            if (n.networkId == netId) {
                netInfo = n;
                found = true;
                break;
            }
        }
        if (!found) {
            return makeError(id, ErrInvalidParams, QString("Network ID %1 not found.").arg(netId.toInt()));
        }

        QJsonObject res;
        res["networkId"] = netInfo.networkId.toInt();
        res["networkName"] = netInfo.networkName;
        res["identityId"] = netInfo.identity.toInt();
        if (!netInfo.serverList.isEmpty()) {
            res["server"] = netInfo.serverList.first().host;
            res["port"] = static_cast<int>(netInfo.serverList.first().port);
            res["ssl"] = netInfo.serverList.first().useSsl;
        }

        SessionThread* st = activeSession(effectiveUserId);
        if (st) {
            st->invokeOnSession([&res, netId](CoreSession* sess) {
                CoreNetwork* cn = sess ? sess->network(netId) : nullptr;
                if (cn) {
                    res["isConnected"] = cn->isConnected();
                    res["myNick"] = cn->myNick();
                    res["latency"] = cn->latency();
                    QJsonArray chans;
                    for (const auto& ch : cn->ircChannels()) {
                        if (ch) {
                            chans.append(ch->name());
                        }
                    }
                    res["channels"] = chans;
                }
            });
        }
        return res;
    }

    // ==========================================
    // 8. network_connect (Write)
    // ==========================================
    if (toolName == "network_connect") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'network_connect' requires Write or Admin scope.");
        }
        if (!args.contains("network_id")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id' is required.");
        }
        const NetworkId netId(args.value("network_id").toInt());

        SessionThread* st = ensureSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInternalError, "Could not start session.");
        }

        bool ok = false;
        st->invokeOnSession([netId, &ok](CoreSession* sess) {
            CoreNetwork* cn = sess ? sess->network(netId) : nullptr;
            if (cn) {
                cn->requestConnect();
                ok = true;
            }
        });

        if (!ok) {
            return makeError(id, ErrInvalidParams, QString("Network ID %1 not found in session.").arg(netId.toInt()));
        }

        QJsonObject res;
        res["status"] = "connecting";
        res["networkId"] = netId.toInt();
        return res;
    }

    // ==========================================
    // 9. network_disconnect (Write)
    // ==========================================
    if (toolName == "network_disconnect") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'network_disconnect' requires Write or Admin scope.");
        }
        if (!args.contains("network_id")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id' is required.");
        }
        const NetworkId netId(args.value("network_id").toInt());

        SessionThread* st = activeSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInvalidRequest, "Session is not active.");
        }

        std::optional<bool> disconnected;
        st->invokeOnSession([netId, &disconnected](CoreSession* sess) {
            CoreNetwork* cn = sess ? sess->network(netId) : nullptr;
            if (cn)
                disconnected = cn->tryRequestDisconnect();
        });

        if (!disconnected) {
            return makeError(id, ErrInvalidParams, QString("Network ID %1 not found in session.").arg(netId.toInt()));
        }
        if (!*disconnected)
            return makeError(id, ErrPolicyDenied, "The session denied the disconnect request.");

        QJsonObject res;
        res["status"] = "disconnecting";
        res["networkId"] = netId.toInt();
        return res;
    }

    // ==========================================
    // 10. network_create (Write)
    // ==========================================
    if (toolName == "network_create") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'network_create' requires Write or Admin scope.");
        }
        if (isAgent && !policy.allowNetworkModification) {
            return makeError(id, ErrPolicyDenied, "Policy Denied: Network modification is disabled for this agent account.");
        }

        const QString netName = args.value("network_name").toString().trimmed();
        if (netName.isEmpty()) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_name' cannot be empty.");
        }

        const QString server = args.value("server").toString("irc.libera.chat").trimmed();
        const int port = args.value("port").toInt(6697);
        const bool useSsl = args.contains("use_ssl") ? args.value("use_ssl").toBool(true) : true;

        NetworkInfo info;
        info.networkName = netName;
        Network::Server srv(server, port, "", useSsl, true);
        info.serverList.append(srv);

        const auto identities = Core::identities(effectiveUserId);
        if (!identities.empty()) {
            info.identity = identities.front().id();
        }

        const bool ok = Core::createNetwork(effectiveUserId, info);
        if (!ok || !info.networkId.isValid()) {
            return makeError(id, ErrInternalError, "Failed to create network in storage backend.");
        }

        SessionThread* st = activeSession(effectiveUserId);
        if (st) {
            st->invokeOnSession([info](CoreSession* sess) {
                if (sess) {
                    sess->createNetwork(info);
                }
            });
        }

        QJsonObject res;
        res["status"] = "created";
        res["networkId"] = info.networkId.toInt();
        res["networkName"] = netName;
        return res;
    }

    // ==========================================
    // 11. network_delete (Write, Destructive Confirmation)
    // ==========================================
    if (toolName == "network_delete") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'network_delete' requires Write or Admin scope.");
        }
        if (isAgent && !policy.allowNetworkModification) {
            return makeError(id, ErrPolicyDenied, "Policy Denied: Network modification is disabled for this agent account.");
        }
        if (!args.contains("network_id")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id' is required.");
        }

        const NetworkId netId(args.value("network_id").toInt());
        const bool confirm = args.value("confirm").toBool(false);
        const QString confirmToken = args.value("confirmation_token").toString().trimmed();

        if (!confirm || confirmToken.isEmpty()) {
            const QString token = generateConfirmationToken(auth, "network_delete", effectiveUserId, args);
            QJsonObject data;
            data["confirmation_token"] = token;
            data["expires_in_seconds"] = 60;
            data["action"] = "network_delete";
            return makeError(id, ErrConfirmationRequired,
                QString("Confirmation Required: 'network_delete' will permanently remove network %1 and its stored channels. "
                        "Call this tool again with confirm: true and confirmation_token: '%2'. Token expires in 60 seconds.")
                    .arg(netId.toInt())
                    .arg(token),
                data);
        }

        if (!validateAndConsumeConfirmationToken(auth, confirmToken, "network_delete", effectiveUserId, args)) {
            return makeError(id, ErrConfirmationRequired, "Confirmation token is invalid, has expired, or does not match the original request (same API token and identical arguments required).");
        }

        using Removal = CoreSession::NetworkRemoval;
        Removal removal = Removal::NotLoaded;
        if (SessionThread* st = activeSession(effectiveUserId)) {
            if (!st->invokeOnSession([netId, &removal](CoreSession* sess) {
                    removal = sess->requestNetworkRemoval(netId);
                })) {
                return makeError(id, ErrInternalError, "The session did not execute the network removal request.");
            }
        }

        if (removal == Removal::NotLoaded) {
            removal = Core::removeNetwork(effectiveUserId, netId) ? Removal::Removed : Removal::Failed;
        }
        QJsonObject res;
        res["status"] = removal == Removal::Pending ? "pending" : (removal == Removal::Removed ? "deleted" : "failed");
        res["networkId"] = netId.toInt();
        return res;
    }

    // ==========================================
    // 12. channel_list (Read)
    // ==========================================
    if (toolName == "channel_list") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'channel_list' requires Read or Admin scope.");
        }

        const int filterNetId = args.value("network_id").toInt(0);
        const auto bufs = Core::requestBuffers(effectiveUserId);

        QJsonArray arr;
        for (const auto& b : bufs) {
            if (filterNetId > 0 && b.networkId().toInt() != filterNetId) {
                continue;
            }
            QJsonObject obj;
            obj["bufferId"] = b.bufferId().toInt();
            obj["networkId"] = b.networkId().toInt();
            obj["name"] = b.bufferName();
            obj["type"] = (b.type() == BufferInfo::ChannelBuffer ? "channel" : (b.type() == BufferInfo::QueryBuffer ? "query" : "status"));

            if (b.type() == BufferInfo::ChannelBuffer) {
                SessionThread* st = activeSession(effectiveUserId);
                if (st) {
                    st->invokeOnSession([&obj, b](CoreSession* sess) {
                        CoreNetwork* cn = sess ? sess->network(b.networkId()) : nullptr;
                        if (cn) {
                            IrcChannel* chan = cn->ircChannel(b.bufferName());
                            if (chan) {
                                obj["joined"] = true;
                                obj["topic"] = chan->topic();
                            }
                            else {
                                obj["joined"] = false;
                            }
                        }
                    });
                }
            }
            arr.append(obj);
        }

        QJsonObject res;
        res["channels"] = arr;
        return res;
    }

    // ==========================================
    // 13. channel_info / channel_users (Read)
    // ==========================================
    if (toolName == "channel_info" || toolName == "channel_users") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'channel_info' requires Read or Admin scope.");
        }
        if (!args.contains("network_id") || !args.contains("channel")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id' and 'channel' are required.");
        }

        const NetworkId netId(args.value("network_id").toInt());
        const QString chanName = args.value("channel").toString().trimmed();
        if (chanName.isEmpty()) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'channel' cannot be empty.");
        }

        SessionThread* st = ensureSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInternalError, "Could not start session.");
        }

        QJsonObject res;
        bool found = false;
        st->invokeOnSession([netId, chanName, &res, &found](CoreSession* sess) {
            CoreNetwork* cn = sess ? sess->network(netId) : nullptr;
            if (cn) {
                IrcChannel* chan = cn->ircChannel(chanName);
                if (chan) {
                    found = true;
                    res["networkId"] = netId.toInt();
                    res["channel"] = chan->name();
                    res["topic"] = chan->topic();
                    res["modes"] = chan->channelModeString();

                    QJsonArray usersArr;
                    for (const auto& u : chan->ircUsers()) {
                        if (!u) continue;
                        QJsonObject uObj;
                        uObj["nick"] = u->nick();
                        uObj["modes"] = chan->userModes(u);
                        uObj["away"] = u->isAway();
                        uObj["realName"] = u->realName();
                        usersArr.append(uObj);
                    }
                    res["users"] = usersArr;
                }
            }
        });

        if (!found) {
            return makeError(id, ErrInvalidParams, QString("Channel '%1' is not joined on network %2.").arg(chanName).arg(netId.toInt()));
        }

        return res;
    }

    // ==========================================
    // 14. channel_join (Write)
    // ==========================================
    if (toolName == "channel_join") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'channel_join' requires Write or Admin scope.");
        }
        if (!args.contains("network_id") || !args.contains("channel")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id' and 'channel' are required.");
        }

        const NetworkId netId(args.value("network_id").toInt());
        const QString chanName = args.value("channel").toString().trimmed();
        const QString key = args.value("key").toString().trimmed();

        if (chanName.isEmpty()) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'channel' cannot be empty.");
        }

        if (isAgent) {
            QString netName;
            const auto nets = Core::networks(effectiveUserId);
            for (const auto& n : nets) {
                if (n.networkId == netId) {
                    netName = n.networkName;
                    break;
                }
            }
            if (policy.restrictToAllowedChannels && !policy.isChannelAllowed(netName, chanName)) {
                return makeError(id, ErrPolicyDenied, QString("Policy Denied: Channel '%1' is not in the allowed channel list.").arg(chanName));
            }
        }

        SessionThread* st = ensureSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInternalError, "Could not start session.");
        }

        std::optional<bool> dispatched;
        st->invokeOnSession([netId, chanName, key, &dispatched](CoreSession* sess) {
            CoreNetwork* cn = sess ? sess->network(netId) : nullptr;
            if (cn) {
                BufferInfo statusBuf = Core::bufferInfo(sess->user(), netId, BufferInfo::StatusBuffer);
                const QString joinCmd = key.isEmpty() ? QStringLiteral("/join %1").arg(chanName) : QStringLiteral("/join %1 %2").arg(chanName, key);
                dispatched = cn->userInput(statusBuf, joinCmd);
            }
        });

        if (!dispatched) {
            return makeError(id, ErrInvalidParams, QString("Network ID %1 is not active.").arg(netId.toInt()));
        }
        if (!*dispatched) {
            return makeError(id, ErrPolicyDenied, "Policy Denied: The IRC command was refused by the live Agent policy.");
        }

        QJsonObject res;
        res["status"] = "join_initiated";
        res["networkId"] = netId.toInt();
        res["channel"] = chanName;
        return res;
    }

    // ==========================================
    // 15. channel_part (Write)
    // ==========================================
    if (toolName == "channel_part") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'channel_part' requires Write or Admin scope.");
        }
        if (!args.contains("network_id") || !args.contains("channel")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id' and 'channel' are required.");
        }

        const NetworkId netId(args.value("network_id").toInt());
        const QString chanName = args.value("channel").toString().trimmed();
        const QString reason = args.value("reason").toString().trimmed();

        if (chanName.isEmpty()) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'channel' cannot be empty.");
        }

        SessionThread* st = activeSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInvalidRequest, "Session is not active.");
        }

        std::optional<bool> dispatched;
        st->invokeOnSession([netId, chanName, reason, &dispatched](CoreSession* sess) {
            CoreNetwork* cn = sess ? sess->network(netId) : nullptr;
            if (cn) {
                BufferInfo chanBuf = Core::bufferInfo(sess->user(), netId, BufferInfo::ChannelBuffer, chanName, false);
                const QString partCmd = reason.isEmpty() ? QStringLiteral("/part %1").arg(chanName) : QStringLiteral("/part %1 %2").arg(chanName, reason);
                dispatched = cn->userInput(chanBuf, partCmd);
            }
        });

        if (!dispatched) {
            return makeError(id, ErrInvalidParams, QString("Network ID %1 is not active.").arg(netId.toInt()));
        }
        if (!*dispatched) {
            return makeError(id, ErrPolicyDenied, "Policy Denied: The IRC command was refused by the live Agent policy.");
        }

        QJsonObject res;
        res["status"] = "part_initiated";
        res["networkId"] = netId.toInt();
        res["channel"] = chanName;
        return res;
    }

    // ==========================================
    // 16. channel_set_topic (Write)
    // ==========================================
    if (toolName == "channel_set_topic") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'channel_set_topic' requires Write or Admin scope.");
        }
        if (!args.contains("network_id") || !args.contains("channel") || !args.contains("topic")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id', 'channel', and 'topic' are required.");
        }

        const NetworkId netId(args.value("network_id").toInt());
        const QString chanName = args.value("channel").toString().trimmed();
        const QString topic = args.value("topic").toString();

        if (chanName.isEmpty()) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'channel' cannot be empty.");
        }

        if (isAgent) {
            if (!policy.allowChannelAdmin) {
                return makeError(id, ErrPolicyDenied, "Policy Denied: Channel administration is not permitted by agent policy.");
            }
        }

        SessionThread* st = activeSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInvalidRequest, "Session is not active.");
        }

        std::optional<bool> dispatched;
        st->invokeOnSession([netId, chanName, topic, &dispatched](CoreSession* sess) {
            CoreNetwork* cn = sess ? sess->network(netId) : nullptr;
            if (cn) {
                BufferInfo chanBuf = Core::bufferInfo(sess->user(), netId, BufferInfo::ChannelBuffer, chanName, false);
                dispatched = cn->userInput(chanBuf, QStringLiteral("/topic %1 %2").arg(chanName, topic));
            }
        });

        if (!dispatched) {
            return makeError(id, ErrInvalidParams, QString("Network ID %1 is not active.").arg(netId.toInt()));
        }
        if (!*dispatched) {
            return makeError(id, ErrPolicyDenied, "Policy Denied: The IRC command was refused by the live Agent policy.");
        }

        QJsonObject res;
        res["status"] = "topic_set";
        res["networkId"] = netId.toInt();
        res["channel"] = chanName;
        res["topic"] = topic;
        return res;
    }

    // ==========================================
    // 17. message_send (Write, plain chat text only)
    // ==========================================
    if (toolName == "message_send") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'message_send' requires Write or Admin scope.");
        }
        if (!args.contains("buffer_id") || !args.contains("text")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'buffer_id' and 'text' are required.");
        }

        const BufferId bufId(args.value("buffer_id").toInt());
        const QString text = args.value("text").toString();
        if (text.isEmpty()) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'text' cannot be empty.");
        }

        const BufferInfo bufInfo = Core::getBufferInfo(effectiveUserId, bufId);
        if (!bufInfo.isValid() || bufInfo.bufferId() != bufId) {
            return makeError(id, ErrInvalidParams, QString("Buffer ID %1 does not belong to user.").arg(bufId.toInt()));
        }

        if (isAgent) {
            if (bufInfo.type() == BufferInfo::QueryBuffer && !policy.allowPrivateMessages) {
                return makeError(id, ErrPolicyDenied, "Policy Denied: Private messages are not permitted by agent policy.");
            }
            if (bufInfo.type() == BufferInfo::ChannelBuffer && policy.restrictToAllowedChannels) {
                QString netName;
                const auto nets = Core::networks(effectiveUserId);
                for (const auto& n : nets) {
                    if (n.networkId == bufInfo.networkId()) {
                        netName = n.networkName;
                        break;
                    }
                }
                if (!policy.isChannelAllowed(netName, bufInfo.bufferName())) {
                    return makeError(id, ErrPolicyDenied, QString("Policy Denied: Access to channel '%1' is not permitted by agent policy.").arg(bufInfo.bufferName()));
                }
            }
            if (!checkAgentRateLimit(effectiveUserId, policy.maxMessagesPerMinute)) {
                return makeError(id, ErrPolicyDenied, QString("Policy Denied: Outbound message rate limit (%1 msgs/min) exceeded.").arg(policy.maxMessagesPerMinute));
            }
        }

        SessionThread* st = ensureSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInternalError, "Could not start session.");
        }

        std::optional<bool> dispatched;
        st->invokeOnSession([bufInfo, text, &dispatched](CoreSession* sess) {
            if (auto* network = sess ? sess->network(bufInfo.networkId()) : nullptr) {
                dispatched = network->userInput(bufInfo, QStringLiteral("/say ") + text);
            }
        });
        if (!dispatched) {
            return makeError(id, ErrInternalError, "Failed to dispatch message to session.");
        }
        if (!*dispatched) {
            return makeError(id, ErrPolicyDenied, "Policy Denied: The IRC command was refused by the live Agent policy.");
        }

        QJsonObject res;
        res["status"] = "sent";
        res["bufferId"] = bufId.toInt();
        return res;
    }

    // ==========================================
    // 18. message_query (Write)
    // ==========================================
    if (toolName == "message_query") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'message_query' requires Write or Admin scope.");
        }
        if (!args.contains("network_id") || !args.contains("nick") || !args.contains("text")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'network_id', 'nick', and 'text' are required.");
        }

        const NetworkId netId(args.value("network_id").toInt());
        const QString nick = args.value("nick").toString().trimmed();
        const QString text = args.value("text").toString();

        if (nick.isEmpty() || text.isEmpty()) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'nick' and 'text' cannot be empty.");
        }

        if (isAgent) {
            if (!policy.allowPrivateMessages) {
                return makeError(id, ErrPolicyDenied, "Policy Denied: Private messages are not permitted by agent policy.");
            }
            if (!checkAgentRateLimit(effectiveUserId, policy.maxMessagesPerMinute)) {
                return makeError(id, ErrPolicyDenied, QString("Policy Denied: Outbound message rate limit (%1 msgs/min) exceeded.").arg(policy.maxMessagesPerMinute));
            }
        }

        const BufferInfo bufInfo = Core::bufferInfo(effectiveUserId, netId, BufferInfo::QueryBuffer, nick, true);
        if (!bufInfo.isValid()) {
            return makeError(id, ErrInternalError, "Failed to create or lookup query buffer.");
        }

        SessionThread* st = ensureSession(effectiveUserId);
        if (!st) {
            return makeError(id, ErrInternalError, "Could not start session.");
        }

        std::optional<bool> dispatched;
        st->invokeOnSession([bufInfo, text, &dispatched](CoreSession* sess) {
            if (auto* network = sess ? sess->network(bufInfo.networkId()) : nullptr) {
                // Treat the text literally, including a leading slash.
                dispatched = network->userInput(bufInfo, QStringLiteral("/say ") + text);
            }
        });
        if (!dispatched) {
            return makeError(id, ErrInternalError, "Failed to dispatch query message to session.");
        }
        if (!*dispatched) {
            return makeError(id, ErrPolicyDenied, "Policy Denied: The IRC command was refused by the live Agent policy.");
        }

        QJsonObject res;
        res["status"] = "sent";
        res["networkId"] = netId.toInt();
        res["nick"] = nick;
        return res;
    }

    // ==========================================
    // 19. backlog_fetch / backlog_get (Read)
    // ==========================================
    if (toolName == "backlog_fetch" || toolName == "backlog_get") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'backlog_fetch' requires Read or Admin scope.");
        }
        if (!args.contains("buffer_id")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'buffer_id' is required.");
        }

        const BufferId bufId(args.value("buffer_id").toInt());
        const int limit = qBound(1, args.value("limit").toInt(50), 500);
        const MsgId first = MsgId(args.value("first_msg_id").toInt(-1));
        const MsgId last = MsgId(args.value("last_msg_id").toInt(-1));

        const BufferInfo bufInfo = Core::getBufferInfo(effectiveUserId, bufId);
        if (!bufInfo.isValid() || bufInfo.bufferId() != bufId) {
            return makeError(id, ErrInvalidParams, QString("Buffer ID %1 does not belong to user.").arg(bufId.toInt()));
        }

        const auto msgs = Core::requestMsgs(effectiveUserId, bufId, first, last, limit);
        QJsonArray msgsArr;
        for (const auto& m : msgs) {
            QJsonObject mObj;
            mObj["msgId"] = m.msgId().toQint64();
            mObj["timestamp"] = m.timestamp().toUTC().toString(Qt::ISODate);
            mObj["type"] = static_cast<int>(m.type());
            mObj["flags"] = static_cast<int>(m.flags());
            mObj["sender"] = m.sender();
            mObj["senderPrefixes"] = m.senderPrefixes();
            mObj["content"] = m.contents();
            msgsArr.append(mObj);
        }

        QJsonObject res;
        res["bufferId"] = bufId.toInt();
        res["messages"] = msgsArr;
        return res;
    }

    // ==========================================
    // 20. buffer_list (Read)
    // ==========================================
    if (toolName == "buffer_list") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'buffer_list' requires Read or Admin scope.");
        }

        const int filterNetId = args.value("network_id").toInt(0);
        const auto bufs = Core::requestBuffers(effectiveUserId);

        QJsonArray arr;
        for (const auto& b : bufs) {
            if (filterNetId > 0 && b.networkId().toInt() != filterNetId) {
                continue;
            }
            QJsonObject obj;
            obj["bufferId"] = b.bufferId().toInt();
            obj["networkId"] = b.networkId().toInt();
            obj["name"] = b.bufferName();
            obj["type"] = (b.type() == BufferInfo::ChannelBuffer ? "channel" : (b.type() == BufferInfo::QueryBuffer ? "query" : "status"));
            arr.append(obj);
        }

        QJsonObject res;
        res["buffers"] = arr;
        return res;
    }

    // ==========================================
    // 21. buffer_activity / buffer_activity_get (Read)
    // ==========================================
    if (toolName == "buffer_activity" || toolName == "buffer_activity_get") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'buffer_activity' requires Read or Admin scope.");
        }

        const auto bufs = Core::requestBuffers(effectiveUserId);
        const auto activities = Core::bufferActivities(effectiveUserId);
        const auto highlights = Core::highlightCounts(effectiveUserId);
        const auto lastMsgs = Core::bufferLastMsgIds(effectiveUserId);
        const auto lastSeens = Core::bufferLastSeenMsgIds(effectiveUserId);

        QJsonArray arr;
        for (const auto& b : bufs) {
            const BufferId bid = b.bufferId();
            QJsonObject obj;
            obj["bufferId"] = bid.toInt();
            obj["networkId"] = b.networkId().toInt();
            obj["name"] = b.bufferName();
            obj["lastMsgId"] = lastMsgs.value(bid).toQint64();
            obj["lastSeenMsgId"] = lastSeens.value(bid).toQint64();
            obj["activity"] = static_cast<int>(activities.value(bid));
            obj["highlightCount"] = highlights.value(bid);
            arr.append(obj);
        }

        QJsonObject res;
        res["buffers"] = arr;
        return res;
    }

    // ==========================================
    // 22. buffer_hide (Write)
    // ==========================================
    if (toolName == "buffer_hide") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'buffer_hide' requires Write or Admin scope.");
        }
        if (!args.contains("buffer_id")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'buffer_id' is required.");
        }

        const BufferId bufId(args.value("buffer_id").toInt());
        const bool hide = args.value("hide").toBool(true);
        const bool permanent = args.value("permanent").toBool(false);

        const BufferInfo bufInfo = Core::getBufferInfo(effectiveUserId, bufId);
        if (!bufInfo.isValid() || bufInfo.bufferId() != bufId) {
            return makeError(id, ErrInvalidParams, QString("Buffer ID %1 does not belong to user.").arg(bufId.toInt()));
        }

        SessionThread* st = activeSession(effectiveUserId);
        if (!st || !st->invokeOnSession([bufId, hide, permanent](CoreSession* sess) {
                auto bvm = sess->bufferViewManager();
                if (bvm) {
                    for (auto* cfg : bvm->bufferViewConfigs()) {
                        if (!cfg) continue;
                        if (hide) {
                            if (permanent) cfg->requestRemoveBufferPermanently(bufId);
                            else cfg->requestRemoveBuffer(bufId);
                        }
                        else {
                            cfg->requestAddBuffer(bufId, 0);
                        }
                    }
                }
            })) {
            return makeError(id, ErrInternalError, "The session did not execute the buffer visibility request.");
        }

        QJsonObject res;
        res["bufferId"] = bufId.toInt();
        res["hidden"] = hide;
        res["permanent"] = permanent;
        return res;
    }

    // ==========================================
    // 23. user_list (Admin)
    // ==========================================
    if (toolName == "user_list") {
        if (!isAdminToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'user_list' requires Admin scope.");
        }
        if (!Core::instanceOrNull() || !Core::instanceOrNull()->storage()) {
            return makeError(id, ErrInternalError, "Storage backend unavailable.");
        }

        const QMap<UserId, QString> allUsers = Core::instanceOrNull()->storage()->getAllAuthUserNames();
        const QList<UserId> activeUsers = Core::instanceOrNull()->activeSessionUsers();
        const QSet<UserId> activeSet(activeUsers.begin(), activeUsers.end());

        QJsonArray arr;
        for (auto it = allUsers.constBegin(); it != allUsers.constEnd(); ++it) {
            const UserId uid = it.key();
            const QString& uname = it.value();
            QJsonObject uObj;
            uObj["userId"] = uid.toInt();
            uObj["username"] = uname;
            uObj["accountType"] = (Core::accountType(uid) == AccountType::Agent ? "agent" : "human");
            uObj["isAdmin"] = Core::isUserAdmin(uid);
            uObj["sessionActive"] = activeSet.contains(uid);
            uObj["agentPolicy"] = QJsonObject::fromVariantMap(Core::agentPolicy(uid).toVariantMap());
            arr.append(uObj);
        }

        QJsonObject res;
        res["users"] = arr;
        return res;
    }

    // ==========================================
    // 24. agent_policy_get (Read)
    // ==========================================
    if (toolName == "agent_policy_get") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'agent_policy_get' requires Read or Admin scope.");
        }

        QJsonObject res;
        res["userId"] = effectiveUserId.toInt();
        res["username"] = effectiveUsername;
        res["accountType"] = (isAgent ? "agent" : "human");
        res["agentPolicy"] = QJsonObject::fromVariantMap(policy.toVariantMap());
        return res;
    }

    // ==========================================
    // 25. agent_policy_set (Admin, Destructive Confirmation)
    // ==========================================
    if (toolName == "agent_policy_set") {
        if (!isAdminToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'agent_policy_set' requires Admin scope.");
        }
        if (!args.contains("username")) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'username' is required.");
        }

        const QString targetUser = args.value("username").toString().trimmed();
        if (targetUser.isEmpty()) {
            return makeError(id, ErrInvalidParams, "Invalid params: 'username' cannot be empty.");
        }

        const UserId targetUid = Core::getUserId(targetUser);
        if (!targetUid.isValid()) {
            return makeError(id, ErrInvalidParams, QString("User '%1' does not exist.").arg(targetUser));
        }

        const bool confirm = args.value("confirm").toBool(false);
        const QString confirmToken = args.value("confirmation_token").toString().trimmed();

        if (!confirm || confirmToken.isEmpty()) {
            const QString token = generateConfirmationToken(auth, "agent_policy_set", targetUid, args);
            QJsonObject data;
            data["confirmation_token"] = token;
            data["expires_in_seconds"] = 60;
            data["action"] = "agent_policy_set";
            return makeError(id, ErrConfirmationRequired,
                QString("Confirmation Required: 'agent_policy_set' updates account security lockdown settings for '%1'. "
                        "Call this tool again with confirm: true and confirmation_token: '%2'. Token expires in 60 seconds.")
                    .arg(targetUser, token),
                data);
        }

        if (!validateAndConsumeConfirmationToken(auth, confirmToken, "agent_policy_set", targetUid, args)) {
            return makeError(id, ErrConfirmationRequired, "Confirmation token is invalid, has expired, or does not match the original request (same API token and identical arguments required).");
        }

        if (args.contains("account_type")) {
            const QString actStr = args.value("account_type").toString().toLower();
            const AccountType newType = (actStr == "agent" ? AccountType::Agent : AccountType::Human);
            Core::setAccountType(targetUid, newType);
        }

        if (args.contains("agent_policy")) {
            const QJsonObject polObj = args.value("agent_policy").toObject();
            const AgentPolicy newPolicy = AgentPolicy::fromVariantMap(polObj.toVariantMap());
            Core::setAgentPolicy(targetUid, newPolicy);
        }

        QJsonObject res;
        res["status"] = "updated";
        res["username"] = targetUser;
        res["accountType"] = (Core::accountType(targetUid) == AccountType::Agent ? "agent" : "human");
        res["agentPolicy"] = QJsonObject::fromVariantMap(Core::agentPolicy(targetUid).toVariantMap());
        return res;
    }

    // ==========================================
    // get_playbook (Any scope)
    // ==========================================
    if (toolName == "get_playbook") {
        QJsonObject res;
        res["playbook"] = playbookMarkdown();
        return res;
    }

    // ==========================================
    // Extra Utilities (set_away, buffer_mark_read, identity_list)
    // ==========================================
    if (toolName == "set_away") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'set_away' requires Write or Admin scope.");
        }
        const bool away = args.value("away").toBool(true);
        const QString requestedMessage = args.value("message").toString();
        const QString awayMsg = away ? (requestedMessage.trimmed().isEmpty() ? tr("away") : requestedMessage) : QString();

        SessionThread* st = ensureSession(effectiveUserId);
        if (!st || !st->invokeOnSession([awayMsg](CoreSession* sess) {
                sess->globalAway(awayMsg);
            })) {
            return makeError(id, ErrInternalError, "The session did not execute the away request.");
        }
        QJsonObject res;
        res["away"] = away;
        res["message"] = awayMsg;
        return res;
    }

    if (toolName == "buffer_mark_read") {
        if (!isWriteToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'buffer_mark_read' requires Write or Admin scope.");
        }
        const BufferId bufId(args.value("buffer_id").toInt());
        const MsgId msgId(args.value("msg_id").toInt());

        const BufferInfo bufInfo = Core::getBufferInfo(effectiveUserId, bufId);
        if (!bufInfo.isValid() || bufInfo.bufferId() != bufId) {
            return makeError(id, ErrInvalidParams, QString("Buffer ID %1 does not belong to user.").arg(bufId.toInt()));
        }

        Core::setBufferLastSeenMsg(effectiveUserId, bufId, msgId);
        QJsonObject res;
        res["bufferId"] = bufId.toInt();
        res["lastSeenMsgId"] = msgId.toQint64();
        return res;
    }

    if (toolName == "identity_list") {
        if (!isReadToken) {
            return makeError(id, ErrAuthFailed, "Forbidden: 'identity_list' requires Read or Admin scope.");
        }
        const auto idList = Core::identities(effectiveUserId);
        QJsonArray arr;
        for (const auto& ident : idList) {
            QJsonObject obj;
            obj["identityId"] = ident.id().toInt();
            obj["identityName"] = ident.identityName();
            obj["realName"] = ident.realName();
            obj["ident"] = ident.ident();
            QJsonArray nicks;
            for (const auto& n : ident.nicks()) {
                nicks.append(n);
            }
            obj["nicks"] = nicks;
            // SSL keys and passwords are intentionally redacted
            arr.append(obj);
        }
        QJsonObject res;
        res["identities"] = arr;
        return res;
    }

    return makeError(id, ErrMethodNotFound, QString("Unknown MCP tool: '%1'").arg(toolName));
}

// Complete JSON Schema for all MCP tools
/* #lizard forgives -- JSON schema builder declaring parameters and metadata for 25 MCP tools */
QJsonArray McpDispatcher::buildToolsSchema(const McpAuthContext& auth)
{
    const bool isAdmin = auth.scopes.testFlag(McpTokenScope::Admin);
    QJsonArray tools;

    auto addTool = [&](const QString& name, const QString& desc, const QJsonObject& properties, const QJsonArray& required = QJsonArray()) {
        QJsonObject tool;
        tool["name"] = name;
        tool["description"] = desc;

        QJsonObject schema;
        schema["type"] = "object";
        schema["properties"] = properties;
        if (!required.isEmpty()) {
            schema["required"] = required;
        }
        tool["inputSchema"] = schema;
        tools.append(tool);
    };

    auto targetUserProp = []() {
        QJsonObject prop;
        prop["type"] = "string";
        prop["description"] = "Target Quassel username to act upon (Admin scope required if different from authenticated token user).";
        return prop;
    };

    auto confirmProps = [](QJsonObject& props) {
        QJsonObject pConfirm;
        pConfirm["type"] = "boolean";
        pConfirm["description"] = "Set to true to execute the destructive operation with a confirmation_token, or false for a dry-run.";
        props["confirm"] = pConfirm;

        QJsonObject pToken;
        pToken["type"] = "string";
        pToken["description"] = "Short-lived confirmation token obtained from an initial dry-run call.";
        props["confirmation_token"] = pToken;
    };

    // 1. session_list (Admin)
    if (isAdmin) {
        addTool("session_list", "List all registered Quassel users, active session status, connected networks, and peer counts (Admin scope required).", QJsonObject());
    }

    // 2. session_info (Read)
    {
        QJsonObject props;
        props["target_user"] = targetUserProp();
        addTool("session_info", "Get detailed status of a user's session including connected networks, joined channels, and active client peers.", props);
    }

    // 3. session_kick_peer (Write)
    {
        QJsonObject props;
        QJsonObject pId;
        pId["type"] = "integer";
        pId["description"] = "Client peer ID to disconnect.";
        props["peer_id"] = pId;
        props["target_user"] = targetUserProp();
        addTool("session_kick_peer", "Disconnect a specific client peer connected to the user session.", props, QJsonArray{"peer_id"});
    }

    // 4. session_stop (Write, Destructive Confirmation)
    {
        QJsonObject props;
        confirmProps(props);
        props["target_user"] = targetUserProp();
        addTool("session_stop", "Gracefully terminate a user session thread. Destructive: requires dry-run confirm=false first to obtain a confirmation token.", props);
    }

    // 5. network_list (Read)
    {
        QJsonObject props;
        props["target_user"] = targetUserProp();
        addTool("network_list", "List all configured IRC networks for the user, with connection status, server, and current nick.", props);
    }

    // 6. network_info (Read)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID to inspect.";
        props["network_id"] = pNet;
        props["target_user"] = targetUserProp();
        addTool("network_info", "Get detailed status for an IRC network including server host, port, TLS state, active channels, and latency.", props, QJsonArray{"network_id"});
    }

    // 7. network_connect (Write)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID to connect.";
        props["network_id"] = pNet;
        props["target_user"] = targetUserProp();
        addTool("network_connect", "Initiate connection to an IRC network.", props, QJsonArray{"network_id"});
    }

    // 8. network_disconnect (Write)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID to disconnect.";
        props["network_id"] = pNet;
        props["target_user"] = targetUserProp();
        addTool("network_disconnect", "Disconnect from an IRC network.", props, QJsonArray{"network_id"});
    }

    // 9. network_create (Write)
    {
        QJsonObject props;
        QJsonObject pName;
        pName["type"] = "string";
        pName["description"] = "Name of the network to create (e.g. LiberaChat).";
        props["network_name"] = pName;
        QJsonObject pServer;
        pServer["type"] = "string";
        pServer["description"] = "Server hostname (default: irc.libera.chat).";
        props["server"] = pServer;
        QJsonObject pPort;
        pPort["type"] = "integer";
        pPort["description"] = "Server port (default: 6697).";
        props["port"] = pPort;
        QJsonObject pSsl;
        pSsl["type"] = "boolean";
        pSsl["description"] = "Whether to use TLS/SSL (default: true).";
        props["use_ssl"] = pSsl;
        props["target_user"] = targetUserProp();
        addTool("network_create", "Configure a new IRC network for the user.", props, QJsonArray{"network_name"});
    }

    // 10. network_delete (Write, Destructive Confirmation)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID to delete.";
        props["network_id"] = pNet;
        confirmProps(props);
        props["target_user"] = targetUserProp();
        addTool("network_delete", "Permanently delete an IRC network configuration. Requires a confirmation token from a dry run. Returns pending while waiting for IRC disconnection. With Read scope, check completion using network_list.", props, QJsonArray{"network_id"});
    }

    // 11. channel_list (Read)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Optional network ID filter.";
        props["network_id"] = pNet;
        props["target_user"] = targetUserProp();
        addTool("channel_list", "List all known channels and buffers with topic and join status.", props);
    }

    // 12. channel_info (Read)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID.";
        props["network_id"] = pNet;
        QJsonObject pChan;
        pChan["type"] = "string";
        pChan["description"] = "Channel name (e.g. #quassel).";
        props["channel"] = pChan;
        props["target_user"] = targetUserProp();
        addTool("channel_info", "Get detailed channel information including topic, mode string, and user occupancy list.", props, QJsonArray{"network_id", "channel"});
    }

    // 13. channel_join (Write)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID.";
        props["network_id"] = pNet;
        QJsonObject pChan;
        pChan["type"] = "string";
        pChan["description"] = "Channel name to join.";
        props["channel"] = pChan;
        QJsonObject pKey;
        pKey["type"] = "string";
        pKey["description"] = "Optional channel key/password.";
        props["key"] = pKey;
        props["target_user"] = targetUserProp();
        addTool("channel_join", "Join an IRC channel on the specified network.", props, QJsonArray{"network_id", "channel"});
    }

    // 14. channel_part (Write)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID.";
        props["network_id"] = pNet;
        QJsonObject pChan;
        pChan["type"] = "string";
        pChan["description"] = "Channel name to leave.";
        props["channel"] = pChan;
        QJsonObject pReason;
        pReason["type"] = "string";
        pReason["description"] = "Optional parting reason message.";
        props["reason"] = pReason;
        props["target_user"] = targetUserProp();
        addTool("channel_part", "Leave (part) an IRC channel.", props, QJsonArray{"network_id", "channel"});
    }

    // 15. channel_set_topic (Write)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID.";
        props["network_id"] = pNet;
        QJsonObject pChan;
        pChan["type"] = "string";
        pChan["description"] = "Channel name.";
        props["channel"] = pChan;
        QJsonObject pTopic;
        pTopic["type"] = "string";
        pTopic["description"] = "New topic string to set.";
        props["topic"] = pTopic;
        props["target_user"] = targetUserProp();
        addTool("channel_set_topic", "Set the topic for an IRC channel.", props, QJsonArray{"network_id", "channel", "topic"});
    }

    // 16. message_send (Write)
    {
        QJsonObject props;
        QJsonObject pBuf;
        pBuf["type"] = "integer";
        pBuf["description"] = "Buffer ID to send message to.";
        props["buffer_id"] = pBuf;
        QJsonObject pText;
        pText["type"] = "string";
        pText["description"] = "Plain chat text to send. Leading slashes are safely escaped via /say.";
        props["text"] = pText;
        props["target_user"] = targetUserProp();
        addTool("message_send", "Send a plain text chat message to an IRC channel or query buffer.", props, QJsonArray{"buffer_id", "text"});
    }

    // 17. message_query (Write)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Network ID.";
        props["network_id"] = pNet;
        QJsonObject pNick;
        pNick["type"] = "string";
        pNick["description"] = "Target nickname for private 1-on-1 chat.";
        props["nick"] = pNick;
        QJsonObject pText;
        pText["type"] = "string";
        pText["description"] = "Plain chat text to send.";
        props["text"] = pText;
        props["target_user"] = targetUserProp();
        addTool("message_query", "Send a private direct message to an IRC nickname.", props, QJsonArray{"network_id", "nick", "text"});
    }

    // 18. backlog_fetch (Read)
    {
        QJsonObject props;
        QJsonObject pBuf;
        pBuf["type"] = "integer";
        pBuf["description"] = "Buffer ID to fetch backlog for.";
        props["buffer_id"] = pBuf;
        QJsonObject pLimit;
        pLimit["type"] = "integer";
        pLimit["description"] = "Maximum messages to retrieve (1-500, default 50).";
        props["limit"] = pLimit;
        QJsonObject pFirst;
        pFirst["type"] = "integer";
        pFirst["description"] = "Minimum message ID boundary.";
        props["first_msg_id"] = pFirst;
        QJsonObject pLast;
        pLast["type"] = "integer";
        pLast["description"] = "Maximum message ID boundary.";
        props["last_msg_id"] = pLast;
        props["target_user"] = targetUserProp();
        addTool("backlog_fetch", "Retrieve message history for a buffer from Quassel persistent storage.", props, QJsonArray{"buffer_id"});
    }

    // 19. buffer_list (Read)
    {
        QJsonObject props;
        QJsonObject pNet;
        pNet["type"] = "integer";
        pNet["description"] = "Optional network ID filter.";
        props["network_id"] = pNet;
        props["target_user"] = targetUserProp();
        addTool("buffer_list", "List all buffers (channel, query, status) belonging to the user.", props);
    }

    // 20. buffer_activity (Read)
    {
        QJsonObject props;
        props["target_user"] = targetUserProp();
        addTool("buffer_activity", "Get unread message markers, highlight counts, and activity states for all buffers.", props);
    }

    // 21. buffer_hide (Write)
    {
        QJsonObject props;
        QJsonObject pBuf;
        pBuf["type"] = "integer";
        pBuf["description"] = "Buffer ID to hide or unhide.";
        props["buffer_id"] = pBuf;
        QJsonObject pHide;
        pHide["type"] = "boolean";
        pHide["description"] = "True to hide, false to unhide (default: true).";
        props["hide"] = pHide;
        QJsonObject pPerm;
        pPerm["type"] = "boolean";
        pPerm["description"] = "True to hide permanently, false to hide temporarily until next activity (default: false).";
        props["permanent"] = pPerm;
        props["target_user"] = targetUserProp();
        addTool("buffer_hide", "Temporarily or permanently hide a buffer from buffer views.", props, QJsonArray{"buffer_id"});
    }

    // 22. user_list (Admin)
    if (isAdmin) {
        addTool("user_list", "List all registered Quassel users, account types, and administrator flags (Admin scope required).", QJsonObject());
    }

    // 23. agent_policy_get (Read)
    {
        QJsonObject props;
        props["target_user"] = targetUserProp();
        addTool("agent_policy_get", "Inspect security lockdown policy and profile type for an account.", props);
    }

    // 24. agent_policy_set (Admin, Destructive Confirmation)
    if (isAdmin) {
        QJsonObject props;
        QJsonObject pUser;
        pUser["type"] = "string";
        pUser["description"] = "Target username to configure.";
        props["username"] = pUser;

        QJsonObject pType;
        pType["type"] = "string";
        pType["enum"] = QJsonArray{"human", "agent"};
        pType["description"] = "Account profile type ('human' or 'agent').";
        props["account_type"] = pType;

        QJsonObject pPolicy;
        pPolicy["type"] = "object";
        pPolicy["description"] = "Agent lockdown policy settings.";
        QJsonObject pPolicyProps;
        pPolicyProps["restrict_to_allowed_channels"] = QJsonObject{{"type", "boolean"}};
        pPolicyProps["allowed_channels"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}};
        pPolicyProps["allow_private_messages"] = QJsonObject{{"type", "boolean"}};
        pPolicyProps["allow_network_modification"] = QJsonObject{{"type", "boolean"}};
        pPolicyProps["allow_channel_admin"] = QJsonObject{{"type", "boolean"}};
        pPolicyProps["read_only"] = QJsonObject{{"type", "boolean"}};
        pPolicyProps["max_messages_per_minute"] = QJsonObject{{"type", "integer"}};
        pPolicy["properties"] = pPolicyProps;
        props["agent_policy"] = pPolicy;

        confirmProps(props);
        addTool("agent_policy_set", "Update account profile type and security lockdown policy. Destructive: requires dry-run confirm=false first to obtain a confirmation token.", props, QJsonArray{"username"});
    }

    // 25. get_playbook (Any)
    addTool("get_playbook", "Get the complete interactive Quassel MCP operator and agent playbook.", QJsonObject());

    return tools;
}
/* CPD-ON */

// Layer 3 Interactive Playbook
QString McpDispatcher::playbookMarkdown()
{
    return QStringLiteral(
        "# Quassel IRC Model Context Protocol (MCP) Playbook\n\n"
        "## 1. Overview\n"
        "Quassel is a distributed IRC client architecture where a centralized daemon (Quassel Core) "
        "maintains persistent 24/7 connections to IRC networks, logs message backlog, and synchronizes "
        "state across human client interfaces and autonomous agents.\n\n"
        "The Quassel MCP Server exposes this functionality via the Model Context Protocol (JSON-RPC 2.0).\n\n"
        "## 2. Authentication & Access Control Scopes\n"
        "Every MCP request must supply a Bearer token (`Authorization: Bearer qmcp_<64hex>`).\n"
        "Tokens are minted with specific scopes:\n"
        "- `Read` (`0x01`): Inspect session state, list networks, list channels, fetch message backlog, query buffer activity.\n"
        "- `Write` (`0x02`): Connect/disconnect networks, join/part channels, set topics, send chat messages, set away.\n"
        "- `Admin` (`0x04`): Multi-user management, listing all sessions, managing accounts, and specifying `target_user`.\n\n"
        "Non-admin tokens are strictly pinned to their owning user account. Attempting to pass `target_user` without `Admin` scope returns error `-32001` (Auth Failed).\n\n"
        "## 3. Four-Layer Cold-Start Discovery\n"
        "Agents can bootstrap themselves without hardcoded assumptions using 4 discovery layers:\n"
        "1. **Layer 1 (Handshake)**: Calling `initialize` returns protocol version (`2025-03-26`), capabilities (`tools`, `resources`, `prompts`), server metadata, and operational instructions.\n"
        "2. **Layer 2 (Tool Enumeration)**: Calling `tools/list` returns the full JSON Schema definitions for all available tools matching caller scopes.\n"
        "3. **Layer 3 (Interactive Playbook)**: Calling `get_playbook` or reading `quassel://playbook` returns this comprehensive reference guide.\n"
        "4. **Layer 4 (Contextual Guidance)**: Error responses return standardized codes with actionable descriptions and remediation advice.\n\n"
        "## 4. Destructive Action Confirmation Protocol\n"
        "Destructive actions (`network_delete`, `session_stop`, `agent_policy_set`) require a 2-step confirmation:\n"
        "1. First call the tool with `confirm: false` (or omit it).\n"
        "2. The server responds with error code `-32003` (`Confirmation Required`) containing a short-lived `confirmation_token` (valid for 60 seconds).\n"
        "3. Call the tool again with `confirm: true` and `confirmation_token: \"<token>\"` to execute the operation.\n\n"
        "## 5. Agent Lockdown Policies\n"
        "Accounts designated with `account_type: \"agent\"` are governed by fine-grained security policies:\n"
        "- `read_only`: When true, all Write operations are rejected with error `-32002` (`Policy Denied`).\n"
        "- `restrict_to_allowed_channels`: Restricts joins and messaging to an explicit allowlist.\n"
        "- `allow_private_messages`: Forbids 1-on-1 private messaging (queries) when false.\n"
        "- `allow_network_modification`: Controls network creation and deletion.\n"
        "- `allow_channel_admin`: Controls topic and mode modifications.\n"
        "- `max_messages_per_minute`: Enforces outbound rate limiting.\n\n"
        "## 6. Standardized Error Codes\n"
        "- `-32700`: Parse error (invalid JSON)\n"
        "- `-32600`: Invalid Request (JSON-RPC 2.0 structure missing)\n"
        "- `-32601`: Method not found\n"
        "- `-32602`: Invalid params (missing parameters or illegal CRLF/NUL characters)\n"
        "- `-32603`: Internal error\n"
        "- `-32001`: Auth Failed (missing or invalid Bearer token or insufficient scope)\n"
        "- `-32002`: Policy Denied (AgentPolicy constraint violated)\n"
        "- `-32003`: Confirmation Required (dry-run token issued for destructive action)\n"
    );
}
