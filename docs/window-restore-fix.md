# Window restore repaint — 30 October 2026

The reported screenshot shows Explorer behind most of the launcher's client area, while the search field and project rows remain visible. The application's custom minimize-to-tray and close-to-tray paths used `ShowWindow(SW_HIDE)`; restore used native `SW_SHOW` / `SW_RESTORE`. This left Slint's visibility state unchanged.

Slint 1.18.1's [Windows/winit visibility implementation](https://github.com/slint-ui/slint/blob/v1.18.1/internal/backends/winit/winitwindowadapter.rs#L1557-L1566) explicitly marks the full surface dirty when showing a previously hidden window. Its source explains that Windows can discard hidden-window pixels without the software surface's buffer age accounting for that. The native calls bypassed this invalidation, matching the partial repaint symptom.

The controller now hides and shows through Slint. Restore clears minimization, preserves the maximized property and explicitly requests a redraw. Startup hiding, minimize-to-tray and close-to-tray share the same hide method. Tray Open, tray click, global shortcut, tray-recovery failure and a secondary launch share the restore method. No redraw timer or continuous background rendering was added.

A secondary process posts `WM_SHOW_LAUNCHER` to the original UI thread so that the original process performs the Slint restore. It grants foreground permission to that process using [AllowSetForegroundWindow](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-allowsetforegroundwindow) before posting; Windows still controls foreground activation.

## Verification

- Before the fix, the production-controller regression failed because hiding did not change the Slint platform's visibility (`!backend->surface->visible`). The boundary regression also failed because a secondary launch directly restored the HWND instead of posting to the UI thread.
- After the fix, eight alternating normal/maximized hide/restore cycles pass: visibility changes reach the Slint platform, minimization clears, maximization and dimensions persist, a redraw is requested, and the rendered frame is unchanged.
- Open nickname and Settings state survives hiding/restoring. The software-rendered restore frame is saved at `.audit/native-build/screenshots/native-restored.bmp`.
- The native boundary test verifies restore-message dispatch, foreground permission transfer and the missing-window case without changing the desktop.
- Release build and all seven CTest targets passed. The UI tests use a custom offscreen Slint platform, not the winit/Windows compositor. They establish the lifecycle/API regression and preserved content, not a manual reproduction of the exact desktop screenshot. Tray, taskbar and compositor smoke testing remains a target-PC check.

Exit the old tray instance before running the replacement executable; the single-instance mechanism would otherwise reopen the old process. The updated bundle preserves the existing user preferences.

## Subsequent native lifecycle finding

The offscreen restore checks did not cover deferred creation of the actual Windows handle. A later native regression found that the controller's startup query returned null, so its native handlers and tray icon were never installed. That initialization is now queued until the native window exists, and Slint always has an explicit close-request handler. This completes the connection between the corrected restore functions and native message delivery. See [the tray lifecycle investigation](tray-lifecycle-fix.md) for the reproduced evidence and real-window regression coverage.
