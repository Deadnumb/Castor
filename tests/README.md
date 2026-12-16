# Castor Tests & Agent Verification Driver

Castor ships an embedded zero-overhead local TCP JSON-lines debug bridge (`--debug-port <port>`, only active when explicitly passed) paired with `tests/castor_ctl.py` — a Playwright/CDP-style driver for AI agents and automated tests.

See [`.agents/skills/verify/SKILL.md`](../.agents/skills/verify/SKILL.md) and [`.agents/skills/verify/features/README.md`](../.agents/skills/verify/features/README.md) for the full verification workflow.

## Quick Commands

```powershell
# 1. Fast built-in headless smoke checks (zero window)
.\build\windows\x64\release\castor.exe --check-qml
.\build\windows\x64\release\castor.exe --test-terminal

# 2. Full Playwright-style offscreen UI + GPU terminal drive (zero desktop disturbance)
$STATE = "build\verify\local\instance.json"
python tests\castor_ctl.py launch --offscreen --state-file $STATE
python tests\castor_ctl.py doctor --state-file $STATE
python tests\castor_ctl.py tree --state-file $STATE
python tests\castor_ctl.py click --state-file $STATE proj_castor-spec
python tests\castor_ctl.py screenshot --state-file $STATE build\verify\local\proof.png
python tests\castor_ctl.py teardown --state-file $STATE
```
