# Quassel IRC Architecture, Security & Code Craft Audit

**Date**: 2026-11-27  
**Branch**: `qt6-dark-theme`  
**Repository**: `revytechai/quassel`  
**Standard**: [RevyTech Code Craft Discipline](file:///home/mlapointe/secure/git/skills/skills/code-craft/SKILL.md) (GoF Design Patterns, Knuth TAOCP Rigor, MVC Architecture, Boundary Escaping)  

---

## 1. Executive Summary & Audit Posture

This comprehensive audit evaluates the entire Quassel IRC codebase (Client, Core, QtUi, UiSupport, and Common subsystems) against the **Code Craft** discipline established in `revytechinc/skills` and `application_guidelines/AGENTS.md` (Rule 33).

### Scan Summary
- **Total Lines of Code**: 68,764 NLOC (5,235 functions across 937 files)
- **SAST / Secret Scanners**:
  - `gitleaks`: **0 secrets / clean** (30 MB scanned)
  - `semgrep`: **0 findings / clean** (1,074 rules over 937 files)
- **Code Shape & Metrics**:
  - `lizard`: 42 functions with Cyclomatic Complexity ($CCN > 20$) or Function Length ($NLOC > 100$)
  - `cpd`: 0 duplicate blocks in production source code (duplication confined to interface override declarations in storage drivers)
- **Test Suite**: 20/20 test targets passing (100% pass rate in `ctest`)

---

## 2. Code Craft Compliance Scorecard

| Area | Rating | Status | Summary |
|---|---|---|---|
| **MVC Separation in UI** | **B+** | *Compliant* | Clean separation across `NetworkModel`, `BufferModel`, `MessageModel`, `ChatView`, and action controllers; minor leak in `MainWin` action setup. |
| **Interface Seams** | **A** | *Strong* | `AbstractSqlStorage`, `AbstractUi`, `AbstractBufferContainer`, and `Storage` enforce clear virtual tables. |
| **Data Persistence & ORM** | **C** | *Needs Modernization* | **No ORM in use.** Raw `QSqlQuery` with hand-written SQL queries duplicated across SQLite and PostgreSQL dialect files; untyped string binding and manual schema migration scripts. |
| **Fuzz Testing & Robustness** | **D** | *Critical Gap* | **Zero fuzzing harnesses in tree.** Negative edge cases currently rely on handcrafted unit tests. High-risk attack surfaces (`IrcParser`, `UiStyle`, `SignalProxy` deserializer) untested against automated adversarial generation. |
| **Algorithmic Rigor (Knuth)** | **B** | *Needs Polish* | Core protocol parser (`IrcParser`) and numeric stringifier use high-CCN switch cascades ($CCN \ge 86$) instead of direct table/hash dispatch. |
| **Boundary Validation & Escaping** | **A-** | *Hardened* | CRLF and null byte injections neutralized in `IrcEncoder`; mIRC formatting bounded in `UiStyle`. Recommended: Trojan Source Unicode stripping. |
| **Lifecycle & Host Hygiene** | **A** | *Strong* | `StandaloneBufferWindow` bound to `Qt::WA_DeleteOnClose` with tracked destruction in `MainWin`; signal proxy connections safely disconnected. |
| **Project Contract & Makefile** | **A** | *Fully Compliant* | Root Makefile satisfies `project-makefile-contract` (`REPO_PURPOSE=fork`, GNU make & bmake compatible). |

---

## 3. Architectural & Abstraction Audit (MVC & Interfaces)

### 3.1 Model-View-Controller (MVC) Split
Quassel's UI architecture aligns closely with Mark's standing preference: *"Any UI is MVC: web, TUI or GUI"*.

1. **Models (No screen/rendering code)**:
   - `NetworkModel` (`src/client/networkmodel.h`): Inherits `TreeModel`. Encapsulates hierarchical IRC state (`NetworkItem`, `BufferItem`, `ChannelBufferItem`, `QueryBufferItem`, `IrcUserItem`). Pure domain logic, headless-testable.
   - `BufferModel` (`src/client/buffermodel.h`): Selection and pop-out state proxy model (`QSortFilterProxyModel`).
   - `MessageModel` (`src/client/messagemodel.h`): Encapsulates chat message log buffers and timestamps.
2. **Views (Pure presentation)**:
   - `ChatView` / `ChatScene`: Render messages via Qt Graphics Framework.
   - `NickView`: Renders channel user lists via `NickViewFilter`.
   - `TopicWidget`: Topic presentation.
   - `StandaloneBufferWindow`: Top-level window hosting popped-out `ChatView`, `NickView`, and input bar.
3. **Controllers (Actions & Input)**:
   - `NetworkModelController`: Bridges user actions (join, part, kick, ban, hide) to model/network dispatches without drawing.
   - `ContextMenuActionProvider` / `ToolBarActionProvider`: Context menu and toolbar controllers.
   - `InputWidget` / `StandaloneBufferWindow::sendInput`: Translates user keystrokes into `Client::userInput()`.

### 3.2 Seams & Interfaces
- Storage backends (`SqliteStorage`, `PostgreSqlStorage`) strictly derive from `AbstractSqlStorage` and `Storage`.
- UI implementations derive from `AbstractUi`, allowing the Core to run headless or with alternative frontends.

---

## 4. Data Persistence & ORM Architecture (Major Deficit)

Quassel currently **does not use an Object-Relational Mapping (ORM)** or typed query layer. It relies entirely on low-level Qt SQL primitives (`QSqlDatabase`, `QSqlQuery`), which creates architectural friction, dialect duplication, and maintenance overhead:

### 4.1 Current Deficits & Code Smells
1. **Dialect Duplication**:
   - Every database schema definition, upgrade migration, and query is maintained twice: once for SQLite (`src/core/SQL/SQLite/`) and once for PostgreSQL (`src/core/SQL/PostgreSQL/`).
   - Schema modifications require manually writing and synchronizing two SQL dialects and raw migration step files (e.g. `version/01_upgrade.sql`, `version/02_upgrade.sql`).
2. **Untyped String-Based Field Access**:
   - Queries bind parameters via untyped string placeholders: `query.bindValue(":user", user)`.
   - Results are extracted by raw positional indexing: `query.value(0).toInt()`, `query.value(1).toString()`.
   - A single typo in a field name, a reordered column in a `SELECT`, or a schema mismatch fails only at runtime, never at compile time.
3. **No Entity Lifecycle or Domain Mapping**:
   - Entities (`User`, `Network`, `Buffer`, `Message`, `Identity`, `CoreState`) are serialized and reconstructed by hand imperatively inside hundreds of lines of boilerplate across `sqlitestorage.cpp` and `postgresqlstorage.cpp`.
4. **Migration Fragility**:
   - Schema upgrades run numbered batch scripts without transactional rollback or automated state reconciliation on failure.

### 4.2 Modernization & ORM Migration Strategy
Adopting an ORM or a modern compile-time typed SQL mapper (such as **QxOrm**, **Wt::Dbo**, or **sqlpp11**) would bring Quassel in line with modern C++ standards:
- **Single Source of Truth**: Define domain entities (`User`, `Buffer`, `Message`, `Network`) once in C++ structs/classes with relationship mappings.
- **Compile-Time Type Safety**: Column names and types are verified by the C++ compiler. Renaming a field updates all query references or breaks the build immediately.
- **Unified Schema & Auto-Migrations**: The ORM abstracts the underlying dialect (SQLite vs PostgreSQL), eliminating 80% of duplicated `.sql` resource files and ensuring safe, bidirectional schema versioning.

---

## 5. Algorithmic Rigor & Complexity Hotspots (Knuth / TAOCP)

The `lizard` complexity audit identified 42 functions with high cyclomatic complexity ($CCN > 20$) or function length ($NLOC > 100$). The most notable algorithmic hotspots are:

### 5.1 Top Complexity Hotspots

| Location | Function | NLOC | CCN | Issue / Shape |
|---|---|---|---|---|
| `src/core/ircparser.cpp:86` | `IrcParser::processNetworkIncoming` | 280 | **87** | Giant sequential if/else cascade on IRC command verbs (`JOIN`, `PART`, `NICK`, `MODE`, `PRIVMSG`). |
| `src/core/eventstringifier.cpp:96` | `EventStringifier::processIrcEventNumeric` | 130 | **86** | Giant switch over 80+ IRC numeric codes. |
| `src/uisupport/qssparser.cpp:217` | `QssParser::parseFormatType` | 150 | **50** | Nested state-machine parsing for QSS format codes. |
| `src/uisupport/multilineedit.cpp:304` | `MultiLineEdit::keyPressEvent` | 145 | **39** | Keyboard handling, history navigation, tab completion routing. |
| `src/common/expressionmatch.cpp:468` | `ExpressionMatch::generateFromMultiWildcard` | 178 | **35** | Wildcard-to-regex string synthesizer. |
| `src/uisupport/uistyle.cpp:813` | `UiStyle::mircToInternal` | 105 | **36** | mIRC 16-color, bold, underline, italic parsing loop. |

### 5.2 Technique Map Recommendations

1. **`IrcParser::processNetworkIncoming` ($CCN = 87$)**:
   - **Current Shape**: Sequential string comparisons for command names ($O(N)$ string matches per incoming message).
   - **Technique**: Direct hash dispatch table (`QHash<QByteArray, CommandHandlerFunc>`).
   - **Target**: $O(1)$ average lookup per command, reducing CCN from 87 to $< 10$.
2. **`EventStringifier::processIrcEventNumeric` ($CCN = 86$)**:
   - **Current Shape**: Massive switch over numeric integers.
   - **Technique**: Direct-index table or sparse sorted array with binary search for sparse numeric ranges.
   - **Target**: $O(1)$ direct array index.
3. **`MessageModel::insertMessagesGracefully` ($CCN = 26$)**:
   - **Current Shape**: Hybrid linear/binary search inserting batches of backlog messages.
   - **Technique**: Use `std::lower_bound` on monotonically increasing `MsgId` timestamps to ensure guaranteed $O(\log N)$ insertion boundary lookup.

---

## 6. Boundary Validation, Escaping & Protocol Security

The Code Craft discipline requires: *"outside input is validated **and escaped** at the boundary — escaping is a separate obligation from validation"*.

### 6.1 Hardened Invariants
- **IRC Command Injection (CRLF)**:
  - Fixed in `IrcEncoder::writeMessage`.
  - Staged and verified: All incoming command parameters strip carriage return (`\r`), newline (`\n`), and null (`\0`) bytes before wire transmission to prevent IRC line injection / command smuggling.
- **Log Credential Redaction**:
  - Fixed in `CoreAccount`: Passwords in account structs are replaced with `[REDACTED]` in `operator<<` QDebug serialization.
- **Database Injection Safety**:
  - `SqliteStorage` and `PostgreSqlStorage` consistently use parameterized SQL queries (`QSqlQuery::bindValue`). Zero string-concatenated SQL queries in data layers.

### 6.2 Recommended Hardening
- **Trojan Source & Unicode Directional Overrides**:
  - Boundary: Incoming messages in `EventStringifier` and `UiStyle::mircToInternal`.
  - Risk: Unicode control characters (`\u202A`–`\u202E`, `\u2066`–`\u2069`) can reverse text rendering, disguising malicious commands, URLs, or sender handles.
  - Action: Sanitize or visually escape directional formatting characters before rendering in `ChatScene`.
- **ANSI Escape Stripping**:
  - Ensure raw terminal escapes (`\x1b[...]`) sent by malicious clients are stripped from chat buffers and loggers.

---

## 7. Code Clones & Shape Analysis (CPD)

- **Scan Target**: `src/` directory (all C/C++ files, minimum 100 tokens).
- **Finding**: Zero duplicate code blocks in application logic.
- **Benign Finding**:
  - An override declaration block was matched between `src/core/postgresqlstorage.h` and `src/core/sqlitestorage.h`. Both headers inherit from `AbstractSqlStorage` and declare identical virtual method overrides.
  - No duplicated business logic or copy-pasted implementations exist between the two drivers.

---

## 8. Lifecycle, Resource Management & Host Hygiene

- **Window Lifecycle**:
  - `StandaloneBufferWindow` is instantiated with `Qt::WA_DeleteOnClose`.
  - `MainWin` tracks standalone windows in `_standaloneWindows` and safely unregisters them on `QObject::destroyed`.
- **Buffer State Integrity**:
  - `BufferModel::isBufferPoppedOut(bufferId)` tracks popped-out status.
  - `ContextMenuActionProvider` suppresses the "Pop Out to Separate Window" action when already popped out, preventing window duplication or stale references.
- **Signal Proxy Disconnection**:
  - Core and Client sessions disconnect cleanly through `SignalProxy::detachObject()`.
- **Test Isolation**:
  - All 20 unit and integration tests execute cleanly in headless environments (`QT_QPA_PLATFORM=offscreen`) with suite-level client initialization.

---

## 9. Comprehensive Fuzz Testing Battle Plan (libFuzzer + ASan/UBSan)

To harden Quassel against zero-day protocol exploits, denial-of-service crashes, and memory corruption, a comprehensive, multi-target fuzzing harness must be integrated directly into the build and testing pipeline.

### 9.1 Fuzz Targets & Attack Vectors

```
+-----------------------------------------------------------------------------------+
|                            QUASSEL FUZZING MATRIX                                 |
+--------------------------+-----------------------+--------------------------------+
| Target Subsystem         | Harness Binary        | Core Exploit / Attack Vectors  |
+--------------------------+-----------------------+--------------------------------+
| 1. IRC Wire Protocol     | fuzz_irc_parser       | - Corrupted RFC 1459/2812 lines|
|    (IrcDecoder / Parser) |                       | - IRCv3 tag parser buffer flow |
|                          |                       | - Malformed CTCP envelopes     |
|                          |                       | - Hostmask & prefix bombs      |
+--------------------------+-----------------------+--------------------------------+
| 2. Message Formatter     | fuzz_uistyle_mirc     | - Truncated mIRC color codes   |
|    (UiStyle / QssParser) |                       | - Trojan Source BiDi overrides |
|                          |                       | - Nested format toggles        |
|                          |                       | - Malformed QSS brush syntax   |
+--------------------------+-----------------------+--------------------------------+
| 3. IPC Deserializer      | fuzz_signalproxy_deser| - Corrupted QDataStream blobs  |
|    (SignalProxy / Deser) |                       | - QVariant recursion bombs     |
|                          |                       | - Declared 4GB allocation OOMs |
+--------------------------+-----------------------+--------------------------------+
| 4. DH1080 Key Exchange   | fuzz_keyx_exchange    | - Malformed base64 public keys |
|    (CoreUserInputHandler)|                       | - Truncated DH parameters      |
|                          |                       | - Blowfish CBC underflow traps |
+--------------------------+-----------------------+--------------------------------+
```

#### Target 1: IRC Wire Protocol (`IrcDecoder` & `IrcParser`)
- **Boundary**: Raw byte streams entering `CoreNetwork` and `IrcParser` directly from IRC servers.
- **Vectors**:
  - Null bytes (`\0`) and bare CR/LF injection embedded within command arguments.
  - IRCv3 message tags: Escaped characters (`\s`, `\r`, `\n`, `\\`), duplicate keys, tags exceeding 4096 bytes without trailing commands.
  - CTCP envelopes: Nested `\x01` delimiters, unterminated quotes, recursive `ACTION`/`DCC`/`VERSION` strings.
  - Prefix / Hostmask spoofing: Strings lacking `!` or `@`, hostnames with non-ASCII bytes, 10KB prefix allocations.
- **Harness**:
  ```cpp
  extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
      if (size == 0 || size > 8192) return 0;
      QByteArray raw(reinterpret_cast<const char*>(data), static_cast<int>(size));
      QList<QByteArray> params;
      QByteArray prefix;
      QByteArray cmd;
      QHash<QString, QString> tags;
      IrcDecoder::parseMessage(raw, prefix, cmd, params, tags);
      return 0;
  }
  ```

#### Target 2: Formatting Engine & Trojan Source (`UiStyle::mircToInternal`)
- **Boundary**: Message text parsing prior to graphics item creation in `ChatScene`.
- **Vectors**:
  - Truncated color codes: Trailing `\x03` at buffer boundary, single-digit colors, out-of-range color indexes (`\x0399,99`).
  - Trojan Source Unicode: BiDi overrides (`\u202A`–`\u202E`, `\u2066`–`\u2069`), zero-width joiners, and mixed RTL/LTR sequences designed to reverse channel text or spoof user handles.
  - Unbounded format nesting: Hundreds of alternating bold (`\x02`), italic (`\x1d`), and underline (`\x1f`) bytes designed to exhaust font cache allocations.

#### Target 3: Core-Client IPC Deserializer (`SignalProxy` & `Serializers`)
- **Boundary**: Deserialization of binary socket streams received by `CoreAuthHandler` and `SignalProxy`.
- **Vectors**:
  - Container length spoofing: Declaring a 32-bit list length of `0xFFFFFFFF` items to trigger uncatchable heap allocation failures (`std::bad_alloc`).
  - Deeply nested map/list recursion bombs inducing call stack overflow.
  - Corrupt enum/type IDs triggering invalid enum-to-type casts.

#### Target 4: Cryptographic Key Exchange (`CoreUserInputHandler::handleKeyx`)
- **Boundary**: Diffie-Hellman 1080 key exchange and Blowfish payload decoders.
- **Vectors**:
  - Invalid Base64 strings, zero-length keys, non-prime DH generator parameters, and short public keys causing arithmetic underflow in OpenSSL/QCA bignum routines.

---

### 9.2 Tooling, Compilation & Execution Architecture

1. **Compiler & Sanitizer Configuration**:
   - Compiler: Clang 18+ with `-fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -g`.
   - **Code Craft Invariant**: All harnesses must terminate abnormal states with `abort()`, never `__builtin_trap()`. On ARM64/AArch64, `__builtin_trap()` produces `SIGTRAP`, preventing libFuzzer from writing crash reproducer artifacts.
2. **Corpus & Dictionaries**:
   - Maintain dedicated token dictionaries (`irc.dict`, `mirc.dict`) containing IRC command verbs (`NICK`, `JOIN`, `PRIVMSG`), IRCv3 tag delimiters, CTCP envelopes (`\x01`), and Unicode directional overrides.
   - Seed initial corpus from real-world IRC backlog dumps and RFC test fixtures.
3. **Continuous Fuzzing Pipeline**:
   - Add CMake option `-DBUILD_FUZZERS=ON` generating standalone binaries under `build/fuzz/`.
   - Nightly/continuous 24-hour fuzzing loop targeting 100 million iterations per harness:
     ```sh
     ./build/fuzz/fuzz_irc_parser -dict=tests/fuzz/irc.dict -max_len=4096 -jobs=8 -workers=8 tests/fuzz/corpus/
     ```

---

## 10. Prioritized Remediation Roadmap

| Priority | Task | Impact | Complexity |
|---|---|---|---|
| **P0** | **ORM Migration / Typed Data Layer** | Adopt a modern C++ ORM or compile-time typed SQL mapper (QxOrm / Wt::Dbo / sqlpp11) to eliminate duplicate SQL dialect files, replace untyped string binding, and unify database migrations. | High |
| **P0** | **libFuzzer Harness Implementation** | Implement standalone libFuzzer + ASan/UBSan targets for `IrcDecoder`, `UiStyle::mircToInternal`, and `SignalProxy` deserializer with dictionary and corpus seeding. | Medium |
| **P1** | **IrcParser Command Dispatch Table** | Refactor `IrcParser::processNetworkIncoming` from $CCN = 87$ sequential checks to a `QHash<QByteArray, Handler>` table. | Low / Medium |
| **P1** | **Trojan Source Unicode Neutralization** | Strip bidirectional Unicode overrides in `UiStyle::mircToInternal` to protect against disguised channel text. | Low |
| **P2** | **EventStringifier Table Refactoring** | Convert numeric switch statement ($CCN = 86$) in `EventStringifier` to an indexed lookup table. | Medium |
| **P2** | **MainWin Action Setup Decomposition** | Decompose `MainWin::setupActions` (197 NLOC) into modular subsystem builders (`setupViewActions`, `setupNetworkActions`, `setupWindowActions`). | Low |
| **P3** | **Machine Contract Output (`--json`)** | Add `--json` and `--jsonl` status reporting to Quassel Core/Client for external system monitoring. | Medium |
