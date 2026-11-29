# Quassel Multi-User MCP Server & Client Token Management — Table of Contents

**Document ID:** QUASSEL-MCP-0000
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

1.0.0  Document Map
1.0.1  Document Dependencies
1.0.2  Recommended Reading Order for Implementing Agents
1.0.3  Cross-Reference Index
1.0.4  Build & Test Status Summary

---

## 1.0.0 Document Map

| File | Title | Status | Description |
|------|-------|--------|-------------|
| [0000-Quassel-MCP-TOC.md](0000-Quassel-MCP-TOC.md) | Master Table of Contents | ACTIVE | Navigation index and dependency graph |
| [0001-Quassel-MCP-Workflow.md](0001-Quassel-MCP-Workflow.md) | Workflow & Agent Protocol | ACTIVE | Red-green TDD law, build commands, task claiming, Definition of Done |
| [0002-Quassel-MCP-Build-Status.md](0002-Quassel-MCP-Build-Status.md) | Build & Test Status | ACTIVE | Baseline build state and new test targets |
| [0100-Quassel-MCP-Security-Overview.md](0100-Quassel-MCP-Security-Overview.md) | Security Overview | ACTIVE | Mandatory MCP security contract (TLS, bearer auth, `/healthz`, hashing, audit) |
| [0101-Quassel-MCP-Security-ThreatModel.md](0101-Quassel-MCP-Security-ThreatModel.md) | Threat Model | ACTIVE | Cross-user isolation, IRC injection, scope escalation, DoS mitigations |
| [0102-Quassel-MCP-Security-AccessControl.md](0102-Quassel-MCP-Security-AccessControl.md) | Access Control & Multi-User ACLs | ACTIVE | Admin designation, `read`/`write`/`admin` scopes, tool matrix, dry-run confirm |
| [0200-Quassel-MCP-Architecture.md](0200-Quassel-MCP-Architecture.md) | Server Architecture & MCP Protocol | ACTIVE | Streamable HTTP, `--mcp-stdio`, 4-layer discovery, `SessionThread` dispatch, tool catalog |
| [0210-Quassel-MCP-Client-Token-Management.md](0210-Quassel-MCP-Client-Token-Management.md) | Client Token Management Spec | ACTIVE | `McpTokenManager` SyncableObject, `Quassel::Feature`, Qt SettingsPage & Dialogs |
| [0300-Quassel-MCP-Implementation-Tasks.md](0300-Quassel-MCP-Implementation-Tasks.md) | Implementation Tasks | ACTIVE | Granular task table with exact file paths, signatures, and acceptance criteria |
| [0400-Quassel-MCP-Testing.md](0400-Quassel-MCP-Testing.md) | Testing & Verification Plan | ACTIVE | Red-green TDD unit tests and live-transport multi-user integration tests |

---

## 1.0.1 Document Dependencies

```mermaid
flowchart TD
    TOC["0000 TOC"]
    WF["0001 Workflow"]
    BS["0002 Build Status"]
    SEC["0100 Security Overview"]
    TM["0101 Threat Model"]
    AC["0102 Access Control"]
    ARCH["0200 Server Architecture"]
    CLI["0210 Client Token Management"]
    IMP["0300 Implementation Tasks"]
    TEST["0400 Testing Plan"]

    TOC --> WF
    TOC --> BS
    TOC --> SEC
    SEC --> TM
    SEC --> AC
    TOC --> ARCH
    TOC --> CLI
    ARCH --> IMP
    CLI --> IMP
    AC --> IMP
    IMP --> TEST
```

---

## 1.0.2 Recommended Reading Order for Implementing Agents

If you are picking up a task from this plan, read in this exact order:

1. `0001-Quassel-MCP-Workflow.md` — Understand red-green TDD, build/test commands, and commit rules.
2. `0100-Quassel-MCP-Security-Overview.md` + `0102-Quassel-MCP-Security-AccessControl.md` — Security rules are non-negotiable.
3. `0200-Quassel-MCP-Architecture.md` (for server tasks) or `0210-Quassel-MCP-Client-Token-Management.md` (for shared/client tasks).
4. `0300-Quassel-MCP-Implementation-Tasks.md` — Claim one `⬜ PENDING` task whose dependencies are `✅ DONE`, and follow its exact specification.
5. `0400-Quassel-MCP-Testing.md` — Write the failing test first, then implement, then verify.

---

## 1.0.3 Cross-Reference Index

- **Bearer token hashing & format**: `0100` §1.3, `0210` §2.2
- **TLS off loopback refusal**: `0100` §1.2, `0200` §2.1, `0300` Task `300.6`
- **`/healthz` contract**: `0100` §1.4, `0200` §2.2, `0300` Task `300.6`
- **4-layer cold-start discovery**: `0200` §2.4, `0300` Task `300.7`
- **Multi-user `Admin` role & `IsAdmin` setting**: `0102` §1.1, `0300` Task `300.2`
- **Cross-thread `SessionThread` dispatch**: `0200` §2.5, `0300` Task `300.3`
- **`Quassel::Feature::McpTokenManagement`**: `0210` §2.1, `0300` Task `300.1`
- **Qt SettingsPage & Create Dialog**: `0210` §2.4, `0300` Tasks `300.10`–`300.11`

---

## 1.0.4 Build & Test Status Summary

See [0002-Quassel-MCP-Build-Status.md](0002-Quassel-MCP-Build-Status.md). Baseline on `qt6-dark-theme`: **20/20** `ctest` targets passing.

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial complete `.plan/` specification |

**Last Updated:** 2026-11-28 23:10 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
