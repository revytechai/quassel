# Quassel MCP — Client Token Management Specification

**Document ID:** QUASSEL-MCP-0210
**Version:** 1.0
**Last Updated:** 2026-11-28
**Maintainer:** Mark LaPointe <mark@cloudbsd.org>
**Status:** ACTIVE
**Classification:** INTERNAL

---

## Table of Contents

2.1.0  Protocol Feature Negotiation (`Quassel::Feature`)
2.2.0  Shared `McpTokenManager` (`SyncableObject`)
2.3.0  Shared `AdminManager` (`SyncableObject`) for Multi-User & Agent Lockdown
2.4.0  `Client` Integration
2.5.0  Qt Client UI: `McpTokensSettingsPage` & `McpTokenCreateDlg`
2.6.0  Qt Client UI: Admin Management Menu & `AdminUsersSettingsPage`
2.7.0  Qt Client Theme: Miami Cyberpunk (`miami-cyberpunk.qss`)

---

## 2.1.0 Protocol Feature Negotiation (`Quassel::Feature`)

In `src/common/quassel.h`, append to `enum class Feature : uint32_t` (after `SkipIrcCaps`):

```cpp
McpTokenManagement,  ///< Manage per-user MCP bearer tokens and view MCP server status
```

- Core advertises `Quassel::Feature::McpTokenManagement` automatically because `Quassel::Features` enumerates all `Q_ENUM(Feature)` values.
- Client checks `Client::isCoreFeatureEnabled(Quassel::Feature::McpTokenManagement)` before synchronizing `McpTokenManager` and before enabling `McpTokensSettingsPage`.
- Works in **both** Remote Core mode and Monolithic mode (do not restrict to `RunMode != Monolithic`).

---

## 2.2.0 Shared `McpTokenManager` (`SyncableObject`)

Files:
- `src/common/mcptokenmanager.h` / `src/common/mcptokenmanager.cpp` (added to `src/common/CMakeLists.txt`)
- `src/core/coremcptokenmanager.h` / `src/core/coremcptokenmanager.cpp` (added to `src/core/CMakeLists.txt`)

### Data Structures

```cpp
struct COMMON_EXPORT McpTokenInfo {
    QString id;           // UUID string
    QString name;         // User-assigned label (e.g., "Claude Desktop")
    QString prefix;       // First 13 chars (e.g., "qmcp_9f2a4c1b")
    uint32_t scopes{0};   // Bitmask of McpTokenScope (Read=1, Write=2, Admin=4)
    QDateTime createdAt;  // UTC
    QDateTime expiresAt;  // Invalid QDateTime means "Does not expire"
    QDateTime lastUsedAt; // Invalid QDateTime means "Not yet"
    bool revoked{false};
};
```

### Synced Properties & RPC Methods on `McpTokenManager`

- **Properties**:
  - `bool mcpEnabled` — Whether the Core is currently running `McpServer`.
  - `QString mcpEndpointUrl` — Advertised endpoint URL (e.g., `http://127.0.0.1:4243/mcp` or `https://<host>:4243/mcp`).
  - `bool userIsAdmin` — Whether the connected user is allowed to mint `Admin`-scoped tokens.
- **Init / Sync State**:
  - `QVariantMap initTokens() const;` / `void initSetTokens(const QVariantMap& map);`
    - Serializes `QList<McpTokenInfo>` + `mcpEnabled` + `mcpEndpointUrl` + `userIsAdmin`. **Never** includes `saltHex`, `digestHex`, or `rawToken`.
- **Client -> Core Requests (`REQUEST(...)`)**:
  - `virtual void requestCreateToken(const QString& name, uint32_t scopes, int expiryDays);`
    - `expiryDays`: `30`, `90`, `365`, or `0` (no expiry).
  - `virtual void requestRevokeToken(const QString& tokenId);`
- **Core -> Client Signals**:
  - `void tokenCreated(const QString& id, const QString& name, const QString& rawToken, const QString& prefix, uint32_t scopes, const QDateTime& expiresAt);`
    - Sent ONLY to the peer/session that requested creation so the UI can display `rawToken` once.
  - `void tokenCreateFailed(const QString& errorMessage);`
  - `void tokenRevoked(const QString& tokenId);`
  - `void tokensUpdated();`

---

## 2.3.0 Shared `AdminManager` (`SyncableObject`) for Multi-User & Agent Lockdown

Files:
- `src/common/adminmanager.h` / `src/common/adminmanager.cpp` (added to `src/common/CMakeLists.txt`)
- `src/core/coreadminmanager.h` / `src/core/coreadminmanager.cpp` (added to `src/core/CMakeLists.txt`)

### Data Structures

```cpp
struct COMMON_EXPORT AdminUserInfo {
    UserId userId;
    QString username;
    QString authenticator;
    AccountType accountType{AccountType::Human};
    bool isAdmin{false};
    bool sessionActive{false};
    int activeMcpTokenCount{0};
    AgentPolicy agentPolicy;
};
```

### Synced State & RPC Methods on `AdminManager`

- **Server-side gate**: `CoreAdminManager` checks `Core::isUserAdmin(_userId)` on `initUsers()` and on **every** `request*` slot. If the connected user is NOT an admin, `initUsers()` returns an empty list with `isAdmin = false` and every RPC emits `adminActionFailed("Forbidden: admin privileges required")`.
- **Client -> Core Requests (`REQUEST(...)`)**:
  - `requestRefreshUsers();`
  - `requestCreateUser(const QString& username, const QString& password, AccountType accountType, bool isAdmin, const AgentPolicy& policy);`
  - `requestDeleteUser(UserId userId);` (refuses to delete self or last admin)
  - `requestSetUserAdmin(UserId userId, bool isAdmin);` (refuses to make an `Agent` an admin or demote last admin)
  - `requestSetAccountType(UserId userId, AccountType accountType);` (switching an admin to `Agent` automatically requires demoting admin first or refuses if last admin)
  - `requestSetAgentPolicy(UserId userId, const AgentPolicy& policy);`
  - `requestRevokeAllUserTokens(UserId userId);`
  - `requestStopUserSession(UserId userId);`
- **Core -> Client Signals**:
  - `void usersUpdated();`
  - `void adminActionFailed(const QString& errorMessage);`

---

## 2.4.0 `Client` Integration

In `src/client/client.h` and `src/client/client.cpp` (exact same pattern as `_highlightRuleManager`):
- Add `McpTokenManager* _mcpTokenManager{nullptr};` and `AdminManager* _adminManager{nullptr};`
- Add `static inline McpTokenManager* mcpTokenManager() { return instance()->_mcpTokenManager; }`
- Add `static inline AdminManager* adminManager() { return instance()->_adminManager; }`
- In `Client::clientConnected()`:
  - If `isCoreFeatureEnabled(Quassel::Feature::McpTokenManagement)`:
    - `_mcpTokenManager = new McpTokenManager(this);`
    - `p->synchronize(mcpTokenManager());`
    - `_adminManager = new AdminManager(this);`
    - `p->synchronize(adminManager());`
- In `Client::disconnectFromCore()`:
  - Cleanly `deleteLater()` and null both `_mcpTokenManager` and `_adminManager`.

---

## 2.5.0 Qt Client UI: `McpTokensSettingsPage` & `McpTokenCreateDlg`

Files (registered in `src/qtui/settingspages/settingspages.cmake`):
- Add `mcptokens` to `SETTINGSPAGES` -> `mcptokenssettingspage.h`, `mcptokenssettingspage.cpp`, `mcptokenssettingspage.ui`.
- Add `mcptokencreatedlg.ui` to `SP_FORMS` (dialog class can live in `mcptokenssettingspage.h/.cpp` or `mcptokencreatedlg.h/.cpp`).
- Register `dlg->registerSettingsPage(new McpTokensSettingsPage(dlg));` in `MainWin::showSettingsDlg()` (`src/qtui/mainwin.cpp`) under category `tr("Remote Cores")` (or `tr("Interface")` when Monolithic, or always registered and disabled via `isSelectable()` when disconnected / core lacks feature).

### UI Rules (aligned with `admin-ui-page-api-keys`, `admin-ui-page-api-key-create`, `Desktop/DESKTOP.md`)

1. **Consistent Labels**:
   - Page title: `MCP Tokens`
   - Action button on list page: `Create MCP token`
   - Dialog title: `Create MCP token`
   - Dialog submit button: `Create MCP token`
2. **Status Banner**:
   - If connected and `mcpEnabled == true`: shows `MCP Server: Running (<mcpEndpointUrl>)`.
   - If connected and `mcpEnabled == false`: shows `MCP Server: Disabled on core (start quasselcore with --mcp)`.
   - If disconnected or core lacks feature: page disabled (`isSelectable()` returns `false`).
3. **Token Table (`QTableWidget` / `QTreeView`)**:
   - Columns: `Status` | `Name` | `Prefix` | `Scopes` | `Created` | `Last used` | `Expires` | `Action`
   - Empty state label when 0 tokens: `No MCP tokens`
   - Unambiguous cells:
     - `Status`: `Active`, `Expired`, or `Revoked`
     - `Last used`: formatted local timestamp, or `Not yet` (never `"never"`)
     - `Expires`: formatted local timestamp, or `Does not expire` (never `"never"`)
     - `Scopes`: human labels (`Read`, `Write`, `Admin`) — no raw numeric bitmasks
     - `Action`: `Revoke` push button (disabled when already revoked) with confirmation `QMessageBox::question`.
4. **Create Dialog (`McpTokenCreateDlg`)**:
   - **Step 1 (Input Form)**:
     - `Name` (`QLineEdit`, placeholder e.g. `Desktop AI assistant`, required non-empty).
     - `Expires` (`QComboBox`: `In 30 days` (30), `In 90 days` (90), `In 1 year` (365), `Does not expire` (0)).
     - `Scopes` group box:
       - `Read` (`QCheckBox`, checked by default) — Read sessions, channels, and backlog
       - `Write` (`QCheckBox`) — Join/part channels, set topics, send messages
       - `Admin` (`QCheckBox`, visible/enabled ONLY when `mcpTokenManager()->userIsAdmin()` is true) — Manage all users and sessions
     - Buttons: `Cancel`, `Create MCP token` (disabled while name empty or no scope checked).
   - **Step 2 (One-Time Token Reveal — shown on `tokenCreated` signal)**:
     - Single concise notice: `This token is shown once. Copy it now.`
     - Read-only `QLineEdit` with `rawToken`, an inline eye-icon show/hide action (`QLineEdit::Password` / `QLineEdit::Normal`), and a `Copy` button (toggles to `Copied` for 2s).
     - Read-only `QPlainTextEdit` showing ready-to-paste MCP client JSON config using `mcpTokenManager()->mcpEndpointUrl()` and the newly minted `rawToken`, plus a `Copy JSON` button.
     - Button: `Done`.

---

## 2.6.0 Qt Client UI: Admin Management Menu & `AdminUsersSettingsPage`

Files (registered in `src/qtui/settingspages/settingspages.cmake`):
- Add `adminusers` to `SETTINGSPAGES` -> `adminuserssettingspage.h`, `adminuserssettingspage.cpp`, `adminuserssettingspage.ui`.
- Add `adminusereditdlg.ui` to `SP_FORMS` (dialog for creating a user/agent or editing an existing user's profile type, admin role, and agent lockdown policy).

### Menu Entry in `MainWin` (`src/qtui/mainwin.cpp`)
- Add action `"AdminUsers"` under the **Settings** menu (or top-level **Admin** menu) titled `tr("Manage &Users & Agents...")`, icon `user-group-properties`.
- **Visibility**: Enabled and visible **only** when connected AND `Client::adminManager() && Client::adminManager()->isAdmin()`. Dynamically updates when `Client::connected()` / `Client::disconnected()` or `AdminManager::usersUpdated()` fires.
- Triggering it opens `SettingsDlg` directly to the `AdminUsersSettingsPage` (or opens a standalone modal dialog hosting `AdminUsersSettingsPage`).
- Also register `new AdminUsersSettingsPage(dlg)` inside `MainWin::showSettingsDlg()` under category `tr("Administration")` (with `isSelectable()` returning `true` only when `isAdmin` is true).

### `AdminUsersSettingsPage` Layout
- **Toolbar / Top Row**:
  - `Create user or agent` button
  - `Refresh` button
- **Users & Agents Table**:
  - Columns: `Username` | `Profile` (`Human` / `Agent`) | `Role` (`Admin` / `User`) | `Session` (`Active` / `Stopped`) | `Channel Lock` (`Unrestricted` / `<N> allowed channels` / `Locked (0 channels)`) | `MCP Tokens` (`<N> active`) | `Actions`
- **Row Actions / Context Buttons**:
  - `Edit profile & locks` -> opens `AdminUserEditDlg`
  - `Make admin` / `Remove admin` -> quick toggle for `Human` accounts (disabled for `Agent` accounts and disabled if this is the last admin)
  - `Revoke tokens` -> revokes all active MCP tokens for the selected user/agent (with confirmation)
  - `Stop session` -> stops active `SessionThread` for the selected user/agent
  - `Delete` -> deletes user/agent (disabled for self and last admin; requires confirmation)

### `AdminUserEditDlg` (Create / Edit User & Agent Lockdown)
- **Account section**:
  - `Username` (`QLineEdit`, read-only when editing existing user)
  - `Password` (`QLineEdit` with inline eye-icon show/hide; required on create, hidden on edit)
  - `Profile type` (`QComboBox`: `Human`, `Agent`)
  - `Administrator` (`QCheckBox`: `Grant administrator privileges` — automatically unchecked and disabled whenever `Profile type == Agent`)
- **Agent Lockdown Policy group box** (enabled when `Profile type == Agent`; greyed out/collapsed when `Human`):
  - `Restrict to allowed channels` (`QCheckBox`, checked by default)
  - `Allowed channels` (`QListWidget` + `QLineEdit` placeholder `#channel or Network:#channel` + `Add` / `Remove` buttons)
  - `Allow private messages (DMs)` (`QCheckBox`, unchecked by default)
  - `Allow network and identity changes` (`QCheckBox`, unchecked by default)
  - `Allow channel topic and mode changes` (`QCheckBox`, unchecked by default)
  - `Read-only mode (block all outbound messages)` (`QCheckBox`, unchecked by default)
  - `Max outbound messages per minute` (`QSpinBox`, range `0..600`, default `20`, special value text `Unlimited` at `0`)
- **Buttons**: `Cancel`, `Save` (or `Create user or agent` in create mode).

---

## 2.7.0 Qt Client Theme: Miami Cyberpunk (`miami-cyberpunk.qss`)

Files:
- `data/stylesheets/miami-cyberpunk.qss` (automatically embedded by `data/CMakeLists.txt` via `stylesheets/*.qss`)
- `src/uisupport/uistyle.cpp` (register in `UiStyle::availableThemes()` and `UiStyle::loadStyleSheet()`)
- `tests/common/uistyletest.cpp` (add theme availability, QSS parse, and load unit tests)

### Palette & Visual Specification
- **Theme ID**: `"miami-cyberpunk"`, Display Name: `"Miami Cyberpunk"`, Path: `"stylesheets/miami-cyberpunk.qss"`.
- **Surfaces**: Deep midnight synthwave indigo-black (`#0b0618` window/dark, `#120924` base/chatview, `#1a0f33` alternate-base/buttons, `#26174a` borders/mid).
- **Accents**:
  - Electric Miami Neon Pink / Magenta: `#ff2a85` (primary highlight, marker line, active tab indicator, hover borders)
  - Electric Vice Cyan: `#00f0ff` (links, URLs, self-nick, focus rings, toolbar active icons)
  - Sunset Amber / Gold: `#ffb84d` (notices, topic, server messages)
  - Neon Mint / Green: `#00ffa3` (joins, active/online status)
  - High-contrast Lavender-White text: `#f0eaff` (primary text), `#9c8ec2` (timestamps/muted)
- **Widget Hygiene**:
  - Solid opaque backgrounds on all `QMenu`, `QComboBox QAbstractItemView`, `QToolTip`, and popup widgets (matching commits `34fe7d9d` and `7b5aaf8e` so no translucent bleed-through occurs on Wayland/X11).
  - Full 16-color cyberpunk sender palette (`sender="00"` .. `sender="0f"`) with >= 4.5:1 WCAG AA contrast against `#120924`.
  - Cleanly styles the new `McpTokensSettingsPage` and `AdminUsersSettingsPage` tables, badges, and dialogs.

---

## Change Log

| Version | Date | Author | Changes |
|---------|------|--------|---------|
| 1.0 | 2026-11-28 | Mark LaPointe | Initial client token management specification |

**Last Updated:** 2026-11-28 23:10 UTC
**Contact:** mark@cloudbsd.org
**Classification:** INTERNAL
