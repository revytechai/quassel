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

#pragma once

#include "core-export.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>

#include "agentpolicy.h"
#include "mcptokenindex.h"
#include "mcptokenmanager.h"
#include "types.h"

class CoreSession;
class SessionThread;

class CORE_EXPORT McpDispatcher : public QObject
{
    Q_OBJECT

public:
    explicit McpDispatcher(QObject* parent = nullptr);
    ~McpDispatcher() override;

    static McpDispatcher* instance();

    /**
     * Process a JSON-RPC 2.0 request or notification from an authenticated MCP context.
     *
     * @param auth Authenticated caller context (userId, username, scopes, isAdmin, accountType)
     * @param request Parsed JSON-RPC 2.0 request object
     * @param isNotification Set to true if the request was an MCP notification (no id)
     * @return Response JSON-RPC 2.0 object (empty if isNotification is true)
     */
    QJsonObject handleRequest(const McpAuthContext& auth, const QJsonObject& request, bool* isNotification = nullptr);

    /**
     * Convenience method to process raw JSON-RPC bytes with token lookup.
     */
    QByteArray processRawMessage(const QString& rawBearerToken, const QByteArray& jsonInput, bool* isNotification = nullptr);

    // Standardized JSON-RPC 2.0 error codes
    static constexpr int ErrParseError = -32700;
    static constexpr int ErrInvalidRequest = -32600;
    static constexpr int ErrMethodNotFound = -32601;
    static constexpr int ErrInvalidParams = -32602;
    static constexpr int ErrInternalError = -32603;
    static constexpr int ErrAuthFailed = -32001;
    static constexpr int ErrPolicyDenied = -32002;
    static constexpr int ErrConfirmationRequired = -32003;

    // Helper builders for responses
    static QJsonObject makeResponse(const QJsonValue& id, const QJsonObject& result);
    static QJsonObject makeError(const QJsonValue& id, int code, const QString& message, const QJsonValue& data = QJsonValue());

    // Layer 3 Interactive Playbook
    static QString playbookMarkdown();

private:
    struct ConfirmationToken
    {
        QString token;
        QString toolName;
        UserId userId;
        QString issuingTokenId;  ///< API token that requested the confirmation
        QJsonObject arguments;   ///< Canonical arguments (without confirm/confirmation_token)
        QDateTime expiresAt;
    };

    // Protocol Handlers
    QJsonObject handleInitialize(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params);
    QJsonObject handleToolsList(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params);
    QJsonObject handleToolsCall(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params);
    QJsonObject handleResourcesList(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params);
    QJsonObject handleResourcesRead(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params);
    QJsonObject handlePromptsList(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params);
    QJsonObject handlePromptsGet(const McpAuthContext& auth, const QJsonValue& id, const QJsonObject& params);

    // Tool Execution
    QJsonObject executeTool(const McpAuthContext& auth, const QJsonValue& id, const QString& toolName, const QJsonObject& args, UserId effectiveUserId, const QString& effectiveUsername);

    // Confirmation Token Management. Tokens are bound to the tool, the target
    // user, the issuing API token, and the exact arguments of the request.
    QString generateConfirmationToken(const McpAuthContext& auth, const QString& toolName, UserId userId, const QJsonObject& arguments);
    bool validateAndConsumeConfirmationToken(const McpAuthContext& auth, const QString& token, const QString& toolName, UserId userId, const QJsonObject& arguments);
    static QJsonObject canonicalConfirmationArguments(const QJsonObject& arguments);

    // Rate Limiting for Agents
    bool checkAgentRateLimit(UserId userId, int maxPerMinute);

    // Schema Generator
    QJsonArray buildToolsSchema(const McpAuthContext& auth);

    static McpDispatcher* _instance;
    QMutex _confirmMutex;
    QHash<QString, ConfirmationToken> _confirmTokens;

    QMutex _rateLimitMutex;
    QHash<UserId, QList<qint64>> _agentMessageTimestamps;
};
