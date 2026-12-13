# Quassel MCP — Workflow & Agent Execution Protocol

**Document ID:** QUASSEL-MCP-0001
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

1.0.0  Standing Rules (Non-Negotiable)
1.0.1  How to Claim and Complete a Task
1.0.2  Build and Test Commands
1.0.3  Code Style & C++ / Qt6 Conventions
1.0.4  Definition of Done

---

## 1.0.0 Standing Rules (Non-Negotiable)

1. **Red-Green TDD is law**: For every task in `0300-Quassel-MCP-Implementation-Tasks.md`, write the failing unit/integration test **first**, run `ctest` to confirm it fails (Red), write the minimal clean implementation to make it pass (Green), then refactor. Never write implementation first and "add tests later".
2. **Never bypass security guards**:
   - No unauthenticated MCP mode (tokens are required even on `127.0.0.1`).
   - Non-loopback bind without TLS cert+key **must** refuse to start.
   - Never log raw bearer tokens or store them in plaintext in SQLite/PostgreSQL.
   - Never allow a non-admin user to mint an `admin`-scoped token or act on another `UserId`.
3. **Zero broken baseline tests**: All 20 existing `ctest` targets plus all new MCP test targets must pass before marking a task `✅ DONE`.
4. **Protocol compatibility**: Use `Quassel::Feature::McpTokenManagement` so legacy clients and legacy cores continue interoperating cleanly.
5. **Cross-platform compatibility**: Code must compile cleanly on **FreeBSD, Linux, and macOS** using standard Qt6 (`Qt6Core`, `Qt6Network`, `Qt6Sql`, `Qt6Widgets`) and C++17 — no Linux-only syscalls (`epoll`, `/proc`, etc.).
6. **Git author**: `Mark LaPointe <mark@cloudbsd.org>`.

---

## 1.0.1 How to Claim and Complete a Task

1. Open [0300-Quassel-MCP-Implementation-Tasks.md](0300-Quassel-MCP-Implementation-Tasks.md).
2. Find the lowest-numbered `⬜ PENDING` task whose `Dependencies` are all `✅ DONE`.
3. Update its `Status` to `🔄 IN PROGRESS` and record your agent identifier in `Assigned To`.
4. Read the task's `#spec` section in `0300` and any referenced sections in `0100`, `0102`, `0200`, or `0210`.
5. Follow Red-Green TDD:
   - Add/update tests in `tests/core/` or `tests/integration/`.
   - Build and run the new test -> verify it fails for the expected reason.
   - Implement the production code in `src/common/`, `src/core/`, `src/client/`, or `src/qtui/`.
   - Build and run the full `ctest` suite -> verify 100% pass.
6. Update `0300` task status to `✅ DONE` and update `0002-Quassel-MCP-Build-Status.md`.

---

## 1.0.2 Build, Test, and Preflight / Audit Gate Commands

The repository already has a configured CMake build directory at `build/`.

### Preflight & Scanner Audit Gate (Run Before Starting & Before Committing)

Per `skills/scanner-gates-install` and `skills/agent-session-preflight`:

```sh
# 1. Verify all security & code-shape scanners are operational
scan-selftest scanners
scan-selftest shape

# 2. If SonarQube reports down, bring it up before final gate:
sonarqube-ctl up

# 3. Run scanners over changed code (must be clean: exit 0)
scan-gitleaks .
scan-semgrep src/
scan-lizard src/core/ src/common/ src/client/ src/qtui/
scan-cpd src/core/ src/common/ src/client/ src/qtui/
```

### Build & CTest

```sh
# Incremental build (Core, Client, Common, QtUi, and all tests)
cmake --build build -j$(nproc 2>/dev/null || sysctl -n hw.ncpu)

# Run a single test by regex (fast feedback during Red-Green TDD)
ctest --test-dir build --output-on-failure -R McpTokenManagerTest

# Run the entire test suite (mandatory before marking any task DONE)
ctest --test-dir build --output-on-failure
```

If you add new `.cpp` files to any `CMakeLists.txt` or `settingspages.cmake`, `cmake --build build` will automatically reconfigure CMake.

---

## 1.0.3 Code Style & C++ / Qt6 Conventions

- Follow `.clang-format` at the repository root.
- Match existing Quassel header guards (`#pragma once` in new files) and GPL v2/v3 license headers used in `src/core/` and `src/qtui/`.
- Use `QJsonDocument`, `QJsonObject`, `QJsonArray` from `QtCore` — do **not** add third-party JSON dependencies.
- Use `QCryptographicHash::Sha256` and `QRandomGenerator::system()` for cryptographic token generation and hashing.
- Use constant-time comparison for token hash verification (compare fixed 32-byte digests with volatile XOR loop, never short-circuit `==` on raw secrets).
- Document time/space complexity on non-trivial parsers/index lookups per `code-craft`.

---

## 1.0.4 Definition of Done

A phase is complete only when:
- Every task in that phase is `✅ DONE` in `0300`.
- All unit and integration tests pass in `ctest --test-dir build --output-on-failure`.
- Live-transport verification (Phase 5) has actually talked to `quasselcore --mcp` over real TCP HTTP (`initialize`, `tools/list`, `resources/read`, `prompts/list`, `tools/call`, `/healthz`, `401`, `403`).

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial workflow specification |

**Last Updated:** 2026-11-28 23:10 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
