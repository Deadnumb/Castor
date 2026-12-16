# Theme and window chrome

Castor supports 3 pure-numeric Win11 Acrylic skins (`light`, `dark`, `pure` — full-window translucent "Linux 嘉豪" mode) centralized strictly in `resources/qml/Theme.qml` (enforced by `xmake lint`), displays real OS Private Working Set in the sidebar footer (`memory_badge`), and renders a unified 38px tab strip + frameless Win11 caption controls (`btn_win_minimize`, `btn_win_maximize`, `btn_win_close`).

## Sub-features

- `skin-cycle-button` cycles `light -> dark -> pure -> light` via `btn_toggle_theme` in the sidebar footer.
- `skin-direct-select` selects an exact skin via `btn_prefs` -> `btn_skin_light`, `btn_skin_dark`, or `btn_skin_pure`.
- `skin-shortcut-cycle` cycles skins via `Ctrl+T` when focus is outside a terminal.
- `memory-live-badge` displays real OS Private Working Set (`Castor <N>MB`) in `memory_badge`.
- `visual-gate-clean` confirms zero fluff captions ("贴心小字"), zero Emoji UI icons, crisp 1px splitter hairlines, and non-clipped controls across all 3 skins.

## How to get to it (user POV)

- Click the moon/sun icon button (`btn_toggle_theme`) in the sidebar bottom footer, or open Preferences (`btn_prefs`) and click `浅` / `深` / `透`.
- Press `Ctrl+T` anywhere outside a focused terminal pane.
- Read live memory usage (`memory_badge`) in the bottom-left sidebar footer.

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance is healthy (`doctor` reports `darkMode: false` on initial `light` skin).

- **Cycle to Dark mode and capture proof:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_toggle_theme`
  - `python tests\castor_ctl.py doctor --run-id $RUN_ID` -> `darkMode: true`, `terminalCount` unchanged.
  - `python tests\castor_ctl.py screenshot --run-id $RUN_ID build\verify\runs\$RUN_ID\evidence\dark.png`
- **Cycle to Pure Acrylic ("Linux 嘉豪") mode and capture proof:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_toggle_theme`
  - `python tests\castor_ctl.py screenshot --run-id $RUN_ID build\verify\runs\$RUN_ID\evidence\pure.png`
- **Verify real memory readout & FlaUI accessibility:**
  - `python tests\castor_ctl.py prop --run-id $RUN_ID memory_badge text` -> matches `Castor <digits>MB`.
  - `python tests\castor_ctl.py flaui-assert --run-id $RUN_ID --name "New Task"`
  - `python tests\castor_ctl.py flaui-assert --run-id $RUN_ID --name "Toggle Theme"`

## Gotchas

- `Ctrl+T` is intercepted as terminal byte `0x14` (`DC4`) whenever a `CastorTerminal` has focus so CLI tools (`fzf`, `bash`) keep working; use `btn_toggle_theme` or `btn_skin_*` during automated tests.
- `grabWindow()` renders the real Qt Quick alpha composition over transparent background; auditing live Windows 11 desktop blur behind DWM Acrylic requires an on-screen `--foreground` run with `ddagrab` when explicitly requested.
