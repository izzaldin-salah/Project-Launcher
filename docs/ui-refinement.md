# Native UI refinement — 30 October 2026

The checked-in React/CSS remains the design authority. It has no nickname editor; the native nickname editor therefore adopts the reference settings-dialog language rather than claiming a nonexistent exact reference: 560 px panel, 16 px corners, DM Sans/Manrope, warm surfaces, 26 px inset, 42 px input, muted divider/footer and charcoal primary action.

Settings is now a full page in the main workspace, retaining the sidebar. Editor, Workspace and Windows groups separate related controls. Custom-editor details expand on demand; all existing native callbacks and persistence remain connected. Back to projects, sidebar navigation and Escape return to the workspace. The page remains scrollable at the minimum 820 × 580 window size.

Motion follows the React reference: 2 px card lift and 180 ms hover response, 200 ms button/switch response, 220 ms nickname/toast fade-and-rise and an 850 ms refresh rotation. Page entry uses a short 180 ms fade. These are finite property transitions that retarget when interrupted. The software renderer cannot apply arbitrary transforms, so small fixed-position surfaces and a rotating native path implement the equivalent motion without rearranging the project model. No new motion dependency was added.

The host synchronizes motion with Windows `SPI_GETCLIENTAREAANIMATION`, including settings-change notifications. Reduced motion removes animation; stopped refresh and settled transitions do not keep Slint animation frames active.

Verification: all seven native CTest targets pass in the optimized x64 Release build. Rendered integration tests exercise the actual nickname Save button, folder-name preservation, modal focus/click behavior, sidebar/back navigation, page visibility, narrow/wide layouts, intermediate fade frames, card lift, refresh movement, reduced motion and animation termination. These use an in-memory Slint platform and isolated settings; they do not modify real startup preferences or the desktop clipboard.

Previews: `native/screenshot_nickname.png`, `native/screenshot_settings.png`, `native/screenshot_settings_custom.png`, `native/screenshot_card_hover.png`. Sources and the prior executable are backed up under `.audit/ui-pass-before`.
