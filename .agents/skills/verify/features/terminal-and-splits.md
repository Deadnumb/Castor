# Terminal and splits

Castor embeds a 2-draw-call D3D11 GPU terminal (`CastorTerminal` / `TerminalPane.qml`) backed by Windows ConPTY with Job Object child cleanup, Windows Terminal non-conflicting font/shell inheritance (`TerminalProfile`), procedural Powerline glyphs, and arbitrary recursive splits (`SplitNodeView.qml`).

## Sub-features

- `term-selftest-conpty` runs synchronous `castor.exe --test-terminal` to prove `Backspace`, `Ctrl+C`, and real agent CLI (`codex --version`) execution plus Job Object teardown.
- `term-wt-prefs` inherits Windows Terminal default shell, font face, size, weight, and cursor shape without importing conflicting WT color schemes.
- `term-typing-backspace` sends printable keys + `Backspace` + `Enter` through `TerminalItem::keyPressEvent`.
- `term-split-recursive` splits the focused pane horizontally or vertically via top bar (`btn_term_split_v`, `btn_term_split_h`) or per-pane header buttons (`btn_split_h_<paneId>`, `btn_split_v_<paneId>`).
- `term-universal-tab` creates a new universal terminal tab via `+` (`btn_term_add`) and closes panes via `btn_close_<paneId>`.

## How to get to it (user POV)

- Click anywhere inside the GPU terminal leaf (`term_primary_0`) and type commands directly.
- Click `+` (`btn_term_add`) in the unified 38px top tab bar to open a new universal tab.
- Click `btn_term_split_v` / `btn_term_split_h` in the top tab bar (or `btn_split_h_term_primary_0` / `btn_split_v_term_primary_0` inside the pane header) to split recursively.
- Open Preferences (`btn_prefs`) and click `btn_cycle_font` to live-switch monospace fonts.

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance is running and `doctor` reports `terminalCount: 1` and `qmlWarnings: []`.
- Wait ~1.5s after launch so `pwsh` + Oh My Posh finishes rendering its initial prompt.

- **Synchronous ConPTY self-test (Windows GUI subsystem requires `-Wait`):**
  - `Start-Process -FilePath ".\build\windows\x64\release\castor.exe" -ArgumentList "--test-terminal" -Wait -PassThru -NoNewWindow`
  - Observable result: exit code `0`, and `%TEMP%\castor_term_test.txt` reports `BACKSPACE_TEST=PASS`, `CTRL_C_TEST=PASS`, `AGENT_CLI_TEST=PASS`.
- **Type & verify terminal output:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID term_primary_0`
  - `python tests\castor_ctl.py type --run-id $RUN_ID term_primary_0 "echo CASTOR_OK"`
  - `python tests\castor_ctl.py key --run-id $RUN_ID term_primary_0 Enter`
  - `python tests\castor_ctl.py term-wait --run-id $RUN_ID "CASTOR_OK" --target term_primary_0`
- **Split terminal recursively:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_split_h_term_primary_0`
  - `python tests\castor_ctl.py doctor --run-id $RUN_ID`
  - Observable result: `terminalCount` increases from `1` to `2` without disturbing the existing shell.
- **Create new universal tab:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_term_add`
  - Observable result: a new tab pill appears in the 38px top tab bar and becomes active.

## Gotchas

- `pwsh` with Oh My Posh takes ~1.2–2.0s on cold launch before accepting input cleanly; always wait for the prompt first.
- If text is selected inside `TerminalItem`, `Ctrl+C` copies selection instead of sending `SIGINT` (`0x03`); click once to clear selection first.
- Skin switching emits `skinChanged()` independently of `tabsChanged()`, so switching skins MUST preserve live terminal processes (`terminalCount` unchanged).
