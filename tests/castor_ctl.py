#!/usr/bin/env python3
"""
castor_ctl.py - Dual-channel verification controller for Castor (Qt 6 Quick + FlaUI).

Features:
  - Primary driver: embedded Qt6Test debug bridge (`--debug-port`)
  - Black-box cross-verification: Windows OS FlaUI.UIA3 (`tests/flaui-probe`)
  - Multi-instance isolation & sandboxing: per-run dossier under `build/verify/runs/<run-id>/`
  - Mandatory screenshot PNG & MP4 recording (offscreen GPU frames OR foreground ddagrab)
  - Live mid-run human observability: `watch` web observer (`http://127.0.0.1:9440`) & `tail`

Zero third-party Python dependencies (Python 3 stdlib only).
"""

import argparse
import html
import http.server
import json
import os
import shutil
import socket
import subprocess
import sys
import time
import urllib.parse
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
RUNS_ROOT = REPO_ROOT / "build" / "verify" / "runs"
DEFAULT_EXE = REPO_ROOT / "build" / "windows" / "x64" / "release" / "castor.exe"
DEFAULT_FLAUI = REPO_ROOT / "tests" / "flaui-probe" / "bin" / "Release" / "net8.0-windows" / "FlaUIProbe.exe"


def now_iso() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%S")


def find_ffmpeg() -> str:
    env_ff = os.environ.get("FFMPEG_PATH", "").strip()
    if env_ff and Path(env_ff).exists():
        return env_ff
    found = shutil.which("ffmpeg")
    if found:
        return found
    for cand in (
        Path(r"D:\CppLib\ffmpeg-8.0.1-full_build-shared\bin\ffmpeg.exe"),
        Path(r"C:\ffmpeg\bin\ffmpeg.exe"),
    ):
        if cand.exists():
            return str(cand)
    raise RuntimeError("ffmpeg not found (set FFMPEG_PATH or add ffmpeg to PATH)")


def find_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def pid_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    if sys.platform == "win32":
        r = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"], capture_output=True, text=True)
        return str(pid) in r.stdout
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


def kill_pid(pid: int) -> None:
    if pid <= 0:
        return
    if sys.platform == "win32":
        subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True)
    else:
        try:
            os.kill(pid, 9)
        except OSError:
            pass


def run_dir_for(args) -> Path:
    if getattr(args, "run_dir", ""):
        return Path(args.run_dir).resolve()
    if getattr(args, "run_id", ""):
        return (RUNS_ROOT / args.run_id).resolve()
    if getattr(args, "state_file", ""):
        return Path(args.state_file).resolve().parent
    raise SystemExit("ERROR: pass --run-id <id> (or --run-dir / --state-file)")


def manifest_path(rdir: Path) -> Path:
    return rdir / "manifest.json"


def load_manifest(rdir: Path) -> dict:
    mp = manifest_path(rdir)
    if not mp.exists():
        raise SystemExit(f"ERROR: run dossier not found: {mp}")
    return json.loads(mp.read_text(encoding="utf-8"))


def save_manifest(rdir: Path, data: dict) -> None:
    rdir.mkdir(parents=True, exist_ok=True)
    manifest_path(rdir).write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")


def append_event(rdir: Path, channel: str, cmd: str, ok: bool, detail: dict, elapsed_ms: int = 0) -> None:
    ev = {
        "ts": now_iso(),
        "channel": channel,
        "cmd": cmd,
        "ok": ok,
        "elapsedMs": elapsed_ms,
        "detail": detail,
    }
    with (rdir / "events.jsonl").open("a", encoding="utf-8") as f:
        f.write(json.dumps(ev, ensure_ascii=False) + "\n")


def rpc(port: int, payload: dict, timeout: float = 10.0) -> dict:
    raw = (json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8")
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as sock:
        sock.settimeout(timeout)
        sock.sendall(raw)
        buf = bytearray()
        while True:
            chunk = sock.recv(65536)
            if not chunk:
                break
            buf.extend(chunk)
            if b"\n" in chunk:
                break
    line = bytes(buf).split(b"\n", 1)[0].decode("utf-8", errors="replace").strip()
    if not line:
        raise RuntimeError("empty response from Castor debug server")
    return json.loads(line)


def update_live_frame(rdir: Path, port: int) -> None:
    try:
        live_png = rdir / "live" / "latest.png"
        live_png.parent.mkdir(parents=True, exist_ok=True)
        tmp_png = rdir / "live" / ".latest.tmp.png"
        res = rpc(port, {"cmd": "screenshot", "path": str(tmp_png)}, timeout=4.0)
        if res.get("ok") and tmp_png.exists():
            os.replace(tmp_png, live_png)
    except Exception:
        pass


def cmd_launch(args) -> int:
    t0 = time.time()
    exe = Path(args.exe) if args.exe else DEFAULT_EXE
    if not exe.exists():
        print(json.dumps({"ok": False, "error": f"binary not found: {exe}"}))
        return 1

    run_id = args.run_id or f"run-{time.strftime('%Y%m%d-%H%M%S')}-{os.getpid()}"
    rdir = (RUNS_ROOT / run_id).resolve()
    if args.run_dir:
        rdir = Path(args.run_dir).resolve()

    sandbox_data = rdir / "sandbox" / "data"
    sandbox_work = rdir / "sandbox" / "workspace"
    evidence_dir = rdir / "evidence"
    live_dir = rdir / "live"
    for d in (sandbox_data, sandbox_work, evidence_dir, live_dir):
        d.mkdir(parents=True, exist_ok=True)

    # Seed isolated sandbox workspace so verification never mutates real repo files
    seed_readme = sandbox_work / "README.md"
    if not seed_readme.exists():
        seed_readme.write_text(f"# Castor Sandbox ({run_id})\n\nIsolated verification workspace.\n", encoding="utf-8")

    port = int(args.port) if args.port and int(args.port) > 0 else find_free_port()
    foreground = bool(args.foreground)
    mode = "foreground" if foreground else "offscreen"

    cli = [
        str(exe),
        "--debug-port", str(port),
        "--data-dir", str(sandbox_data),
        "--work-dir", str(sandbox_work),
    ]
    if getattr(args, "open_dir", ""):
        cli.extend(["--open-dir", str(Path(args.open_dir).resolve())])
    if not foreground:
        cli.append("--verify-offscreen")

    # IMPORTANT: Never pass CREATE_NEW_PROCESS_GROUP on Windows; it disables CTRL_C_EVENT in ConPTY!
    creationflags = subprocess.DETACHED_PROCESS if sys.platform == "win32" else 0
    proc = subprocess.Popen(
        cli,
        cwd=str(exe.parent),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        creationflags=creationflags,
    )

    deadline = time.time() + float(args.timeout)
    last_err = ""
    doctor_res = None
    while time.time() < deadline:
        if proc.poll() is not None:
            print(json.dumps({"ok": False, "error": f"castor exited early with code {proc.returncode}"}))
            return 1
        try:
            res = rpc(port, {"cmd": "doctor"}, timeout=1.5)
            if res.get("ok") and res.get("windowVisible"):
                doctor_res = res
                break
        except Exception as exc:
            last_err = str(exc)
        time.sleep(0.15)

    if not doctor_res:
        kill_pid(proc.pid)
        print(json.dumps({"ok": False, "error": f"timeout waiting for Castor on port {port}: {last_err}"}))
        return 1

    manifest = {
        "runId": run_id,
        "status": "running",
        "mode": mode,
        "pid": int(doctor_res["pid"]),
        "hwnd": int(doctor_res.get("hwnd", 0)),
        "port": port,
        "exe": str(exe),
        "exeMtime": time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(exe.stat().st_mtime)),
        "runDir": str(rdir),
        "sandboxDataDir": str(sandbox_data),
        "sandboxWorkDir": str(sandbox_work),
        "evidenceDir": str(evidence_dir),
        "startedAt": now_iso(),
        "endedAt": None,
        "recorderPid": 0,
        "recorderOut": "",
        "lastDoctor": doctor_res,
    }
    save_manifest(rdir, manifest)
    update_live_frame(rdir, port)
    append_event(rdir, "lifecycle", "launch", True, {"mode": mode, "pid": manifest["pid"], "port": port}, int((time.time() - t0) * 1000))

    print(json.dumps({"ok": True, "manifest": manifest, "doctor": doctor_res}, ensure_ascii=False))
    return 0


def cmd_record_start(args) -> int:
    rdir = run_dir_for(args)
    m = load_manifest(rdir)
    out_mp4 = Path(args.out).resolve() if args.out else (rdir / "evidence" / "demo.mp4")
    out_mp4.parent.mkdir(parents=True, exist_ok=True)

    stop_flag = rdir / "live" / "recorder.stop"
    stop_flag.unlink(missing_ok=True)

    frames_dir = rdir / "live" / "frames"
    if frames_dir.exists():
        shutil.rmtree(frames_dir, ignore_errors=True)
    frames_dir.mkdir(parents=True, exist_ok=True)

    if m.get("mode") == "foreground" and not args.force_bridge:
        ffmpeg = find_ffmpeg()
        doc = rpc(int(m["port"]), {"cmd": "doctor"})
        dpr = float(doc.get("dpr", 1.0))
        x = max(0, int(round(int(doc.get("x", 0)) * dpr)))
        y = max(0, int(round(int(doc.get("y", 0)) * dpr)))
        w = max(64, int(round(int(doc.get("width", 1280)) * dpr))) & ~1
        h = max(64, int(round(int(doc.get("height", 720)) * dpr))) & ~1
        ff_cmd = [
            ffmpeg, "-y",
            "-threads", "4",
            "-f", "lavfi",
            "-i", f"ddagrab=output_idx=0:framerate=24,hwdownload,format=bgra,crop={w}:{h}:{x}:{y}",
            "-c:v", "libx264", "-preset", "veryfast", "-crf", "22", "-pix_fmt", "yuv420p",
            "-movflags", "+faststart",
            str(out_mp4),
        ]
        creationflags = (subprocess.BELOW_NORMAL_PRIORITY_CLASS | subprocess.CREATE_NO_WINDOW) if sys.platform == "win32" else 0
        rec = subprocess.Popen(ff_cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, creationflags=creationflags)
        m["recorderMode"] = "ddagrab"
        m["recorderPid"] = rec.pid
        m["recorderOut"] = str(out_mp4)
        save_manifest(rdir, m)
        append_event(rdir, "recorder", "record-start", True, {"mode": "ddagrab", "out": str(out_mp4), "pid": rec.pid})
        print(json.dumps({"ok": True, "mode": "ddagrab", "pid": rec.pid, "out": str(out_mp4)}))
        return 0

    # Offscreen (or bridge) frame-capture recorder: grabs live GPU Scene Graph frames silently -> MP4
    creationflags = (subprocess.BELOW_NORMAL_PRIORITY_CLASS | subprocess.CREATE_NO_WINDOW) if sys.platform == "win32" else 0
    rec = subprocess.Popen(
        [sys.executable, str(Path(__file__).resolve()), "_record-loop", "--run-dir", str(rdir), "--fps", str(args.fps), "--out", str(out_mp4)],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        creationflags=creationflags,
    )
    m["recorderMode"] = "gpu-frames"
    m["recorderPid"] = rec.pid
    m["recorderOut"] = str(out_mp4)
    save_manifest(rdir, m)
    append_event(rdir, "recorder", "record-start", True, {"mode": "gpu-frames", "fps": args.fps, "out": str(out_mp4), "pid": rec.pid})
    print(json.dumps({"ok": True, "mode": "gpu-frames", "pid": rec.pid, "out": str(out_mp4)}))
    return 0


def cmd_record_loop(args) -> int:
    rdir = Path(args.run_dir).resolve()
    m = load_manifest(rdir)
    port = int(m["port"])
    fps = max(2, min(15, int(args.fps)))
    interval = 1.0 / float(fps)
    frames_dir = rdir / "live" / "frames"
    frames_dir.mkdir(parents=True, exist_ok=True)
    stop_flag = rdir / "live" / "recorder.stop"
    live_png = rdir / "live" / "latest.png"

    idx = 0
    while not stop_flag.exists() and pid_alive(int(m["pid"])):
        t0 = time.time()
        frame_path = frames_dir / f"frame_{idx:05d}.png"
        try:
            res = rpc(port, {"cmd": "screenshot", "path": str(frame_path)}, timeout=2.0)
            if res.get("ok") and frame_path.exists():
                idx += 1
                try:
                    shutil.copyfile(frame_path, live_png)
                except Exception:
                    pass
        except Exception:
            break
        sleep_s = interval - (time.time() - t0)
        if sleep_s > 0:
            time.sleep(sleep_s)

    if idx >= 1:
        ffmpeg = find_ffmpeg()
        out_mp4 = Path(args.out).resolve()
        out_mp4.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [
                ffmpeg, "-y",
                "-threads", "4",
                "-framerate", str(fps),
                "-i", str(frames_dir / "frame_%05d.png"),
                "-vf", "pad=ceil(iw/2)*2:ceil(ih/2)*2",
                "-c:v", "libx264", "-preset", "veryfast", "-crf", "22", "-pix_fmt", "yuv420p",
                "-movflags", "+faststart",
                str(out_mp4),
            ],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
    shutil.rmtree(frames_dir, ignore_errors=True)
    return 0


def cmd_record_stop(args) -> int:
    rdir = run_dir_for(args)
    m = load_manifest(rdir)
    rec_pid = int(m.get("recorderPid", 0))
    out_mp4 = Path(m.get("recorderOut") or (rdir / "evidence" / "demo.mp4"))

    if rec_pid > 0:
        if m.get("recorderMode") == "gpu-frames":
            (rdir / "live" / "recorder.stop").write_text("stop", encoding="utf-8")
            deadline = time.time() + 15.0
            while time.time() < deadline and pid_alive(rec_pid):
                time.sleep(0.15)
            if pid_alive(rec_pid):
                kill_pid(rec_pid)
        else:
            # ddagrab ffmpeg stop
            kill_pid(rec_pid)
            time.sleep(0.3)

    m["recorderPid"] = 0
    save_manifest(rdir, m)
    exists = out_mp4.exists()
    size = out_mp4.stat().st_size if exists else 0
    append_event(rdir, "recorder", "record-stop", exists and size > 0, {"out": str(out_mp4), "bytes": size})
    print(json.dumps({"ok": exists and size > 0, "out": str(out_mp4), "bytes": size}))
    return 0 if (exists and size > 0) else 1


def cmd_flaui(args) -> int:
    t0 = time.time()
    rdir = run_dir_for(args)
    m = load_manifest(rdir)
    pid = int(m["pid"])
    probe = Path(args.probe) if args.probe else DEFAULT_FLAUI
    if not probe.exists():
        res = {"ok": False, "error": f"FlaUIProbe not built at {probe}"}
        append_event(rdir, "flaui", args.command, False, res, int((time.time() - t0) * 1000))
        print(json.dumps(res))
        return 1

    if args.command == "flaui-inspect":
        out_path = Path(args.out).resolve() if args.out else (rdir / "evidence" / "flaui_uia.json")
        cli = [str(probe), "inspect", "--pid", str(pid), "--out", str(out_path)]
    elif args.command == "flaui-assert":
        cli = [str(probe), "assert", "--pid", str(pid), "--name", args.name]
    elif args.command == "flaui-click":
        cli = [str(probe), "click", "--pid", str(pid), "--name", args.name]
    else:
        raise SystemExit(f"unknown flaui cmd: {args.command}")

    proc = subprocess.run(cli, capture_output=True, text=True, timeout=15)
    raw = (proc.stdout or "").strip().splitlines()
    try:
        res = json.loads(raw[-1]) if raw else {"ok": False, "error": proc.stderr.strip()}
    except Exception:
        res = {"ok": False, "error": proc.stdout.strip() or proc.stderr.strip()}

    append_event(rdir, "flaui", args.command, bool(res.get("ok")), res, int((time.time() - t0) * 1000))
    if args.command == "flaui-click":
        update_live_frame(rdir, int(m["port"]))
    print(json.dumps(res, ensure_ascii=False))
    return 0 if res.get("ok") else 1


def cmd_teardown(args) -> int:
    rdir = run_dir_for(args)
    mp = manifest_path(rdir)
    if not mp.exists():
        print(json.dumps({"ok": True, "note": "manifest already absent"}))
        return 0

    m = load_manifest(rdir)
    if int(m.get("recorderPid", 0)) > 0:
        cmd_record_stop(argparse.Namespace(run_id="", run_dir=str(rdir), state_file=""))
        m = load_manifest(rdir)

    pid = int(m["pid"])
    port = int(m["port"])
    try:
        rpc(port, {"cmd": "quit"}, timeout=2.0)
    except Exception:
        pass

    deadline = time.time() + 3.0
    graceful = False
    while time.time() < deadline:
        if not pid_alive(pid):
            graceful = True
            break
        time.sleep(0.15)

    if not graceful:
        kill_pid(pid)
        time.sleep(0.3)

    stopped = not pid_alive(pid)
    m["status"] = "stopped" if stopped else "kill-failed"
    m["endedAt"] = now_iso()
    save_manifest(rdir, m)
    append_event(rdir, "lifecycle", "teardown", stopped, {"pid": pid, "graceful": graceful})
    print(json.dumps({"ok": stopped, "runId": m["runId"], "pid": pid, "graceful": graceful, "evidenceDir": m["evidenceDir"]}))
    return 0 if stopped else 1


def cmd_list(_args) -> int:
    runs = []
    if RUNS_ROOT.exists():
        for d in sorted(RUNS_ROOT.iterdir(), reverse=True):
            mp = d / "manifest.json"
            if mp.exists():
                try:
                    m = json.loads(mp.read_text(encoding="utf-8"))
                    m["alive"] = pid_alive(int(m.get("pid", 0)))
                    runs.append(m)
                except Exception:
                    pass
    print(json.dumps({"ok": True, "runs": runs}, indent=2, ensure_ascii=False))
    return 0


def cmd_tail(args) -> int:
    rdir = run_dir_for(args)
    ev_path = rdir / "events.jsonl"
    pos = 0
    print(f"Tailing {ev_path} (Ctrl+C to exit)...", flush=True)
    try:
        while True:
            if ev_path.exists():
                with ev_path.open("r", encoding="utf-8") as f:
                    f.seek(pos)
                    for line in f:
                        line = line.strip()
                        if not line:
                            continue
                        try:
                            ev = json.loads(line)
                            tag = "PASS" if ev.get("ok") else "FAIL"
                            print(f"[{ev.get('ts')}] [{ev.get('channel')}] {ev.get('cmd')} => {tag} ({ev.get('elapsedMs', 0)}ms)", flush=True)
                        except Exception:
                            print(line, flush=True)
                    pos = f.tell()
            time.sleep(0.25)
    except KeyboardInterrupt:
        return 0


WATCH_HTML = """<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><title>Castor Live Verification Observer</title>
<style>
  * { box-sizing: border-box; font-family: "Segoe UI Variable Text", "Segoe UI", sans-serif; }
  body { margin: 0; background: #0f1116; color: #e5e7eb; display: flex; height: 100vh; overflow: hidden; }
  #left { width: 290px; border-right: 1px solid #242936; padding: 14px; overflow-y: auto; background: #141821; }
  #mid { flex: 1; display: flex; flex-direction: column; padding: 14px; gap: 12px; overflow-y: auto; }
  #right { width: 390px; border-left: 1px solid #242936; padding: 14px; overflow-y: auto; background: #141821; }
  h2 { margin: 0 0 10px 0; font-size: 14px; font-weight: 600; color: #f3f4f6; }
  .run { padding: 10px; border: 1px solid #252b3b; border-radius: 8px; margin-bottom: 8px; cursor: pointer; background: #191e2a; }
  .run.active { border-color: #3b82f6; background: #1d2638; }
  .dot { display: inline-block; width: 8px; height: 8px; border-radius: 50%; margin-right: 6px; }
  .dot.on { background: #22c55e; } .dot.off { background: #6b7280; }
  .meta { font-size: 12px; color: #9ca3af; margin-top: 4px; }
  #liveImg { width: 100%; max-height: 58vh; object-fit: contain; border-radius: 8px; border: 1px solid #262c3b; background: #090b10; }
  .ev { font-family: "Cascadia Mono", Consolas, monospace; font-size: 11.5px; padding: 6px 8px; border-bottom: 1px solid #1f2430; }
  .ok { color: #4ade80; } .fail { color: #f87171; } .ch { color: #60a5fa; }
  .gallery { display: flex; flex-wrap: wrap; gap: 10px; }
  .gallery img { height: 120px; border-radius: 6px; border: 1px solid #262c3b; cursor: pointer; }
  video { width: 100%; max-height: 360px; border-radius: 8px; border: 1px solid #262c3b; background: #000; }
</style></head><body>
<div id="left"><h2>Castor Sandboxed Runs</h2><div id="runs"></div></div>
<div id="mid">
  <h2 id="title">Live View</h2>
  <img id="liveImg" alt="Live offscreen GPU frame" />
  <div id="videoBox"></div>
  <div class="gallery" id="gallery"></div>
</div>
<div id="right"><h2>Live Action Timeline (events.jsonl)</h2><div id="events"></div></div>
<script>
let selected = null;
async function refresh() {
  const r = await (await fetch('/api/runs')).json();
  const runsEl = document.getElementById('runs');
  if (!selected && r.runs.length) selected = r.runs[0].runId;
  runsEl.innerHTML = r.runs.map(x => `
    <div class="run ${x.runId===selected?'active':''}" onclick="selected='${x.runId}';refresh()">
      <div><span class="dot ${x.alive?'on':'off'}"></span><b>${x.runId}</b></div>
      <div class="meta">PID ${x.pid} | ${x.mode} | ${x.lastDoctor?Math.round(x.lastDoctor.privateWsMb)+'MB':''}</div>
      <div class="meta">${x.startedAt} (${x.status})</div>
    </div>`).join('');
  if (!selected) return;
  const det = await (await fetch('/api/run/' + encodeURIComponent(selected))).json();
  document.getElementById('title').textContent = `Live View — ${selected} (${det.manifest.mode}, PID ${det.manifest.pid})`;
  if (det.hasLive) document.getElementById('liveImg').src = `/file/${encodeURIComponent(selected)}/live/latest.png?t=${Date.now()}`;
  document.getElementById('events').innerHTML = det.events.slice(-80).reverse().map(e => `
    <div class="ev"><span class="${e.ok?'ok':'fail'}">${e.ok?'PASS':'FAIL'}</span>
    <span class="ch">[${e.channel}]</span> <b>${e.cmd}</b> (${e.elapsedMs}ms)
    <div style="color:#9ca3af;word-break:break-all">${JSON.stringify(e.detail).slice(0,180)}</div></div>`).join('');
  const mp4s = det.evidence.filter(f => f.endsWith('.mp4'));
  const vbox = document.getElementById('videoBox');
  if (mp4s.length && vbox.dataset.src !== selected + mp4s[0]) {
    vbox.dataset.src = selected + mp4s[0];
    vbox.innerHTML = `<h2>Recorded Demo (${mp4s[0]})</h2><video controls autoplay loop muted src="/file/${encodeURIComponent(selected)}/evidence/${encodeURIComponent(mp4s[0])}"></video>`;
  } else if (!mp4s.length) { vbox.innerHTML = ''; vbox.dataset.src = ''; }
  document.getElementById('gallery').innerHTML = det.evidence.filter(f => f.endsWith('.png')).map(f =>
    `<a href="/file/${encodeURIComponent(selected)}/evidence/${encodeURIComponent(f)}" target="_blank"><img src="/file/${encodeURIComponent(selected)}/evidence/${encodeURIComponent(f)}" title="${f}" /></a>`
  ).join('');
}
refresh();
setInterval(refresh, 700);
</script></body></html>
"""


def cmd_watch(args) -> int:
    port = int(args.port)

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *a):
            return

        def send_json(self, obj, code=200):
            data = json.dumps(obj, ensure_ascii=False).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            parsed = urllib.parse.urlparse(self.path)
            path = parsed.path
            if path == "/" or path == "/index.html":
                body = WATCH_HTML.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/html; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            if path == "/api/runs":
                runs = []
                if RUNS_ROOT.exists():
                    for d in sorted(RUNS_ROOT.iterdir(), reverse=True):
                        mp = d / "manifest.json"
                        if mp.exists():
                            try:
                                m = json.loads(mp.read_text(encoding="utf-8"))
                                m["alive"] = pid_alive(int(m.get("pid", 0)))
                                runs.append(m)
                            except Exception:
                                pass
                self.send_json({"ok": True, "runs": runs})
                return
            if path.startswith("/api/run/"):
                rid = urllib.parse.unquote(path[len("/api/run/"):])
                rdir = (RUNS_ROOT / rid).resolve()
                if not str(rdir).startswith(str(RUNS_ROOT.resolve())) or not (rdir / "manifest.json").exists():
                    self.send_json({"ok": False, "error": "not found"}, 404)
                    return
                m = load_manifest(rdir)
                events = []
                evp = rdir / "events.jsonl"
                if evp.exists():
                    for line in evp.read_text(encoding="utf-8", errors="replace").splitlines():
                        try:
                            events.append(json.loads(line))
                        except Exception:
                            pass
                ev_dir = rdir / "evidence"
                evidence = sorted([p.name for p in ev_dir.iterdir() if p.is_file()]) if ev_dir.exists() else []
                self.send_json({
                    "ok": True,
                    "manifest": m,
                    "hasLive": (rdir / "live" / "latest.png").exists(),
                    "events": events,
                    "evidence": evidence,
                })
                return
            if path.startswith("/file/"):
                rel = urllib.parse.unquote(path[len("/file/"):])
                target = (RUNS_ROOT / rel).resolve()
                if not str(target).startswith(str(RUNS_ROOT.resolve())) or not target.is_file():
                    self.send_response(404)
                    self.end_headers()
                    return
                ctype = "application/octet-stream"
                if target.suffix == ".png":
                    ctype = "image/png"
                elif target.suffix == ".mp4":
                    ctype = "video/mp4"
                elif target.suffix == ".json":
                    ctype = "application/json"
                data = target.read_bytes()
                self.send_response(200)
                self.send_header("Content-Type", ctype)
                self.send_header("Cache-Control", "no-store")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
                return
            self.send_response(404)
            self.end_headers()

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
    print(f"Castor Live Observer listening at http://127.0.0.1:{port} (Ctrl+C to stop)", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


def main() -> int:
    p = argparse.ArgumentParser(prog="castor_ctl.py")
    sub = p.add_subparsers(dest="command", required=True)

    p_launch = sub.add_parser("launch")
    p_launch.add_argument("--run-id", default="")
    p_launch.add_argument("--run-dir", default="")
    p_launch.add_argument("--exe", default="")
    p_launch.add_argument("--port", type=int, default=0)
    p_launch.add_argument("--foreground", action="store_true", help="Launch visibly on desktop for complex OS-level verification")
    p_launch.add_argument("--offscreen", action="store_true", help="Explicitly launch off-monitor (default)")
    p_launch.add_argument("--open-dir", default="", help="Open a real project directory on launch")
    p_launch.add_argument("--timeout", type=float, default=12.0)

    def add_run_args(sp):
        sp.add_argument("--run-id", default="")
        sp.add_argument("--run-dir", default="")
        sp.add_argument("--state-file", default="")

    p_down = sub.add_parser("teardown")
    add_run_args(p_down)

    sub.add_parser("list")

    p_tail = sub.add_parser("tail")
    add_run_args(p_tail)

    p_watch = sub.add_parser("watch")
    p_watch.add_argument("--port", type=int, default=9440)

    p_rstart = sub.add_parser("record-start")
    add_run_args(p_rstart)
    p_rstart.add_argument("--out", default="")
    p_rstart.add_argument("--fps", type=int, default=8)
    p_rstart.add_argument("--force-bridge", action="store_true")

    p_rstop = sub.add_parser("record-stop")
    add_run_args(p_rstop)

    p_rloop = sub.add_parser("_record-loop")
    p_rloop.add_argument("--run-dir", required=True)
    p_rloop.add_argument("--fps", type=int, default=8)
    p_rloop.add_argument("--out", required=True)

    p_fi = sub.add_parser("flaui-inspect")
    add_run_args(p_fi)
    p_fi.add_argument("--probe", default="")
    p_fi.add_argument("--out", default="")

    p_fa = sub.add_parser("flaui-assert")
    add_run_args(p_fa)
    p_fa.add_argument("--probe", default="")
    p_fa.add_argument("--name", required=True)

    p_fc = sub.add_parser("flaui-click")
    add_run_args(p_fc)
    p_fc.add_argument("--probe", default="")
    p_fc.add_argument("--name", required=True)

    p_doc = sub.add_parser("doctor")
    add_run_args(p_doc)

    p_tree = sub.add_parser("tree")
    add_run_args(p_tree)
    p_tree.add_argument("--out", default="")

    p_click = sub.add_parser("click")
    add_run_args(p_click)
    p_click.add_argument("target")

    p_drag = sub.add_parser("drag")
    add_run_args(p_drag)
    p_drag.add_argument("src")
    p_drag.add_argument("dst")
    p_drag.add_argument("zone", nargs="?", default="right")

    p_fill = sub.add_parser("fill")
    add_run_args(p_fill)
    p_fill.add_argument("target")
    p_fill.add_argument("text")

    p_type = sub.add_parser("type")
    add_run_args(p_type)
    p_type.add_argument("target")
    p_type.add_argument("text")

    p_key = sub.add_parser("key")
    add_run_args(p_key)
    p_key.add_argument("target")
    p_key.add_argument("key")
    p_key.add_argument("--ctrl", action="store_true")
    p_key.add_argument("--shift", action="store_true")
    p_key.add_argument("--alt", action="store_true")

    p_prop = sub.add_parser("prop")
    add_run_args(p_prop)
    p_prop.add_argument("target")
    p_prop.add_argument("name")

    p_tread = sub.add_parser("term-read")
    add_run_args(p_tread)
    p_tread.add_argument("target", nargs="?", default="term_primary_0")
    p_tread.add_argument("--out", default="")

    p_twait = sub.add_parser("term-wait")
    add_run_args(p_twait)
    p_twait.add_argument("contains")
    p_twait.add_argument("--target", default="term_primary_0")
    p_twait.add_argument("--timeout", type=float, default=6.0)

    p_shot = sub.add_parser("screenshot")
    add_run_args(p_shot)
    p_shot.add_argument("path", nargs="?", default="")

    args = p.parse_args()

    if args.command == "launch":
        return cmd_launch(args)
    if args.command == "teardown":
        return cmd_teardown(args)
    if args.command == "list":
        return cmd_list(args)
    if args.command == "tail":
        return cmd_tail(args)
    if args.command == "watch":
        return cmd_watch(args)
    if args.command == "record-start":
        return cmd_record_start(args)
    if args.command == "record-stop":
        return cmd_record_stop(args)
    if args.command == "_record-loop":
        return cmd_record_loop(args)
    if args.command in ("flaui-inspect", "flaui-assert", "flaui-click"):
        return cmd_flaui(args)

    t0 = time.time()
    rdir = run_dir_for(args)
    m = load_manifest(rdir)
    port = int(m["port"])

    if args.command == "term-wait":
        deadline = time.time() + float(args.timeout)
        last_text = ""
        while time.time() < deadline:
            res = rpc(port, {"cmd": "term_read", "target": args.target})
            if not res.get("ok"):
                append_event(rdir, "qt-bridge", "term-wait", False, res, int((time.time() - t0) * 1000))
                print(json.dumps(res, ensure_ascii=False))
                return 1
            last_text = res.get("text", "")
            if args.contains in last_text:
                out = {"ok": True, "matched": args.contains, "target": args.target}
                append_event(rdir, "qt-bridge", "term-wait", True, out, int((time.time() - t0) * 1000))
                update_live_frame(rdir, port)
                print(json.dumps(out, ensure_ascii=False))
                return 0
            time.sleep(0.12)
        out = {"ok": False, "error": f"timeout waiting for '{args.contains}'", "text": last_text}
        append_event(rdir, "qt-bridge", "term-wait", False, out, int((time.time() - t0) * 1000))
        print(json.dumps(out, ensure_ascii=False))
        return 1

    mutating = False
    if args.command == "doctor":
        res = rpc(port, {"cmd": "doctor"})
        if res.get("ok"):
            m["lastDoctor"] = res
            save_manifest(rdir, m)
    elif args.command == "tree":
        res = rpc(port, {"cmd": "tree"})
        out_p = Path(args.out).resolve() if args.out else (rdir / "evidence" / "qt_tree.json")
        if res.get("ok"):
            out_p.parent.mkdir(parents=True, exist_ok=True)
            out_p.write_text(json.dumps(res["items"], indent=2, ensure_ascii=False), encoding="utf-8")
            res["out"] = str(out_p)
    elif args.command == "click":
        mutating = True
        res = rpc(port, {"cmd": "click", "target": args.target})
    elif args.command == "drag":
        mutating = True
        res = rpc(port, {"cmd": "drag", "from": args.src, "to": args.dst, "zone": args.zone})
    elif args.command == "fill":
        mutating = True
        res = rpc(port, {"cmd": "fill", "target": args.target, "text": args.text})
    elif args.command == "type":
        mutating = True
        res = rpc(port, {"cmd": "type", "target": args.target, "text": args.text})
    elif args.command == "key":
        mutating = True
        mods = []
        if args.ctrl:
            mods.append("ctrl")
        if args.shift:
            mods.append("shift")
        if args.alt:
            mods.append("alt")
        res = rpc(port, {"cmd": "key", "target": args.target, "key": args.key, "mods": mods})
    elif args.command == "prop":
        res = rpc(port, {"cmd": "prop", "target": args.target, "name": args.name})
    elif args.command == "term-read":
        res = rpc(port, {"cmd": "term_read", "target": args.target})
        if args.out and res.get("ok"):
            out_p = Path(args.out).resolve()
            out_p.parent.mkdir(parents=True, exist_ok=True)
            out_p.write_text(res.get("text", ""), encoding="utf-8")
    elif args.command == "screenshot":
        out_p = Path(args.path).resolve() if args.path else (rdir / "evidence" / f"shot-{int(time.time())}.png")
        res = rpc(port, {"cmd": "screenshot", "path": str(out_p)})
        if res.get("ok") and out_p.exists():
            try:
                shutil.copyfile(out_p, rdir / "live" / "latest.png")
            except Exception:
                pass
    else:
        raise SystemExit(f"unknown command: {args.command}")

    elapsed = int((time.time() - t0) * 1000)
    log_detail = {k: v for k, v in res.items() if k not in ("items", "text")}
    if hasattr(args, "target") and args.target:
        log_detail["target"] = args.target
    append_event(rdir, "qt-bridge", args.command, bool(res.get("ok")), log_detail, elapsed)
    if mutating and res.get("ok"):
        update_live_frame(rdir, port)

    print(json.dumps(res, ensure_ascii=False))
    return 0 if res.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main())
