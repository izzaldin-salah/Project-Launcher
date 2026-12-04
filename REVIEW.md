# Project Launcher repair verification — 30 October 2026

The native application now includes the developer workspace expansion (version 1.2.0): terminals, cached Git status, managed project icons, per-project quick actions and local server management. All 15 Release CTest targets passed with no skips (30.46 seconds), including real npm and Rust HTTP servers. See [the expansion report](docs/feature-expansion-report.md) for features, the complete changed-file inventory, tests and limitations. Earlier repair history is retained below.

## Delivered

- `release/ProjectLauncher.exe` — optimized native C++20 application, 4,507,136 bytes. SHA-256: `239F18D6F6E5EB87DBC69691294437047DD1A24D9147D754E0B96F485AB3447B`.
- `release/slint_cpp.dll` — required Slint runtime.
- `release/vc_redist.x64.exe` — Microsoft's signed runtime prerequisite installer. Signature verified as Valid / Microsoft Corporation. It was packaged, not installed on this development PC.
- Updated runtime/build instructions and embedded-font licenses in `release/`.
- `ProjectLauncher-Windows-x64.zip` — distributable release bundle.
- Rendered evidence: `native/screenshot_slint.png`, `native/screenshot_list.png`, `native/screenshot_settings.png`.

Executable SHA-256: `BB8971F8D3FA821E2AFCB8183B1B357B1959DA244669EE4AB88389CB1D25B5C0`. The packaged executable matches the tested build byte for byte. Backups of earlier repairs are under `.audit/pre-repair`, `.audit/restore-before` and `.audit/tray-before`.

## Corrections

| Finding | Correction and evidence |
| --- | --- |
| Missing-root watcher crash | Worker threads are always joined; overlapped reads are cancelled and drained before releasing their storage. Restart/shutdown tests pass. |
| False clipboard success | Copy uses the real window owner, checks native API results, frees memory on failure and only reports success after ownership transfer. Boundary tests verify Unicode content, failure paths and allocation ownership without touching the desktop clipboard. Rendered Copy clicks are verified not to launch the project. |
| Missing custom editor settings | Settings now offers installed/unavailable editors, detection refresh, executable picker, name and argument fields, and save/remove for multiple custom editors. Controller tests cover browsing, persistence, removal and default selection. |
| PATH command wrappers failing | Detection resolves App Paths/PATH and VS Code-style bin wrappers to the real executable. Batch scripts are explicitly rejected as custom executables. No shell interpolation is used. |
| Incorrect quoting | A real helper executable is launched asynchronously from a path with spaces and receives an Arabic project path correctly, including quoted/repeated `{path}` placeholders. Quoting round trips also cover drive roots, trailing backslashes, empty arguments and quotes. |
| UI-thread filesystem scans | A dedicated condition-variable worker scans configuration snapshots. Pending requests coalesce and results carry generations, so stale-root results are discarded. Tests verify the worker thread, coalescing and rapid root switching. Search remains entirely in memory. |
| Excess monitoring work | Watchers subscribe to immediate directory-name changes rather than recursive file writes. Tests verify creation, rename, deletion and ignoring ordinary file writes. |
| Missing-root recovery/status | Monitoring watches the nearest existing ancestor and rebinds as missing path components appear. Tests cover multi-level creation, root deletion and recreation. Failures and scan time are shown accurately in the footer. |
| Hidden instances/startup | All custom hide/show paths now use Slint's visibility API, restoring full software-surface invalidation after hiding. Reopening dispatches a message to the owning UI thread instead of directly showing its HWND. Restore clears minimization without clearing maximization, requests a redraw, then focuses. Startup only hides with an available tray icon. Closing exits when tray mode is off; minimizing/closing hides when it is on. Explorer restart attempts to restore the tray icon. |
| Silent Windows integration failures | Startup writes/deletes, hotkey registration and tray insertion check results. The controller retains the prior preference when registration or saving fails. Mocked controller tests exercise success/failure paths without changing Windows login settings. A boundary test verifies single-instance restore message dispatch and foreground permission transfer. |
| Unsafe or silent settings persistence | Explicit profile paths isolate tests. Writes use unique temporary files, flushing and atomic same-directory replacement. Failures roll back preferences. A controlled read-lock test first failed, then passed after a bounded transient-sharing retry; permanent errors still report failure. Invalid/missing JSON and field values recover gracefully. |
| Unicode initials/search | Initials preserve complete Unicode characters. Search uses Windows Unicode case matching. Arabic and Cyrillic cases and normalized path associations are covered. |
| Incorrect Recently opened | Only successfully recorded launches appear; they are ordered newest first. Never-opened pinned projects are excluded. |
| Add project replacing the root | The selected folder is saved as an individual project association. The root stays unchanged, nested folders are not accidentally added, and duplicates are combined. Controller tests cover repeat selection and restart persistence. |
| Nonportable CMake | Removed machine-specific SDK/runtime paths and unconditional GCC flags. CMake has separate MSVC/MinGW options, CTest registration, normal Slint discovery and installation rules. The provided PowerShell wrapper now uses these directly instead of rewriting sources. |
| Incomplete release dependencies | The package includes Slint and the official Visual C++ runtime installer, with accurate instructions. MinGW support runtimes are linked statically; import inspection shows no pthread DLL dependency. The obsolete pthread DLL was moved to the backup. |
| External asset/font paths | DM Sans, Manrope and the icon are embedded. Generated UI code has no `load_from_path` resource calls. Font licenses are packaged. |
| Visual/layout faults | Fixed overflowing grid metadata, excessive list spacing, invisible More dots, footer placement, long-path elision, responsive header/search sizing and scroll behavior. Replaced the old black reference screenshot with a real offscreen render. Grid, list, Settings and 820/960/1440-pixel layouts were rendered and inspected. |
| Keyboard/dialog behavior | Ctrl+K focuses search, Ctrl+, toggles Settings, and Escape dismisses dialogs. Rendered interaction tests cover nickname options, Escape and the actual List toggle. Settings content scrolls at smaller window sizes. |

## Verification performed

Native build: GCC 14.2 / CMake / Ninja / Slint 1.18.1, Windows x64, Release with `-O2 -DNDEBUG` and stripped executable.

```powershell
cmake --build .audit/native-build --parallel 2
ctest --test-dir .audit/native-build --output-on-failure
```

**8/8 targets passed:** original unit tests, Unicode/persistence regressions, real helper-process launch tests, watcher recovery tests, scanner-worker tests, native clipboard/window boundary tests, rendered UI/controller integration tests, and real Windows/winit lifecycle tests.

The rendered tests use Slint's software renderer and the production controller, with an in-memory platform and deterministic picker/native-integration substitutes. They exercise mouse events for Copy, Open, nickname options and List view; save/reload nicknames and preferences; add folders without changing the root; reject stale scans; handle failed writes; and resize the UI. Native clipboard and startup state on this PC were not changed.

React reference verification: locked dependencies installed successfully, `npm run build` passed, and `tsc --noEmit` passed. React source and design CSS were preserved. The local dev server is available at `http://127.0.0.1:8443/`.

## Verification limits

- MSVC is not installed in this environment. The MSVC CMake branch and instructions are implemented, but an actual MSVC compile was not run. The delivered executable was built with GCC.
- Native lifecycle tests now exercise real Windows/winit message delivery, hiding, hidden-window lookup, restoration and close/Exit behavior. Shell icon insertion and shortcut registration still use substitutes; actual tray visibility/menus, shortcut conflicts and login startup warrant a target-PC smoke test.
- A clean Windows VM was unavailable. Dependency imports and the bundled installer signature were inspected; clean-PC execution was not tested.
- The connected in-app browser could not reach this machine's loopback server. React was built/type-checked and compared through source/design tokens; a running-browser side-by-side screenshot comparison was unavailable.
- RAM, idle CPU and startup latency were not benchmarked. Unsupported performance numbers were removed from the README.
- The workspace is not a Git repository. Changes remain in place; no commit was made.

See `native/README.md` for building, testing, packaging and usage instructions. On a PC without the Visual C++ x64 runtime, install the bundled Microsoft prerequisite before launching the app, and keep the Slint DLL alongside the executable.

## Restore repaint follow-up

The user reported a mostly transparent client area after minimizing and reopening. Direct Win32 hide/show calls bypassed Slint's full-surface invalidation when showing a hidden window. These paths now use Slint hide/show, including minimize-to-tray, close-to-tray, startup hiding, tray/global-shortcut restore and reopening the executable. Eight alternating normal/maximized hide/restore cycles preserve rendered content in the offscreen regression, and Settings/nickname state survives restoring. The visibility and single-instance regression checks both failed against the previous implementation before the fix; all seven targets pass afterward (9.55 seconds total). Actual Windows compositor/tray repaint still requires desktop confirmation. See [window restore investigation](docs/window-restore-fix.md) for the source evidence and test limits.

## Missing tray / hidden-process follow-up

A new native regression reproduced `HWND immediately after initialize: 0`, followed by a valid HWND inside the event loop and zero tray registration calls. Slint/winit creates the native window after initialization. The launcher had therefore skipped subclassing, tray insertion and hotkey setup. Its default close behavior hid the window while `RunUntilQuit` kept the process alive. Earlier offscreen tests did not exercise this startup ordering.

Native setup now runs through a queued UI event after window creation. Slint's close-request callback is always installed: it hides only while tray mode has a registered icon, and otherwise explicitly quits the event loop. Subclass installation failure disables background integration and leaves the window visible. Seven real-window scenarios cover close/reopen, minimize/tray restore, real Exit, no-tray close, failed tray/subclass setup, startup success/failure and Explorer tray loss. All eight CTest targets passed after this fix (10.26 seconds total). These tests use real HWNDs and message delivery with substituted shell registrations; they do not claim a visual inspection of Windows notification icons. See [tray lifecycle investigation](docs/tray-lifecycle-fix.md).

## UI follow-up

Settings is now a full workspace page. The nickname editor follows the Figma dialog styling, and native hover, dialog, toast, switch and refresh motion has been added with Windows reduced-motion support. All seven native test targets passed after this update. See docs/ui-refinement.md for the implementation and rendered test evidence.

