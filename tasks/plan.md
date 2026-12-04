# Developer workspace expansion

Requested specification: [feature-expansion-request](../docs/feature-expansion-request.md). Execute sequentially in this chat with one agent, as explicitly requested. The user has authorized implementation and asked not to stop at planning. The workspace has no Git repository; preserve a source backup in `.audit/feature-expansion-before`.

## Design

Keep the Figma shell, card sizing, typography, colors and motion. Add a terminal button and compact Actions control to both card views. Keep nickname editing available through More; add icon selection/reset and a project action panel there. The action panel uses the existing full-page settings pattern with action rows, an editor and recent output. A running badge opens the panel. Terminal preferences join Settings.

Extend existing settings with optional terminal preferences, project icon assignments and per-project actions with stable IDs. Old profiles remain valid. Only explicit Run launches an action. Managed actions run user-authored commands through Windows cmd with a separately supplied working directory, redirected output, a kill-on-close Job Object, and suspended creation before job assignment. Each action has an event-driven monitor/reader, bounded output and a stop event; no idle polling. Stop attempts Ctrl+Break through a short-lived signal-helper mode, then force-stops only that job after a deadline. Hiding does not stop jobs. Full exit stops and joins all managed actions. Terminal actions are user-owned and not killed on exit.

One sleeping Git worker limits concurrency to one CLI command, caches results and coalesces refresh requests. Initial project rendering precedes Git work. Refresh triggers are discovery, explicit refresh, project interaction and action completion; no periodic polling. Timeouts and bounded output apply to Git processes too.

One icon worker decodes and resizes local files, writes managed copies under the profile's icon directory and caches bounded RGBA thumbnails. Main-thread Slint images are constructed from cached pixel data; no decoding in card rendering. Missing/invalid files fall back gracefully. PNG/JPG are required; SVG is supported if the native decoder can safely rasterize it.

URLs are parsed after ANSI normalization and bounded across output chunks. Keep detected local and network URLs separate, prefer local, allow an optional explicit HTTP(S) URL, and never open a URL automatically. Only a user click opens the validated selection.

## Phase 1 — core services (must pass before UI integration)

1. Configuration types/persistence: backward compatible round-trip, action IDs/validation, terminal settings, icon metadata.
2. Native process foundation: safe argv quoting, redirected asynchronous output, timeouts, Job Objects, duplicate prevention, simultaneous actions, completion/error states, bounded output, graceful/forced stopping and cleanup.
3. ANSI/URL detector: chunk boundaries, localhost/loopback/IPv6/private addresses, dynamic ports, local preference, invalid URL rejection.
4. Terminal launcher: Windows Terminal detection, PowerShell fallback, custom executable/templates, Unicode/spaces in working directories; test using owned helpers.
5. Git service: real temporary Git repositories (clean/modified/non-repository/detached), missing executable/timeouts, cache/coalescing.
6. Icon service: formats, managed copy, decoding/resize cache, missing/invalid images.

Use isolated fixtures and failure-first regression tests. Build with the existing CMake/CTest setup. No real projects, login settings or user clipboard changes.

## Phase 2 — UI integration

7. Add card fields and compact controls to Grid/List without displacing names or existing actions. Keep Copy, pin and nickname independent of card launch.
8. Add project action screen for CRUD, working directory picker, terminal/managed mode, server mode, optional URL, one-click Run/Stop, execution status, exit code, recent output and URL actions.
9. Integrate Git/image/process services with controller callbacks through the Slint event loop and lifetime guards. Refresh metadata on interaction and process completion. Keep the previous native window/tray lifecycle fix intact.
10. Add terminal settings and icon pick/reset controls using existing Figma fields/buttons. Render representative screens and responsive sizes, exercise controls in offscreen tests and compare the design reference source.

## Phase 3 — verification and delivery

11. Run all existing and added native targets, real npm server fixtures with dynamic ports, concurrent/duplicate/action failure/stop cleanup cases, and Rust fixture when the toolchain is available. Report unavailable toolchains honestly.
12. Review process ownership, handle inheritance, callbacks after teardown, config save rollback, output/URL parsing, caches and native close/reopen behavior. Fix regressions and rerun affected checks.
13. Build Windows x64 Release, package runtime/fonts/instructions, update ZIP/checksums and the user's `New folder` copy when unlocked. Verify all packaged executables match the tested build. Report features, changed files, tests, executable and limits.

## Risks to verify

- Commands containing quotes, shell metacharacters and Unicode paths must preserve intentional command semantics without inserting project paths into shell source.
- Job assignment must happen before any child can spawn; stop/exit must never target unrelated process names or ports.
- Concurrent child launches must inherit only their own pipe handles.
- Bounded output must handle UTF-8/ANSI split across chunks and avoid retaining stale URLs between runs.
- Replacing/deleting icon files, malformed settings and failed saves must not erase old user associations.

Progress is tracked in [todo](todo.md).
