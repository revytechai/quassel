# Quassel MCP — Access Control & Multi-User ACLs

**Document ID:** QUASSEL-MCP-0102
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

1.0.0  Multi-User Admin Designation in Quassel Core
1.1.0  Account Profile Types (`Human` vs `Agent`) & Lockdown Policies
1.2.0  Token Scopes
1.3.0  Per-Tool Authorization Matrix
1.4.0  Dry-Run & Confirm-Token Protocol for Destructive Tools

---

## 1.0.0 Multi-User Admin Designation in Quassel Core

Quassel's `quasseluser` table does not currently have an `is_admin` column. To avoid a breaking SQL schema migration while providing deterministic multi-user administration:

1. **Persistence**: Store boolean user setting `"IsAdmin"` via `Core::setUserSetting(userId, "IsAdmin", true/false)`.
2. **Default bootstrap rule**:
   - During `Core::setupCore(...)`, the initial `adminUser` is explicitly marked `Core::setUserSetting(adminUserId, "IsAdmin", true)`.
   - For existing databases that predate this feature: if **no** user has `"IsAdmin"` set, `UserId(1)` (the lowest existing user ID) is treated as admin, or the operator can explicitly set/unset admin status via CLI:
     - `quasselcore --set-admin <username>`
     - `quasselcore --unset-admin <username>`
3. **Helper API on `Core`**:
   - `static bool isUserAdmin(UserId userId);`
   - `static bool setUserAdmin(UserId userId, bool isAdmin);`
     - **Safety guard 1**: Refuses (`returns false`) to grant admin to an `AccountType::Agent` user.
     - **Safety guard 2**: Refuses (`returns false`) to demote the **last remaining admin** in storage so the server can never become admin-less.
4. **Enforcement**:
   - Only users where `Core::isUserAdmin(userId) == true` may mint tokens containing `McpTokenScope::Admin` or access the Client Admin Management UI / `CoreAdminManager` RPCs.
   - Even if a token has `Admin` stored from earlier, if the owning user's `IsAdmin` flag is later revoked, `Admin` privileges are denied at request time.

---

## 1.1.0 Account Profile Types (`Human` vs `Agent`) & Lockdown Policies

Every Quassel user account has an explicit profile type stored via `Core::setUserSetting(userId, "AccountType", ...)`:

```cpp
enum class AccountType : uint8_t {
    Human = 0,  // Default for all existing and newly created human accounts
    Agent = 1,  // AI agent / bot account with server-enforced lockdown policies
};
```

For `AccountType::Agent` accounts, an `AgentPolicy` struct is persisted via `Core::setUserSetting(userId, "AgentPolicy", QVariantMap)` and enforced **server-side** at both the **MCP Dispatcher** AND **`CoreSession` / `CoreNetwork`** layers (so an agent cannot bypass locks via raw IRC commands or a regular Quassel client):

```cpp
struct COMMON_EXPORT AgentPolicy {
    QStringList allowedChannels;          // Exact channel names (e.g. "#ops") or "NetworkName:#channel"; case-insensitive match. Empty = NO channels allowed when locked!
    bool restrictToAllowedChannels{true}; // When true, agent may ONLY read/join/send in allowedChannels
    bool allowPrivateMessages{false};     // Deny /query and PRIVMSG to individual nicks when false
    bool allowNetworkModification{false}; // Deny createNetwork/removeNetwork/createIdentity/removeIdentity
    bool allowChannelAdmin{false};        // Deny /topic, /mode, /kick, /ban
    bool readOnly{false};                 // Instant kill-switch: blocks all outbound IRC writes
    int maxMessagesPerMinute{20};         // Sliding-window outbound PRIVMSG rate limit (0 = unlimited)
};
```

### Enforcement Points (Defense in Depth)
1. **MCP Layer (`McpDispatcher`)**:
   - `backlog_get`, `channel_list`, `channel_users`, `buffer_activity_get`: When `restrictToAllowedChannels == true`, filter results to `allowedChannels` only and return `-32003 Forbidden` if a disallowed `buffer_id` or `channel` is explicitly requested.
   - `channel_join`, `channel_part`: Return `-32003 Forbidden` if channel is not in `allowedChannels`.
   - `channel_set_topic`: Return `-32003 Forbidden` if `!allowChannelAdmin` or channel not in `allowedChannels`.
   - `message_send`: Return `-32003 Forbidden` if `readOnly`, if target is a query buffer and `!allowPrivateMessages`, if target channel not in `allowedChannels`, or `-32004 Rate Limited` if `maxMessagesPerMinute` exceeded.
2. **CoreSession / IRC Layer (`CoreSession::msgFromClient`, `createNetwork`, `removeNetwork`, `createIdentity`, `removeIdentity`)**:
   - Enforces the exact same `AgentPolicy` check so even if an agent connects via SignalProxy instead of MCP, locks still hold.

---

## 1.2.0 Token Scopes

Define a Qt flags enum in `src/common/mcptokenmanager.h`:

```cpp
enum class McpTokenScope : uint32_t {
    None  = 0x00,
    Read  = 0x01,  // Inspect own session, networks, channels, users, backlog, activity
    Write = 0x02,  // Connect/disconnect networks, join/part channels, topic, away, send messages, mark read
    Admin = 0x04,  // Multi-user administration (list/create/delete users, list all sessions, act on target_user)
};
Q_DECLARE_FLAGS(McpTokenScopes, McpTokenScope)
```

- A token MUST have at least one scope (`scopes != None`).
- `Write` does not automatically imply `Read` unless both flags are selected (UI defaults `Read` checked when `Write` is checked, or both selectable).
- `Admin` can only be granted if `Core::isUserAdmin(userId)` is true.

---

## 1.2.0 Per-Tool Authorization Matrix

| Tool Name | Required Scope | Accepts `target_user`? | Destructive (Dry-Run)? |
|---|---|---|---|
| `get_playbook` | Any valid token (`Read \| Write \| Admin`) | No | No |
| `session_get_state` | `Read` | Admin only | No |
| `network_list` | `Read` | Admin only | No |
| `channel_list` | `Read` | Admin only | No |
| `channel_users` | `Read` | Admin only | No |
| `backlog_get` | `Read` | Admin only | No |
| `buffer_activity_get` | `Read` | Admin only | No |
| `identity_list` | `Read` | Admin only | No |
| `session_start` | `Write` | Admin only | No |
| `session_stop` | `Write` | Admin only | **Yes** |
| `set_away` | `Write` | Admin only | No |
| `network_connect` | `Write` | Admin only | No |
| `network_disconnect` | `Write` | Admin only | No |
| `channel_join` | `Write` | Admin only | No |
| `channel_part` | `Write` | Admin only | No |
| `channel_set_topic` | `Write` | Admin only | No |
| `message_send` | `Write` | Admin only | No |
| `buffer_mark_read` | `Write` | Admin only | No |
| `session_list` | `Admin` | N/A (all users) | No |
| `user_list` | `Admin` | N/A | No |
| `user_create` | `Admin` | N/A | No |
| `user_delete` | `Admin` | N/A | **Yes** |

**Target User Resolution Rule**:
- If `target_user` is omitted or empty: `effectiveUserId = auth.userId`.
- If `target_user` is provided and resolves to a different `UserId`:
  - Require `auth.scopes.testFlag(McpTokenScope::Admin)` AND `Core::isUserAdmin(auth.userId)`.
  - Otherwise return JSON-RPC error `-32003` (`"Forbidden: admin scope required to operate on another user"`).

---

## 1.3.0 Dry-Run & Confirm-Token Protocol for Destructive Tools

Applies to: `session_stop`, `user_delete`.

1. **First call (no `confirm_token` argument)**:
   - Server does **not** mutate state.
   - Server generates a random one-time `confirm_token` (128-bit hex) stored in an in-memory map on `McpServer` bound to `{tokenId, toolName, canonicalArgsHash, expiresAt = now + 60s}`.
   - Server returns a tool result with `dry_run: true`, a human-readable summary of what will be affected, and `confirm_token: "<hex>"`.
2. **Second call (with `confirm_token`)**:
   - Server verifies the `confirm_token` exists, is not expired, matches the same `tokenId`, same `toolName`, and identical `canonicalArgsHash`.
   - Removes the token (single-use) and executes the operation.
   - If mismatched or expired, returns `-32602` (`"Invalid or expired confirm_token; re-run without confirm_token to obtain a fresh dry-run"`).

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial access control & multi-user ACL spec |

**Last Updated:** 2026-11-28 23:10 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
