# Workspace and Markdown

The translucent Acrylic left sidebar shows real local project folders (`Project -> Sessions`) with customizable monogram/icon badges and keeps Git Worktrees hidden until explicitly enabled. The collapsible Right Sidebar browses real files in the active project, opening Markdown and source files in `md4c` + syntax-highlighted tabs inside any split group. `WorkspaceLayoutStore` persists tabs, split tree, sidebar states, zoom (`uiScale`), and skin to `<dataDir>/workspace-layout.json`.

## Sub-features

- `open-folder`: launch with `--open-dir <path>` or click `btn_open_folder` to register a real local folder and read `.git/HEAD` and `.git/worktrees/` directly.
- `project-badge`: click a project's monogram badge to customize its icon and color palette inline.
- `right-sidebar-files`: toggle the collapsible Right Sidebar via `btn_toggle_right_sidebar` (`Ctrl+Alt+B` / `Ctrl+Shift+E`) and click any local Markdown or source file to open it in a tab.
- `worktree-opt-in`: toggle Worktree grouping via `btn_prefs` -> `btn_toggle_worktree`.
- `sidebar-collapse`: collapse/expand the left sidebar via `btn_collapse_sidebar` / `btn_expand_sidebar` (`Ctrl+B`).
- `layout-persistence`: writes `workspace-layout.json` inside the instance's isolated `dataDir` on every layout/skin/zoom/worktree change.

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance launched with `--open-dir <repo-or-folder>` so a real project is loaded.

- **Toggle Right Sidebar and open `README.md`:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_toggle_right_sidebar`
  - `python tests\castor_ctl.py click --run-id $RUN_ID "README.md"`
  - Observable result: `README.md` opens in the active tab group with `md4c` heading/code-block rendering.
- **Toggle optional Worktree 3rd tier:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_prefs`
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_toggle_worktree`
  - Observable result: `workspace-layout.json` records `"worktreesEnabled": true`.
- **Collapse and restore sidebar:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_collapse_sidebar`
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_expand_sidebar`

## Gotchas

- Every sandboxed verification run uses its own isolated `dataDir` under `build/verify/runs/$RUN_ID/sandbox/data/`, so `projects.json`, `workspace-layout.json`, and `sessions/*.jsonl` stay isolated from user app data.
