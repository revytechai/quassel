# Quassel MCP — Threat Model

**Document ID:** QUASSEL-MCP-0101
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

1.0.0  Assets to Protect
1.1.0  Threat Matrix & Mitigations

---

## 1.0.0 Assets to Protect

1. **Multi-user IRC messages & private queries** stored in Quassel's SQLite/PostgreSQL backlog.
2. **User IRC sessions & identities** (nickserv credentials, SASL keys, channel ops).
3. **Quassel Core user accounts** (`quasseluser` table) and MCP bearer tokens.
4. **Core process stability** (preventing OOM, deadlocks on `SessionThread`, or unauthenticated exposure).

---

## 1.1.0 Threat Matrix & Mitigations

| ID | Threat | Attack Vector | Mitigation |
|----|--------|---------------|------------|
| T1 | **Cross-tenant data leakage** | User A passes `target_user: "bob"` or Bob's `bufferId` / `networkId` | Every non-admin token ignores `target_user` (or returns `403`). Every storage/session query binds strictly to `effectiveUserId`; `Core::getBufferInfo(effectiveUserId, bufferId)` verifies ownership. |
| T2 | **Scope escalation (read-only agent mutating IRC)** | Prompt injection causes a read-only agent to call `message_send` or `channel_part` | Tool dispatcher checks token's `scopes` bitmask before dispatch. Read-only tokens (`Scope::Read`) receive `-32003 Forbidden` on any `Write` or `Admin` tool. |
| T3 | **Privilege escalation via client RPC** | Non-admin user crafts a SignalProxy `requestCreateToken` with `Admin` scope | `CoreMcpTokenManager::requestCreateToken` checks `Core::isUserAdmin(_userId)` server-side and strips/rejects `Scope::Admin` for non-admin users. |
| T4 | **IRC command / CRLF injection** | Agent passes `"hello\r\nPART #ops"` or `"/quote KILL ..."` to `message_send` | Boundary validator rejects `\r`, `\n`, `\0` in all string parameters. `message_send` uses `/say` or direct `PRIVMSG` rather than evaluating leading `/` as IRC commands. |
| T5 | **Plaintext token theft from DB / logs** | Attacker reads `quassel-storage.sqlite` or `quasselcore.log` | Only salted SHA-256 digests and 13-char prefixes are persisted; raw tokens are never logged. |
| T6 | **Accidental cleartext exposure on LAN/WAN** | Operator sets `--mcp-listen 0.0.0.0` without TLS certs | `McpServer::startListening()` refuses to bind any non-loopback address without valid TLS cert + key. |
| T7 | **Accidental destructive action by an agent** | Agent calls `user_delete` or `network_remove` in a single hallucinated turn | Destructive tools require a two-step dry-run + `confirm_token` bound to `{tool, userId, targetId, expiry(60s)}`. |
| T8 | **Timing side-channel on token verification** | Attacker measures comparison time across token bytes | Fixed-length 32-byte constant-time XOR comparison on SHA-256 digests. |
| T9 | **HTTP DoS / oversized payloads** | Client streams gigabytes to `/mcp` | Hard `1 MiB` body cap and per-connection read timeout (`30 s`) disconnect abusive sockets. |

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial threat model |

**Last Updated:** 2026-11-28 23:10 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
