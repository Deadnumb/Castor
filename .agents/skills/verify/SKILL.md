---
name: verify
description: "Dual-channel verification driver for the Castor Qt 6 Quick desktop app: Qt6Test embedded debug bridge (primary) + FlaUI.UIA3 (black-box OS cross-check), sandboxed per-instance dossiers, mandatory PNG + MP4 evidence, and live mid-run observer."
---

# Castor Verification Driver (`/verify`)

Castor is a native Windows desktop app built with **Qt 6.9 Quick (QML + C++20)** and **xmake** (zero WebView, zero CMake). Every completed feature or bug fix MUST be verified against an isolated, sandboxed Castor instance with **screenshot PNG + MP4 video proof** saved in the instance's dossier (`build/verify/runs/<run-id>/evidence/`) and preserved after teardown.

Before driving any feature, read the maintained feature index at [features/README.md](./features/README.md).

## Architecture (Dual-Channel + Sandbox Dossier)

1. **Primary Channel — Qt6Test Debug Bridge (`src/testing/debug_server.cpp`)**: local TCP JSON-lines bridge (`--debug-port <port>`, zero overhead when omitted) using official `QTest::mouseClick` / `QTest::keyClick` plus direct GPU `grabWindow()` and `TerminalBuffer` readback.
2. **Black-Box Cross-Verification — FlaUI.UIA3 (`tests/flaui-probe/`)**: attaches by exact PID to verify the Windows OS UI Automation tree (`Accessible.name`, control types, OS bounding rectangles) and execute real OS-level UIA clicks on foreground flows.
3. **Multi-Process Isolation & Sandbox Dossier**: every run creates `build/verify/runs/<run-id>/` with isolated `sandbox/data/` (`--data-dir`), `sandbox/workspace/` (`--work-dir`), ephemeral debug port, structured `manifest.json`, live `events.jsonl`, `live/latest.png`, and `evidence/`. Multiple verification runs can run in parallel without stepping on each other or touching real user data.
4. **Tiered Mode Rule**:
   - **Default (`--offscreen`)**: routine UI logic, terminal VT/ConPTY/keys, layout, memory -> runs silently off-monitor (`x=-3200`, `WindowDoesNotAcceptFocus`) while still recording crisp GPU MP4 video.
   - **Foreground (`--foreground`)**: mandatory for OS-coupled complex features that offscreen cannot prove — real Win11 DWM Acrylic blur over desktop, Chinese IME candidate tracking, native border resize / Aero Snap, and FlaUI OS-level black-box mouse interactions (`ffmpeg ddagrab` real compositor video).

## Launch

Build Castor and FlaUIProbe if source changed:

```powershell
xmake build
& "C:\Program Files\dotnet\dotnet.exe" build tests\flaui-probe\FlaUIProbe.csproj -c Release
```

Launch a sandboxed verification instance (default offscreen; add `--foreground` only when verifying OS-level DWM Acrylic / IME / Aero Snap / FlaUI interactive clicks):

```powershell
$RUN_ID = "verify-" + (Get-Date -Format "yyyyMMdd-HHmmss")
python tests\castor_ctl.py launch --run-id $RUN_ID
```

**Ready condition:** `launch` creates `build/verify/runs/$RUN_ID/manifest.json` and returns `{"ok": true}` only after `doctor` confirms `windowVisible: true`, `terminalCount >= 1`, and isolated sandbox dirs are bound.

## Live Mid-Run Human Observability

While any Agent is debugging or verifying Castor (even completely offscreen), the user can watch every running sandboxed instance live without desktop interference:

```powershell
# Browser Trace-Viewer style live dashboard (auto-refreshing GPU frames + events.jsonl + MP4 playback)
python tests\castor_ctl.py watch --port 9440
# Open http://127.0.0.1:9440

# Or lightweight live terminal event stream for one run:
python tests\castor_ctl.py tail --run-id $RUN_ID
```

## Doctor

Run read-only health inspection before driving features:

```powershell
python tests\castor_ctl.py doctor --run-id $RUN_ID
```

Confirm `ok: true`, `qmlWarnings: []`, `privateWsMb > 0`, `terminalCount >= 1`, and `dataDir`/`workDir` pointing inside `build/verify/runs/$RUN_ID/sandbox/`.

## Drive

Drive primarily via **Qt6Test bridge** (`objectName` or visible text label) and cross-verify via **FlaUI.UIA3**:

- Start mandatory video recording (GPU frames in offscreen mode; `ddagrab` in foreground mode):
  `python tests\castor_ctl.py record-start --run-id $RUN_ID`
- Qt internal tree snapshot:
  `python tests\castor_ctl.py tree --run-id $RUN_ID`
- FlaUI OS-level black-box UIA tree cross-check (by exact PID):
  `python tests\castor_ctl.py flaui-inspect --run-id $RUN_ID`
  `python tests\castor_ctl.py flaui-assert --run-id $RUN_ID --name "New Task"`
- Click / fill / type / key via Qt6Test bridge:
  `python tests\castor_ctl.py click --run-id $RUN_ID proj_castor-spec`
  `python tests\castor_ctl.py fill --run-id $RUN_ID chat_input "Verify message"`
  `python tests\castor_ctl.py type --run-id $RUN_ID term_primary_0 "echo ok"`
  `python tests\castor_ctl.py key --run-id $RUN_ID term_primary_0 c --ctrl`
- Read property / live terminal transcript / wait for output:
  `python tests\castor_ctl.py prop --run-id $RUN_ID markdown_title text`
  `python tests\castor_ctl.py term-read --run-id $RUN_ID term_primary_0 --out build\verify\runs\$RUN_ID\evidence\term.txt`
  `python tests\castor_ctl.py term-wait --run-id $RUN_ID "CTRLC_LIVE_OK"`
- Capture screenshot PNG & stop MP4 recording:
  `python tests\castor_ctl.py screenshot --run-id $RUN_ID build\verify\runs\$RUN_ID\evidence\after.png`
  `python tests\castor_ctl.py record-stop --run-id $RUN_ID`

## Evidence (Mandatory Gate)

Every feature or bug-fix verification MUST leave the following surviving files in `build/verify/runs/<run-id>/`:
1. `manifest.json` + `events.jsonl` (full run dossier and action/assertion log).
2. **Screenshots (`evidence/*.png`)**: before/after or key state PNGs inspected directly via `read_file` against Castor's visual gate (zero "贴心小字", zero Emoji UI icons, crisp DPI fonts, no clipped controls).
3. **Video demo (`evidence/demo.mp4`)**: non-empty playable H.264 MP4 demonstrating the completed/fixed behavior end-to-end.
4. **Dual-channel proof**: Qt bridge tree/property/terminal output (`qt_tree.json`, `term.txt`) cross-checked with FlaUI OS UIA output (`flaui_uia.json`).
5. **Honest memory telemetry**: real `privateWsMb` and `privateBytesMb` recorded in `manifest.json`; zero `EmptyWorkingSet`, zero `CMakeLists.txt`, zero WebView/Electron.

## Cleanup

Always tear down the exact verification run (even after failures):

```powershell
python tests\castor_ctl.py teardown --run-id $RUN_ID
```

`teardown` stops any running recorder first, sends graceful `quit` over the debug socket (triggering Job Object child termination), kills ONLY the exact recorded PID if needed (never by process name), marks `manifest.json` as `stopped`, and **preserves `manifest.json`, `events.jsonl`, and all `evidence/*` files**. Confirm the evidence PNG and MP4 still exist after teardown.

## Helpers

- [`tests/castor_ctl.py`](../../../tests/castor_ctl.py): sandboxed multi-instance launcher, Qt bridge driver, FlaUI wrapper, MP4 recorder, and `watch` live observer (`python tests\castor_ctl.py --help`).
- [`tests/flaui-probe/`](../../../tests/flaui-probe/): `.NET 8 + FlaUI.UIA3` OS black-box cross-verification probe.
- [`src/testing/debug_server.cpp`](../../../src/testing/debug_server.cpp): zero-overhead embedded Qt6Test debug bridge.
