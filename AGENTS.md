# AGENTS.md — Repository Guardrails

Mechanical rules are enforced by `xmake lint` (`tests/lint_repo.py`) and unit tests (`tests/test_*.py`). Keep this file concise: when a recurring mistake can be checked mechanically, encode a rule instead of adding prose.

## Enforced Checks

| Rule | Enforcer |
| :--- | :--- |
| Build with `xmake` only (no `CMakeLists.txt`); LGPLv3 Qt 6 modules only | `xmake lint` (`[no-cmake]`, `[no-gpl-qt]`) |
| No WebView / Electron / `xterm.js`, no `EmptyWorkingSet`, no hardcoded personal paths | `xmake lint` (`[banned-api]`) |
| No `QtQuick.Shapes`, no Emoji UI icons | `xmake lint` (`[no-qtquick-shapes]`, `[no-emoji-ui]`) |
| All QML colors defined in `resources/qml/Theme.qml` (pure numeric tokens) | `xmake lint` (`[theme-tokens-only]`) |
| Interactive QML controls expose `objectName` and `Accessible.name` (or use `resources/qml/ui/`) | `xmake lint` (`[qml-a11y]`) |
| No tombstone comments or stage/changelog narration in comments or docs (ZH+EN) | `xmake lint` (`[no-tombstones]`) |
| No internal workflow jargon or opaque shorthand in comments or docs | `xmake lint` (`[no-internal-jargon]`) |
| No hand-maintained directory trees in docs | `xmake lint` (`[no-dir-tree]`) |
| Canonical short domain terms only (`schema/glossary.json`, no ambiguous aliases) | `xmake lint` (`[canonical-terms]`) |
| Persisted JSON and JSON-RPC contracts conform to `schema/*.schema.json` | `python -m unittest discover -s tests -p "test_schemas.py"` |

## Engineering Principles

1. **Reuse before hand-rolling**: inspect Qt 6 built-ins, existing `resources/qml/ui/` controls, and established packages before writing custom infrastructure.
2. **UI restraint**: zero helper fluff, onboarding captions, or decorative pills. Every visual element must serve a concrete purpose.
3. **Clear code comments**: use concise English comments describing module contracts and non-obvious invariants. Leave change rationale in Git commit messages.
4. **Automated UI verification**: project-specific UI test recipes live in `.agents/skills/verify/SKILL.md` for agents running local verification.
