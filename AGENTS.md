# AGENTS.md — Castor Rules & Enforcers

Every mechanical rule is enforced by `xmake lint` (`tests/lint_repo.py`) and `.agents/skills/verify/`. Keep this file short: if an agent repeats a mistake twice, encode a check instead of adding prose.

## Enforced Guardrails

| Rule | Enforcer |
| :--- | :--- |
| xmake only (zero `CMakeLists.txt`), LGPLv3 Qt6 modules only | `xmake lint` (`[no-cmake]`, `[no-gpl-qt]`) |
| Zero WebView / Electron / `xterm.js`, zero `EmptyWorkingSet`, zero hardcoded personal paths | `xmake lint` (`[banned-api]`) |
| Zero `QtQuick.Shapes`, zero Emoji UI icons | `xmake lint` (`[no-qtquick-shapes]`, `[no-emoji-ui]`) |
| All QML colors live in `resources/qml/Theme.qml` (pure numeric tokens) | `xmake lint` (`[theme-tokens-only]`) |
| Interactive QML controls expose `objectName` + `Accessible.name` (or use `resources/qml/ui/`) | `xmake lint` (`[qml-a11y]`) |
| Zero tombstone comments or stage/changelog narration in code comments & docs (ZH+EN) | `xmake lint` (`[no-tombstones]`) |
| Zero internal workflow jargon or opaque shorthand in comments & docs | `xmake lint` (`[no-internal-jargon]`) |
| Zero hand-maintained directory trees in docs | `xmake lint` (`[no-dir-tree]`) |
| Persisted JSON and JSON-RPC contracts conform to `schema/*.schema.json` | `python -m unittest discover -s tests -p "test_schemas.py"` |
| UI changes pass Light/Dark/Pure Acrylic screenshots, H.264 `demo.mp4`, and `FlaUI.UIA3` | `.agents/skills/verify/SKILL.md` |

## Judgment Calls (Not Mechanically Checkable)

1. **Reuse before hand-rolling**: inspect Qt 6 built-ins, existing `resources/qml/ui/` controls, and external research before writing custom infrastructure.
2. **Zero "贴心小字"**: no helper captions, onboarding prose, or decorative pills. Every pixel must have a reason to exist.
3. **State blockers directly**: when missing permissions, tools, or product direction, report the block cleanly instead of hacking brittle workarounds.
4. **Desktop & thermal etiquette**: run `tests/castor_ctl.py` offscreen by default (foreground only for OS-coupled DWM/IME checks), cap builds/ffmpeg at 4 threads, and always `teardown`.
