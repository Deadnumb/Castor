# Workspace and Markdown

Users can switch active projects from the left Acrylic sidebar, load real local Markdown documents (such as `docs/SPEC.md`), and hide or restore the Markdown document pane without disturbing the chat or terminal.

## Sub-features

- `project-switch` updates the top workspace title and loads the selected project's document.
- `markdown-load-spec` loads the real local `docs/SPEC.md` when `castor-spec` is selected.
- `markdown-close` closes the Markdown pane via its tab `×` button.
- `markdown-reopen` restores the Markdown pane via the top bar `</> Code` toggle button.

## How to get to it (user POV)

- Click any item under `Recent` in the left Acrylic sidebar (`proj_ai-coding-agent`, `proj_castor-spec`, etc.).
- Click the `×` button (`btn_close_markdown`) on the Markdown tab header to collapse the document pane.
- Click the `Code` button (`btn_toggle_code`) in the center top bar to toggle the Markdown pane back open or closed.

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance is healthy (`doctor` reports `activeWorkspace: "ai-coding-agent"`, `activeDocTitle: "README.md"`).
- `docs/SPEC.md` exists in the repo root.

- **Switch to `castor-spec`.** Run `python tests\castor_ctl.py click --run-id $RUN_ID proj_castor-spec`.
  - Check `python tests\castor_ctl.py prop --run-id $RUN_ID workspace_title text` -> `"castor-spec"`.
  - Check `python tests\castor_ctl.py prop --run-id $RUN_ID markdown_title text` -> `"SPEC.md"`.
- **Close Markdown pane.** Run `python tests\castor_ctl.py click --run-id $RUN_ID btn_close_markdown`.
  - Check `python tests\castor_ctl.py prop --run-id $RUN_ID markdown_pane visible` -> `false`.
- **Reopen Markdown pane via `Code` toggle.** Run `python tests\castor_ctl.py click --run-id $RUN_ID btn_toggle_code`.
  - Check `python tests\castor_ctl.py prop --run-id $RUN_ID markdown_pane visible` -> `true`.
- **Proof.** Capture tree snapshot and screenshot:
  - `python tests\castor_ctl.py tree --run-id $RUN_ID --out build\verify\$RUN_ID\workspace-tree.json`
  - `python tests\castor_ctl.py screenshot --run-id $RUN_ID build\verify\$RUN_ID\workspace-spec.png`

## Gotchas

- `castor-spec` resolves `docs/SPEC.md` upward from the current/exe directory; if absent, `markdown_title` falls back to `README.md`.
- Toggling `markdown_pane` hidden redistributes center width to `chat_pane`; assert `visible: false` rather than checking geometry width alone.
