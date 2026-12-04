# Project Launcher — Feature Expansion

## Role

Act as a Senior C++20 Windows Desktop Engineer and Slint UI Developer.

Extend my existing **Project Launcher** application with four new features:

1. Open Terminal Here
2. Git Status & Branch
3. Custom Project Icons
4. Project Quick Actions & Local Development Server Manager

**Existing stack:** C++20, Slint UI, Windows APIs, CMake.

## Critical Requirements

- Inspect the existing codebase before implementing changes.
- Preserve the current Figma-based UI/UX design.
- Integrate new controls naturally into existing project cards and screens.
- Do not redesign the application.
- Preserve all existing features, configuration, and user data.
- Avoid breaking List/Grid views, Working Now, nicknames, search, and IDE launching.
- Do not introduce Electron, React, WebView2, Chromium, or a background web server.
- Minimize CPU, memory, disk access, and unnecessary background processes.

---

# Feature 1 — Open Terminal Here

Add a terminal icon to every project.

When clicked:

- Open Windows Terminal in the selected project's directory.
- Fall back to PowerShell if Windows Terminal is unavailable.
- Support custom terminal executables in Settings.
- Correctly handle project paths containing spaces and Unicode.
- Do not modify project files.

The terminal must launch immediately without blocking the launcher.

---

# Feature 2 — Git Status & Branch

Display Git information for projects containing Git repositories.

Show:

- Current branch name.
- Clean or modified working-tree indicator.
- Optionally, the number of changed files.
- A clear indication when a folder isn't a Git repository.

Example:

**My AI Server**

`AntigravityAPI`

`main · 3 modified`

Implementation:

- Use Git CLI commands asynchronously.
- Never block the Slint UI thread.
- Cache results.
- Refresh when a project is selected, when the user explicitly requests a refresh, or when its status may have changed.
- Avoid continuous Git polling.
- Limit concurrent Git subprocesses.
- Handle missing Git installations, detached HEAD, and command failures.
- Use timeouts so a slow repository cannot freeze the application.

Git information should not delay the initial project list display.

---

# Feature 3 — Custom Project Icons

Allow users to customize the icon displayed for each project.

Requirements:

- Support PNG, JPG, and SVG where practical.
- Allow choosing an icon from a local file.
- Provide a default folder icon.
- Allow resetting to the default icon.
- Display custom icons in List and Grid views.
- Preserve the original project nickname and folder name.
- Persist icon assignments across restarts.

Performance:

- Cache resized icons.
- Limit displayed icon dimensions.
- Avoid repeatedly decoding image files.
- Load icons lazily when practical.
- Handle missing or invalid icon files gracefully.

Save icon metadata in the existing configuration system, and use managed copies when necessary to keep icons available.

---

# Feature 4 — Project Quick Actions & Local Server Manager

This is the most important new feature.

Allow users to configure executable actions for individual projects and run them directly from Project Launcher.

## 4.1 Quick Actions

Each project can have multiple custom actions.

Examples:

- Start development server: `npm run dev`
- Start Next.js: `npm run dev`
- Start Vite: `npm run dev`
- Start Rust application: `cargo run`
- Build project: `npm run build`
- Run tests: `npm test`
- Open GitHub repository
- Run another custom development command

The user should be able to:

- Add an action.
- Edit its name and command.
- Delete it.
- Select the working directory.
- Choose whether it opens a terminal or runs as a managed process.
- Run it using one click.
- Stop managed processes.
- View execution status.

Actions are configured per project and stored persistently.

Never execute commands automatically just because the launcher opened or scanned a project.

## 4.2 Local Development Server Manager

For actions that start a local development server, implement additional functionality.

When the user clicks **Run**:

1. Launch the configured command inside the project's directory.
2. Capture stdout and stderr asynchronously.
3. Show a running indicator.
4. Detect the local URL advertised by the server.
5. Display the detected URL.
6. Allow opening the URL in the default browser.
7. Allow copying the URL.
8. Allow stopping the running server.

### Example

Project: **Music Room**

Command: `npm run dev`

Status: Running

Local URL: `http://localhost:5173`

Available actions:

- Open Browser
- Copy URL
- Stop Server

### URL detection

Support common development servers including:

- Vite
- Next.js
- React development servers
- Angular
- Other tools that print local HTTP addresses

Detect URLs from process output.

Recognize examples such as:

- `http://localhost:5173`
- `http://127.0.0.1:3000`
- `http://localhost:4200`

Normalize ANSI-colored terminal output before parsing.

Do not assume a fixed port.

Do not invent a URL if none was detected.

Allow manually configuring an optional URL for tools that do not print their address.

When several URLs are detected, distinguish local and network addresses, preferring a local address for browser opening.

Do not automatically open arbitrary URLs printed in process output.

## 4.3 Running Process Management

Each managed action should have a clear state:

- Stopped
- Starting
- Running
- Completed
- Failed

Requirements:

- Prevent duplicate launches of the same managed action.
- Allow independent actions to run simultaneously.
- Display failures and exit codes where available.
- Capture a bounded amount of recent output.
- Use asynchronous pipe reading.
- Avoid busy-waiting.
- Use native Windows process management.
- Handle executable paths and arguments safely.
- Use Windows Job Objects or equivalent reliable process-tree management where appropriate.
- Provide graceful shutdown when supported, with a clearly identified forced-stop fallback.
- Never terminate unrelated processes based only on executable names or port numbers.
- Do not automatically kill managed servers when the launcher window is merely hidden.

When the application fully exits, follow a clear documented policy for managed child processes. Default to safely stopping managed processes, with explicit handling for graceful and forced shutdown.

## 4.4 Quick Actions Interface

Extend existing project cards with a small Run/Actions control.

Maintain the existing Figma layout.

Each project should expose:

- Open in IDE
- Open Terminal
- Run Quick Action
- Copy Path
- Existing Working Now pin
- Existing nickname and icon functionality

When a server is running, display a compact status such as:

**Running · localhost:5173**

Clicking it should reveal options to open the browser, copy the URL, stop the server, or inspect recent output.

Implement a simple per-project Quick Actions configuration panel using existing UI design patterns.

Support both List and Grid views.

Do not allow new controls to overcrowd project cards.

---

# Architecture & Performance

Organize the implementation into maintainable components appropriate for the existing codebase.

Suggested responsibilities:

- TerminalLauncher
- GitStatusService
- ProjectIconManager
- QuickActionManager
- ProcessManager
- LocalUrlDetector

These are logical responsibilities, not mandatory file names. Reuse existing abstractions where suitable.

Technical requirements:

- No background polling loops.
- No unnecessary persistent child processes.
- Use worker threads or asynchronous operations where needed.
- Keep all blocking I/O off the UI thread.
- Update Slint UI state on the appropriate event-loop thread.
- Use bounded buffers for process output.
- Cache Git results and decoded icons.
- Clean up process handles, pipes, and threads correctly.
- Preserve backward compatibility with existing settings.
- Handle Windows Unicode paths.
- Build for Windows x64 Release.

The launcher itself should remain lightweight even when several projects are registered.

Development servers naturally consume additional system resources while running; distinguish their resource usage from the launcher's own resource usage.

---

# Implementation Workflow

Complete the following three phases sequentially using one coding agent.

## Phase 1 — Core Services

Implement and test:

- Terminal launching
- Git status detection
- Icon management
- Quick Action configuration
- Managed process execution
- URL detection

## Phase 2 — UI Integration

Integrate every feature into the existing Slint interface.

Preserve the current layout, visual design, animations, and interactions.

Implement states, controls, indicators, and configuration panels.

## Phase 3 — Testing & Optimization

Compile and test the application.

Test:

- Launching terminal in directories with Unicode and spaces.
- Git clean, modified, non-repository, and detached-HEAD states.
- Custom icons, missing files, and icon caching.
- Running and stopping npm development servers.
- Running Rust commands.
- Detecting dynamically assigned ports.
- Missing or invalid commands.
- Simultaneous server execution.
- Duplicate launch prevention.
- Process cleanup.
- Quick Actions persistence.
- Correct behavior in List/Grid layouts.
- Existing Project Launcher functionality.

Use temporary test projects instead of modifying real project data.

Compare updated screens with the existing Figma reference.

Fix build errors and obvious regressions.

---

# Final Instructions

Do not rebuild the application from scratch.

Do not replace existing architecture unnecessarily.

Do not stop at planning. Implement the features in the current workspace.

Complete and verify each phase before advancing.

Use one agent; no subagents or orchestration required.

At completion, report:

1. Features implemented.
2. Files modified or created.
3. Build and test results.
4. Executable location.
5. Any remaining limitations.

**Goal:** Transform Project Launcher into a lightweight developer workspace where I can find projects, open them in my IDE, inspect Git status, launch terminals, run development servers, and access their local URLs without manually typing commands.
