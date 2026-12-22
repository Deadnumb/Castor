---
name: castor-orchestrate
description: Drive agent tasks and runtime-owned foreground terminals through the native castor-cli executable over Castor's local runtime IPC.
---

# Castor Orchestration CLI

`castor-cli` spawns, messages, awaits, inspects, stops, and kills agent tasks, and creates, inspects, and controls foreground terminals owned by the local `castor-runtime` process. There is no persistent MCP server; invoke the CLI only when coordinating.

## Command Reference

The command reference is printed by the executable itself, so it matches the binary that will run:

- `castor-cli skill` prints the complete guide as Markdown: every subcommand, option, default, accepted value, result shape, and exit code, with the terminal rules and the startup-script guidance for `.bat` and `.ps1`.
- `castor-cli skill --json` returns the same guide as a JSON string in `markdown`.
- `castor-cli skill --output <path>` writes the guide to a file for agent loaders that read it from disk.
- `castor-cli <subcommand> --help` prints the same facts for one command.

Read the guide before the first invocation and again whenever the binary changes. Flags, defaults, and exit codes live only there, so a copy kept in this file could disagree with the executable.
