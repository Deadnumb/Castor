# Theme and window chrome

Users can switch between Light and Dark Win11 Acrylic themes via the top bar toggle button or `Ctrl+T`, monitor live real OS memory usage in the top-right badge, and inspect compliance with Castor's visual gate.

## Sub-features

- `theme-button-toggle` flips `darkMode` via `btn_toggle_theme`.
- `theme-shortcut-toggle` flips `darkMode` via `Ctrl+T`.
- `memory-live-badge` displays real OS Private Working Set (`Castor <N>MB`) in `memory_badge`.
- `visual-gate-clean` verifies zero fluff captions ("贴心小字"), zero Emoji UI icons, and no clipped controls.

## How to get to it (user POV)

- Click the moon/sun icon button (`btn_toggle_theme`) in the center top bar.
- Press `Ctrl+T` anywhere inside the Castor window.
- Read the live memory indicator (`memory_badge`) in the top-right terminal header bar.

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance is healthy (`doctor` reports `darkMode: false`).

- **Toggle Dark mode via toolbar button.**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_toggle_theme`
  - `python tests\castor_ctl.py doctor --run-id $RUN_ID`
  - Observable result: `darkMode` becomes `true`.
- **Capture Dark mode proof.**
  - `python tests\castor_ctl.py screenshot --run-id $RUN_ID build\verify\$RUN_ID\dark-mode.png`
- **Toggle back to Light mode via button.**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_toggle_theme`
  - `python tests\castor_ctl.py doctor --run-id $RUN_ID`
  - Observable result: `darkMode` returns to `false`.
- **Verify real memory readout.**
  - `python tests\castor_ctl.py prop --run-id $RUN_ID memory_badge text`
  - Observable result: matches `Castor <digits>MB` and aligns with `doctor`'s `privateWsMb`.

## Gotchas

- `Ctrl+T` shortcut is bound at `Window` level; if a `CastorTerminal` has active focus, `TerminalItem::keyPressEvent` intercepts `Ctrl+T` as terminal control byte `0x14` (`DC4`) so CLI apps like `fzf` or `bash` keep working. Click a non-terminal area or use `btn_toggle_theme` when testing window-level theme switching.
- `grabWindow()` shows the QML alpha composition cleanly (dark terminal + translucent sidebar); for auditing the live Windows 11 desktop blur behind DWM Acrylic, perform an on-screen `ddagrab` capture only when requested.
