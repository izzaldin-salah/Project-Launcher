# Project Launcher repair plan

The user authorized correction of the findings in REVIEW.md against the supplied master prompt. Work remains in this checkout, as one agent. Preserve the React reference and Slint visual hierarchy; do not modify project contents or real preferences during tests.

1. Add isolated regression tests for Unicode names/search, recent history, path normalization, persistence, launch arguments and watcher events. Give configuration an explicit file override for tests; remove test-source rewriting.
2. Repair Unicode handling, recent ordering, safe persistence and explicit added-project associations in config/project discovery. Keep immediate-child scanning and deduplicate normalized paths.
3. Repair native clipboard ownership, executable detection/quoting, startup results, tray/shortcut results and hidden-window restoration. Test native boundary failures without changing the desktop clipboard or login settings.
4. Use one condition-variable worker for discovery. Only publish current-root results on the UI thread. Watch directory-name changes only, recover missing roots by watching an existing ancestor, and show accurate status/errors.
5. Add installed/default/custom editor controls (including executable picker, arguments, save/remove), and connect Add project without replacing the root. Keep the existing appearance, keyboard interactions and responsive layouts.
6. Make CMake portable to MSVC and MinGW, register isolated CTest checks, embed resources, document runtime prerequisites and package the rebuilt release. Verify native rendering using an in-process offscreen renderer when available.
7. Run the complete build/tests, inspect the changes and update REVIEW.md with fixes, evidence and any environment-dependent verification limits. Do not claim MSVC, clean-PC compatibility or desktop interactions were tested unless they were.
