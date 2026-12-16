# Agent chat

The Agent Chat leaf (`AgentChatPane.qml` + `AgentBridge` + `CodexDriver`) reads persisted local JSONL transcripts (`<dataDir>/sessions/*.jsonl`) on cold start with zero background agent processes, and wakes a real `codex app-server` (stdio JSON-RPC, npm `.cmd` shim statically unpacked to `node.exe` with zero `cmd.exe`) on demand when the user sends a prompt.

## Sub-features

- `codex-handshake-selftest` runs `castor.exe --test-codex-handshake` to prove static shim unpacking (`node.exe`), `initialize`/`initialized`, and `thread/start` with zero LLM token cost.
- `chat-cold-hibernate` opens existing sessions with `live: false` ("休眠") and reads `<dataDir>/sessions/*.jsonl` in ~1 ms without spawning `codex`.
- `chat-on-demand-wake` fills `chat_input` and sends via `btn_chat_send` (or `Enter`), waking `codex app-server`, streaming `item/agentMessage/delta` chunks (or surfacing exact `turn/completed` / `error` diagnostics cleanly in the bubble), and persisting the turn to JSONL.
- `chat-new-task` creates a fresh hibernated session via `+` (`btn_new_task`) in the sidebar header.

## How to get to it (user POV)

- Click the bottom composer input (`chat_input`), type a prompt, and press `Enter` or click the accent arrow button (`btn_chat_send`).
- Click `btn_chat_send` while streaming (changes to stop icon) to send `turn/interrupt` with stopped-tombstone protection against late trailing deltas.
- Click `+` (`btn_new_task`) in the top-left sidebar header to start a new session.

## Driving it with castor_ctl.py

Preconditions:

- Isolated Castor instance is healthy (`doctor` reports `messageCount: 2` on default session `s-conpty`).
- `codex` CLI is installed on `PATH` for live protocol verification.

- **Zero-token Codex protocol handshake self-test (requires `-Wait`):**
  - `Start-Process -FilePath ".\build\windows\x64\release\castor.exe" -ArgumentList "--test-codex-handshake" -Wait -PassThru -NoNewWindow`
  - Observable result: exit code `0`, and `%TEMP%\castor_codex_handshake.txt` contains `OK=true`, `PROGRAM=...node.exe`, and a non-empty `THREAD_ID`.
- **Send live prompt and verify wake + JSONL persistence:**
  - `python tests\castor_ctl.py fill --run-id $RUN_ID chat_input "Reply with OK"`
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_chat_send`
  - Wait 2–4s, then inspect `doctor` (`messageCount` increased from `2` to `4`) and `<sandbox>/data/sessions/s-conpty.jsonl` (contains `session.created` with `threadId` + assistant turn with either streamed reply or explicit upstream error diagnostic — never a silent empty bubble).
- **Create new task:**
  - `python tests\castor_ctl.py click --run-id $RUN_ID btn_new_task`
  - Observable result: `messageCount` becomes `0` and a new session row appears at the top of `Castor`.

## Gotchas

- If the user's configured upstream Codex model/provider fails auth or network (e.g. `opencode-go` without active token/proxy), `CodexDriver` surfaces the exact `turn.error.message` / `additionalDetails` inside the assistant bubble and records it in JSONL. Report upstream auth/network failures accurately instead of hiding them.
