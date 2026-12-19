---
name: castor-orchestrate
description: Coordinate child coding agents through the native zero-overhead castor-cli executable over Castor's local runtime IPC.
---

# Castor Orchestration CLI

Use `castor-cli` to spawn, message, await, inspect, stop, and kill agent tasks managed by the local `castor-runtime` process. There is no persistent MCP server; invoke the CLI only when coordinating tasks.

## Endpoint Resolution

Global flags work with every subcommand:

- `--json`: emit compact JSON on stdout (and structured JSON errors on stderr).
- `--instance <name>`: target a named runtime instance (default: `default`).
- `--pipe <path>`: connect to an explicit Windows Named Pipe path.
- `--token <hex>`: present an explicit capability token.

When `--pipe` or `--token` is omitted, `castor-cli` resolves them in order:

1. Explicit CLI flags.
2. `CASTOR_IPC_PIPE` and `CASTOR_IPC_TOKEN` environment variables.
3. `%LOCALAPPDATA%\Castor\runtime-<instance>.json`.

## Commands

- Spawn a child task:
  `castor-cli --json spawn --prompt "<instruction>" --mode attached --agent codex --cwd "<repo-dir>"`
  Supported modes are `attached` (default) and `standalone`. Supported agents are `codex` (default) and `claude`.
- Send a follow-up message to an active task:
  `castor-cli --json send <task-id> "<message>"`
- Wait for one or more tasks (event-driven, zero polling):
  `castor-cli --json wait <task-id...> --timeout 120`
  Blocks on the runtime until every listed task reaches a terminal state (`completed`, `failed`, `stopped`, `killed`) or `waiting_input`, or until `--timeout` seconds elapse. Omit `--timeout` (or pass `0`) to wait without a deadline.
- Inspect one task or list all visible tasks:
  `castor-cli --json status [task-id]`
- Request graceful stop or forced kill:
  `castor-cli --json stop <task-id>`
  `castor-cli --json kill <task-id>`
- Inspect or stop the local runtime daemon:
  `castor-cli --json runtime-status`
  `castor-cli --json runtime-stop`

## Lifecycle Modes

- `attached`: bound to the parent task. When the parent completes, fails, stops, or is killed, the runtime automatically transitions active `attached` children to `stopped` and tears them down.
- `standalone`: independent session that continues running after the parent terminates.

## One-Level Topology Contract

The runtime enforces a strict 1-level parent-child tree using scoped capability tokens:

- Root sessions hold `depth = 0` and `canSpawn = true`.
- Spawned child tasks receive `depth = 1` and `canSpawn = false`.
- Any spawn attempt using a child token is rejected deterministically by the runtime with `ERR_MAX_DEPTH_EXCEEDED`.

Do not instruct child tasks to spawn nested grandchildren. Complete your delegated slice directly and report back.

## Exit Codes

- `0`: command succeeded.
- `1`: connection, authentication, RPC, or runtime error.
- `2`: invalid CLI arguments.
- `124`: `wait` deadline elapsed before tasks finished.
