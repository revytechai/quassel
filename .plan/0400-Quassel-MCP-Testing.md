# Quassel MCP — Testing & Verification Plan (Red-Green TDD)

**Document ID:** QUASSEL-MCP-0400
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

4.0.0  Testing Discipline
4.1.0  Unit Test Suites (`tests/core/`)
4.2.0  Client UI & Sync Tests (`tests/integration/`)
4.3.0  Live-Transport & Multi-User Isolation Suite (`McpLiveTransportTest`)
4.4.0  Verification Evidence Checklist

---

## 4.0.0 Testing Discipline

- **Red-Green TDD**: Write each test case below **before** implementing the corresponding production code. Confirm the test fails first, then implement until green.
- **No permissive fakes**: Live-transport tests must start a real `McpServer` bound to `127.0.0.1` on an ephemeral port (`port = 0`) and send real HTTP/1.1 requests over `QTcpSocket` / `QNetworkAccessManager`.
- **100% pass requirement**: All 20 baseline tests + all 5 new MCP test suites must pass in `ctest --test-dir build --output-on-failure`.

---

## 4.1.0 Unit Test Suites (`tests/core/`)

### 1. `McpTokenManagerTest` (`tests/core/mcptokenmanagertest.cpp`)
- `TokenGenerationAndHashing`: Generated token starts with `qmcp_`, length 69, unique across calls; salted SHA-256 verifies raw token and rejects 1-bit flip; raw token is never present in serialized `UserSetting`.
- `ExpiryAndRevocation`: Expired token returns `std::nullopt`; revoked token returns `std::nullopt`; `"Does not expire"` (invalid `QDateTime`) remains valid.
- `AdminGuardRules`: Non-admin user cannot mint `Scope::Admin` token; `Agent` account cannot be granted admin; last remaining admin cannot be demoted.
- `AgentPolicyChannelMatching`:
  - `restrictToAllowedChannels = true`, `allowedChannels = {"#ops", "Libera:#ci"}` -> allows `#OPS`, `Libera:#ci`; denies `#general`, `OFTC:#ci`.
  - `restrictToAllowedChannels = true`, `allowedChannels = {}` -> denies all channels.
  - `restrictToAllowedChannels = false` -> allows all channels.
- `AgentPolicyEnforcementInCoreSession`:
  - `readOnly = true` blocks `message_send`.
  - `allowPrivateMessages = false` blocks query buffers and `/query`.
  - `allowChannelAdmin = false` blocks `/topic`, `/mode`, `/kick`, `/ban`.
  - `maxMessagesPerMinute = 2` allows 2 messages and rejects the 3rd within 60s.
- `OfflineUserTokenIndex`: Reloading index from SQLite storage authenticates a token belonging to a user with no active `SessionThread`.

### 2. `McpProtocolTest` (`tests/core/mcpprotocoltest.cpp`)
- `InitializeColdStartDiscovery`: Returns `protocolVersion`, non-empty `instructions`, and `capabilities` containing `tools`, `resources`, `prompts`.
- `FourLayerDiscovery`:
  - `resources/list` includes `quassel://playbook` and `quassel://session/state`.
  - `resources/read` returns markdown playbook.
  - `prompts/list` includes `triage_unread` and `join_and_announce`.
  - `tools/call` on `get_playbook` returns matching markdown.
- `BoundaryValidation`:
  - Rejects `\r`, `\n`, `\0` in `channel`, `topic`, `text`, `username` with `-32602`.
  - Rejects malformed JSON-RPC (`-32600`), unknown method (`-32601`).
- `ScopeFiltering`:
  - `tools/list` for a `Read`-only token hides `Admin` tools.
  - `tools/call` on `message_send` with a `Read`-only token returns `-32003 Forbidden`.
- `DryRunConfirmFlow`:
  - Calling `user_delete` without `confirm_token` returns `dry_run: true` + `confirm_token` and does NOT delete the user.
  - Calling `user_delete` with a wrong `confirm_token` fails (`-32602`).
  - Calling `user_delete` with the valid `confirm_token` succeeds once; replaying the same token fails.

### 3. `McpSessionToolsTest` (`tests/core/mcpsessiontoolstest.cpp`)
- `SessionLifecycle`: `session_start` spins up `SessionThread`; `session_get_state` returns networks/buffers; `session_stop` (with dry-run confirm) shuts it down.
- `MessageSendPlainTextOnly`: Passing `"/part #ops"` to `message_send` sends literal text via `/say /part #ops` and does NOT part the channel.
- `BacklogOwnership`: User A cannot read User B's `buffer_id` via `backlog_get` (`-32003` / `-32602`).

---

## 4.2.0 Client UI & Sync Tests (`tests/integration/`)

### 4. `McpTokensSettingsPageTest` (`tests/integration/mcptokenssettingspagetest.cpp`)
- `TokenTableFormatting`: Verifies `Not yet` for unused `lastUsedAt`, `Does not expire` for invalid `expiresAt`, and human-readable scope names (`Read, Write`).
- `CreateDialogAdminCheckbox`: `Admin` scope checkbox is hidden/disabled when `userIsAdmin == false` and enabled when `userIsAdmin == true`.
- `AdminUsersPageVisibility`: Admin menu action and `AdminUsersSettingsPage::isSelectable()` are `false` for regular users and `true` for admins.
- `AgentProfileLocksAdminCheckbox`: Selecting `Profile type = Agent` in `AdminUserEditDlg` unchecks and disables `Grant administrator privileges` and enables the Agent Lockdown Policy controls.

---

## 4.3.0 Live-Transport & Multi-User Isolation Suite (`McpLiveTransportTest`)

### 5. `McpLiveTransportTest` (`tests/integration/mcplivetransporttest.cpp`)
Spins up a real Core (SQLite in temp dir) + `McpServer` listening on `127.0.0.1:0` with 3 users:
- `alice` (`Human`, `Admin`)
- `bob` (`Human`, non-admin)
- `bot1` (`Agent`, locked to `#ops`, `allowPrivateMessages = false`, `maxMessagesPerMinute = 2`)

Tests executed over real TCP/HTTP:
1. `HealthzUnauthenticated`: `GET /healthz` without `Authorization` header returns `200 OK` with `{"status":"ok",...}`.
2. `AuthRequiredOnLoopback`: `POST /mcp` with no header, malformed header, or wrong token returns `401 Unauthorized`.
3. `TlsRequiredOffLoopback`: Attempting `McpServer::startListening()` on `0.0.0.0` without TLS cert+key returns `false` and does not bind.
4. `OversizedBodyRejected`: `POST /mcp` with > 1 MiB body returns `413 Payload Too Large`.
5. `FullHandshakeAndDiscovery`: `POST /mcp` (`initialize` -> captures `Mcp-Session-Id`, `notifications/initialized` -> `202`, `tools/list`, `resources/read`, `prompts/list`, `DELETE /mcp` -> `204`).
6. `MultiUserCrossTenantIsolation`:
   - `bob`'s token calling `session_get_state` with `target_user: "alice"` returns `-32003 Forbidden`.
   - `alice`'s `Admin` token calling `session_list` sees `alice`, `bob`, and `bot1`, and can call `agent_policy_set` to update `bot1`'s allowed channels live.
7. `AgentChannelLockLive`:
   - `bot1`'s token can call `channel_list` / `backlog_get` for `#ops`, and receives `-32003 Forbidden` for `#secret`.
   - After `alice` updates `bot1`'s `agent_policy_set` to add `#alerts`, `bot1` is immediately allowed on `#alerts`.
8. `RevokedTokenImmediateRejection`: After revoking `bob`'s token, the very next `POST /mcp` with that token returns `401 Unauthorized`.

---

## 4.4.0 Verification Evidence Checklist

Before declaring the project complete, record output of:
```sh
cmake --build build -j$(nproc 2>/dev/null || sysctl -n hw.ncpu)
ctest --test-dir build --output-on-failure
```
Confirm **25/25** (20 existing + 5 new) test targets pass with 0 failures.

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial Red-Green TDD & live-transport verification plan |

**Last Updated:** 2026-11-28 23:14 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
