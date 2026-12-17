# Castor Verification Feature Map

This directory is the maintained source for verifying user-facing behavior in **Castor**. Read this index before driving the app, then follow the matching feature recipe.

## Baseline preconditions

- Run static guardrails first: `xmake lint` and `python -m unittest discover -s tests -p "test_lint_*.py"`.
- Build Release binary via `xmake build -j 4` (`build\windows\x64\release\castor.exe`) and ensure `FlaUIProbe.exe` (`tests\flaui-probe\`) is present.
- Launch a sandboxed offscreen instance (`--foreground` ONLY for OS-level DWM Acrylic / IME / Aero Snap checks):
  `python tests\castor_ctl.py launch --run-id $RUN_ID`
- Run `python tests\castor_ctl.py doctor --run-id $RUN_ID` and confirm `ok: true`, `qmlWarnings: []`, `terminalCount: 1`, and isolated sandbox dirs.
- Start recording via `python tests\castor_ctl.py record-start --run-id $RUN_ID` before driving user actions.
- Never drive an instance that was not started by this verification run.

## Driving conventions

- Address every control by its stable `objectName` (or visible text) through `tests/castor_ctl.py` (Qt6Test primary channel).
- Cross-verify OS-level accessibility and bounding rects with `flaui-inspect` / `flaui-assert` (FlaUI.UIA3 black-box channel).
- Capture both screenshot PNG (`screenshot`) and recorded MP4 (`record-start` / `record-stop`, capped at 4 threads) into `build/verify/runs/$RUN_ID/evidence/`.
- Always run `python tests\castor_ctl.py teardown --run-id $RUN_ID` at the end and confirm `manifest.json`, `events.jsonl`, PNGs, and `demo.mp4` survive.

## Proof and skip reporting

- Report exact commands run, observed values, and artifact paths.
- If a path is unreachable because a prerequisite is missing, report it as blocked with the unmet precondition; never substitute a different path and call it verified.
- Note that offscreen mode proves the real D3D11 Scene Graph, layout, typography, and terminal output via `grabWindow()`, while true Windows 11 DWM desktop blur translucency requires an on-screen `ddagrab` capture when explicitly requested.

## Features

- [Terminal and splits](./terminal-and-splits.md) covers GPU terminal keyboard input (`Backspace`, `Ctrl+C`, real CLI execution), Windows Terminal font/shell inheritance, adding universal tabs, and arbitrary recursive split panes.
- [Workspace and Markdown](./workspace-and-markdown.md) covers opening local project folders (`--open-dir`), 2-tier `Project -> Sessions` sidebar with customizable badges, optional Worktree tier toggle, collapsible Right Sidebar file tree, `md4c` Markdown & syntax-highlighted source viewer, and layout persistence across restarts.
- [Agent chat](./agent-chat.md) covers zero-jitter hibernated JSONL transcript loading, on-demand `codex app-server` wake + streaming/error diagnostics, `--test-codex-handshake`, and creating new sessions via `New Task`.
- [Theme and window chrome](./theme-and-chrome.md) covers Light / Dark / Pure Acrylic ("Linux 嘉豪") 3-skin pure-numeric switching via button, prefs drawer, and `Ctrl+T`, real memory reporting, and visual-gate compliance.
