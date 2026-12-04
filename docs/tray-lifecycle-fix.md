# Missing tray and hidden process — 30 October 2026

The user reported that closing the launcher left it running with no tray icon, and launching it again did not restore it. Ending its task was the only recovery.

## Reproduced cause

An integration test running the production controller on the actual Windows/winit backend printed:

```text
HWND immediately after initialize: 0
HWND in event loop: 0x260914; tray adds: 0
FAIL: native integrations were not attached to the live Slint HWND
```

The controller queried the native handle immediately after `show()`, before the window existed. Its `if (hwnd)` block skipped subclassing, tray insertion and shortcut registration. The unhandled Slint close request then hid the window. The app uses `RunUntilQuit`, so the process remained alive. Reopening sent a restore message to a window that had no installed message handler.

The [Slint event-loop source](https://github.com/slint-ui/slint/blob/v1.18.1/internal/backends/winit/event_loop.rs#L90-L103) creates inactive windows during `resumed`; queued UI callbacks are dispatched afterward. A zero-delay timer is insufficient: timers may run during `new_events`, before `resumed`.

## Change

- Queue native setup with `slint::invoke_from_event_loop` and retrieve the HWND there. Check subclass installation before registering shell features.
- Install `Window::on_close_requested` independently of native setup. With tray mode and a registered icon, return Slint's hide response. Otherwise explicitly quit the event loop so an inaccessible background process is not left running.
- Retain Slint hide/show for surface repaint and the UI-thread restore message for secondary launches.
- On tray or subclass setup failure, keep the window visible and let Close exit. On Explorer tray-recreation failure, restore the window and fall back to exit on Close.

No periodic native-handle polling or redraw loop was added.

## Verification

The new `window_lifecycle_tests` target creates real Windows/winit windows owned by the test, uses the production controller and native message delivery, and keeps all settings in isolated fixtures. It checks seven scenarios: tray enabled, tray disabled, failed tray insertion, failed subclassing, startup with a tray, startup with failed tray insertion, and Explorer tray loss.

It exercises `WM_CLOSE`, hidden-window lookup plus the restore message, `SC_MINIMIZE`, tray-click callback delivery and tray Exit. The event loop must return through production Close/Exit behavior; a three-second watchdog fails the scenario if it remains stuck. Registrations target the actual live HWND and are cleaned up when the controller exits. Shell insertion and global shortcut registration are substituted; no real notification icons, desktop shortcuts or login entries are changed.

All eight CTest targets passed after the optimized Release build. Actual shell icon visibility and interactive tray-menu presentation remain target-PC checks.

For the already-stuck old process, end its task once before replacing its executable. The source fix only takes effect in the new process; opening the replacement while the old instance still holds its mutex cannot upgrade that running process.
