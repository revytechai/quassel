# Quassel MCP — Implementation Tasks

**Document ID:** QUASSEL-MCP-0300
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

3.0.0  Master Task Table
3.1.0  Phase 1 Detailed Specifications (Common + Core Seams + Agent Policy)
3.2.0  Phase 2 Detailed Specifications (Client Sync + MCP Token UI + Admin Management UI)
3.3.0  Phase 3 Detailed Specifications (MCP Server Transport + Discovery)
3.4.0  Phase 4 Detailed Specifications (Session Control & Multi-User Tool Catalog)
3.5.0  Phase 5 Detailed Specifications (Live Transport & Multi-User Verification)

---

## 3.0.0 Master Task Table

| ID | Task | Priority | Status | Assigned To | Owner | Phase | Start | End | Dependencies | Files | Spec | Notes |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 300.0 | Preflight & Scanner Audit Gate (`scan-selftest`, `sonarqube-ctl up`) | P0 | ✅ DONE | Antigravity | Mark LaPointe | Phase 0 | 2026-11-28 | 2026-11-28 | | `Makefile`, `~/.local/bin/scan-*` | [Spec](#3000) | 84/84 scanner & shape tests passed; SonarQube UP |
| 300.1 | Add `Quassel::Feature::McpTokenManagement` & CLI options | P0 | ✅ DONE | Antigravity | Mark LaPointe | Phase 1 | 2026-11-28 | 2026-11-28 | `300.0` | `src/common/quassel.h`, `src/common/quassel.cpp` | [Spec](#3001) | Added McpTokenManagement feature and --mcp* / --set-admin CLI options; 20/20 ctest pass |
| 300.2 | Add `AccountType`, `AgentPolicy`, `Core` admin & policy helpers | P0 | ✅ DONE | Antigravity | Mark LaPointe | Phase 1 | 2026-11-28 | 2026-11-28 | `300.1` | `src/common/agentpolicy.h/.cpp`, `src/core/core.h/.cpp` | [Spec](#3002) | Added AccountType, AgentPolicy, Core isUserAdmin/setUserAdmin/accountType/setAccountType/agentPolicy; AgentPolicyTest 100% pass |
| 300.3 | Add `SessionThread::invokeOnSession` & `Core` session lifecycle API | P0 | ✅ DONE | Antigravity | Mark LaPointe | Phase 1 | 2026-11-28 | 2026-11-28 | `300.2` | `src/core/sessionthread.h/.cpp`, `src/core/core.h/.cpp` | [Spec](#3003) | Added SessionThread::invokeOnSession with init sync + Core activeSessionUsers/activeSession/ensureSession/stopSession |
| 300.4 | Enforce `AgentPolicy` in `CoreSession` & `CoreNetwork` | P0 | ✅ DONE | Antigravity | Mark LaPointe | Phase 1 | 2026-11-28 | 2026-11-28 | `300.2`, `300.3` | `src/core/coresession.cpp`, `src/core/corenetwork.cpp` | [Spec](#3004) | CoreSession::checkAgentPolicyForInput enforces readOnly, channel allowlist, private msg block, rate limits, and network/identity modification blocks |
| 300.5 | Implement `McpTokenManager`, `CoreMcpTokenManager`, & `McpTokenIndex` | P0 | ✅ DONE | Antigravity | Mark LaPointe | Phase 1 | 2026-11-28 | 2026-11-28 | `300.2` | `src/common/mcptokenmanager.h/.cpp`, `src/core/coremcptokenmanager.h/.cpp`, `src/core/mcptokenindex.h/.cpp` | [Spec](#3005) | Salted SHA-256, scopes, expiry, offline index, McpTokenManagerTest 100% pass |
| 300.6 | Implement `AdminManager` & `CoreAdminManager` (`SyncableObject`) | P0 | ✅ DONE | Antigravity | Mark LaPointe | Phase 1 | 2026-11-28 | 2026-11-28 | `300.2`, `300.5` | `src/common/adminmanager.h/.cpp`, `src/core/coreadminmanager.h/.cpp`, `src/core/coresession.h/.cpp` | [Spec](#3006) | Admin-only RPCs for users/agents/locks synchronized in CoreSession |
| 300.7 | Wire `McpTokenManager` & `AdminManager` into `Client` | P0 | ✅ DONE | Agent 1 (Client UI) | Mark LaPointe | Phase 2 | 2026-11-28 | 2026-11-29 | `300.5`, `300.6` | `src/client/client.h`, `src/client/client.cpp` | [Spec](#3007) | Feature-gated sync on connect/disconnect |
| 300.8 | Build `McpTokensSettingsPage` & `McpTokenCreateDlg` | P0 | ✅ DONE | Agent 1 (Client UI) | Mark LaPointe | Phase 2 | 2026-11-28 | 2026-11-29 | `300.7` | `src/qtui/settingspages/mcptokenssettingspage.*`, `mcptokencreatedlg.ui`, `settingspages.cmake`, `src/qtui/mainwin.cpp` | [Spec](#3008) | Token table, scopes, expiry, one-time reveal + JSON copy |
| 300.9 | Build Admin Management Menu & `AdminUsersSettingsPage` + `AdminUserEditDlg` | P0 | ✅ DONE | Agent 1 (Client UI) | Mark LaPointe | Phase 2 | 2026-11-28 | 2026-11-29 | `300.7` | `src/qtui/settingspages/adminuserssettingspage.*`, `adminusereditdlg.ui`, `settingspages.cmake`, `src/qtui/mainwin.cpp` | [Spec](#3009) | Admin menu, Human/Agent profiles, Make Admin, Channel locks |
| 300.10 | Build `McpDispatcher` (JSON-RPC 2.0 + 4-layer cold-start discovery) | P0 | ✅ DONE | Agent 2 (MCP Server) | Mark LaPointe | Phase 3 | 2026-11-28 | 2026-11-29 | `300.5` | `src/core/mcpdispatcher.h/.cpp` | [Spec](#30010) | `initialize` instructions, resources, prompts, `get_playbook` |
| 300.11 | Build `McpServer` (Streamable HTTP, TLS off loopback, `/healthz`, `--mcp-stdio`) | P0 | ✅ DONE | Agent 2 (MCP Server) | Mark LaPointe | Phase 3 | 2026-11-28 | 2026-11-29 | `300.10` | `src/core/mcpserver.h/.cpp`, `src/core/core.h/.cpp` | [Spec](#30011) | Mandatory bearer auth + TLS enforcement |
| 300.12 | Implement Read & Write Session Control Tools (`session_*`, `network_*`, `channel_*`, `message_send`, `backlog_*`) | P0 | ✅ DONE | Agent 2 (MCP Server) | Mark LaPointe | Phase 4 | 2026-11-28 | 2026-11-29 | `300.3`, `300.4`, `300.10` | `src/core/mcpdispatcher.cpp` | [Spec](#30012) | Enforces scopes, CRLF/NUL sanitization, AgentPolicy |
| 300.13 | Implement Admin Tools (`session_list`, `user_*`, `agent_policy_*`) + Dry-Run Confirm | P0 | ✅ DONE | Agent 2 (MCP Server) | Mark LaPointe | Phase 4 | 2026-11-28 | 2026-11-29 | `300.6`, `300.12` | `src/core/mcpdispatcher.cpp` | [Spec](#30013) | Two-step confirm token for `session_stop`, `user_delete` |
| 300.14 | Live-Transport & Multi-User Isolation Integration Tests | P0 | ✅ DONE | Antigravity | Mark LaPointe | Phase 5 | 2026-11-28 | 2026-11-29 | `300.11`, `300.13` | `tests/integration/mcplivetransporttest.cpp`, `tests/integration/CMakeLists.txt` | [Spec](#30014) | Real HTTP TCP client verifying auth, TLS refusal, isolation, channel lock |
| 300.15 | Add Miami Cyberpunk Client Theme (`miami-cyberpunk.qss`) | P1 | ✅ DONE | Antigravity | Mark LaPointe | Phase 2 | 2026-11-28 | 2026-11-28 | `300.0` | `data/stylesheets/miami-cyberpunk.qss`, `src/uisupport/uistyle.cpp`, `tests/common/uistyletest.cpp` | [Spec](#30015) | Synthwave indigo/neon-pink/cyan palette + opaque popups + UiStyle tests pass |

---

## 3.1.0 Phase 0 & Phase 1 Detailed Specifications

### 300.0 Preflight & Scanner Audit Gate {#3000}

**Exact Steps:**
1. Run `scan-selftest scanners` and `scan-selftest shape`.
2. Verify `gitleaks`, `bandit`, `semgrep`, `trivy`, `lizard`, and `cpd` all report `ok`.
3. If `sonarqube` reports down, start it with `sonarqube-ctl up` (or confirm remote `SCAN_REMOTE` config) and re-run `scan-selftest scanners`.
4. Before final sign-off of every phase, run `scan-gitleaks`, `scan-semgrep`, `scan-lizard`, and `scan-cpd` over modified files and ensure 0 findings and CCN <= 20 / NLOC <= 100 on all new functions.

**Acceptance Criteria:**
- [ ] `scan-selftest scanners` and `scan-selftest shape` pass.
- [ ] All newly added C++ functions stay under `lizard` complexity limits (`CCN <= 20`, `NLOC <= 100`) and have 0 `cpd` duplicate blocks.

### 300.1 Add `Quassel::Feature::McpTokenManagement` & CLI options {#3001}

**Exact Changes:**
1. In `src/common/quassel.h`, inside `enum class Feature : uint32_t`, append after `SkipIrcCaps`:
   ```cpp
   McpTokenManagement,  ///< Manage per-user MCP tokens, admin user management, and agent policies
   ```
2. In `src/common/quassel.cpp`, in the core CLI options block (right after `metrics-listen`), register:
   - `mcp` (bool), `mcp-port` (default `"4243"`), `mcp-listen` (default `"127.0.0.1,::1"`), `mcp-tls-cert`, `mcp-tls-key`, `mcp-stdio` (bool), `mcp-token-file`, `set-admin`, `unset-admin`.

**Acceptance Criteria:**
- [ ] `quasselcore --help` lists all new `--mcp*` and `--set-admin` / `--unset-admin` options.
- [ ] Existing 20 `ctest` targets still pass.

---

### 300.2 Add `AccountType`, `AgentPolicy`, `Core` admin & policy helpers {#3002}

**Exact Changes:**
1. Create `src/common/agentpolicy.h` and `src/common/agentpolicy.cpp` (register in `src/common/CMakeLists.txt`):
   - Define `enum class AccountType : uint8_t { Human = 0, Agent = 1 };`
   - Define `struct COMMON_EXPORT AgentPolicy` with fields from `0102` §1.1.0 (`allowedChannels`, `restrictToAllowedChannels`, `allowPrivateMessages`, `allowNetworkModification`, `allowChannelAdmin`, `readOnly`, `maxMessagesPerMinute`).
   - Implement `QVariantMap toVariantMap() const;` and `static AgentPolicy fromVariantMap(const QVariantMap& map);`
   - Implement `bool isChannelAllowed(const QString& networkName, const QString& channelName) const;`
     - Case-insensitive match against `allowedChannels`. Supports `"#channel"` (any network) and `"NetworkName:#channel"` (specific network). If `restrictToAllowedChannels == false`, returns `true`. If `restrictToAllowedChannels == true` and `allowedChannels` is empty, returns `false`.
2. In `src/core/core.h` and `src/core/core.cpp`:
   - Add `static bool isUserAdmin(UserId userId);` (checks `"IsAdmin"` setting; if no user in storage has `"IsAdmin"` set yet, lowest `UserId` defaults to admin).
   - Add `static bool setUserAdmin(UserId userId, bool isAdmin);` (refuses if `isAdmin && accountType(userId) == AccountType::Agent`; refuses if `!isAdmin` and `userId` is the only remaining admin).
   - Add `static AccountType accountType(UserId userId);` and `static bool setAccountType(UserId userId, AccountType type);` (if switching to `Agent` while `isUserAdmin(userId)` is true, refuses if last admin, otherwise clears `IsAdmin`).
   - Add `static AgentPolicy agentPolicy(UserId userId);` and `static void setAgentPolicy(UserId userId, const AgentPolicy& policy);`
   - In `Core::setupCore(...)`, after `addUser(adminUser, ...)`, call `setUserAdmin(adminUid, true)`.
   - Handle `--set-admin <user>` and `--unset-admin <user>` in `Core::initAsync()` (similar to `--change-userpass`).

**Acceptance Criteria (Red-Green TDD first in `tests/core/mcptokenmanagertest.cpp`):**
- [ ] `AgentPolicy::isChannelAllowed` matches `#ops` and `Libera:#ops` case-insensitively and denies `#secret` and empty allowlist.
- [ ] `Core::setUserAdmin` refuses promoting an `Agent` account and refuses demoting the last admin.

---

### 300.3 Add `SessionThread::invokeOnSession` & `Core` session lifecycle API {#3003}

**Exact Changes:**
1. In `src/core/sessionthread.h` and `src/core/sessionthread.cpp`:
   - Keep a `Worker* _worker{nullptr};` pointer on `SessionThread` and a `QMutex`/`QWaitCondition` for `_sessionInitialized`.
   - Add `bool invokeOnSession(std::function<void(CoreSession*)> fn, int timeoutMs = 5000);`:
     - If `!_sessionInitialized`, wait up to `timeoutMs` for `onSessionInitialized()`.
     - If `QThread::currentThread() == &_sessionThread`, call `fn(_worker->session())` directly.
     - Otherwise invoke via `QMetaObject::invokeMethod(_worker, [this, &fn]() { if (_worker->session()) fn(_worker->session()); }, Qt::BlockingQueuedConnection);`.
2. In `src/core/core.h` and `src/core/core.cpp`:
   - Expose `QList<UserId> activeSessionUsers() const;`
   - Expose `SessionThread* activeSession(UserId userId) const;`
   - Expose `SessionThread* ensureSession(UserId userId, bool restoreState = true);`
   - Expose `bool stopSession(UserId userId);` (calls `session->shutdown()` and removes from `_sessions`).

**Acceptance Criteria:**
- [ ] Calling `ensureSession(uid)` starts the thread and `invokeOnSession` safely reads `session->user() == uid` without racing initialization.
- [ ] Calling `stopSession(uid)` cleanly shuts down and removes `uid` from `activeSessionUsers()`.

---

### 300.4 Enforce `AgentPolicy` in `CoreSession` & `CoreNetwork` {#3004}

**Exact Changes:**
1. In `src/core/coresession.h/.cpp`:
   - Maintain a sliding-window `QQueue<qint64> _agentMsgTimestampsMs;` for rate limiting.
   - Add `bool checkAgentPolicyForInput(const BufferInfo& bufInfo, const QString& msg, QString* denialReason = nullptr);`
     - Returns `true` immediately if `Core::accountType(_user) == AccountType::Human`.
     - For `AccountType::Agent`, loads `Core::agentPolicy(_user)` and checks:
       1. `readOnly` -> deny.
       2. Query buffer (`BufferInfo::QueryBuffer`) or `/query` / `/msg` -> deny if `!allowPrivateMessages`.
       3. Channel buffer or `/join` / `/part` -> deny if `!policy.isChannelAllowed(netName, targetChannel)`.
       4. `/topic`, `/mode`, `/kick`, `/ban` -> deny if `!allowChannelAdmin`.
       5. `maxMessagesPerMinute > 0` -> prune timestamps older than 60,000 ms; if queue size >= limit, deny.
   - Call `checkAgentPolicyForInput` at the top of `CoreSession::msgFromClient`. If denied, emit `displayStatusMsg` with denial reason and return without sending to IRC.
   - In `createNetwork`, `removeNetwork`, `createIdentity`, `removeIdentity`: if `Agent` and `!policy.allowNetworkModification`, log warning and return without mutating.

**Acceptance Criteria:**
- [ ] Unit test verifies an `Agent` locked to `#ops` cannot send to `#general`, cannot DM when `allowPrivateMessages == false`, cannot `/topic` when `allowChannelAdmin == false`, and is throttled above `maxMessagesPerMinute`.

---

### 300.5 Implement `McpTokenManager`, `CoreMcpTokenManager`, & `McpTokenIndex` {#3005}

**Exact Changes:**
1. Create `src/common/mcptokenmanager.h/.cpp` (add to `src/common/CMakeLists.txt`):
   - Define `McpTokenScope` flags (`None=0`, `Read=1`, `Write=2`, `Admin=4`) and `McpTokenInfo` struct (`0210` §2.2.0).
   - `class COMMON_EXPORT McpTokenManager : public SyncableObject` with `SYNCABLE_OBJECT`, properties `mcpEnabled`, `mcpEndpointUrl`, `userIsAdmin`, `initTokens`/`initSetTokens`, `REQUEST` slots `requestCreateToken` & `requestRevokeToken`, and signals `tokenCreated`, `tokenCreateFailed`, `tokenRevoked`, `tokensUpdated`.
2. Create `src/core/mcptokenindex.h/.cpp` (add to `src/core/CMakeLists.txt`):
   - Thread-safe (`QReadWriteLock`) index across all users.
   - `void reloadFromStorage();`, `void reloadUser(UserId uid);`, `void removeUser(UserId uid);`
   - `std::optional<McpAuthContext> authenticate(const QString& rawBearerToken);`
     - Extracts 13-char prefix, looks up bucket, verifies salted SHA-256 with constant-time XOR compare, checks `!revoked` and `!expired`, updates `lastUsedAt` (throttled write to storage, e.g., at most once per 60s per token).
   - Static crypto helpers: `generateRawToken()`, `hashToken(salt, rawToken)`, `constantTimeEquals(a, b)`.
3. Create `src/core/coremcptokenmanager.h/.cpp` (add to `src/core/CMakeLists.txt`):
   - Instantiated inside `CoreSession` and registered with `_signalProxy->synchronize(_mcpTokenManager)`.
   - `requestCreateToken`: validates non-empty name, `scopes != 0`, strips/rejects `Admin` if `!Core::isUserAdmin(_userId)`, generates `qmcp_<64hex>`, persists salted SHA-256 via `Core::setUserSetting(_userId, "McpTokens", ...)`, reloads `Core::instance()->mcpTokenIndex()->reloadUser(_userId)`, emits `tokenCreated(...)` once with `rawToken`.
   - `requestRevokeToken`: marks `revoked = true`, saves, reloads index, emits `tokenRevoked`.
4. Instantiate `_mcpTokenIndex = new McpTokenIndex(this)` in `Core` and call `_mcpTokenIndex->reloadFromStorage()` in `Core::initAsync()`.

**Acceptance Criteria (Red-Green TDD in `tests/core/mcptokenmanagertest.cpp`):**
- [ ] Raw token starts with `qmcp_` and is 69 chars long; never stored in `UserSetting`.
- [ ] Valid token authenticates to correct `UserId` and `scopes`.
- [ ] Revoked token and expired token fail authentication (return `std::nullopt`).
- [ ] Non-admin user attempting to mint `Admin` scope is rejected.
- [ ] Offline user's token authenticates after `reloadFromStorage()`.

---

### 300.6 Implement `AdminManager` & `CoreAdminManager` (`SyncableObject`) {#3006}

**Exact Changes:**
1. Create `src/common/adminmanager.h/.cpp` (add to `src/common/CMakeLists.txt`):
   - `AdminUserInfo` struct (`0210` §2.3.0).
   - `class COMMON_EXPORT AdminManager : public SyncableObject` with `SYNCABLE_OBJECT`, `isAdmin()`, `users()`, `REQUEST` slots (`requestRefreshUsers`, `requestCreateUser`, `requestDeleteUser`, `requestSetUserAdmin`, `requestSetAccountType`, `requestSetAgentPolicy`, `requestRevokeAllUserTokens`, `requestStopUserSession`), and signals `usersUpdated`, `adminActionFailed`.
2. Create `src/core/coreadminmanager.h/.cpp` (add to `src/core/CMakeLists.txt`):
   - Instantiated inside `CoreSession` and synced via `_signalProxy->synchronize(_adminManager)`.
   - Every slot starts with: `if (!Core::isUserAdmin(_userId)) { emit adminActionFailed(tr("Forbidden: administrator privileges required.")); return; }`.
   - Implements user create/delete, admin promote/demote (using `Core::setUserAdmin` guards), profile type change, agent policy update, revoke all tokens, and stop session.

**Acceptance Criteria:**
- [ ] Non-admin `CoreAdminManager` returns empty user list and rejects every `request*` RPC.
- [ ] Admin `CoreAdminManager` can create a `Human` or `Agent` user, lock an `Agent` to `#ops`, promote another `Human` to admin, and cannot demote the last admin or delete itself.

---

## 3.2.0 Phase 2 Detailed Specifications

### 300.7 Wire `McpTokenManager` & `AdminManager` into `Client` {#3007}

**Exact Changes:**
1. In `src/client/client.h` and `src/client/client.cpp`:
   - Add `_mcpTokenManager` and `_adminManager` members + static accessors `Client::mcpTokenManager()` and `Client::adminManager()`.
   - In `Client::clientConnected()`, when `isCoreFeatureEnabled(Quassel::Feature::McpTokenManagement)`, allocate and `p->synchronize(...)` both managers.
   - In `Client::disconnectFromCore()`, `deleteLater()` and null both pointers.

**Acceptance Criteria:**
- [ ] Headless sync test (`HeadlessSyncTest` / new sync test) connects client to core and receives synced `McpTokenManager` and `AdminManager` state.

---

### 300.8 Build `McpTokensSettingsPage` & `McpTokenCreateDlg` {#3008}

**Exact Changes:**
1. Create `src/qtui/settingspages/mcptokenssettingspage.h`, `.cpp`, `.ui` and `src/qtui/settingspages/mcptokencreatedlg.ui`.
2. Add `mcptokens` to `SETTINGSPAGES` and `mcptokencreatedlg.ui` to `SP_FORMS` in `src/qtui/settingspages/settingspages.cmake`.
3. Register `dlg->registerSettingsPage(new McpTokensSettingsPage(dlg));` in `MainWin::showSettingsDlg()` (`src/qtui/mainwin.cpp`).
4. Follow every label & UX rule in `0210` §2.5.0:
   - Button & dialog title both say `Create MCP token`.
   - Columns: `Status`, `Name`, `Prefix`, `Scopes`, `Created`, `Last used` (`Not yet`), `Expires` (`Does not expire`), `Action` (`Revoke`).
   - One-time token reveal with inline eye-icon show/hide, `Copy` / `Copied` button, and dynamic JSON config snippet using `mcpTokenManager()->mcpEndpointUrl()`.

**Acceptance Criteria:**
- [ ] GUI unit test (`tests/integration/mcptokenssettingspagetest.cpp`) verifies table rendering, `Not yet` / `Does not expire` formatting, `Admin` checkbox hidden for non-admin users, and `Create MCP token` flow.

---

### 300.9 Build Admin Management Menu & `AdminUsersSettingsPage` + `AdminUserEditDlg` {#3009}

**Exact Changes:**
1. Create `src/qtui/settingspages/adminuserssettingspage.h`, `.cpp`, `.ui` and `src/qtui/settingspages/adminusereditdlg.ui`.
2. Add `adminusers` to `SETTINGSPAGES` and `adminusereditdlg.ui` to `SP_FORMS` in `src/qtui/settingspages/settingspages.cmake`.
3. In `src/qtui/mainwin.h` and `src/qtui/mainwin.cpp`:
   - Add action `"AdminUsers"` (`tr("Manage &Users & Agents...")`) in the Settings menu (and visible ONLY when `Client::adminManager() && Client::adminManager()->isAdmin()`).
   - Register `new AdminUsersSettingsPage(dlg)` in `MainWin::showSettingsDlg()` under `tr("Administration")`.
4. Implement `AdminUserEditDlg` per `0210` §2.6.0:
   - Profile type (`Human` / `Agent`), `Grant administrator privileges` (auto-unchecked and disabled for `Agent`), password field with eye-icon show/hide on create.
   - Agent Lockdown Policy group box: `Restrict to allowed channels`, `Allowed channels` list + Add/Remove, `Allow private messages`, `Allow network and identity changes`, `Allow channel topic and mode changes`, `Read-only mode`, `Max outbound messages per minute`.

**Acceptance Criteria:**
- [ ] Menu action hidden for non-admin users, visible for admin users.
- [ ] Selecting `Agent` disables `Grant administrator privileges` and enables the Agent Lockdown Policy group box.

---

## 3.3.0 Phase 3 Detailed Specifications

### 300.10 Build `McpDispatcher` (JSON-RPC 2.0 + 4-layer cold-start discovery) {#30010}

**Exact Changes:**
1. Create `src/core/mcpdispatcher.h` and `src/core/mcpdispatcher.cpp` (add to `src/core/CMakeLists.txt`).
2. `QJsonObject handleRequest(const McpAuthContext& auth, const QJsonObject& req, bool* isNotification = nullptr);`
3. Implement:
   - `initialize`: returns `protocolVersion: "2025-03-26"`, `capabilities: { tools: {}, resources: {}, prompts: {} }`, `serverInfo: { name: "quasselcore-mcp", version: ... }`, and `instructions` string (`0200` §2.4.0).
   - `notifications/initialized`: sets `*isNotification = true`, returns empty object.
   - `ping`: returns `{}`.
   - `resources/list` & `resources/read`: `quassel://playbook`, `quassel://session/state`.
   - `prompts/list` & `prompts/get`: `triage_unread`, `join_and_announce`.
   - `tools/list`: returns all tools visible to the caller's scopes (filtering out `Admin` tools for non-admin tokens).
   - `tools/call`: validates input strings (no `\r`, `\n`, `\0`), checks scopes, resolves `effectiveUserId` (enforcing `target_user` admin gate), logs audit line (never raw token), dispatches to tool handler.

**Acceptance Criteria (Red-Green TDD in `tests/core/mcpprotocoltest.cpp`):**
- [ ] `initialize` returns non-empty `instructions` and all 3 capabilities (`tools`, `resources`, `prompts`).
- [ ] `resources/read` for `quassel://playbook` and `tools/call` for `get_playbook` both return the playbook.
- [ ] Malformed JSON-RPC returns `-32600` / `-32601` / `-32602`.
- [ ] CRLF or NUL in any string parameter returns `-32602`.

---

### 300.11 Build `McpServer` (Streamable HTTP, TLS off loopback, `/healthz`, `--mcp-stdio`) {#30011}

**Exact Changes:**
1. Create `src/core/mcpserver.h` and `src/core/mcpserver.cpp` (add to `src/core/CMakeLists.txt`).
2. `bool startListening();`
   - Parses `--mcp-listen` and `--mcp-port`.
   - For every listen address: if `!addr.isLoopback()`, verify TLS cert and key load cleanly; if missing or invalid, log critical error and **return `false`** (refuse to start).
   - Supports both IPv4 and IPv6 listeners (`QTcpServer` for loopback, `QSslServer` / `SslServer` when TLS is configured).
3. HTTP parser (modeled cleanly on `MetricsServer`, with `1 MiB` body cap and `30 s` idle timeout):
   - `GET /healthz` -> unauthenticated `200 OK` / `503` minimal JSON (`0100` §1.4.0).
   - All other paths -> extract `Authorization: Bearer <token>`, authenticate via `Core::instance()->mcpTokenIndex()->authenticate(...)`; on failure return `401 Unauthorized` + `WWW-Authenticate: Bearer`.
   - `POST /mcp` -> parse JSON, invoke `McpDispatcher::handleRequest`, set `Mcp-Session-Id` on `initialize`, return `200 OK` (`application/json`) or `202 Accepted` for notifications.
   - `GET /mcp` -> SSE stream if `Accept: text/event-stream`, else `405`.
   - `DELETE /mcp` -> terminate `Mcp-Session-Id`, return `204`.
4. `bool startStdio();` for `--mcp-stdio`:
   - Reads token from `QUASSEL_MCP_TOKEN` or `--mcp-token-file`; exits non-zero if missing/invalid.
   - Reads newline-delimited JSON from `stdin`, writes JSON responses to `stdout`.
5. Wire `_mcpServer` into `Core::initAsync()` when `--mcp` or `--mcp-stdio` is set, and expose `mcpEnabled()` / `mcpEndpointUrl()` on `Core` for `CoreMcpTokenManager`.

**Acceptance Criteria:**
- [ ] Binding `0.0.0.0` without TLS certs fails and returns `false`.
- [ ] `GET /healthz` returns `200` without auth; `POST /mcp` without auth returns `401`.

---

## 3.4.0 Phase 4 Detailed Specifications

### 300.12 Implement Read & Write Session Control Tools {#30012}

Implement tools 1–19 in `src/core/mcpdispatcher.cpp` per `0200` §2.7.0:
- Read tools (`Scope::Read`): `session_get_state`, `network_list`, `channel_list`, `channel_users`, `backlog_get`, `buffer_activity_get`, `identity_list` (redacting SSL keys/passwords).
- Write tools (`Scope::Write`): `session_start`, `session_stop` (dry-run), `set_away`, `network_connect`, `network_disconnect`, `channel_join`, `channel_part`, `channel_set_topic`, `message_send` (plain text via `/say`), `buffer_mark_read`.
- Every tool checks `AgentPolicy` when `Core::accountType(effectiveUserId) == AccountType::Agent`.
- Every `buffer_id` lookup uses `Core::getBufferInfo(effectiveUserId, BufferId(id))` and returns `-32003` / `-32602` if invalid/not owned.

---

### 300.13 Implement Admin Tools & Dry-Run Confirm {#30013}

Implement tools 20–25 in `src/core/mcpdispatcher.cpp` per `0200` §2.7.0:
- `session_list`, `user_list`, `user_create`, `user_delete` (dry-run), `user_set_admin`, `agent_policy_get`, `agent_policy_set`.
- Implement dry-run `ConfirmTokenStore` (60s TTL, single-use, bound to `{tokenId, toolName, canonicalArgsHash}`) for `session_stop` and `user_delete`.

---

## 3.5.0 Phase 5 Detailed Specifications

### 300.14 Live-Transport & Multi-User Isolation Integration Tests {#30014}

Create `tests/integration/mcplivetransporttest.cpp` and register in `tests/integration/CMakeLists.txt`. See [0400-Quassel-MCP-Testing.md](0400-Quassel-MCP-Testing.md) for the exact test matrix.

---

### 300.15 Add Miami Cyberpunk Client Theme (`miami-cyberpunk.qss`) {#30015}

**Exact Changes:**
1. Create `data/stylesheets/miami-cyberpunk.qss` using `data/stylesheets/dark.qss` as structural template with the Miami Cyberpunk palette (`0210` §2.7.0): deep midnight indigo surfaces (`#0b0618` / `#120924` / `#1a0f33`), electric neon pink (`#ff2a85`), electric cyan (`#00f0ff`), sunset gold (`#ffb84d`), neon mint (`#00ffa3`), crisp `#f0eaff` text, 16 high-contrast sender colors, and solid opaque backgrounds on all menus, combo popups, and tooltips.
2. In `src/uisupport/uistyle.cpp`:
   - Add `{QStringLiteral("miami-cyberpunk"), QCoreApplication::translate("UiStyle", "Miami Cyberpunk"), QStringLiteral("stylesheets/miami-cyberpunk.qss")}` to `UiStyle::availableThemes()`.
   - Add `"miami-cyberpunk"` resolution in `UiStyle::loadStyleSheet()` (or resolve dynamically via `availableThemes()`).
3. In `tests/common/uistyletest.cpp` (Red-Green TDD first):
   - Verify `UiStyle::availableThemes()` includes `"miami-cyberpunk"`.
   - Verify `miami-cyberpunk.qss` parses cleanly with `QssParser` and applies without errors.

**Acceptance Criteria:**
- [ ] `"Miami Cyberpunk"` appears in View -> Theme menu and Appearance Settings -> Theme dropdown.
- [ ] `ctest --test-dir build --output-on-failure -R UiStyleTest` passes.

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial granular task table for implementing agents |

**Last Updated:** 2026-11-28 23:14 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
