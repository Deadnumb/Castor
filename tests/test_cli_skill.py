#!/usr/bin/env python3
"""Contract tests for the castor-cli command surface.

Each layer is exercised against the built executable:

1. `castor-cli skill` renders every subcommand, positional, option, default, enum member, and
   description that `--help` reports, together with the exit codes, so the guide matches the binary
   that printed it.
2. Argument rules are enforced before any connection is attempted.
3. The `terminal` family puts exactly one JSON-RPC request per invocation on the wire. A stub runtime
   listening on a real named pipe records every request, which pins method names and params, the exit
   codes, and the text and JSON renderings of each result.
4. The documented startup-script patterns for batch and PowerShell capture a handle for real.

The wire and script layers need Windows named pipes and the Windows script hosts, so they are
skipped elsewhere. Set `CASTOR_CLI_BIN` to test an executable outside the default build output.
"""

from __future__ import annotations

import ctypes
import functools
import importlib.util
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from typing import Any, Callable

REPO_ROOT = Path(__file__).resolve().parent.parent
CLI_BIN = Path(os.environ.get("CASTOR_CLI_BIN") or REPO_ROOT / "build/windows/x64/release/castor-cli.exe")
STUB_REL = "resources/skills/castor-orchestrate/SKILL.md"
TOKEN = "contract-token"

EXIT_OK, EXIT_ERROR, EXIT_INVALID_ARGS, EXIT_TIMEOUT = 0, 1, 2, 124


def _text(data: bytes) -> str:
    """Decode CLI output; Windows console streams end lines with CRLF."""
    return data.decode("utf-8", errors="replace").replace("\r\n", "\n")


def _run(args: list[str], env: dict[str, str] | None = None, timeout: float = 30) -> tuple[int, str, str]:
    """Run the CLI and return (exit code, stdout, stderr)."""
    proc = subprocess.run([str(CLI_BIN), *args], capture_output=True, env=env, timeout=timeout)
    return proc.returncode, _text(proc.stdout), _text(proc.stderr)


def _require_cli() -> None:
    if not CLI_BIN.is_file():
        raise unittest.SkipTest(
            f"{CLI_BIN} is not built; run `xmake build castor-cli` or point CASTOR_CLI_BIN at an executable"
        )


def _absent_runtime_env() -> dict[str, str]:
    """Environment naming a runtime endpoint that nothing listens on."""
    suffix = f"{os.getpid()}-{time.perf_counter_ns()}"
    return {**os.environ, "CASTOR_IPC_PIPE": rf"\\.\pipe\castor-cli-tests-absent-{suffix}", "CASTOR_IPC_TOKEN": TOKEN}


def _result_json(stdout: str) -> dict[str, Any]:
    """Parse a JSON result printed by the CLI.

    The IPC client materializes a null `error` member on every result object before handing it over, so
    that member carries no information and is ignored here.
    """
    value = json.loads(stdout)
    if isinstance(value, dict) and value.get("error", 1) is None:
        value.pop("error")
    return value


def _ansi_code_page() -> str:
    """Code page Windows uses when it hands arguments to an executable."""
    return f"cp{ctypes.windll.kernel32.GetACP()}"


def _representable_in_ansi_code_page(text: str) -> bool:
    """True when `text` survives the narrow argument encoding unchanged."""
    try:
        return text.encode(_ansi_code_page()).decode(_ansi_code_page()) == text
    except (UnicodeEncodeError, UnicodeDecodeError, LookupError):
        return False


@functools.lru_cache(maxsize=None)
def _guide() -> str:
    code, out, err = _run(["skill"])
    if code != EXIT_OK or err:
        raise AssertionError(f"`castor-cli skill` failed with exit code {code}: {err}")
    return out


@functools.lru_cache(maxsize=None)
def _help(path: tuple[str, ...]) -> dict[str, list[dict[str, str]]]:
    """Run `--help` for one command path and parse its positionals, options, and subcommands."""
    code, out, err = _run([*path, "--help"])
    if code != EXIT_OK:
        raise AssertionError(f"`castor-cli {' '.join(path)} --help` failed with exit code {code}: {err}")

    entries: dict[str, list[dict[str, str]]] = {"positionals": [], "options": [], "subcommands": []}
    section: str | None = None
    current: dict[str, str] | None = None
    for line in out.split("\n"):
        if not line.strip():
            # A blank line ends a table; what follows is a footer or the next table heading.
            section, current = None, None
            continue
        if section is None:
            heading = line.strip()
            if heading in ("POSITIONALS:", "OPTIONS:", "SUBCOMMANDS:"):
                section = heading[:-1].lower()
            continue
        if line[:2] == "  " and line[2] != " ":
            # A table row: two spaces of indent, then the name, its spec, and a wrapped description.
            body = line.strip()
            if body.startswith("-"):
                body = body[body.index(",") + 1:].strip()  # drop the short form
            parts = re.split(r"\s{2,}", body, maxsplit=1)
            name, _, spec = parts[0].partition(" ")
            current = {"name": name, "spec": spec, "description": parts[1] if len(parts) > 1 else ""}
            entries[str(section)].append(current)
        elif current is not None and line.startswith(" " * 10):
            current["description"] = (current["description"] + " " + line.strip()).strip()
    return entries


def _heading(path: tuple[str, ...]) -> str:
    """Heading line of the guide section for one command path."""
    return "#" * (len(path) + 1) + " " + " ".join(path)


def _section(markdown: str, heading: str) -> str:
    """Body of a section, from its heading up to the next heading of the same or a higher level."""
    lines = markdown.split("\n")
    start = lines.index(heading)
    level = len(heading) - len(heading.lstrip("#"))
    end = len(lines)
    for index in range(start + 1, len(lines)):
        match = re.match(r"^(#{1,6}) ", lines[index])
        if match and len(match.group(1)) <= level:
            end = index
            break
    return "\n".join(lines[start:end])


def _walk_commands(path: tuple[str, ...]) -> list[tuple[str, ...]]:
    """One command path and every path below it, in help order."""
    children = [(*path, entry["name"]) for entry in _help(path)["subcommands"]]
    return [path, *(nested for child in children for nested in _walk_commands(child))]


def _lint_single_doc(content: bytes) -> list[str]:
    """Lint a document placed at the skill path in an otherwise empty tree."""
    spec = importlib.util.spec_from_file_location("castor_lint_repo_cli_tests", REPO_ROOT / "tests/lint_repo.py")
    if spec is None or spec.loader is None:
        raise RuntimeError("tests/lint_repo.py could not be loaded")
    linter = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(linter)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        doc = root / STUB_REL
        doc.parent.mkdir(parents=True)
        doc.write_bytes(content)
        return [v for v in linter.lint_repo(root) if v.startswith(STUB_REL)]


def _record(handle: str, **overrides: Any) -> dict[str, Any]:
    """A terminal record as the documented contract shapes it."""
    record: dict[str, Any] = {
        "id": handle,
        "title": "build",
        "status": "running",
        "cwd": "C:\\repo",
        "cols": 120,
        "rows": 30,
        "createdAtMs": 1,
        "workspaceId": "ws-1",
        "slot": "build",
        "command": "npm run build",
        "detach": False,
    }
    record.update(overrides)
    return record


_RECORD_FIELDS = "  status=running  workspace=ws-1  slot=build  title=build  cwd=C:\\repo"


def _success(method: str, params: dict[str, Any]) -> dict[str, Any]:
    """Successful results shaped like the documented contract, keyed by the addressed handle."""
    handle = params.get("sessionId", "term-active-1")
    results: dict[str, Callable[[], dict[str, Any]]] = {
        "terminal.create": lambda: {**_record("term-9-1"), "outcome": "reused"},
        "terminal.split": lambda: {**_record("term-9-2"), "outcome": "created"},
        "terminal.list": lambda: {
            "terminals": [_record("term-9-1"), _record("term-9-2")],
            "workspaces": [{"id": "ws-1", "name": "Castor", "active": True}],
        },
        "terminal.show": lambda: {**_record(handle), "tail": ["line one", "line two"]},
        "terminal.read": lambda: {
            "sessionId": handle,
            "status": "running",
            "tail": ["line one", "line two"],
            "truncated": False,
            "limited": False,
            "nextCursor": 2,
            "latestCursor": 2,
            "source": "stream",
        },
        "terminal.send": lambda: {"sessionId": handle, "accepted": True, "submitObserved": False},
        "terminal.wait": lambda: {
            "sessionId": handle, "status": "exited", "exitCode": 0, "timedOut": False, "wakeReason": "exit",
        },
        "terminal.rename": lambda: _record(handle, title="renamed"),
        "terminal.switch": lambda: {"sessionId": handle, "navigated": True},
        "terminal.close": lambda: {"closed": ["term-9-1", "term-9-2"], "closedCount": 2},
    }
    return results[method]()


class RpcRefusal(Exception):
    """A runtime-side failure delivered in the error envelope."""

    def __init__(self, code: str, message: str) -> None:
        super().__init__(message)
        self.code = code
        self.message = message


if sys.platform == "win32":
    from ctypes import wintypes

    # Protocol v2 framing: a 16-byte little-endian header followed by the JSON payload.
    _FRAME = struct.Struct("<IIHHI")
    _FRAME_MAGIC = 0x32545343
    _HELLO, _HELLO_ACK, _RPC_REQUEST, _RPC_RESPONSE, _ERROR = 1, 2, 3, 4, 255
    _MAX_PAYLOAD = 16 * 1024 * 1024

    _ERROR_IO_PENDING = 997
    _ERROR_PIPE_CONNECTED = 535
    _CLIENT_GONE = {109, 232, 233}  # broken pipe, no data, pipe not connected
    _FILE_FLAG_OVERLAPPED = 0x40000000
    _PIPE_ACCESS_DUPLEX = 0x00000003
    _PIPE_UNLIMITED_INSTANCES = 255
    _WAIT_OBJECT_0 = 0
    _IO_TIMEOUT_S = 60.0

    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)

    class _Overlapped(ctypes.Structure):
        _fields_ = [
            ("Internal", ctypes.c_size_t),
            ("InternalHigh", ctypes.c_size_t),
            ("Offset", wintypes.DWORD),
            ("OffsetHigh", wintypes.DWORD),
            ("hEvent", wintypes.HANDLE),
        ]

    def _bind(name: str, restype: Any, *argtypes: Any) -> Callable[..., Any]:
        function = getattr(_kernel32, name)
        function.restype = restype
        function.argtypes = list(argtypes)
        return function

    _CreateNamedPipeW = _bind(
        "CreateNamedPipeW", wintypes.HANDLE, wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
        wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
    )
    _ConnectNamedPipe = _bind("ConnectNamedPipe", wintypes.BOOL, wintypes.HANDLE, ctypes.POINTER(_Overlapped))
    _DisconnectNamedPipe = _bind("DisconnectNamedPipe", wintypes.BOOL, wintypes.HANDLE)
    _Buffer = ctypes.POINTER(ctypes.c_char)  # accepts byte arrays directly
    _ReadFile = _bind(
        "ReadFile", wintypes.BOOL, wintypes.HANDLE, _Buffer, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
        ctypes.POINTER(_Overlapped),
    )
    _WriteFile = _bind(
        "WriteFile", wintypes.BOOL, wintypes.HANDLE, _Buffer, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD),
        ctypes.POINTER(_Overlapped),
    )
    _WaitForSingleObject = _bind("WaitForSingleObject", wintypes.DWORD, wintypes.HANDLE, wintypes.DWORD)
    _GetOverlappedResult = _bind(
        "GetOverlappedResult", wintypes.BOOL, wintypes.HANDLE, ctypes.POINTER(_Overlapped),
        ctypes.POINTER(wintypes.DWORD), wintypes.BOOL,
    )
    _CancelIoEx = _bind("CancelIoEx", wintypes.BOOL, wintypes.HANDLE, ctypes.POINTER(_Overlapped))
    _CreateEventW = _bind("CreateEventW", wintypes.HANDLE, ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR)
    _CloseHandle = _bind("CloseHandle", wintypes.BOOL, wintypes.HANDLE)

    class StubRuntime:
        """Protocol v2 server on a real named pipe that records what the CLI sends.

        Each CLI invocation is one connection: a Hello frame, then at most one RPC request. Connections
        are served concurrently, so several invocations can be in flight. `overrides` maps a method to a
        replacement responder; one returning None leaves the request unanswered, which models a runtime
        that misses a deadline.
        """

        def __init__(self, reject_hello: str | None = None) -> None:
            self.pipe_path = f"\\\\.\\pipe\\castor-cli-tests-{os.getpid()}-{time.perf_counter_ns()}"
            self.hellos: list[dict[str, Any]] = []
            self.requests: list[dict[str, Any]] = []
            self.raw_payloads: list[bytes] = []
            self.overrides: dict[str, Callable[[dict[str, Any]], dict[str, Any] | None]] = {}
            self.errors: list[str] = []
            self._reject_hello = reject_hello
            self._ready = threading.Event()
            self._stop = threading.Event()
            self._thread = threading.Thread(target=self._serve, daemon=True, name="stub-runtime-acceptor")

        @property
        def env(self) -> dict[str, str]:
            """Environment that points the CLI at this runtime."""
            return {**os.environ, "CASTOR_IPC_PIPE": self.pipe_path, "CASTOR_IPC_TOKEN": TOKEN}

        def start(self) -> None:
            self._thread.start()
            if not self._ready.wait(10):
                raise AssertionError(f"stub runtime did not create {self.pipe_path}: {self.errors}")

        def stop(self) -> None:
            self._stop.set()
            self._thread.join(timeout=10)

        def _create_instance(self) -> int | None:
            # Byte mode without a wait policy; overlapped so shutdown and deadlines can interrupt I/O.
            handle = _CreateNamedPipeW(
                self.pipe_path, _PIPE_ACCESS_DUPLEX | _FILE_FLAG_OVERLAPPED, 0, _PIPE_UNLIMITED_INSTANCES,
                65536, 65536, 0, None,
            )
            if not handle or handle in (-1, 2**64 - 1):
                self.errors.append(f"CreateNamedPipeW failed with error {ctypes.get_last_error()}")
                return None
            return handle

        def _new_overlapped(self) -> _Overlapped:
            overlapped = _Overlapped()
            overlapped.hEvent = _CreateEventW(None, True, False, None)
            if not overlapped.hEvent:
                raise ctypes.WinError(ctypes.get_last_error())
            return overlapped

        def _wait_pending(self, handle: int, overlapped: _Overlapped, count: Any) -> None:
            """Wait for a pending operation; abandon it when stopping or past the I/O deadline."""
            deadline = time.monotonic() + _IO_TIMEOUT_S
            while _WaitForSingleObject(overlapped.hEvent, 50) != _WAIT_OBJECT_0:
                if self._stop.is_set() or time.monotonic() > deadline:
                    _CancelIoEx(handle, ctypes.byref(overlapped))
                    _GetOverlappedResult(handle, ctypes.byref(overlapped), count, True)
                    raise TimeoutError("pipe I/O was abandoned")

        def _accept(self, handle: int) -> bool:
            """Wait for one client; False once the server is stopping."""
            overlapped = self._new_overlapped()
            try:
                if _ConnectNamedPipe(handle, ctypes.byref(overlapped)):
                    return True
                err = ctypes.get_last_error()
                if err == _ERROR_PIPE_CONNECTED:
                    return True  # the client connected before the wait began
                if err != _ERROR_IO_PENDING:
                    raise ctypes.WinError(err)
                while _WaitForSingleObject(overlapped.hEvent, 50) != _WAIT_OBJECT_0:
                    if self._stop.is_set():
                        _CancelIoEx(handle, ctypes.byref(overlapped))
                        _DisconnectNamedPipe(handle)
                        return False
                return True
            finally:
                _CloseHandle(overlapped.hEvent)

        def _read_some(self, handle: int, size: int) -> bytes:
            """Read up to `size` bytes; an empty result means the client closed its end."""
            buffer = ctypes.create_string_buffer(size)
            count = wintypes.DWORD(0)
            overlapped = self._new_overlapped()
            try:
                if not _ReadFile(handle, buffer, size, ctypes.byref(count), ctypes.byref(overlapped)):
                    err = ctypes.get_last_error()
                    if err != _ERROR_IO_PENDING:
                        raise ctypes.WinError(err)
                    self._wait_pending(handle, overlapped, ctypes.byref(count))
                if not _GetOverlappedResult(handle, ctypes.byref(overlapped), ctypes.byref(count), False):
                    raise ctypes.WinError(ctypes.get_last_error())
                return buffer.raw[: count.value]
            finally:
                _CloseHandle(overlapped.hEvent)

        def _read_exact(self, handle: int, size: int) -> bytes:
            data = bytearray()
            while len(data) < size:
                chunk = self._read_some(handle, size - len(data))
                if not chunk:
                    raise EOFError
                data += chunk
            return bytes(data)

        def _read_frame(self, handle: int) -> tuple[int, bytes]:
            """Read one frame; EOFError when the peer closed its end."""
            magic, length, frame_type, _flags, _stream = _FRAME.unpack(self._read_exact(handle, _FRAME.size))
            if magic != _FRAME_MAGIC or length > _MAX_PAYLOAD:
                raise ValueError(f"malformed frame header: magic={magic:#x} length={length}")
            return frame_type, self._read_exact(handle, length)

        def _write_all(self, handle: int, data: bytes) -> None:
            offset = 0
            while offset < len(data):
                buffer = ctypes.create_string_buffer(data[offset:], len(data) - offset)
                count = wintypes.DWORD(0)
                overlapped = self._new_overlapped()
                try:
                    if not _WriteFile(handle, buffer, len(data) - offset, ctypes.byref(count), ctypes.byref(overlapped)):
                        err = ctypes.get_last_error()
                        if err != _ERROR_IO_PENDING:
                            raise ctypes.WinError(err)
                        self._wait_pending(handle, overlapped, ctypes.byref(count))
                    if not _GetOverlappedResult(handle, ctypes.byref(overlapped), ctypes.byref(count), False):
                        raise ctypes.WinError(ctypes.get_last_error())
                    offset += count.value
                finally:
                    _CloseHandle(overlapped.hEvent)

        def _write_frame(self, handle: int, frame_type: int, body: dict[str, Any]) -> None:
            payload = json.dumps(body).encode("utf-8")
            self._write_all(handle, _FRAME.pack(_FRAME_MAGIC, len(payload), frame_type, 0, 0) + payload)

        def _serve(self) -> None:
            """Keep one spare pipe instance listening so a client never finds the pipe absent."""
            try:
                listener = self._create_instance()
                self._ready.set()
                while listener is not None and not self._stop.is_set():
                    if not self._accept(listener):
                        break
                    threading.Thread(
                        target=self._serve_connection, args=(listener,), daemon=True, name="stub-runtime-connection"
                    ).start()
                    listener = self._create_instance()
                if listener is not None:
                    _CloseHandle(listener)
            except Exception as exc:  # reported to the test through `errors`
                self.errors.append(f"acceptor: {type(exc).__name__}: {exc}")
            finally:
                self._ready.set()

        def _serve_connection(self, handle: int) -> None:
            try:
                self._exchange(handle)
            except EOFError:
                pass
            except OSError as exc:
                if exc.winerror not in _CLIENT_GONE:
                    self.errors.append(f"connection: {exc}")
            except Exception as exc:
                self.errors.append(f"connection: {type(exc).__name__}: {exc}")
            finally:
                _CloseHandle(handle)

        def _exchange(self, handle: int) -> None:
            frame_type, payload = self._read_frame(handle)
            if frame_type != _HELLO:
                self.errors.append(f"expected a Hello frame, got type {frame_type}")
                return
            self.hellos.append(json.loads(payload.decode("utf-8")))
            if self._reject_hello is not None:
                self._write_frame(handle, _ERROR, {"message": self._reject_hello})
                return
            self._write_frame(handle, _HELLO_ACK, {"ok": True})
            while True:
                frame_type, payload = self._read_frame(handle)
                if frame_type != _RPC_REQUEST:
                    continue
                # Routing tolerates any bytes; argument encoding is asserted on the raw payload.
                self.requests.append(json.loads(payload.decode("utf-8", errors="replace")))
                self.raw_payloads.append(payload)
                request = self.requests[-1]
                method = request["method"]
                params = request.get("params") or {}
                try:
                    responder = self.overrides.get(method, lambda p: _success(method, p))
                    result = responder(params)
                except RpcRefusal as refusal:
                    answer: dict[str, Any] = {"id": request["id"], "error": {"code": refusal.code, "message": refusal.message}}
                else:
                    if result is None:
                        continue  # unanswered: the connection stays open until the client gives up
                    answer = {"id": request["id"], "result": result}
                self._write_frame(handle, _RPC_RESPONSE, answer)


class SkillGuideTests(unittest.TestCase):
    """The generated guide is checked against `--help` and against the command specification."""

    @classmethod
    def setUpClass(cls) -> None:
        _require_cli()

    def test_guide_is_markdown_with_skill_frontmatter(self) -> None:
        guide = _guide()
        self.assertTrue(
            guide.startswith(
                "---\nname: castor-orchestrate\ndescription: Drive agent tasks and runtime-owned "
                "foreground terminals through the native castor-cli executable over Castor's local runtime IPC.\n"
                "---\n\n# Castor Orchestration CLI\n"
            ),
            guide[:400],
        )
        self.assertTrue(guide.isascii(), "the guide stays ASCII so every loader reads it alike")

    def test_guide_matches_help_for_every_command(self) -> None:
        for path in _walk_commands(()):
            with self.subTest(command=" ".join(path) or "<root>"):
                body = _guide() if not path else _section(_guide(), _heading(path))
                flat = re.sub(r"\s+", " ", body)
                parsed = _help(path)
                for entry in parsed["subcommands"]:
                    self.assertIn(f"`{entry['name']}`", body)
                for entry in [*parsed["positionals"], *parsed["options"]]:
                    if entry["name"] == "--help":
                        continue
                    spelled = entry["name"] + ("..." if "..." in entry["spec"] else "")
                    bullet = next((line for line in body.split("\n") if line.startswith(f"- `{spelled}`")), "")
                    self.assertTrue(bullet, f"`castor-cli {' '.join(path)}` has no bullet for {spelled}")
                    for members in re.findall(r"\{([^}]*)\}", entry["spec"]):
                        self.assertIn("<" + members.replace(",", "|") + ">", bullet)
                    # A trailing bracket after the type is the default; a range after `in` is not.
                    default = re.search(r"(?<!in )\[([^\]]+)\]$", entry["spec"])
                    if default:
                        self.assertIn(f"(default: `{default.group(1)}`)", bullet)
                    if entry["description"]:
                        self.assertIn(re.sub(r"\s+", " ", entry["description"]), flat)

    def test_every_terminal_subcommand_and_option_from_the_specification(self) -> None:
        surface = {
            "create": "--workspace --title --cwd --command --slot --reuse --restart --detach",
            "split": "--terminal --direction --title --command",
            "list": "--workspace --include-visual-layouts",
            "show": "--terminal",
            "read": "--terminal --cursor --limit --screen",
            "send": "--terminal --text --enter --wait-submit",
            "wait": "--terminal --for --timeout-ms",
            "rename": "--terminal --title",
            "switch": "--terminal",
            "close": "--terminal --workspace --all",
        }
        family = _section(_guide(), "## terminal")
        for name, options in surface.items():
            with self.subTest(subcommand=name):
                self.assertIn(f"`{name}`", family)
                body = _section(_guide(), f"### terminal {name}")
                self.assertIn(f"Usage: `castor-cli terminal {name} ", body)
                for option in options.split():
                    # Every option opens a bullet, which starts with the flag and then a value hint.
                    self.assertRegex(body, rf"(?m)^- `{re.escape(option)}[ `]")

    def test_alternatives_are_rendered_as_exclusive_forms(self) -> None:
        for command, usage in (
            ("create", "([--reuse] | [--restart])"),
            ("read", "([--cursor <n>] | [--screen])"),
            ("close", "(--terminal <handle> | --workspace <id|active> --all)"),
        ):
            with self.subTest(subcommand=command):
                self.assertIn(usage, _section(_guide(), f"### terminal {command}"))

    def test_canonical_exit_codes_are_documented(self) -> None:
        section = _section(_guide(), "## Exit Codes")
        for code in (EXIT_OK, EXIT_ERROR, EXIT_INVALID_ARGS, EXIT_TIMEOUT):
            self.assertRegex(section, rf"(?m)^- `{code}`: \S")

    def test_global_flags_and_endpoint_resolution_are_documented(self) -> None:
        section = _section(_guide(), "## Global Flags and Endpoint Resolution")
        for needle in ("--json", "--instance", "--pipe", "--token", "CASTOR_IPC_PIPE", "CASTOR_IPC_TOKEN"):
            self.assertIn(needle, section)

    def test_startup_script_guidance_is_included(self) -> None:
        body = _section(_guide(), "## terminal")
        for needle in ("`.bat`", "`.ps1`", "PowerShell:", "Batch:", "$LASTEXITCODE", "%ERRORLEVEL%", "ConvertFrom-Json"):
            self.assertIn(needle, body)

    def test_stub_defers_to_the_executable(self) -> None:
        stub = (REPO_ROOT / STUB_REL).read_text(encoding="utf-8")
        # The frontmatter is byte-identical, so the generated guide can stand in for the stub.
        self.assertTrue(stub.startswith(_guide().split("\n# Castor Orchestration CLI\n")[0] + "\n"), stub[:400])
        self.assertIn("`castor-cli skill`", stub)
        for duplicated in ("--terminal", "--prompt", "terminal create", "orch.spawn", "## Exit Codes"):
            self.assertNotIn(duplicated, stub)

    def test_generated_guide_and_stub_pass_doc_lint(self) -> None:
        self.assertEqual(_lint_single_doc(_guide().encode("utf-8")), [])
        self.assertEqual(_lint_single_doc((REPO_ROOT / STUB_REL).read_bytes()), [])


class SkillOutputTests(unittest.TestCase):
    """`skill --output`, `--json`, and failure reporting."""

    @classmethod
    def setUpClass(cls) -> None:
        _require_cli()

    def test_output_file_equals_stdout_and_uses_lf(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "nested" / "dirs" / "SKILL.md"
            code, out, err = _run(["skill", "--output", str(target)])
            self.assertEqual((code, out, err), (EXIT_OK, "", ""))
            self.assertEqual(target.read_bytes(), _guide().encode("utf-8"))

    def test_output_json_reports_the_path(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "SKILL.md"
            code, out, err = _run(["skill", "--json", "--output", str(target)])
            self.assertEqual((code, err), (EXIT_OK, ""))
            self.assertEqual(json.loads(out), {"ok": True, "outputPath": str(target)})
            self.assertEqual(target.read_bytes(), _guide().encode("utf-8"))

    def test_json_output_carries_the_markdown(self) -> None:
        code, out, err = _run(["skill", "--json"])
        self.assertEqual((code, err), (EXIT_OK, ""))
        self.assertEqual(json.loads(out), {"ok": True, "markdown": _guide()})

    def test_global_flags_are_accepted_before_the_subcommand(self) -> None:
        code, out, err = _run(["--json", "skill"])
        self.assertEqual((code, err), (EXIT_OK, ""))
        self.assertEqual(json.loads(out)["markdown"], _guide())

    def test_skill_needs_no_runtime(self) -> None:
        code, _, err = _run(["skill"], env=_absent_runtime_env())
        self.assertEqual((code, err), (EXIT_OK, ""))

    def test_unwritable_output_path_fails_with_write_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / "file.txt").write_text("keep", encoding="utf-8")
            # A path below a regular file and an existing directory both refuse to be written.
            for target in (Path(tmp) / "file.txt" / "SKILL.md", Path(tmp)):
                with self.subTest(target=target.name):
                    code, out, err = _run(["skill", "--output", str(target)])
                    self.assertEqual((code, out), (EXIT_ERROR, ""))
                    self.assertIn("ERR_WRITE_FAILED", err)
                    code, out, err = _run(["skill", "--json", "--output", str(target)])
                    self.assertEqual((code, out), (EXIT_ERROR, ""))
                    self.assertEqual(json.loads(err)["errorCode"], "ERR_WRITE_FAILED")
            self.assertEqual((Path(tmp) / "file.txt").read_text(encoding="utf-8"), "keep")

    def test_output_path_outside_the_ascii_range_round_trips(self) -> None:
        # Windows hands the executable arguments in the ANSI code page, so the probe uses characters
        # that page can represent; elsewhere the round trip cannot succeed and the case is skipped.
        if sys.platform != "win32" or not _representable_in_ansi_code_page("终端 目录"):
            self.skipTest(f"the ANSI code page cannot carry the probe path")
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "终端 目录" / "SKILL.md"
            code, out, err = _run(["skill", "--json", "--output", str(target)])
            self.assertEqual((code, err), (EXIT_OK, ""))
            self.assertEqual(json.loads(out)["outputPath"], str(target))
            self.assertEqual(target.read_bytes(), _guide().encode("utf-8"))


class ArgumentRuleTests(unittest.TestCase):
    """Rules the parser enforces before any connection is attempted."""

    invalid_cases = [
        (["terminal", "read", "--screen", "--cursor", "4"], "--cursor excludes --screen"),
        (["terminal", "create", "--reuse", "--restart"], "--reuse excludes --restart"),
        (["terminal", "close", "--terminal", "t", "--all"], "--terminal excludes --all"),
        (["terminal", "close", "--terminal", "t", "--workspace", "ws-1"], "--terminal excludes --workspace"),
        (["terminal", "close"], "At least 1 option"),
        (["terminal", "close", "--workspace", "ws-1"], "--workspace requires --all"),
        (["terminal", "close", "--all"], "--all requires --workspace"),
        (["terminal", "create", "--reuse"], "--reuse requires"),
        (["terminal", "create", "--restart"], "--restart requires"),
        (["terminal", "split", "--terminal", "t"], "--direction"),
        (["terminal", "split", "--terminal", "t", "--direction", "vertical", "--reuse"], "--reuse requires"),
        (["terminal", "split", "--terminal", "t", "--direction", "diagonal"], "diagonal"),
        (["terminal", "send"], "--text"),
        (["terminal", "send", "--text", "ls", "--wait-submit", "abc"], "--wait-submit"),
        (["terminal", "wait", "--for", "exit"], "--timeout-ms"),
        (["terminal", "wait", "--for", "idle", "--timeout-ms", "100"], "idle"),
        (["terminal", "wait", "--for", "exit", "--timeout-ms", "0"], "not in range"),
        (["terminal", "read", "--limit", "0"], "--limit"),
        (["terminal", "read", "--cursor", "-1"], "--cursor"),
        (["terminal"], "subcommand"),
        (["terminal", "pause"], "subcommand"),
        (["terminal", "rename", "--terminal", "t"], "--title"),
        (["terminal", "show", "--title", "x"], "--terminal"),
        (["skill", "--output", ""], "value must not be empty"),
    ]

    @classmethod
    def setUpClass(cls) -> None:
        _require_cli()

    def test_invalid_invocations_exit_two_before_connecting(self) -> None:
        # The pipe does not exist: a connection attempt would exit 1 instead of 2.
        env = _absent_runtime_env()
        for args, message in self.invalid_cases:
            with self.subTest(command=" ".join(args)):
                code, out, err = _run(args, env=env)
                self.assertEqual((code, out), (EXIT_INVALID_ARGS, ""))
                self.assertIn("ERR_INVALID_ARGS", err)
                self.assertIn(message, err)

    def test_valid_forms_pass_argument_parsing(self) -> None:
        env = _absent_runtime_env()
        for args in (
            ["terminal", "create"],
            ["terminal", "create", "--slot", "build", "--reuse"],
            ["terminal", "create", "--title", "build", "--restart"],
            ["terminal", "read", "--screen"],
            ["terminal", "read", "--cursor", "0", "--limit", "1"],
            ["terminal", "close", "--workspace", "active", "--all"],
            ["terminal", "send", "--text", "ls", "--enter"],
            # An empty text with `--enter` is the way to press Enter.
            ["terminal", "send", "--text", "", "--enter"],
            ["terminal", "wait", "--for", "tui-idle", "--timeout-ms", "1"],
        ):
            with self.subTest(command=" ".join(args)):
                code, _, err = _run(args, env=env)
                self.assertEqual(code, EXIT_ERROR, err)
                self.assertIn("ERR_CONNECT_FAILED", err)

    def test_argument_errors_are_json_when_requested(self) -> None:
        for args in (["--json", "terminal", "read", "--screen", "--cursor", "4"],
                     ["terminal", "read", "--screen", "--cursor", "4", "--json"]):
            with self.subTest(command=" ".join(args)):
                code, out, err = _run(args)
                self.assertEqual((code, out), (EXIT_INVALID_ARGS, ""))
                self.assertEqual(
                    json.loads(err),
                    {"ok": False, "errorCode": "ERR_INVALID_ARGS", "message": "--cursor excludes --screen"},
                )


class _RuntimeTests(unittest.TestCase):
    """Base for tests that talk to the stub runtime."""

    runtime: StubRuntime

    @classmethod
    def setUpClass(cls) -> None:
        _require_cli()
        if sys.platform != "win32":
            raise unittest.SkipTest("the wire contract is exercised over Windows named pipes")
        cls.runtime = StubRuntime()
        cls.runtime.start()

    @classmethod
    def tearDownClass(cls) -> None:
        cls.runtime.stop()

    def setUp(self) -> None:
        self.runtime.requests.clear()
        self.runtime.hellos.clear()
        self.runtime.overrides.clear()
        self.runtime.errors.clear()

    def tearDown(self) -> None:
        self.assertEqual(self.runtime.errors, [])


class TerminalRpcTests(_RuntimeTests):
    """Exact JSON-RPC requests, results, exit codes, and renderings of the terminal family."""

    def test_method_and_params_for_every_terminal_command(self) -> None:
        cases = [
            (("terminal", "create"), "terminal.create", {"workspace": "active"}),
            (
                ("terminal", "create", "--workspace", "ws-1", "--title", "build", "--cwd", "C:\\repo",
                 "--command", "npm run build", "--slot", "build", "--reuse", "--detach"),
                "terminal.create",
                {"workspace": "ws-1", "title": "build", "cwd": "C:\\repo", "command": "npm run build",
                 "slot": "build", "reuse": True, "detach": True},
            ),
            (("terminal", "create", "--title", "build", "--restart"), "terminal.create",
             {"workspace": "active", "title": "build", "restart": True}),
            (
                ("terminal", "split", "--terminal", "term-9-1", "--direction", "vertical", "--title", "logs",
                 "--command", "tail -f log", "--slot", "logs", "--restart"),
                "terminal.split",
                {"sessionId": "term-9-1", "direction": "vertical", "title": "logs", "command": "tail -f log",
                 "slot": "logs", "restart": True},
            ),
            (("terminal", "list"), "terminal.list", {}),
            (("terminal", "list", "--workspace", "active", "--include-visual-layouts"), "terminal.list",
             {"workspace": "active", "includeVisualLayouts": True}),
            (("terminal", "show", "--terminal", "term-9-1"), "terminal.show", {"sessionId": "term-9-1"}),
            (("terminal", "read"), "terminal.read", {}),
            (("terminal", "read", "--terminal", "term-9-1", "--cursor", "40", "--limit", "5"), "terminal.read",
             {"sessionId": "term-9-1", "cursor": 40, "limit": 5}),
            (("terminal", "read", "--screen"), "terminal.read", {"screen": True}),
            (("terminal", "send", "--text", "ls", "--enter", "--wait-submit", "2"), "terminal.send",
             {"text": "ls", "enter": True, "waitSubmitMs": 2000}),
            (("terminal", "send", "--terminal", "term-9-1", "--text", "x"), "terminal.send",
             {"text": "x", "sessionId": "term-9-1"}),
            (("terminal", "send", "--text", "", "--enter"), "terminal.send", {"text": "", "enter": True}),
            (("terminal", "wait", "--terminal", "term-9-1", "--for", "exit", "--timeout-ms", "1500"), "terminal.wait",
             {"for": "exit", "timeoutMs": 1500, "sessionId": "term-9-1"}),
            (("terminal", "wait", "--for", "tui-idle", "--timeout-ms", "1500"), "terminal.wait",
             {"for": "tui-idle", "timeoutMs": 1500}),
            (("terminal", "rename", "--terminal", "term-9-1", "--title", "new name"), "terminal.rename",
             {"sessionId": "term-9-1", "title": "new name"}),
            (("terminal", "switch", "--terminal", "term-9-1"), "terminal.switch", {"sessionId": "term-9-1"}),
            (("terminal", "close", "--terminal", "term-9-1"), "terminal.close", {"sessionId": "term-9-1"}),
            (("terminal", "close", "--workspace", "ws-1", "--all"), "terminal.close", {"workspace": "ws-1", "all": True}),
        ]
        for args, method, params in cases:
            with self.subTest(command=" ".join(args)):
                self.runtime.requests.clear()
                code, out, err = _run([*args, "--json"], env=self.runtime.env)
                self.assertEqual((code, err), (EXIT_OK, ""))
                self.assertEqual(self.runtime.requests, [{"jsonrpc": "2.0", "id": 1, "method": method, "params": params}])

    def test_json_output_is_the_runtime_result_verbatim(self) -> None:
        code, out, err = _run(["terminal", "show", "--terminal", "term-9-2", "--json"], env=self.runtime.env)
        self.assertEqual((code, err), (EXIT_OK, ""))
        self.assertEqual(_result_json(out), {**_record("term-9-2"), "tail": ["line one", "line two"]})

    def test_text_output_puts_the_handle_first(self) -> None:
        cases = [
            (("terminal", "create"), "term-9-1  outcome=reused" + _RECORD_FIELDS),
            (("terminal", "split", "--terminal", "term-9-1", "--direction", "horizontal"),
             "term-9-2  outcome=created" + _RECORD_FIELDS),
            (("terminal", "list"), "term-9-1" + _RECORD_FIELDS + "\nterm-9-2" + _RECORD_FIELDS),
            (("terminal", "show", "--terminal", "term-9-2"), "term-9-2" + _RECORD_FIELDS + "\nline one\nline two"),
            (("terminal", "read", "--terminal", "term-9-2"), "line one\nline two"),
            (("terminal", "send", "--terminal", "term-9-2", "--text", "ls", "--enter"),
             "term-9-2  accepted=true  submitObserved=false"),
            (("terminal", "wait", "--terminal", "term-9-2", "--for", "exit", "--timeout-ms", "1000"),
             "term-9-2  wakeReason=exit  timedOut=false  status=exited  exitCode=0"),
            (("terminal", "rename", "--terminal", "term-9-2", "--title", "renamed"),
             "term-9-2  status=running  workspace=ws-1  slot=build  title=renamed  cwd=C:\\repo"),
            (("terminal", "switch", "--terminal", "term-9-2"), "term-9-2  navigated=true"),
            (("terminal", "close", "--workspace", "ws-1", "--all"), "closedCount=2  closed=term-9-1,term-9-2"),
        ]
        for args, expected in cases:
            with self.subTest(command=" ".join(args)):
                code, out, err = _run(args, env=self.runtime.env)
                self.assertEqual((code, err), (EXIT_OK, ""))
                self.assertEqual(out, expected + "\n")

    def test_list_accepts_a_session_record_array_and_reports_empty_sets(self) -> None:
        for result, expected in (
            ({"terminals": [_record("term-9-3")]}, "term-9-3" + _RECORD_FIELDS + "\n"),
            ({"sessions": [_record("term-9-3")]}, "term-9-3" + _RECORD_FIELDS + "\n"),
            ({"terminals": [], "workspaces": []}, "No terminals found.\n"),
            ({"sessions": []}, "No terminals found.\n"),
            ({}, "No terminals found.\n"),
        ):
            with self.subTest(result=result):
                self.runtime.overrides["terminal.list"] = lambda p, value=result: value
                code, out, _ = _run(["terminal", "list"], env=self.runtime.env)
                self.assertEqual((code, out), (EXIT_OK, expected))

    def test_handshake_and_token_are_sent_as_documented(self) -> None:
        _run(["terminal", "list"], env=self.runtime.env)
        _run(["terminal", "list", "--token", "explicit-token"], env=self.runtime.env)
        # Each endpoint flag reaches its own field and is used verbatim, before or after the subcommand.
        env = {k: v for k, v in os.environ.items() if k not in ("CASTOR_IPC_PIPE", "CASTOR_IPC_TOKEN", "CASTOR_INSTANCE")}
        _run(["terminal", "list", "--pipe", self.runtime.pipe_path, "--token", "flag-token"], env=env)
        _run(["--pipe", self.runtime.pipe_path, "--token", "flag-token", "terminal", "list"], env=env)
        self.assertEqual(
            self.runtime.hellos,
            [
                {"version": 2, "token": token, "client": "castor-cli"}
                for token in (TOKEN, "explicit-token", "flag-token", "flag-token")
            ],
        )

    def test_runtime_error_keeps_its_code_and_exits_one(self) -> None:
        def refuse(params: dict[str, Any]) -> dict[str, Any]:
            raise RpcRefusal("ERR_NOT_FOUND", "Terminal not found")

        self.runtime.overrides["terminal.show"] = refuse
        code, out, err = _run(["terminal", "show", "--terminal", "gone"], env=self.runtime.env)
        self.assertEqual((code, out), (EXIT_ERROR, ""))
        self.assertIn("error [ERR_NOT_FOUND]: Terminal not found", err)
        code, out, err = _run(["terminal", "show", "--terminal", "gone", "--json"], env=self.runtime.env)
        self.assertEqual((code, out), (EXIT_ERROR, ""))
        self.assertEqual(json.loads(err), {"ok": False, "errorCode": "ERR_NOT_FOUND", "message": "Terminal not found"})

    def test_timeout_reported_by_the_runtime_exits_124(self) -> None:
        self.runtime.overrides["terminal.wait"] = lambda p: {
            "sessionId": "term-9-2", "status": "running", "timedOut": True, "wakeReason": "timeout",
        }
        self.runtime.overrides["orch.wait"] = lambda p: {"timedOut": True, "wakeReason": "timeout", "tasks": []}
        args = ["terminal", "wait", "--terminal", "term-9-2", "--for", "tui-idle", "--timeout-ms", "300"]
        code, out, err = _run([*args, "--json"], env=self.runtime.env)
        self.assertEqual((code, err), (EXIT_TIMEOUT, ""))
        self.assertEqual(_result_json(out), {
            "sessionId": "term-9-2", "status": "running", "timedOut": True, "wakeReason": "timeout",
        })
        code, out, _ = _run(args, env=self.runtime.env)
        self.assertEqual(code, EXIT_TIMEOUT)
        self.assertEqual(out, "term-9-2  wakeReason=timeout  timedOut=true  status=running\n")
        code, out, _ = _run(["wait", "task-1", "--timeout", "1", "--json"], env=self.runtime.env)
        self.assertEqual(code, EXIT_TIMEOUT)
        self.assertEqual(_result_json(out), {"timedOut": True, "wakeReason": "timeout", "tasks": []})
        code, out, _ = _run(["wait", "task-1", "--timeout", "1"], env=self.runtime.env)
        self.assertEqual((code, out), (EXIT_TIMEOUT, "wakeReason=timeout timedOut=true\n"))

    def test_handshake_rejection_exits_one_with_the_runtime_message(self) -> None:
        rejecting = StubRuntime(reject_hello="authentication failed")
        rejecting.start()
        try:
            code, out, err = _run(["terminal", "list"], env=rejecting.env)
            self.assertEqual((code, out), (EXIT_ERROR, ""))
            self.assertIn("ERR_HANDSHAKE_FAILED", err)
            self.assertIn("authentication failed", err)
        finally:
            rejecting.stop()
            self.assertEqual(rejecting.errors, [])

    def test_missing_pipe_exits_one(self) -> None:
        code, out, err = _run(["terminal", "list"], env=_absent_runtime_env())
        self.assertEqual((code, out), (EXIT_ERROR, ""))
        self.assertIn("ERR_CONNECT_FAILED", err)

    def test_deadline_without_a_runtime_answer_exits_124(self) -> None:
        # The CLI grants the runtime a fixed margin past the requested deadline before giving up, so
        # the invocations run at once and the case costs one such margin.
        self.runtime.overrides["terminal.wait"] = lambda p: None
        self.runtime.overrides["orch.wait"] = lambda p: None
        terminal_timeout = {"sessionId": "term-9-2", "timedOut": True, "wakeReason": "timeout"}
        task_timeout = {"tasks": [], "timedOut": True, "wakeReason": "timeout"}
        # (arguments, expected stdout as JSON or text, expected stderr)
        cases = [
            (["terminal", "wait", "--terminal", "term-9-2", "--for", "exit", "--timeout-ms", "200", "--json"],
             terminal_timeout, ""),
            (["terminal", "wait", "--terminal", "term-9-2", "--for", "exit", "--timeout-ms", "200"], "", "wait timed out\n"),
            (["wait", "task-1", "--timeout", "1", "--json"], task_timeout, ""),
            (["wait", "task-1", "--timeout", "1"], "", "wait timed out\n"),
        ]
        started = time.monotonic()
        processes = [
            subprocess.Popen([str(CLI_BIN), *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=self.runtime.env)
            for args, _out, _err in cases
        ]
        for process, (args, out, err) in zip(processes, cases):
            with self.subTest(command=" ".join(args)):
                stdout, stderr = process.communicate(timeout=30)
                self.assertEqual(process.returncode, EXIT_TIMEOUT)
                self.assertEqual(_text(stderr), err)
                if isinstance(out, dict):
                    self.assertEqual(_result_json(_text(stdout)), out)
                else:
                    self.assertEqual(_text(stdout), out)
        self.assertLess(time.monotonic() - started, 20)

    @unittest.expectedFailure
    def test_text_outside_the_ascii_range_is_utf8_on_the_wire(self) -> None:
        # Windows hands the executable arguments in the ANSI code page, so non-ASCII text reaches the
        # runtime as bytes that are not UTF-8. The case pins that limitation; once the executable
        # receives UTF-8 arguments, replace the decorator with the plain assertion below.
        if _ansi_code_page() == "cp65001":
            self.skipTest("the process already runs under a UTF-8 code page")
        _run(["terminal", "send", "--terminal", "term-9-1", "--text", "终端", "--json"], env=self.runtime.env)
        decoded = json.loads(self.runtime.raw_payloads[-1].decode("utf-8"))
        self.assertEqual(decoded["params"]["text"], "终端")


class StartupScriptTests(_RuntimeTests):
    """The documented batch and PowerShell patterns, run as real scripts."""

    @property
    def script_env(self) -> dict[str, str]:
        # Both hosts resolve `castor-cli` through PATH, exactly as the documented snippets spell it.
        return {**self.runtime.env, "PATH": f"{CLI_BIN.parent}{os.pathsep}{os.environ.get('PATH', '')}"}

    EXPECTED_LINES = (
        "HANDLE=term-9-1\n"
        "term-9-1  wakeReason=exit  timedOut=false  status=exited  exitCode=0\n"
        "WAIT_EXIT=0\n"
        "INVALID_EXIT=2\n"
    )

    def test_batch_script_captures_handles_and_exit_codes(self) -> None:
        comspec = os.environ.get("ComSpec") or shutil.which("cmd.exe")
        if not comspec:
            self.skipTest("cmd.exe is not available")
        script = (
            "@echo off\r\n"
            "for /f \"tokens=1\" %%H in ('castor-cli terminal create --slot build --reuse --command \"npm run build\"') do set \"HANDLE=%%H\"\r\n"
            "echo HANDLE=%HANDLE%\r\n"
            "castor-cli terminal wait --terminal %HANDLE% --for exit --timeout-ms 1000\r\n"
            "echo WAIT_EXIT=%ERRORLEVEL%\r\n"
            "castor-cli terminal close\r\n"
            "echo INVALID_EXIT=%ERRORLEVEL%\r\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "startup.bat"
            path.write_bytes(script.encode("utf-8"))
            proc = subprocess.run([comspec, "/d", "/c", "call", str(path)], capture_output=True, env=self.script_env, timeout=60)
        self.assertEqual(_text(proc.stdout), self.EXPECTED_LINES)
        self.assertIn("ERR_INVALID_ARGS", _text(proc.stderr))
        self.assertEqual([request["method"] for request in self.runtime.requests], ["terminal.create", "terminal.wait"])
        self.assertEqual(
            self.runtime.requests[0]["params"],
            {"workspace": "active", "command": "npm run build", "slot": "build", "reuse": True},
        )

    def test_powershell_script_captures_handles_and_exit_codes(self) -> None:
        powershell = shutil.which("powershell.exe") or shutil.which("powershell")
        if not powershell:
            self.skipTest("Windows PowerShell is not available")
        script = (
            "$handle = \"$(castor-cli terminal create --slot build --reuse --command 'npm run build')\".Split()[0]\n"
            "Write-Output \"HANDLE=$handle\"\n"
            "& castor-cli terminal wait --terminal $handle --for exit --timeout-ms 1000\n"
            "Write-Output \"WAIT_EXIT=$LASTEXITCODE\"\n"
            "& castor-cli terminal close\n"
            "Write-Output \"INVALID_EXIT=$LASTEXITCODE\"\n"
        )
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "startup.ps1"
            path.write_text(script, encoding="utf-8")
            proc = subprocess.run(
                [powershell, "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", str(path)],
                capture_output=True, env=self.script_env, timeout=60,
            )
        self.assertEqual(_text(proc.stdout), self.EXPECTED_LINES)
        self.assertIn("ERR_INVALID_ARGS", _text(proc.stderr))
        self.assertEqual([request["method"] for request in self.runtime.requests], ["terminal.create", "terminal.wait"])


if __name__ == "__main__":
    unittest.main()
