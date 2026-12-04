# Project Launcher for Windows

Native C++20 + Slint launcher for Windows 10/11 x64, version 1.2.0. The React application in `src/` remains the design reference; the native application does not require React, Node.js, Chromium, WebView2 or Electron. Development commands use your own installed tools.

## Running the release

Keep `ProjectLauncher.exe` and `slint_cpp.dll` together. On a PC without the Microsoft Visual C++ 2015–2022 x64 runtime, run the bundled, Microsoft-signed `vc_redist.x64.exe` once before opening the launcher. Windows supplies the remaining system libraries. The included runtime installer is a prerequisite installer, not the launcher.

When replacing an older version, first use the existing launcher's tray menu → **Exit**. If an older version is stuck without a window or tray icon, end its `ProjectLauncher.exe` task once in Task Manager. Closing a window in tray mode leaves that process running; opening another executable restores the existing process. Extract the updated bundle and launch its executable after exiting the old instance. Preferences remain in the existing settings file.

The MinGW release links its GCC, C++ and threading runtimes statically. Fonts and icons are embedded, so no development paths, font installation or internet connection are needed by the application. Font licenses are in `licenses/`. Slint licensing also applies: https://slint.dev/license/.

## Using the launcher

- Settings opens as a full page beside the sidebar. Use **Back to projects**, a workspace navigation item, or Escape to return. Custom editor fields expand through **Add custom editor** / **Edit custom editor**.
- The nickname editor uses the Figma dialog palette, typography, spacing and buttons. It focuses/selects the current nickname, supports Enter to save, Tab between actions and Escape to cancel, and never renames the underlying folder.
- Card/button hover feedback, dialog fades/rises, toast transitions, refresh rotation and switch motion use native Slint animation. Windows **Animation effects** controls reduced motion. The software renderer uses small position/path changes in place of unsupported rotation/scale transforms; refresh animation only runs during a scan.
- The initial root is the real Windows Documents known folder plus `PROJECTS`. Immediate subfolders appear as projects. Nested folders are not separate projects.
- **Add project** remembers a selected individual folder, including folders outside the root; it does not change the root or modify the folder. Duplicate paths are combined. Individually added folders are rechecked on refresh; root folder changes are monitored automatically.
- Settings → **Choose folder** changes the scanned root. Missing roots are handled by watching the closest accessible ancestor until the root appears. Monitoring errors are shown in the footer; Refresh retries.
- Click a card or Open to launch its folder in the one global default editor. Copy, pin and nickname controls act independently.
- Settings lists installed editors and marks unavailable choices. Detect editors refreshes detection from Windows App Paths, PATH and standard user/system installation locations. Command wrappers are resolved to their underlying executable.
- Custom editors have a name, executable picker and arguments. Save editor makes that editor the default. Select a saved custom editor to edit or remove it. `{path}` inserts the quoted absolute project path; when omitted, the path is appended. Select the real `.exe`, rather than `.cmd` or `.bat` scripts.
- Nicknames, pins, view, launch history, added folders and preferences persist in `%LOCALAPPDATA%\ProjectLauncher\settings.json`. Nicknames never rename folders. Failed saves leave the prior settings active and display an error.
- Ctrl+K focuses search; Ctrl+, opens Settings; Escape dismisses dialogs. The optional global Ctrl+Shift+P always shows/focuses the launcher. A conflicting shortcut is reported.
- With tray mode enabled and a tray icon available, minimizing or closing hides the window; the tray menu can Open or Exit. Without tray mode, closing exits and releases resources. Startup only hides the window when a usable tray icon exists. Reopening a hidden instance restores it.

Discovery uses one sleeping worker and publishes current-root results on the UI thread. Directory notifications only monitor folder-name changes, avoiding rescans on ordinary build-output file writes. Search runs in memory.

## Developer workspace

Both Grid and List cards include a **Terminal** button and a split **Run / Actions** control. The arrow opens a full project workspace beside the sidebar. **Run** executes the first saved action; with no actions it opens the editor. A running badge opens the same workspace. Existing Open, Copy, pin and nickname controls retain their behavior.

### Terminals and Git

Terminal opens the project directory in Windows Terminal when available, otherwise Windows PowerShell. Settings → Terminal accepts a custom `.exe` and argument template. `{path}` inserts the directory; `{command}` inserts the configured quick-action command. Quote placeholders in your template when your terminal expects a single argument, for example `--working-directory "{path}"`. Quick actions in a custom terminal require `{command}`. Templates are parsed into arguments before substitution. Terminal launching happens on a worker; spaces, apostrophes and Unicode paths are supported.

Git labels show branch plus Clean or a modified-file count, Detached HEAD, Not a Git repository, or an unavailable/error state. Details and Refresh Git are in the project workspace. Git runs asynchronously with one concurrent command, a five-second timeout, bounded output and cached results. Discovery, project interactions, explicit Refresh and managed-action completion trigger checks; no timer polls repositories. Refresh requested during an active check schedules one follow-up check. Git is optional and uses the installed `git.exe` from PATH.

### Project icons

Choose icon in the project workspace accepts PNG, JPG/JPEG and standalone SVG. The launcher saves a managed, resized PNG under `%LOCALAPPDATA%\ProjectLauncher\icons`; deleting the original source does not remove your icon. Reset restores the folder icon and removes an unused managed copy. Nicknames and actual folders remain unchanged. Missing/invalid icons fall back to the folder icon.

Decoding happens on a worker. Thumbnails are at most 96 pixels; the decoded cache holds 256 entries and visible/configured image objects are reused. Raster files are limited to 8 MB, 8192 pixels per dimension and 16 megapixels. SVG is limited to 2 MB and 4096 pixels per dimension, with scripts, DTDs and external resources rejected. SVGs requiring external assets/fonts should be exported to PNG first.

### Quick actions and servers

Add, edit and delete actions in each project's workspace. Set a name, command, optional working directory, execution mode, URL detection toggle and optional HTTP(S) URL. An empty directory means the project folder; relative directories are relative to that project. Actions and icon/terminal preferences persist in the existing settings file. Scanning, restoring a window and opening the launcher never execute actions.

Examples: `npm run dev`, `npm run build`, `npm test`, `cargo run`, or another command you normally run in Command Prompt. Commands intentionally use Windows `cmd.exe /D /S /C` semantics; select the project directory separately instead of embedding it in the command. Your tools must be installed and available to the launcher (restart the launcher after changing PATH). Up to 64 actions can be saved per project, with 16 managed actions active across projects. Duplicate launches of an active managed action are rejected.

Managed actions display Stopped, Starting, Running, Completed or Failed, with exit codes, recent stdout/stderr and Run/Stop controls. The most recent 64 KiB of normalized output is retained per run; at most 256 run records are cached. ANSI color/control sequences are removed. HTTP(S) URLs advertised by development tools are detected across output chunks, including dynamic ports, IPv4 and IPv6. Local/loopback addresses are preferred over private-network addresses; wildcard bind addresses are normalized to loopback. Public output URLs are ignored; an explicit configured HTTP(S) URL may be public. No URL is invented or opened automatically. Choose a URL and use Open browser or Copy URL yourself.

**Managed process policy:** each action owns a Windows Job Object assigned before the suspended root command resumes. Stop requests Ctrl+Break, waits up to 1.5 seconds for the owned tree, then force-stops that job if needed. The UI identifies the forced fallback. Full Exit stops all managed jobs; hiding/minimizing to the tray leaves them running. When a root command finishes, remaining children in its job are also cleaned up. Processes are never selected for termination by name or port. Detached commands that intentionally escape ordinary job inheritance are unsupported.

**Open in terminal mode:** the terminal owns the command. Launcher records that the terminal opened, but does not capture output, detect its running state, provide Stop, or terminate it on Exit. Stop it in that terminal. The built-in terminal action stays interactive after its command finishes.

Developer servers consume their own CPU/RAM; their resource use is separate from the launcher. No startup, memory or idle-CPU benchmark is claimed.

## Build prerequisites

- Windows 10/11 x64
- CMake 3.21+
- Slint C++ SDK 1.18.1, with its CMake package, headers, compiler and compatible Windows DLL
- Visual Studio 2022 Build Tools with Desktop development with C++, or MinGW-w64 GCC 14+
- Ninja if using the Ninja generator

Use a Developer PowerShell for MSVC. For MinGW, put the compiler's `bin` directory on PATH so its build-time compiler dependencies can load. Set the SDK path explicitly; no user-specific installation path is encoded in CMake.

### MSVC

```powershell
cmake -S native -B native/build-msvc -G "Visual Studio 17 2022" -A x64 -DSlint_DIR="C:/path/to/slint/lib/cmake/Slint"
cmake --build native/build-msvc --config Release
ctest --test-dir native/build-msvc -C Release --output-on-failure
```

### MinGW + Ninja

```powershell
cmake -S native -B native/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++.exe -DSlint_DIR="C:/path/to/slint/lib/cmake/Slint"
cmake --build native/build --parallel 2
ctest --test-dir native/build --output-on-failure
```

Use a fresh build directory when changing compilers. Normal CMake Release defaults enable compiler optimization; do not reuse an older cache that cleared `CMAKE_CXX_FLAGS_RELEASE`.

## Tests

CTest defines 15 targets: the original eight plus feature/persistence/URL, process-tree, terminal, Git, icon, real npm-server and real Rust-server tests. Git tests require Git. npm and Rust fixtures run offline without third-party dependencies, use dynamic loopback ports and make local HTTP requests. They require Node/npm and Rust/Cargo respectively; those two targets explicitly skip with code 77 when their tools are absent. Supply tools on the test process PATH; no installation is performed by CTest. The standalone GNU Rust linker's codepage limitation is handled in the fixture by keeping compiler output in an ASCII path while retaining the Unicode project working directory.

Tests cover graceful/forced tree cleanup, simultaneous servers, independent Stop, full-exit cleanup, duplicate prevention, bounded output, actual PowerShell encoded command execution, Unicode/quoted arguments, managed icon copies/cache, Git refresh during an active request and config-save rollback. Rendered UI tests exercise the real Grid/List controls, action CRUD/run/stop/browser/copy boundaries, model stability during streaming output and responsive screens.

Restore regressions check Slint visibility transitions, redraw requests, minimized/maximized state, repeated frame preservation and open Settings/nickname state. Single-instance boundary tests check that restoration is dispatched to the owning UI thread. Settings/folder fixtures are isolated below the test working directory. Clipboard/browser tests substitute native boundaries instead of changing the desktop clipboard or opening a browser. UI tests render into memory without creating a desktop window or changing startup settings; screenshots are written under the build directory's `screenshots/` folder.

`window_lifecycle_tests` creates its own real Windows/winit windows and exercises native close, minimize, restore and Exit messages. It checks registration against the live HWND, hidden-instance discovery and restore, startup hiding, tray/subclass failure fallback and Explorer tray-loss recovery. Shell icon insertion and global shortcut registration are substituted, so this test does not create notification icons or register desktop shortcuts. Login settings are not changed.

A PowerShell wrapper is also available: `native/tests/run_isolated_tests.ps1 -BuildDirectory <build-directory>`. It now uses CMake/CTest directly; no production source is rewritten for tests.

## Packaging

```powershell
./native/scripts/package.ps1 -BuildDirectory native/build -RuntimeInstaller "C:/path/to/vc_redist.x64.exe"
```

This installs the application, inferred DLLs, README and font licenses into `release/`, and copies the supplied runtime installer after verifying its Microsoft signature. Obtain that installer from Microsoft's official download: https://aka.ms/vs/17/release/vc_redist.x64.exe. The script never installs it on the development PC. Do not claim the application is dependency-free or standalone without its Slint DLL and the Visual C++ runtime.

Actual desktop tray, login-startup and global-shortcut behavior should also be smoke-tested on the target PC. Automated offscreen tests are not a substitute for those Windows-shell checks. No startup-speed, RAM or idle-CPU figures are claimed without measurement.
