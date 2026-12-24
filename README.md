# Launchdeck

Fast, lightweight native Windows 10/11 (x64) desktop project launcher built with **C++20** and **Slint** — zero Electron, WebView2, or Node.js runtime overhead (~20 MB RAM, 0% idle CPU).

![Launchdeck — All Projects](assets/screenshots/all-projects.png)

![Launchdeck — Preferences](assets/screenshots/preferences.png)

## Download

Grab the latest Windows x64 installer (`Launchdeck-Setup-Windows-x64.exe`) and `SHA256SUMS.txt` from [GitHub Releases](https://github.com/izzaldin-salah/Project-Launcher/releases/latest).

- Per-user install (no admin privileges required)
- Automatically installs the Visual C++ runtime if missing
- Built-in in-app updater with SHA-256 verification

> **Windows SmartScreen note:** Release builds are currently unsigned open-source binaries, so Windows Defender SmartScreen may display *"Windows protected your PC"* on first run. Verify the installer hash against `SHA256SUMS.txt` (`Get-FileHash Launchdeck-Setup-Windows-x64.exe -Algorithm SHA256`), then choose **More info → Run anyway**.

## Features

- **Instant project discovery & live watching:** Watches your primary `PROJECTS` root plus any additional folders with real-time filesystem updates and automatic repo favicon detection.
- **80+ tech stacks & companion tool links:** Detects languages, frameworks, and game engines for cards and sidebar filtering, plus companion cloud dashboards (Supabase, Firebase, Vercel, Netlify, Cloudflare, Expo, Fly.io, Convex) and per-project custom bookmarks.
- **Multi-stack script & dev server detection:** Automatically discovers runnable scripts across Node/Bun/pnpm/Yarn, Deno, Python (Django/FastAPI/Flask/Streamlit/pytest), Rust/Tauri, Flutter/Dart, Go, .NET, PHP/Laravel, Ruby/Rails, Maven/Gradle, CMake, Elixir, Zig, Docker Compose, Justfile, Taskfile, and Makefile—with live streaming logs, copyable output, and automatic localhost URL detection.
- **Git awareness:** Live branch, dirty working tree status, Dirty-first sorting, and one-click GitHub/GitLab remote open.
- **Working Now pinning & sorting:** Pin active repos, sort by **Recent**, **A–Z**, or **Dirty**, assign per-project editor overrides, and search instantaneously (`Ctrl+K`).
- **Actionable attention inbox & native Windows integration:** Frameless rounded window chrome, optional close to system tray, configurable global hotkey (default `Ctrl+Alt+L`), launch at startup, and custom IDE/terminal presets (VS Code, Cursor, Zed, Antigravity IDE, or custom `.exe`).

## Project Structure

```text
├── .github/                  # Windows CI and automated release workflows
├── assets/
│   ├── fonts/                # Embedded IBM Plex Sans & Mono fonts + OFL license
│   ├── icons/
│   │   ├── editors/          # IDE & terminal icons
│   │   ├── stacks/           # 80 Simple Icons tech-stack SVGs
│   │   └── ui/               # Interface & window-control SVGs
│   └── app.ico                   # Shared Windows, Slint, and installer icon
├── installer/                # Inno Setup 6 installer script (launchdeck.iss)
├── scripts/                  # Dev watcher, staging, and installer build scripts
├── src/                      # C++20 application, scanner, Git, process & updater modules
├── tests/                    # 15 CTest suites (unit, Git, process, terminal, UI & lifecycle)
├── third_party/              # Vendored nlohmann/json header
├── ui/                       # Slint desktop UI views & components
├── app.rc                    # Windows executable icon & version metadata
└── CMakeLists.txt
```

## Building from Source (Windows x64)

### Prerequisites
- Windows 10/11 x64
- [Slint C++ SDK 1.18+](https://github.com/slint-ui/slint/releases)
- MSYS2 UCRT64 (`mingw-w64-ucrt-x86_64-gcc`, `cmake`, `ninja`) or MSVC 2022
- Optional: [Inno Setup 6](https://jrsoftware.org/isinfo.php) to build `Launchdeck-Setup-Windows-x64.exe`

### Configure, Build, and Test

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_CXX_COMPILER=g++.exe `
  -DSlint_DIR="C:/path/to/slint/lib/cmake/Slint"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

### Fast Local Dev Loop

```powershell
./scripts/dev.ps1 -Watch
```

### Build Windows Installer

```powershell
./scripts/build-installer.ps1 -BuildDirectory build -DownloadVCRedist
```

## Licenses

- Launchdeck is licensed under the GNU General Public License v3.0 ([LICENSE](LICENSE)).
- Embedded IBM Plex fonts are licensed under the SIL Open Font License (`assets/fonts/OFL-IBMPlex.txt`).
- Slint licensing applies: https://slint.dev/license/.
