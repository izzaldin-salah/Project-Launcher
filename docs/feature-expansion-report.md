# Project Launcher 1.2.0 — developer workspace

Implemented in the existing native C++20/Slint application, sequentially with one agent. The React/Figma reference source is preserved. Original requirements: [feature-expansion-request.md](feature-expansion-request.md). Source backup: `.audit/feature-expansion-before/`. No Git repository was present, so no commit was created.

## Delivered behavior

- **Terminal:** compact button in Grid/List, asynchronous Windows Terminal selection with PowerShell fallback, custom executable/templates in Settings, Unicode/spaces/apostrophes handled as arguments and literal working directories.
- **Git:** branch, Clean/modified count, detached HEAD, non-repository and missing/error states. One asynchronous worker, five-second timeout, cached results, explicit/event-driven refresh. A refresh during an active command queues one follow-up; selection refresh is prioritized. Inherited Git directory/index/config overrides cannot redirect the repository check.
- **Icons:** local PNG/JPG/SVG selection and reset, folder fallback, persistent managed PNG copies, background resize/decode and caching. Original icon files and actual project folders are not modified.
- **Quick actions:** persistent per-project CRUD, commands, working directory picker, managed/terminal mode, server detection and optional URL. First saved action runs from the card; the arrow opens the project workspace. No scan/startup/restore automatically runs a command.
- **Server management:** Starting/Running/Stopped/Completed/Failed, exit codes, bounded recent output, detected dynamic-port HTTP(S) URLs, local/network distinction, browser/copy only on user action, independent Stop and duplicate prevention.
- **Ownership and exit:** managed commands start suspended, join a kill-on-close Job Object, then resume. Stop attempts Ctrl+Break, waits for the owned tree, then reports forced fallback when necessary. Full Exit stops managed jobs; window hiding preserves them. Terminal-mode actions belong to the user's terminal and are stopped there.
- **Preserved UI:** Figma sidebar, palette, typography, card sizes, Settings page, nickname dialog, motion/reduced motion, search, pin, Copy and IDE launching. The new workspace uses the existing full-page screen pattern.

## Changed files

Paths below are relative to the project workspace. Generated build files, screenshots and package output are excluded from this source inventory.

| Area | Modified files | Created files |
| --- | --- | --- |
| Configuration and discovery | `native/src/config.hpp`, `config.cpp`, `project_scanner.hpp`, `project_scanner.cpp` | — |
| Native integration | `native/src/main.cpp`, `win32_utils.hpp`, `win32_utils.cpp` | — |
| Core services | — | `native/src/terminal_launcher.hpp`, `terminal_launcher.cpp`, `git_status.hpp`, `git_status.cpp`, `local_url.hpp`, `local_url.cpp`, `process_manager.hpp`, `process_manager.cpp`, `native_process.hpp`, `native_process.cpp` |
| Icon services | — | `native/src/project_icons.hpp`, `project_icons.cpp`, `icon_codec.hpp`, `icon_codec.cpp` |
| UI controller | — | `native/src/workspace_controller.hpp`, `workspace_controller.cpp`, `workspace_actions.cpp` |
| Slint UI | `native/ui/app_window.slint`, `components.slint`, `icons.slint`, `project_card.slint`, `settings_screen.slint` | `native/ui/project_controls.slint`, `project_workspace.slint` |
| Tests | `native/tests/ui_tests.cpp` | `native/tests/feature_tests.cpp`, `git_tests.cpp`, `icon_tests.cpp`, `process_fixture.cpp`, `process_tests.cpp`, `terminal_tests.cpp`, `server_tests.cpp`, `rust_tests.cpp`, `http_probe.hpp` |
| Build/docs | `native/CMakeLists.txt`, `native/README.md`, `REVIEW.md` | `docs/feature-expansion-request.md`, this report, `tasks/plan.md`, `tasks/todo.md`, `tasks/ledger.md` |

`launcher_core` contains the platform services; `launcher_assets` owns decoding; `launcher_workspace` handles UI orchestration. All worker completions enter Slint through guarded event-loop callbacks. A single-shot 50 ms coalescer exists only while data arrives; no idle polling was added. Streaming output does not replace unchanged card/action/URL models. Icon and Git view caches prevent core-cache eviction from causing repeated loads/checks. Discovery copies only its needed configuration fields.

## Verification

Release build: Windows x64, GCC 14.2, CMake/Ninja, Slint 1.18.1, `-O2 -DNDEBUG`, stripped executable, static GCC/C++/thread runtime. The existing Slint DLL and Windows system libraries remain prerequisites.

```powershell
cmake --build .audit/native-build --parallel 2
ctest --test-dir .audit/native-build --output-on-failure
```

For the full verification, temporary official Rust 1.99.1/Cargo 1.99.1 binaries were checksum-verified and supplied only on the test process PATH. They were not installed globally or included in the application package. The HTTP fixture tests were run with local-loopback access enabled because the ordinary tool sandbox blocks those requests.

The suite defines 15 targets, including all eight pre-expansion targets. Tests cover:

- Existing backend, persistence, IDE argument passing, clipboard API boundaries, watcher recovery, scanner coalescing and window lifecycle.
- New settings round-trip, Unicode names, ANSI split across chunks, output caps, malformed URL/IPv6 rejection, dynamic ports and local preference.
- Real Git clean/dirty/detached/non-repository/missing-tool states, inherited-environment isolation, cache and force-while-in-flight coalescing.
- Real helper launch/CWD/argv in Unicode/spaced/apostrophe directories, and actual execution of the prepared encoded PowerShell action.
- Real PNG/JPG/SVG import, managed copy after source removal, cache reuse, missing/invalid/external-reference rejection and reset/save rollback.
- Managed simultaneous actions, duplicate rejection, failure/timeout, bounded output, whole-tree graceful/forced Stop, independent jobs and destructor cleanup.
- Two simultaneous real offline npm servers on different assigned ports, successful HTTP requests, independent Stop, npm build/error and full-exit cleanup.
- Real offline `cargo run` serving an assigned HTTP port, URL/output detection, Stop/tree cleanup, and failed Rust compilation with exit code/output.
- Production Slint controller and physical Grid/List controls, action CRUD, run/stop, URL open/copy boundaries, streaming-model stability, icon/terminal preferences and responsive layouts.

Visual checks compared the existing Figma reference source/design tokens with rendered Grid, List, project workspace, action editor and Settings, including 820-pixel layouts. Screenshots are in `.audit/native-build/screenshots/`. The pass fixed overlapping header/output alignment, a missing chevron, and uninitialized card flags that falsely showed idle projects as running. Existing motion and reduced-motion behavior were preserved.

Final complete Release run: **15/15 passed, zero failed, zero skipped, 30.46 seconds**. Native UI tests took 12.58 seconds; real npm servers 6.25 seconds; Rust server/compile failure 3.66 seconds; window lifecycle 0.94 seconds. Full CMake build completed successfully before that run.

Tested executable: `.audit/native-build/ProjectLauncher.exe`, 4,507,136 bytes, SHA-256 `239F18D6F6E5EB87DBC69691294437047DD1A24D9147D754E0B96F485AB3447B`. `release/ProjectLauncher.exe` matches the tested build. All six payload files in `ProjectLauncher-Windows-x64.zip` match `release/SHA256SUMS.txt`. ZIP: 40,433,779 bytes, SHA-256 `F2F79148C10A63B19D9A0CD9C963CDC5FF46115B32B98AA31A8FCC6471C951AB`. The packaged runtime installer has a valid Microsoft signature. Evidence is saved in `.audit/feature-expansion-final-tests.log` and `.audit/feature-expansion-delivery.json`.

The existing `New folder/ProjectLauncher.exe` copy was updated on 2026-10-31. One remaining hidden instance at that exact path was sent the application's normal tray Exit command and exited normally. All six copied payload files and the checksum manifest match the verified release; no forced termination was used.

## Limits

- MSVC and a clean Windows VM were unavailable; the delivered build uses GCC. Shell icon insertion/global shortcut registration are substituted in automated lifecycle tests; actual notification-area visibility, login startup and shortcut conflicts still need a target-PC smoke test.
- Developer commands require the user's own installed tools and dependencies. Only controlled offline Node/npm and Rust fixtures were run; every third-party framework/version was not separately installed.
- The standalone GNU Rust linker rejects some Unicode object paths. The Rust fixture keeps its build-output directory ASCII while retaining a Unicode project/CWD. This is a developer-toolchain restriction; Launcher displays failures from those tools.
- Terminal-mode commands are deliberately user-owned: no managed output capture, running-state tracking or Stop. Managed commands must keep their server under the ordinary process tree; intentionally detached services are unsupported.
- Icons have documented size/format restrictions; unsupported standalone SVG features should be exported to PNG. Console output is best displayed as UTF-8; legacy encodings may show replacement characters.
- No RAM/CPU/startup benchmark or clean-PC execution claim is made. Managed development servers have their own resource cost.

Usage and exact limits are documented in [native README](../native/README.md).
