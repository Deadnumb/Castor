# Castor Verification Feature Map

This directory is the maintained source for verifying user-facing behavior in **Castor**. Read this index before driving the app, then follow the matching feature recipe.

## Baseline preconditions

- Build Release binary via `xmake build` (`build\windows\x64\release\castor.exe`) and `FlaUIProbe.exe` (`tests\flaui-probe\`).
- Launch a sandboxed instance (`--foreground` only for OS-level DWM Acrylic / IME / Aero Snap / FlaUI interactive clicks):
  `python tests\castor_ctl.py launch --run-id $RUN_ID`
- Run `python tests\castor_ctl.py doctor --run-id $RUN_ID` and confirm `ok: true`, `qmlWarnings: []`, `terminalCount: 1`, and isolated sandbox dirs.
- Start recording via `python tests\castor_ctl.py record-start --run-id $RUN_ID` before driving user actions.
- Never drive an instance that was not started by this verification run.

## Driving conventions

- Address every control by its stable `objectName` (or visible text) through `tests/castor_ctl.py` (Qt6Test primary channel).
- Cross-verify OS-level accessibility and bounding rects with `flaui-inspect` / `flaui-assert` (FlaUI.UIA3 black-box channel).
- Capture both screenshot PNG (`screenshot`) and recorded MP4 (`record-start` / `record-stop`) into `build/verify/runs/$RUN_ID/evidence/`.
- Always run `python tests\castor_ctl.py teardown --run-id $RUN_ID` at the end and confirm `manifest.json`, `events.jsonl`, PNGs, and `demo.mp4` survive.

## Proof and skip reporting

- Report exact commands run, observed values, and artifact paths.
- If a path is unreachable because a prerequisite is missing, report it as blocked with the unmet precondition; never substitute a different path and call it verified.
- Note that `--offscreen` proves the real D3D11 Scene Graph, layout, typography, and terminal output via `grabWindow()`, while true Windows 11 DWM desktop blur translucency requires an on-screen `ffmpeg -f lavfi -i ddagrab` capture when the user explicitly requests one.

## Features

- [Terminal and splits](./terminal-and-splits.md) covers GPU terminal keyboard input (`Backspace`, `Ctrl+C`, real CLI execution), adding tabs, vertical/horizontal split panes, and clearing.
- [Workspace and Markdown](./workspace-and-markdown.md) covers project switching, loading real local Markdown (`docs/SPEC.md`), and closing/reopening the Markdown pane.
- [Agent chat](./agent-chat.md) covers composing prompts, live streaming replies, model switching, and resetting via `New Task`.
- [Theme and window chrome](./theme-and-chrome.md) covers Light/Dark mode switching via toolbar button and `Ctrl+T`, real memory reporting, and visual-gate compliance.
