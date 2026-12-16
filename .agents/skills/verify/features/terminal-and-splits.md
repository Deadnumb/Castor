# Terminal and splits

The right GPU terminal panel launches a real interactive PowerShell ConPTY session, handles full keyboard editing and interrupts (`Backspace`, `Ctrl+C`), executes real CLI tools, and lets the user create new tabs or dynamically split panes horizontally and vertically.

## Sub-features

- `term-typing-backspace` sends real printable keys plus `Backspace` and `Enter` through `TerminalItem::keyPressEvent`.
- `term-ctrl-c` interrupts a blocking command (`ping -t`) with `Ctrl+C` (`0x03`) and returns to a responsive prompt.
- `term-cli-exec` runs an installed agent CLI (`codex --version` / `claude --version`) inside the terminal.
- `term-add-tab` creates a second live terminal tab on demand via `+`.
- `term-split-panes` toggles vertical and horizontal split panes lazily via toolbar buttons.
- `term-clear` clears scrollback and redraws the active terminal prompt.

## How to get to it (user POV)

- Click anywhere inside the dark right terminal canvas (`term_primary_0`) and type commands directly.
- Click `+` (`btn_term_add`) in the dark terminal tab bar to open a new terminal tab.
- Click the vertical split (`btn_term_split_v`) or horizontal split (`btn_term_split_h`) icon buttons in the terminal tab bar to split the active tab.
- Click the trash icon (`btn_term_clear`) to clear the active terminal.

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance is running with `$STATE` and `doctor` reports `terminalCount: 1` and `qmlWarnings: []`.
- Wait ~1.5s after launch so `pwsh` prompt finishes initializing (`term-wait` for `Castor` or `>`).

- **Focus and test Backspace.** Click `term_primary_0`, type `echo "VERIFY_BS_OK"XXX`, press `Backspace` 3 times, then `Enter`:
  - `python tests\castor_ctl.py click --run-id $RUN_ID term_primary_0`
  - `python tests\castor_ctl.py type --run-id $RUN_ID term_primary_0 "echo \"VERIFY_BS_OK\"XXX"`
  - Repeat 3 times: `python tests\castor_ctl.py key --run-id $RUN_ID term_primary_0 Backspace`
  - `python tests\castor_ctl.py key --run-id $RUN_ID term_primary_0 Enter`
  - `python tests\castor_ctl.py term-wait --run-id $RUN_ID "VERIFY_BS_OK" --target term_primary_0`
  - Observable result: `term-read` contains `VERIFY_BS_OK` and does NOT contain `VERIFY_BS_OKXXX`.
- **Test `Ctrl+C` interrupt.** Start `ping -t 127.0.0.1`, wait 1s, send `Ctrl+C`, then echo confirmation:
  - `python tests\castor_ctl.py type --run-id $RUN_ID term_primary_0 "ping -t 127.0.0.1"`
  - `python tests\castor_ctl.py key --run-id $RUN_ID term_primary_0 Enter`
  - Sleep 1.2s, then `python tests\castor_ctl.py key --run-id $RUN_ID term_primary_0 c --ctrl`
  - Sleep 0.7s, then type `echo "VERIFY_CTRLC_OK"` + `Enter` and run `term-wait "VERIFY_CTRLC_OK"`.
  - Observable result: `term-read` shows `Control-C` followed by `VERIFY_CTRLC_OK`.
- **Toggle vertical split.** Click `btn_term_split_v`:
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_term_split_v`
  - `python tests\castor_ctl.py doctor --run-id $RUN_ID`
  - Observable result: `terminalCount` increases from `1` to `2` and `tree` shows `term_secondary_0` visible.
- **Create new tab.** Click `btn_term_add`:
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_term_add`
  - Observable result: `tree` shows `term_tab_1` and `term_primary_1`.
- **Proof.** Capture transcript and GPU screenshot:
  - `python tests\castor_ctl.py term-read --run-id $RUN_ID term_primary_0 --out build\verify\$RUN_ID\term.txt`
  - `python tests\castor_ctl.py screenshot --run-id $RUN_ID build\verify\$RUN_ID\terminal-split.png`

## Gotchas

- `pwsh` with Oh-My-Posh takes ~1.2–2.0s on cold launch before accepting input cleanly; always wait for the initial prompt before sending the first command.
- If text is currently selected inside `TerminalItem`, `Ctrl+C` copies the selection instead of sending `SIGINT` (`0x03`); clear selection with a single click first.
- `grabWindow()` captures the Qt Quick GPU scene (dark translucent terminal surface), not the Windows desktop wallpaper behind DWM Acrylic.
