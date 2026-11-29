# Quassel MCP — Security Overview

**Document ID:** QUASSEL-MCP-0100
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

1.0.0  Security Posture
1.1.0  Bearer Authentication (Always Required)
1.2.0  Mandatory TLS Off Loopback
1.3.0  Cryptographic Token Generation & Storage
1.4.0  `/healthz` Endpoint Contract
1.5.0  Boundary Validation & IRC Injection Defense
1.6.0  Audit Logging

---

## 1.0.0 Security Posture

Quassel Core is a multi-user IRC bouncer holding long-lived IRC credentials, private messages, and user accounts. Exposing an MCP interface turns Quassel Core into an agent-callable control plane. Every rule in `skills/mcp-streamable-http` and `application_guidelines/AGENTS.md` is enforced in code — fail closed on every ambiguity.

---

## 1.1.0 Bearer Authentication (Always Required)

- **No unauthenticated mode**: Every MCP path (`/mcp` and any sub-path) requires `Authorization: Bearer <token>` — **including on `127.0.0.1` and `::1`**.
- **Fail closed**: If the token store is empty, uninitialized, or the header is missing/malformed/expired/revoked, respond with HTTP `401 Unauthorized` and JSON-RPC error / `WWW-Authenticate: Bearer`.
- **Stdio mode (`--mcp-stdio`)**: Reads the bearer token from `--mcp-token-env` (default `QUASSEL_MCP_TOKEN`) or `--mcp-token-file` (mode `0600`). Refuses to start if no valid token is supplied. Never accepts an unauthenticated stdio session.

---

## 1.2.0 Mandatory TLS Off Loopback

- Loopback addresses are strictly `QHostAddress::isLoopback()` (`127.0.0.1/8` and `::1`).
- `0.0.0.0`, `::`, empty host, and any LAN/public IP are **non-loopback**.
- If any configured `--mcp-listen` address is non-loopback:
  - Both TLS certificate and TLS private key MUST be present and valid (reusing `--ssl-cert`/`--ssl-key` or `--mcp-tls-cert`/`--mcp-tls-key`).
  - If either cert or key is missing, unreadable, or invalid, `McpServer::startListening()` **MUST refuse to listen, log a critical error, and return `false`**. Never fall back to plaintext HTTP off loopback.
- On loopback (`127.0.0.1`, `::1`), plaintext HTTP is permitted (and default), while bearer auth remains mandatory.

---

## 1.3.0 Cryptographic Token Generation & Storage

- **Token format**: `qmcp_<64 lowercase hex chars>` (256 bits of entropy from `QRandomGenerator::system()`).
- **Display prefix**: First 13 characters (`qmcp_` + 8 hex chars, e.g. `qmcp_9f2a4c1b`). Used in UI tables and audit logs; never reveals enough entropy to guess the secret.
- **Storage at rest**:
  - Generate a random 16-byte per-token salt (`saltHex`).
  - Compute `digest = SHA-256(saltBytes || rawTokenUtf8)`.
  - Persist `{id, name, prefix, saltHex, digestHex, scopes, createdAt, expiresAt, lastUsedAt, revoked}` via `Core::setUserSetting(userId, "McpTokens", ...)`.
  - **Never persist `rawToken`**. Return `rawToken` exactly once over the authenticated SignalProxy RPC to the requesting client.
- **Verification**:
  - Look up candidate records by `prefix` (O(1) hash map bucket in memory), compute `SHA-256(salt || presentedToken)`, and verify with a constant-time byte comparison loop.
  - Reject if `revoked == true` or (`expiresAt.isValid() && QDateTime::currentDateTimeUtc() >= expiresAt`).

---

## 1.4.0 `/healthz` Endpoint Contract

- `GET /healthz` is the **only** HTTP path exempted from bearer authentication.
- Answered directly by `McpServer` (never static).
- Checks `Core::isConfigured()` and storage readiness under a short bounded check (no blocking IRC I/O).
- **Minimal unauthenticated response**:
  - Healthy (`200 OK`): `{"status":"ok","service":"quasselcore-mcp","version":"<quasselVersion>"}`
  - Unhealthy (`503 Service Unavailable`): `{"status":"unavailable","service":"quasselcore-mcp"}`
  - Never expose internal DB errors, user counts, hostnames, or stack traces on `/healthz`.

---

## 1.5.0 Boundary Validation & IRC Injection Defense

- **HTTP body size cap**: Reject HTTP request bodies larger than `1 MiB` (`1048576` bytes) with `413 Payload Too Large` to prevent memory exhaustion.
- **Strict JSON-RPC 2.0 validation**: Reject malformed JSON (`-32700`), missing `jsonrpc: "2.0"` or `method` (`-32600`), unknown methods (`-32601`), invalid params (`-32602`).
- **IRC CRLF / NUL stripping**: Reject any input containing `\r`, `\n`, or `\0` in `channel`, `topic`, `nick`, `key`, `reason`, or `message` parameters with `-32602 Invalid params`.
- **Plain message vs IRC command separation**:
  - `message_send` sends plain text only. If `text` starts with `/`, prefix or send via `CoreNetwork::putCmd("PRIVMSG", ...)` (or escape `/say`) so untrusted text cannot smuggle `/oper`, `/quote`, `/part`, or `/quit`.
  - Channel joins, parts, topic updates, and away states each have dedicated typed tools (`channel_join`, `channel_part`, `channel_set_topic`, `set_away`).

---

## 1.6.0 Audit Logging

Every MCP tool invocation logs one structured line via `qInfo()` (or `qWarning()` on auth/ACL failure):
- Timestamp (handled by Quassel logger)
- `tokenId` and `prefix` (NEVER the raw bearer token)
- Authenticated `userId` and effective `targetUserId`
- Tool name (`tools/call`)
- Outcome (`ok`, `denied`, `error`) and latency in ms

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial security overview |

**Last Updated:** 2026-11-28 23:10 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
