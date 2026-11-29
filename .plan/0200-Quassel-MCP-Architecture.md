# Quassel MCP — Server Architecture & Protocol Specification

**Document ID:** QUASSEL-MCP-0200
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

2.0.0  Component Overview
2.1.0  CLI Options & Configuration
2.2.0  HTTP / Streamable HTTP & `/healthz` Transport
2.3.0  Stdio Alternate Transport (`--mcp-stdio`)
2.4.0  4-Layer Cold-Start Discovery (Mandatory)
2.5.0  Cross-Thread `SessionThread` Dispatch Seam
2.6.0  Offline-User Token Index & On-Demand Session Spawning
2.7.0  Complete MCP Tool Schemas

---

## 2.0.0 Component Overview

New server-side files in `src/core/` (added to `src/core/CMakeLists.txt`):

| File | Responsibility |
|---|---|
| `src/core/coremcptokenmanager.h/.cpp` | `CoreMcpTokenManager` (subclasses `McpTokenManager`); persists salted SHA-256 tokens via `Core::setUserSetting`; notifies `Core` token index on create/revoke. |
| `src/core/mcptokenindex.h/.cpp` | Thread-safe in-memory index (`QReadWriteLock`) mapping `prefix -> list<TokenRecord>` across **all** Quassel users so `McpServer` can authenticate any user (online or offline) in O(1). |
| `src/core/mcpdispatcher.h/.cpp` | Pure JSON-RPC 2.0 & MCP protocol engine (`initialize`, `notifications/initialized`, `ping`, `tools/list`, `tools/call`, `resources/list`, `resources/read`, `prompts/list`, `prompts/get`). Transport-agnostic so both HTTP and stdio share 100% of protocol logic and unit tests can test it directly. |
| `src/core/mcpserver.h/.cpp` | Streamable HTTP server (`QTcpServer` / `QSslServer` pattern matching `MetricsServer` + `SslServer`) and `--mcp-stdio` runner; enforces bearer auth, TLS off loopback, `/healthz`, body limits, and `Mcp-Session-Id`. |

---

## 2.1.0 CLI Options & Configuration

Register in `src/common/quassel.cpp` (inside the `RunMode::CoreOnly` / `RunMode::Monolithic` core options block):

| Flag | Default | Description |
|---|---|---|
| `--mcp` | off | Enable the MCP Streamable HTTP server. |
| `--mcp-port` | `4243` | TCP port for MCP Streamable HTTP requests. |
| `--mcp-listen` | `127.0.0.1,::1` | Comma-separated listen addresses. Non-loopback requires TLS cert+key. |
| `--mcp-tls-cert` | (falls back to `--ssl-cert`) | TLS certificate path for MCP server. |
| `--mcp-tls-key` | (falls back to `--ssl-key`) | TLS private key path for MCP server. |
| `--mcp-stdio` | off | Run MCP over stdin/stdout (requires `QUASSEL_MCP_TOKEN` env var or `--mcp-token-file`). |
| `--mcp-token-file` | empty | Optional bootstrap token file (mode `0600`) for stdio or headless setup. |
| `--set-admin` | empty | CLI admin helper: mark `<username>` as Quassel admin and exit. |
| `--unset-admin` | empty | CLI admin helper: remove admin flag from `<username>` and exit. |

---

## 2.2.0 HTTP / Streamable HTTP & `/healthz` Transport

`McpServer` implements MCP Streamable HTTP (`2025-03-26` + backward compatible with `2024-11-05`):

1. **`GET /healthz`** (no auth):
   - Returns `200 OK`, `Content-Type: application/json`, body `{"status":"ok","service":"quasselcore-mcp","version":"..."}` when `Core::isConfigured()` is true, else `503 Service Unavailable`.
2. **`POST /mcp`** (requires `Authorization: Bearer <token>`):
   - Validates `Content-Type: application/json` and body size <= 1 MiB.
   - On `initialize`: creates a new `Mcp-Session-Id` (UUID), sets response header `Mcp-Session-Id: <uuid>`, returns `200 OK` with JSON-RPC result.
   - On notifications (`notifications/initialized`, no `id`): returns `202 Accepted` with empty body.
   - On standard requests (`ping`, `tools/list`, `tools/call`, `resources/*`, `prompts/*`): returns `200 OK`, `Content-Type: application/json`, JSON-RPC 2.0 response.
3. **`GET /mcp`** (requires `Authorization: Bearer <token>`):
   - If `Accept` includes `text/event-stream`, keeps connection open as an SSE stream (`Content-Type: text/event-stream`, `Cache-Control: no-cache`) for server pings/keepalive; otherwise returns `405 Method Not Allowed`.
4. **`DELETE /mcp`** (requires `Authorization: Bearer <token>`):
   - Terminates the `Mcp-Session-Id` session and returns `204 No Content`.
5. **All other paths**: `404 Not Found` (still gated behind auth so internal routes are never probed unauthenticated).

---

## 2.3.0 Stdio Alternate Transport (`--mcp-stdio`)

When `--mcp-stdio` is set:
- Read bearer token from `QUASSEL_MCP_TOKEN` environment variable or `--mcp-token-file`.
- Authenticate token via `McpTokenIndex`; if missing or invalid, write error to `stderr` and exit non-zero (fail closed).
- Read newline-delimited JSON-RPC 2.0 messages from `stdin` (using `QSocketNotifier` on fd 0 or a dedicated reader thread), dispatch through `McpDispatcher`, and write compact single-line JSON responses to `stdout` (`fflush(stdout)`).
- Ensure all Qt logging goes to `stderr` or `--logfile`, **never** `stdout`.

---

## 2.4.0 4-Layer Cold-Start Discovery (Mandatory)

Per `skills/mcp-streamable-http`, ship all four layers inside `McpDispatcher`:

1. **`initialize` -> `result.instructions`**:
   - Short mandatory workflow string explaining: call `session_get_state` / `network_list` / `channel_list` before sending messages; `message_send` is plain text (use `channel_join`/`channel_part`/`channel_set_topic` for IRC actions); destructive actions (`session_stop`, `user_delete`) dry-run first and require `confirm_token`; admin tokens may pass `target_user`.
2. **`resources/list` & `resources/read`**:
   - `quassel://playbook` (`text/markdown`): Full operator/agent playbook explaining Quassel concepts (User -> Session -> Network -> Buffer/Channel -> Backlog), scopes, and workflows.
   - `quassel://session/state` (`application/json`): Live JSON snapshot of the authenticated user's session state (requires `Read` scope).
3. **`prompts/list` & `prompts/get`**:
   - `triage_unread`: Guides agent to call `buffer_activity_get`, fetch `backlog_get` for unread/highlighted buffers, summarize, and optionally `buffer_mark_read`.
   - `join_and_announce`: Guides agent to verify network connection via `network_list`, join channel via `channel_join`, and post via `message_send`.
4. **`get_playbook` tool**:
   - Returns the exact same markdown playbook as `quassel://playbook` for clients that do not surface MCP resources/prompts.

---

## 2.5.0 Cross-Thread `SessionThread` Dispatch Seam

Because `CoreSession` lives inside `SessionThread::_sessionThread`:

1. Add a thread-safe execution helper to `SessionThread` (`src/core/sessionthread.h/.cpp`):
   ```cpp
   // Executes fn(CoreSession*) on the SessionThread worker thread and returns
   // whether the session was available. Waits briefly if initialization is still in progress.
   bool invokeOnSession(std::function<void(CoreSession*)> fn, int timeoutMs = 5000);
   ```
   - Implementation detail:
     - Store `QPointer<CoreSession>` on `Worker` (already present!).
     - Expose `Worker::invoke(std::function<void(CoreSession*)>)` as a slot invoked via `QMetaObject::invokeMethod(_worker, ..., Qt::BlockingQueuedConnection)`.
     - If `!_sessionInitialized`, wait on a `QEventLoop` / `QWaitCondition` connected to `SessionThread::initialized` bounded by `timeoutMs` before invoking.
     - Guard against deadlock: if `QThread::currentThread() == &_sessionThread`, call directly.
2. Add safe session management methods on `Core` (`src/core/core.h/.cpp`):
   - `QList<UserId> activeSessionUsers() const;`
   - `SessionThread* activeSession(UserId userId) const;` (does NOT spawn)
   - `SessionThread* ensureSession(UserId userId, bool restoreState = true);` (spawns if not active)
   - `bool stopSession(UserId userId);` (gracefully shuts down user's `SessionThread`)

---

## 2.6.0 Offline-User Token Index & On-Demand Session Spawning

- On `Core::initAsync()` (right after `_storage` is initialized), call `_mcpTokenIndex->reloadFromStorage()`:
  - Iterates `Core::instance()->_storage->getAllAuthUserNames()` to get every registered `UserId`.
  - Reads `Core::getUserSetting(uid, "McpTokens")` for each user and populates the `QReadWriteLock`-protected index.
- Whenever `CoreMcpTokenManager` creates or revokes a token for `uid`, it calls `Core::instance()->mcpTokenIndex()->reloadUser(uid)`.
- Whenever `user_delete` removes a user, it calls `Core::instance()->mcpTokenIndex()->removeUser(uid)`.
- When an authenticated MCP call needs an active `CoreSession` (e.g., `channel_join`, `message_send`, `session_start`), `McpDispatcher` calls `Core::instance()->ensureSession(effectiveUserId, true)`. Read-only backlog queries (`backlog_get`, `buffer_activity_get`) can read directly from thread-safe `Core::requestMsgs(...)` / `Storage` even if the session is stopped!

---

## 2.7.0 Complete MCP Tool Schemas

Every tool returns `{ "content": [{ "type": "text", "text": "<JSON or markdown>" }], "isError": false }`.

1. **`get_playbook`** `{}` -> Markdown workflow guide.
2. **`session_list`** (Admin) `{}` -> `{ "users": [{ "userId": 1, "username": "alice", "isAdmin": true, "sessionActive": true, "connectedNetworks": 2 }] }`.
3. **`session_start`** (`Write`) `{ "target_user"?: string }` -> Starts/restores `SessionThread`, returns session state summary.
4. **`session_stop`** (`Write`, **dry-run**) `{ "target_user"?: string, "confirm_token"?: string }` -> Stops user's `SessionThread`.
5. **`session_get_state`** (`Read`) `{ "target_user"?: string }` -> `{ "userId", "username", "sessionActive", "networks": [...], "buffers": [...], "identities": [...] }`.
6. **`set_away`** (`Write`) `{ "away": boolean, "message"?: string, "target_user"?: string }` -> Calls `session->globalAway(away ? message : QString())`.
7. **`network_list`** (`Read`) `{ "target_user"?: string }` -> List of `{ "networkId", "networkName", "connectionState", "myNick", "identityId" }`.
8. **`network_connect`** (`Write`) `{ "network_id": int, "target_user"?: string }` -> Calls `net->requestConnect()`.
9. **`network_disconnect`** (`Write`) `{ "network_id": int, "target_user"?: string }` -> Calls `net->requestDisconnect()`.
10. **`channel_list`** (`Read`) `{ "network_id"?: int, "target_user"?: string }` -> List of buffers (`bufferId`, `networkId`, `name`, `type`, `topic`, `joined`).
11. **`channel_join`** (`Write`) `{ "network_id": int, "channel": string, "key"?: string, "target_user"?: string }` -> Validates no CRLF, invokes `net->userInput(statusBuf, "/join ...")`.
12. **`channel_part`** (`Write`) `{ "network_id": int, "channel": string, "reason"?: string, "target_user"?: string }` -> Validates no CRLF, invokes `net->userInput(chanBuf, "/part ...")`.
13. **`channel_set_topic`** (`Write`) `{ "network_id": int, "channel": string, "topic": string, "target_user"?: string }` -> Validates no CRLF, invokes `net->userInput(chanBuf, "/topic ...")`.
14. **`channel_users`** (`Read`) `{ "network_id": int, "channel": string, "target_user"?: string }` -> List of `{ "nick", "modes", "away", "realName" }` from `CoreIrcChannel`.
15. **`message_send`** (`Write`) `{ "buffer_id": int, "text": string, "target_user"?: string }` -> Validates buffer ownership & no CRLF/NUL; sends plain text via `net->userInput(bufInfo, "/say " + text)` so leading `/` cannot smuggle IRC commands.
16. **`backlog_get`** (`Read`) `{ "buffer_id": int, "limit"?: int (default 50, max 500), "first_msg_id"?: int, "last_msg_id"?: int, "target_user"?: string }` -> Verifies buffer ownership via `Core::getBufferInfo`, returns messages from `Core::requestMsgs`.
17. **`buffer_activity_get`** (`Read`) `{ "target_user"?: string }` -> Returns `{ "buffers": [{ "bufferId", "name", "lastMsgId", "lastSeenMsgId", "highlightCount", "activity" }] }`.
18. **`buffer_mark_read`** (`Write`) `{ "buffer_id": int, "msg_id": int, "target_user"?: string }` -> Verifies ownership, updates `Core::setBufferLastSeenMsg` and `CoreBufferSyncer` if session active.
19. **`identity_list`** (`Read`) `{ "target_user"?: string }` -> Returns user's `CoreIdentity` list (nicks, ident, realName; **redacts** private SSL keys/passwords).
20. **`user_list`** (`Admin`) `{}` -> Returns all Quassel users `{ "userId", "username", "accountType", "isAdmin", "authenticator", "sessionActive", "agentPolicy" }`.
21. **`user_create`** (`Admin`) `{ "username": string, "password": string, "account_type"?: "human"|"agent", "is_admin"?: boolean, "agent_policy"?: object }` -> Calls `Core::addUser`, sets `AccountType`, `IsAdmin` (rejected if `agent`), and `AgentPolicy`.
22. **`user_delete`** (`Admin`, **dry-run**) `{ "username": string, "confirm_token"?: string }` -> Stops user session, purges MCP tokens, calls `_storage->delUser(uid)`.
23. **`user_set_admin`** (`Admin`) `{ "username": string, "is_admin": boolean }` -> Promotes/demotes a `Human` account (refuses on `Agent` or last admin).
24. **`agent_policy_get`** (`Admin` or self-`Read`) `{ "target_user"?: string }` -> Returns `{ "username", "accountType", "agentPolicy" }`.
25. **`agent_policy_set`** (`Admin`) `{ "username": string, "account_type"?: "human"|"agent", "agent_policy": { "restrict_to_allowed_channels", "allowed_channels", "allow_private_messages", "allow_network_modification", "allow_channel_admin", "read_only", "max_messages_per_minute" } }` -> Updates profile type and lockdown policy immediately (enforced live on active sessions).

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial detailed server architecture & protocol spec |

**Last Updated:** 2026-11-28 23:10 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
