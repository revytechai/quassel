# Quassel MCP — Build & Test Status

**Document ID:** QUASSEL-MCP-0002
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

1.0.0  Baseline Status
1.0.1  Planned New Test Targets
1.0.2  Phase Gate Checklist

---

## 1.0.0 Baseline Status

- **Branch**: `qt6-dark-theme`
- **Build Directory**: `build/`
- **Qt Version**: Qt6 (`Qt6Core`, `Qt6Network`, `Qt6Sql`, `Qt6Widgets`, `Qt6Test`)
- **Existing Test Suite**: **20/20 passing** (`ctest --test-dir build`)
- **Scanner & Audit Preflight (`scan-selftest scanners` / `scan-selftest shape`)**:
  - `scan-gitleaks`: **PASS**
  - `scan-bandit`: **PASS**
  - `scan-semgrep`: **PASS**
  - `scan-trivy`: **PASS**
  - `scan-lizard`: **PASS**
  - `scan-cpd`: **PASS**
  - `scan-sonar`: **PASS** (`scan-selftest: 84 passed, 0 failed`)

---

## 1.0.1 Planned New Test Targets

| Target Name | Location | Phase | Status |
|---|---|---|---|
| `AgentPolicyTest` | `tests/core/agentpolicytest.cpp` | Phase 1 | ✅ PASS (24/24 ctest) |
| `McpTokenManagerTest` | `tests/core/mcptokenmanagertest.cpp` | Phase 1 | ✅ PASS (24/24 ctest) |
| `UiStyleTest` (Miami Cyberpunk) | `tests/common/uistyletest.cpp` | Phase 2 | ✅ PASS (24/24 ctest) |
| `McpProtocolTest` | `tests/core/mcpprotocoltest.cpp` | Phase 3 | ✅ PASS (24/24 ctest) |
| `McpLiveTransportTest` | `tests/integration/mcplivetransporttest.cpp` | Phase 5 | ✅ PASS (24/24 ctest) |

---

## 1.0.2 Phase Gate Checklist

- [x] Phase 1: Shared `McpTokenManager`, `CoreMcpTokenManager`, `AdminManager`, `CoreAdminManager`, `Core` admin + session seams, unit tests green
- [x] Theme: Miami Cyberpunk theme added and verified (`data/stylesheets/miami-cyberpunk.qss`)
- [x] Phase 2: Client `McpTokensSettingsPage` & `AdminUsersSettingsPage`, `Quassel::Feature::McpTokenManagement`, UI integration
- [x] Phase 3: `McpServer` (Streamable HTTP + `--mcp-stdio`, TLS enforcement, `/healthz`, 4-layer discovery)
- [x] Phase 4: Full multi-user session control tool catalog (25 tools) + dry-run confirm guards
- [x] Phase 5: Live-transport end-to-end integration tests & multi-user isolation verified

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial baseline status |

**Last Updated:** 2026-11-28 23:10 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
