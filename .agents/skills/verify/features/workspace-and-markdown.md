# Workspace and Markdown

The translucent Acrylic sidebar presents a zero-overhead 2-tier tree (`Project -> Sessions`) by default, keeping Git Worktrees hidden until explicitly enabled. Local Markdown files (`README.md`, `docs/SPEC.md`) open cleanly in any split leaf, and `WorkspaceLayoutStore` persists exact tabs, splits, sidebar state, and skin to `<dataDir>/workspace-layout.json`.

## Sub-features

- `project-switch` clicks a project row (`proj_Castor`, `proj_castor-spec`) and loads its local Markdown (`README.md` or `docs/SPEC.md`).
- `session-switch` clicks a session row (`sess_s-conpty`, `sess_s-theme`, `sess_s-codex`) to load its local JSONL transcript immediately without spawning any background agent process.
- `worktree-opt-in` reveals the 3rd Worktree grouping tier (`main`, `wt/theme-tokens`) ONLY when toggled on via `btn_prefs` -> `btn_toggle_worktree`.
- `sidebar-collapse` collapses/expands the left sidebar via `btn_collapse_sidebar` / `btn_expand_sidebar` (or `Ctrl+B`).
- `layout-persistence` writes `workspace-layout.json` inside the instance's isolated `dataDir` on every layout/skin/worktree change.

## How to get to it (user POV)

- Click any project (`proj_Castor`, `proj_castor-spec`) or session (`sess_s-conpty`, `sess_s-theme`, `sess_s-codex`) in the left sidebar.
- Click the preferences button (`btn_prefs`) in the sidebar footer, then toggle `Worktree` (`btn_toggle_worktree`).
- Close or split the Markdown leaf via its `CastorPaneHeader` buttons (`btn_split_h_markdown_pane`, `btn_close_markdown_pane`).

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance is healthy (`doctor` reports `activeDocTitle: "README.md"`).
- `docs/SPEC.md` exists in the repo root.

- **Switch to `castor-spec` and load real `SPEC.md`:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID proj_castor-spec`
  - `python tests\castor_ctl.py prop --run-id $RUN_ID markdown_title text` -> `"SPEC.md"`.
- **Toggle optional Worktree 3rd tier:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_prefs`
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_toggle_worktree`
  - Observable result: sidebar groups sessions under `main` and `wt/theme-tokens` branch headers and persists `"worktreesEnabled": true` in `workspace-layout.json`.
- **Collapse and restore sidebar:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_collapse_sidebar`
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_expand_sidebar`

## Gotchas

- `castor-spec` resolves `docs/SPEC.md` upward from the workspace/exe directory; if absent, `markdown_title` falls back to `README.md`.
- Every sandboxed verification run uses its own isolated `dataDir` under `build/verify/runs/$RUN_ID/sandbox/data/`, so `workspace-layout.json` and `sessions/*.jsonl` never pollute user app data.
