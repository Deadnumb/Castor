#!/usr/bin/env python3
"""Schema integrity and payload contract tests for Castor's schema/ directory.

Validates all persisted JSON and JSON-RPC schemas with `jsonschema.Draft202012Validator`.
"""

from __future__ import annotations

import json
import unittest
from datetime import datetime
from pathlib import Path
from typing import Any

try:
    import jsonschema  # type: ignore[import-not-found]
except ImportError as exc:
    raise ImportError(
        "jsonschema is required to run Castor schema tests; install it with `pip install jsonschema`"
    ) from exc

REPO_ROOT = Path(__file__).resolve().parent.parent
SCHEMA_DIR = REPO_ROOT / "schema"

EXPECTED_SCHEMAS = (
    "workspace-layout.schema.json",
    "projects.schema.json",
    "session-event.schema.json",
    "terminal-prefs.schema.json",
    "markdown-style.schema.json",
    "runtime-rpc.schema.json",
    "orchestration-rpc.schema.json",
)


def _is_valid_rfc3339_datetime(value: str) -> bool:
    if "T" not in value and "t" not in value:
        return False
    try:
        dt = datetime.fromisoformat(value)
    except ValueError:
        return False
    return dt.tzinfo is not None


def load_schema(filename: str) -> dict[str, Any]:
    path = SCHEMA_DIR / filename
    return json.loads(path.read_text(encoding="utf-8"))


class TestCastorSchemas(unittest.TestCase):
    @staticmethod
    def _make_validator(schema: dict[str, Any]) -> Any:
        checker = jsonschema.FormatChecker()
        checker.checks("date-time", ValueError)(
            lambda val: isinstance(val, str) and _is_valid_rfc3339_datetime(val)
        )
        return jsonschema.Draft202012Validator(schema, format_checker=checker)

    def assertValid(self, schema: dict[str, Any], payload: Any) -> None:
        validator = self._make_validator(schema)
        errors = [e.message for e in validator.iter_errors(payload)]
        self.assertEqual(errors, [], f"Expected valid payload, got errors: {errors}")

    def assertInvalid(self, schema: dict[str, Any], payload: Any) -> None:
        validator = self._make_validator(schema)
        errors = list(validator.iter_errors(payload))
        self.assertTrue(len(errors) > 0, f"Expected payload to fail validation: {payload!r}")

    def test_all_schemas_are_well_formed_draft_2020_12(self) -> None:
        actual = sorted(p.name for p in SCHEMA_DIR.glob("*.schema.json"))
        self.assertEqual(actual, sorted(EXPECTED_SCHEMAS))

        for name in EXPECTED_SCHEMAS:
            schema = load_schema(name)
            self.assertEqual(schema.get("$schema"), "https://json-schema.org/draft/2020-12/schema", name)
            self.assertTrue(str(schema.get("$id", "")).startswith("https://castor.dev/schema/"), name)
            self.assertTrue(bool(schema.get("title")), name)
            self.assertTrue(bool(schema.get("description")), name)
            jsonschema.Draft202012Validator.check_schema(schema)

    def test_workspace_layout_v2_valid_payloads(self) -> None:
        schema = load_schema("workspace-layout.schema.json")

        # Empty single-group layout matching WorkspaceLayoutStore::initEmptyLayout()
        empty_layout = {
            "version": 2,
            "skin": "dark",
            "uiScale": 1.0,
            "sidebarCollapsed": False,
            "rightSidebarOpen": False,
            "worktreesEnabled": False,
            "activeGroupId": "grp-1",
            "nextId": 20,
            "rootNode": {
                "type": "group",
                "id": "grp-1",
                "tabIds": [],
                "activeTabId": "",
            },
            "allTabs": [],
        }
        self.assertValid(schema, empty_layout)

        # Nested recursive split layout matching WorkspaceLayoutStore::saveNow()
        nested_layout = {
            "version": 2,
            "skin": "pure",
            "uiScale": 1.15,
            "sidebarCollapsed": True,
            "rightSidebarOpen": True,
            "worktreesEnabled": True,
            "activeGroupId": "grp-24",
            "nextId": 26,
            "rootNode": {
                "type": "split",
                "id": "spl-25",
                "orientation": "horizontal",
                "ratio": 0.55,
                "first": {
                    "type": "group",
                    "id": "grp-1",
                    "tabIds": ["tab_chat_21", "tab_file_22"],
                    "activeTabId": "tab_chat_21",
                },
                "second": {
                    "type": "split",
                    "id": "spl-23",
                    "orientation": "vertical",
                    "ratio": 0.5,
                    "first": {
                        "type": "group",
                        "id": "grp-24",
                        "tabIds": ["term_23"],
                        "activeTabId": "term_23",
                    },
                    "second": {
                        "type": "group",
                        "id": "grp-26",
                        "tabIds": ["tab_markdown_26"],
                        "activeTabId": "tab_markdown_26",
                    },
                },
            },
            "allTabs": [
                {
                    "id": "tab_chat_21",
                    "kind": "chat",
                    "title": "Refactor runtime",
                    "icon": "messageSquare",
                    "filePath": "",
                    "sessionId": "sess_a1b2c3d4e5",
                    "projectPath": "/workspace/castor",
                },
                {
                    "id": "tab_file_22",
                    "kind": "file",
                    "title": "workspace_layout.cpp",
                    "icon": "code",
                    "filePath": "/workspace/castor/src/core/workspace_layout.cpp",
                    "sessionId": "",
                    "projectPath": "/workspace/castor",
                },
                {
                    "id": "term_23",
                    "kind": "terminal",
                    "title": "pwsh 7",
                    "icon": "terminal",
                    "filePath": "",
                    "sessionId": "",
                    "projectPath": "/workspace/castor",
                },
                {
                    "id": "tab_markdown_26",
                    "kind": "markdown",
                    "title": "README.md",
                    "icon": "doc",
                    "filePath": "/workspace/castor/README.md",
                    "sessionId": "",
                    "projectPath": "/workspace/castor",
                },
            ],
        }
        self.assertValid(schema, nested_layout)

        # Optional terminalTheme property validates for both supported values
        self.assertValid(schema, dict(empty_layout, skin="light", rightSidebarOpen=True, terminalTheme="dark"))
        self.assertValid(schema, dict(nested_layout, terminalTheme="follow"))

        # Optional uiFont property validates for both system default ("") and named font families
        self.assertValid(schema, dict(empty_layout, uiFont=""))
        self.assertValid(schema, dict(nested_layout, uiFont="Segoe UI"))

        # Optional persisted sidebar widths validate within bounds
        self.assertValid(schema, dict(empty_layout, sidebarWidth=252, rightSidebarWidth=272))
        self.assertValid(schema, dict(nested_layout, sidebarWidth=190, rightSidebarWidth=480))

        # Optional per-category zoom scales validate for full, partial, and boundary values
        self.assertValid(
            schema,
            dict(
                empty_layout,
                categoryScales={
                    "terminal": 1.2,
                    "chat": 0.75,
                    "markdown": 2.0,
                    "code": 1.0,
                    "sidebar": 0.9,
                },
            ),
        )
        self.assertValid(schema, dict(nested_layout, categoryScales={"code": 1.35}))
        self.assertValid(schema, dict(empty_layout, categoryScales={}))

        # Multi-workspace isolated layouts with zoomedGroupId and preview tab flag
        multi_ws_layout = dict(
            empty_layout,
            activeWorkspaceId="ws-proj_1-main",
            zoomedGroupId="grp-1",
            layoutsByWorkspace={
                "ws-proj_1-main": {
                    "activeGroupId": "grp-1",
                    "zoomedGroupId": "grp-1",
                    "rootNode": {"type": "group", "id": "grp-1", "tabIds": ["tab_file_1"], "activeTabId": "tab_file_1"},
                    "allTabs": [
                        {
                            "id": "tab_file_1",
                            "kind": "file",
                            "title": "main.cpp",
                            "icon": "code",
                            "filePath": "/workspace/castor/src/app/main.cpp",
                            "sessionId": "",
                            "projectPath": "/workspace/castor",
                            "isPreview": True,
                        }
                    ],
                },
                "ws-proj_1-feat": {
                    "activeGroupId": "grp-2",
                    "rootNode": {"type": "group", "id": "grp-2", "tabIds": [], "activeTabId": ""},
                    "allTabs": [],
                },
            },
        )
        self.assertValid(schema, multi_ws_layout)

    def test_workspace_layout_rejects_v1_and_invalid_payloads(self) -> None:
        schema = load_schema("workspace-layout.schema.json")

        # Schema v1 shape must fail validation against v2
        stale_v1 = {
            "version": 1,
            "skin": "dark",
            "sidebarCollapsed": False,
            "worktreesEnabled": False,
            "activeTabId": "tab-1",
            "tabs": [
                {
                    "id": "tab-1",
                    "title": "Main",
                    "root": {"type": "pane", "id": "p1", "kind": "chat"},
                }
            ],
        }
        self.assertInvalid(schema, stale_v1)

        # Out-of-range uiScale
        bad_scale = {
            "version": 2,
            "skin": "dark",
            "uiScale": 3.0,
            "sidebarCollapsed": False,
            "rightSidebarOpen": False,
            "worktreesEnabled": False,
            "activeGroupId": "grp-1",
            "rootNode": {"type": "group", "id": "grp-1", "tabIds": [], "activeTabId": ""},
            "allTabs": [],
        }
        self.assertInvalid(schema, bad_scale)

        # Out-of-range split ratio
        bad_ratio = {
            "version": 2,
            "skin": "light",
            "uiScale": 1.0,
            "sidebarCollapsed": False,
            "rightSidebarOpen": False,
            "worktreesEnabled": False,
            "activeGroupId": "grp-1",
            "rootNode": {
                "type": "split",
                "id": "spl-1",
                "orientation": "horizontal",
                "ratio": 0.95,
                "first": {"type": "group", "id": "grp-1", "tabIds": [], "activeTabId": ""},
                "second": {"type": "group", "id": "grp-2", "tabIds": [], "activeTabId": ""},
            },
            "allTabs": [],
        }
        self.assertInvalid(schema, bad_ratio)

        # Unknown skin
        bad_skin = dict(bad_scale, uiScale=1.0, skin="neon")
        self.assertInvalid(schema, bad_skin)

        # Unknown terminalTheme
        bad_term_theme = dict(bad_scale, uiScale=1.0, terminalTheme="light")
        self.assertInvalid(schema, bad_term_theme)

        # Non-string uiFont values must fail validation
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, uiFont=123))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, uiFont=None))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, uiFont=["Segoe UI"]))

        # Out-of-range or non-integer sidebar widths must fail validation
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, sidebarWidth=100))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, sidebarWidth=900))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, rightSidebarWidth=120))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, rightSidebarWidth="272"))

        # Invalid categoryScales bounds, unknown keys, and wrong types must fail validation
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, categoryScales={"terminal": 0.5}))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, categoryScales={"code": 2.5}))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, categoryScales={"browser": 1.0}))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, categoryScales={"chat": "large"}))

        # Invalid multi-workspace layout fields must fail validation
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, activeWorkspaceId=""))
        self.assertInvalid(schema, dict(bad_scale, uiScale=1.0, layoutsByWorkspace={"ws-1": {"activeGroupId": "grp-1"}}))
        self.assertInvalid(
            schema,
            dict(
                bad_scale,
                uiScale=1.0,
                allTabs=[{"id": "t1", "kind": "file", "title": "a.cpp", "isPreview": "yes"}],
            ),
        )

    def test_projects_schema_valid_and_invalid_payloads(self) -> None:
        schema = load_schema("projects.schema.json")

        # Matches ProjectStore::save() serialization
        persisted_projects = {
            "version": 1,
            "activeProjectId": "proj_12ab34cd",
            "activeSessionId": "sess_9988776655",
            "nextSessionNum": 4,
            "projects": [
                {
                    "id": "proj_12ab34cd",
                    "name": "Castor",
                    "path": "/workspace/castor",
                    "badgeLetter": "C",
                    "iconName": "terminal",
                    "colorIndex": 2,
                    "branch": "main",
                    "worktrees": ["main", "feat/runtime-rpc"],
                    "sessions": [
                        {
                            "id": "sess_9988776655",
                            "title": "Implement JSON-RPC schema",
                            "worktree": "main",
                            "live": False,
                            "updatedAt": "14:32",
                            "provider": "codex",
                            "threadId": "thr_abc123",
                        },
                        {
                            "id": "sess_antigravity_01",
                            "title": "Review visual layout",
                            "worktree": "main",
                            "provider": "antigravity",
                        },
                    ],
                },
                {
                    "id": "proj_55667788",
                    "name": "Companion",
                    "path": "/workspace/companion",
                    "icon": "code",
                    "colorIndex": 0,
                    "sessions": [],
                },
            ],
        }
        self.assertValid(schema, persisted_projects)

        # Empty workspace registry (legacy v1 still valid for migration)
        empty_projects = {
            "version": 1,
            "activeProjectId": "",
            "activeSessionId": "",
            "projects": [],
        }
        self.assertValid(schema, empty_projects)

        # Schema v2 registry with activeWorkspaceId and per-project workspaces
        v2_projects = {
            "version": 2,
            "activeProjectId": "proj_1",
            "activeWorkspaceId": "ws-proj_1-main",
            "activeSessionId": "",
            "nextSessionNum": 2,
            "projects": [
                {
                    "id": "proj_1",
                    "name": "Castor",
                    "path": "/workspace/castor",
                    "colorIndex": 1,
                    "workspaces": [
                        {
                            "id": "ws-proj_1-main",
                            "name": "Main",
                            "path": "/workspace/castor",
                            "worktree": "",
                            "branch": "main",
                            "isDefault": True,
                        },
                        {
                            "id": "ws-proj_1-wt1",
                            "name": "feat/ws",
                            "path": "/workspace/castor-wt1",
                            "worktree": "feat/ws",
                            "branch": "feat/ws",
                            "isDefault": False,
                        },
                    ],
                    "sessions": [],
                }
            ],
        }
        self.assertValid(schema, v2_projects)

        # Unsupported version
        self.assertInvalid(schema, dict(empty_projects, version=3))
        self.assertInvalid(schema, dict(v2_projects, projects=[dict(v2_projects["projects"][0], workspaces=[{"id": "w1"}])]))

        # colorIndex outside 0..7 palette bounds
        bad_color = {
            "version": 1,
            "activeProjectId": "proj_1",
            "activeSessionId": "",
            "projects": [
                {
                    "id": "proj_1",
                    "name": "Castor",
                    "path": "/workspace/castor",
                    "colorIndex": 8,
                    "sessions": [],
                }
            ],
        }
        self.assertInvalid(schema, bad_color)

        # Unknown extra property on project entry
        extra_field = {
            "version": 1,
            "activeProjectId": "proj_1",
            "activeSessionId": "",
            "projects": [
                {
                    "id": "proj_1",
                    "name": "Castor",
                    "path": "/workspace/castor",
                    "colorIndex": 1,
                    "sessions": [],
                    "unexpected": True,
                }
            ],
        }
        self.assertInvalid(schema, extra_field)

    def test_session_event_schema_valid_and_invalid_payloads(self) -> None:
        schema = load_schema("session-event.schema.json")

        valid_events = [
            {
                "version": 1,
                "sessionId": "sess_01",
                "seq": 1,
                "ts": "2026-04-12T10:00:00Z",
                "kind": "session.created",
                "projectPath": "/workspace/castor",
                "provider": "codex",
                "threadId": "thr_01",
            },
            {
                "version": 1,
                "sessionId": "sess_01",
                "seq": 2,
                "ts": "2026-04-12T10:00:02Z",
                "kind": "turn.user",
                "role": "user",
                "text": "Audit schema validation.",
            },
            {
                "version": 1,
                "sessionId": "sess_01",
                "seq": 3,
                "ts": "2026-04-12T10:00:03Z",
                "kind": "tool.completed",
                "role": "tool",
                "toolName": "read_file",
                "durationMs": 14,
                "codeTitle": "schema/projects.schema.json",
                "codeBody": "{ \"version\": 1 }",
            },
            {
                "version": 1,
                "sessionId": "sess_01",
                "seq": 4,
                "ts": "2026-04-12T10:00:05.123Z",
                "kind": "turn.assistant.completed",
                "role": "assistant",
                "text": "All 5 schemas validated.",
                "projectPath": "/workspace/castor",
                "provider": "codex",
                "threadId": "thr_01",
                "durationMs": 3120,
                "traceIcon": "zap",
                "traceText": "codex · turn completed",
                "traceMs": "3120 ms",
            },
        ]
        for ev in valid_events:
            self.assertValid(schema, ev)

        # seq must be >= 1
        self.assertInvalid(schema, dict(valid_events[1], seq=0))
        # Unknown event kind
        self.assertInvalid(schema, dict(valid_events[1], kind="turn.unknown"))
        # Negative durationMs
        self.assertInvalid(schema, dict(valid_events[2], durationMs=-5))
        # Malformed timestamp
        self.assertInvalid(schema, dict(valid_events[0], ts="not-a-timestamp"))
        # Unexpected extra key
        self.assertInvalid(schema, dict(valid_events[0], extra="nope"))

    def test_terminal_prefs_schema_valid_and_invalid_payloads(self) -> None:
        schema = load_schema("terminal-prefs.schema.json")

        # Exact TerminalProfile::saveOverrides() output
        saved_override = {
            "version": 1,
            "source": "user-override",
            "shellCommand": '"pwsh.exe" -NoLogo',
            "fontFamily": "Cascadia Mono",
            "fontSizePx": 14,
            "fontWeight": "normal",
            "cursorShape": "block",
        }
        self.assertValid(schema, saved_override)

        # Minimal valid defaults
        minimal = {
            "version": 1,
            "source": "windows-terminal",
            "fontFamily": "Consolas",
            "fontSizePx": 12,
            "fontWeight": "medium",
            "cursorShape": "bar",
        }
        self.assertValid(schema, minimal)

        # Forbidden visual conflict properties (colorScheme / opacity) must fail
        self.assertInvalid(schema, dict(saved_override, colorScheme="One Half Dark"))
        self.assertInvalid(schema, dict(saved_override, opacity=0.5))
        # Out-of-range fontSizePx
        self.assertInvalid(schema, dict(saved_override, fontSizePx=6))
        self.assertInvalid(schema, dict(saved_override, fontSizePx=42))
        # Invalid fontWeight
        self.assertInvalid(schema, dict(saved_override, fontWeight="heavy"))

    def test_markdown_style_schema_validates_bundled_config_and_rejects_bad_payloads(self) -> None:
        schema = load_schema("markdown-style.schema.json")
        bundled = json.loads((REPO_ROOT / "resources" / "themes" / "markdown-style.json").read_text(encoding="utf-8"))
        self.assertValid(schema, bundled)

        # Reject unknown preset name
        self.assertInvalid(schema, dict(bundled, preset="gigantic"))
        # Reject out-of-range lineHeightPercent
        bad_typo = dict(bundled["typography"], lineHeightPercent=80)
        self.assertInvalid(schema, dict(bundled, typography=bad_typo))
        # Reject malformed hex color
        bad_dark = dict(bundled["palettes"]["dark"], heading="white")
        self.assertInvalid(schema, dict(bundled, palettes={"dark": bad_dark, "light": bundled["palettes"]["light"]}))
        # Reject unknown top-level key
        self.assertInvalid(schema, dict(bundled, mysteryFlag=True))

    def test_runtime_rpc_schema_valid_frames(self) -> None:
        schema = load_schema("runtime-rpc.schema.json")

        valid_frames = [
            {"jsonrpc": "2.0", "id": 1, "method": "projects.list"},
            {"jsonrpc": "2.0", "id": "req-2", "method": "projects.list", "params": {}},
            {
                "jsonrpc": "2.0",
                "id": 3,
                "method": "projects.open",
                "params": {"path": "/workspace/castor"},
            },
            {
                "jsonrpc": "2.0",
                "id": 4,
                "method": "projects.files",
                "params": {"projectId": "proj_12ab34cd", "relPath": "src/core"},
            },
            {
                "jsonrpc": "2.0",
                "id": 5,
                "method": "sessions.list",
                "params": {"projectId": "proj_12ab34cd"},
            },
            {
                "jsonrpc": "2.0",
                "id": 6,
                "method": "sessions.read",
                "params": {"sessionId": "sess_01", "afterSeq": 0},
            },
            {
                "jsonrpc": "2.0",
                "id": 7,
                "method": "agent.send",
                "params": {
                    "sessionId": "sess_01",
                    "prompt": "Explain the split tree invariant.",
                    "projectPath": "/workspace/castor",
                    "provider": "codex",
                    "threadId": "thr_01",
                },
            },
            {
                "jsonrpc": "2.0",
                "id": 8,
                "method": "agent.stop",
                "params": {"sessionId": "sess_01"},
            },
            {
                "jsonrpc": "2.0",
                "method": "agent.delta",
                "params": {"sessionId": "sess_01", "delta": "Hello ", "seq": 3, "turnId": "t1"},
            },
            {
                "jsonrpc": "2.0",
                "method": "agent.completed",
                "params": {
                    "sessionId": "sess_01",
                    "status": "completed",
                    "seq": 4,
                    "durationMs": 820,
                },
            },
            {
                "jsonrpc": "2.0",
                "method": "agent.error",
                "params": {
                    "sessionId": "sess_01",
                    "message": "provider process exited",
                    "code": -32001,
                    "retryable": False,
                },
            },
            {
                "jsonrpc": "2.0",
                "id": 1,
                "result": {"projects": []},
            },
            {
                "jsonrpc": "2.0",
                "id": None,
                "error": {"code": -32700, "message": "Parse error"},
            },
        ]
        for frame in valid_frames:
            self.assertValid(schema, frame)

    def test_runtime_rpc_schema_rejects_invalid_frames(self) -> None:
        schema = load_schema("runtime-rpc.schema.json")

        invalid_frames = [
            # Wrong JSON-RPC version
            {"jsonrpc": "1.0", "id": 1, "method": "projects.list"},
            # Unknown RPC method
            {"jsonrpc": "2.0", "id": 1, "method": "projects.deleteAll"},
            # Client request missing id
            {"jsonrpc": "2.0", "method": "projects.open", "params": {"path": "/repo"}},
            # Server notification carrying an id
            {
                "jsonrpc": "2.0",
                "id": 99,
                "method": "agent.delta",
                "params": {"sessionId": "sess_01", "delta": "hi"},
            },
            # Missing required prompt on agent.send
            {"jsonrpc": "2.0", "id": 7, "method": "agent.send", "params": {"sessionId": "sess_01"}},
            # Response containing both result and error
            {
                "jsonrpc": "2.0",
                "id": 1,
                "result": {},
                "error": {"code": -32603, "message": "conflict"},
            },
            # Unknown parameter on agent.stop
            {
                "jsonrpc": "2.0",
                "id": 8,
                "method": "agent.stop",
                "params": {"sessionId": "sess_01", "force": True},
            },
            # Boolean id must not pass as integer
            {"jsonrpc": "2.0", "id": True, "method": "projects.list"},
        ]
        for frame in invalid_frames:
            self.assertInvalid(schema, frame)

    def test_orchestration_rpc_schema_valid_and_invalid_frames(self) -> None:
        schema = load_schema("orchestration-rpc.schema.json")
        sample_task = {
            "taskId": "task-abcdef123456",
            "sessionId": "sess-abcdef123456",
            "parentTaskId": "root",
            "depth": 1,
            "mode": "attached",
            "agentType": "codex",
            "cwd": ".",
            "prompt": "Audit IPC framing",
            "state": "running",
            "resultSummary": "",
            "errorMessage": "",
            "createdAtMs": 1734567890000,
            "updatedAtMs": 1734567890001,
        }
        valid_frames = [
            {
                "jsonrpc": "2.0",
                "id": 1,
                "method": "orch.spawn",
                "params": {"prompt": "Audit IPC", "mode": "attached", "agentType": "codex", "cwd": "."},
            },
            {
                "jsonrpc": "2.0",
                "id": "r2",
                "method": "orch.send",
                "params": {"taskId": "task-1", "message": "Check headers"},
            },
            {
                "jsonrpc": "2.0",
                "id": 3,
                "method": "orch.wait",
                "params": {"taskIds": ["task-1"], "timeoutMs": 5000, "wakeOnWaitingInput": True},
            },
            {"jsonrpc": "2.0", "id": 4, "method": "orch.status"},
            {"jsonrpc": "2.0", "id": 5, "method": "orch.status", "params": {"taskId": "task-1"}},
            {"jsonrpc": "2.0", "id": 6, "method": "orch.stop", "params": {"taskId": "task-1"}},
            {"jsonrpc": "2.0", "id": 7, "method": "orch.kill", "params": {"taskId": "task-1"}},
            {"jsonrpc": "2.0", "id": 1, "result": {"task": sample_task}},
            {
                "jsonrpc": "2.0",
                "id": 3,
                "result": {"timedOut": False, "wakeReason": "terminal", "tasks": [sample_task]},
            },
            {"jsonrpc": "2.0", "id": 4, "result": {"tasks": [sample_task]}},
            {
                "jsonrpc": "2.0",
                "id": 1,
                "error": {
                    "code": -32002,
                    "message": "Nested grandchild spawn is forbidden by runtime topology policy",
                    "data": {"errorCode": "ERR_MAX_DEPTH_EXCEEDED"},
                },
            },
        ]
        for frame in valid_frames:
            self.assertValid(schema, frame)

        invalid_frames = [
            # Depth > 1 violates 1-level topology invariant
            {"jsonrpc": "2.0", "id": 1, "result": {"task": dict(sample_task, depth=2)}},
            # Missing required prompt on orch.spawn
            {"jsonrpc": "2.0", "id": 1, "method": "orch.spawn", "params": {"mode": "attached"}},
            # Empty taskIds on orch.wait
            {"jsonrpc": "2.0", "id": 3, "method": "orch.wait", "params": {"taskIds": []}},
            # Unknown agentType
            {"jsonrpc": "2.0", "id": 1, "method": "orch.spawn", "params": {"prompt": "hi", "agentType": "other"}},
            # Leaking scopedToken on taskRecord
            {"jsonrpc": "2.0", "id": 4, "result": {"tasks": [dict(sample_task, scopedToken="secret")]}},
            # Unknown errorCode
            {
                "jsonrpc": "2.0",
                "id": 1,
                "error": {"code": -32099, "message": "boom", "data": {"errorCode": "ERR_UNKNOWN"}},
            },
        ]
        for frame in invalid_frames:
            self.assertInvalid(schema, frame)


if __name__ == "__main__":
    unittest.main()
