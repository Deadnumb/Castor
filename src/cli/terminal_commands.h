#pragma once

#include "cli/cli_app.h"

#include <CLI/CLI.hpp>

#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

namespace castor::cli::terminal_rpc {

// JSON-RPC methods behind the `terminal` command family.
inline constexpr const char *kCreate = "terminal.create";
inline constexpr const char *kSplit = "terminal.split";
inline constexpr const char *kList = "terminal.list";
inline constexpr const char *kShow = "terminal.show";
inline constexpr const char *kRead = "terminal.read";
inline constexpr const char *kSend = "terminal.send";
inline constexpr const char *kWait = "terminal.wait";
inline constexpr const char *kRename = "terminal.rename";
inline constexpr const char *kSwitch = "terminal.switch";
inline constexpr const char *kClose = "terminal.close";

} // namespace castor::cli::terminal_rpc

// `castor-cli terminal`: foreground terminal passthrough over the runtime's JSON-RPC link.
//
// Terminals created here belong to castor-runtime rather than to the caller's process tree, so a
// service keeps running and stays interactive after the agent session or script that started it ends.
//
// Conventions shared by every method below:
// - A terminal is addressed by the `sessionId` param: the runtime-issued terminal session id that the
//   CLI exposes as `--terminal <handle>`. An absent `sessionId` means the active terminal.
// - `workspace` is a workspace id or the literal `active`.
// - Optional members are omitted from `params` when their flag is absent, so "not requested" and the
//   runtime default are one state.
// - A terminal record is the runtime's terminal session record (`id`, `title`, `status`, `cwd`,
//   `cols`, `rows`, `createdAtMs`, ...) extended with `workspaceId`, `slot`, `command`, and `detach`,
//   plus `exitCode` once the process has exited.
// - `detach` asks for a process that outlives a runtime shutdown. It is unrelated to the runtime's
//   `terminal.attach` / `terminal.detach` methods, which connect a UI to a PTY stream.
// - Runtime failures use the standard error envelope: unknown handles and workspaces are
//   `ERR_NOT_FOUND`, and a slot or title that is already live without `reuse` or `restart` is
//   `ERR_TERMINAL_IN_USE`.
namespace castor::cli {

// Largest deadline that still leaves room for the IPC margin without overflowing uint32 milliseconds.
inline constexpr std::uint32_t kMaxTimeoutMs = std::numeric_limits<std::uint32_t>::max() - 10000u;
inline constexpr std::uint32_t kMaxDurationSec = kMaxTimeoutMs / 1000u;

// Extra IPC time granted on top of a runtime-side deadline so the runtime reports the timeout.
inline constexpr std::uint32_t kDeadlineMarginMs = 5000;

// Every command that addresses one terminal spells the selector identically.
inline CLI::Option *addHandleOption(CLI::App &sub, std::string &handle, bool required)
{
    auto *opt = sub.add_option("--terminal", handle,
                               required ? "Runtime-issued terminal handle"
                                        : "Runtime-issued terminal handle; omit for the active terminal")
                  ->type_name("handle")
                  ->check(kNonEmptyValidator);
    return required ? opt->required() : opt;
}

inline CLI::Option *addWorkspaceOption(CLI::App &sub, std::string &workspace, std::string_view description)
{
    return sub.add_option("--workspace", workspace, std::string(description))
        ->type_name("id|active")
        ->check(kNonEmptyValidator);
}

inline void setSessionId(castor::json::JsonValue &params, const std::string &handle)
{
    if (!handle.empty()) params["sessionId"] = handle;
}

// `--reuse` and `--restart` need a stable identity to match against.
inline void checkSlotRequest(bool reuse, bool restart, const std::string &slot, const std::string &title)
{
    if ((reuse || restart) && slot.empty() && title.empty()) {
        throw CLI::RequiresError(reuse ? "--reuse" : "--restart", "--slot <name> or --title <name>");
    }
}

inline void setSlotRequest(castor::json::JsonValue &params, const std::string &slot, bool reuse, bool restart)
{
    if (!slot.empty()) params["slot"] = slot;
    if (reuse) params["reuse"] = true;
    if (restart) params["restart"] = true;
}

// Adds the `terminal` command family to the root app; the selected subcommand fills `plan`.
inline CLI::App *addTerminalCommands(CLI::App &app, RpcPlan &plan)
{
    namespace rpc = terminal_rpc;

    auto *family = app.add_subcommand("terminal", "Create, inspect, and control runtime-owned foreground terminals")
                       ->require_subcommand(1)
                       ->fallthrough();
    // The footer quotes script snippets, so the literal uses a delimiter that no snippet can end early.
    family->footer(R"md(Handles are runtime-issued and stable for the life of the terminal; `create`, `split`, and `list` return them. A terminal record carries the handle in `id`, plus `title`, `status`, `cwd`, `workspaceId`, `slot`, and `detach`, and `exitCode` once the process has exited. Unless a command names one, an omitted `--terminal` addresses the active terminal.

Reading and driving a terminal:
- Read output before sending input unless the next keystroke is obvious.
- `terminal read` returns accumulated output with escape sequences stripped, so anything that repaints (shells, progress bars, TUIs) reads as stacked fragments. Pass `--screen` when the answer depends on what the terminal actually shows.
- Page long output by cursor: continue from `nextCursor` while `limited` is true and `nextCursor` differs from `latestCursor`.
- Use `terminal send` for shells, dev servers, and REPLs. Deliver messages to agent tasks with `castor-cli send`, never by typing into their terminals.
- `terminal switch` asks the Castor window to show a terminal, so run it only when the user asked to switch.
- `--direction vertical` splits left/right; `--direction horizontal` splits top/bottom.

Reproducible startup scripts (`.bat` and `.ps1`):
- Give each terminal a `--slot` and pass `--reuse`, so running the script again adopts the live terminal instead of opening a duplicate.
- In text mode every command that returns a terminal prints its handle as the first whitespace-delimited token on stdout, so the handle is captured without JSON.
- PowerShell: `$handle = "$(castor-cli terminal create --slot build --reuse --command 'npm run build')".Split()[0]`
- Batch: `for /f "tokens=1" %%H in ('castor-cli terminal create --slot build --reuse --command "npm run build"') do set "HANDLE=%%H"`
- Branch on the exit code, `$LASTEXITCODE` in PowerShell and `%ERRORLEVEL%` in batch: `0` success, `1` connection or runtime failure, `2` invalid arguments, `124` the wait deadline elapsed.
- Batch has no JSON parser, so keep batch scripts in text mode. In PowerShell pipe `--json` output to `ConvertFrom-Json` when more than the handle is needed.
- Quote every argument that contains spaces, and keep `--command` as one quoted argument.
- Keep argument text ASCII unless the ANSI code page is UTF-8: Windows encodes command-line arguments in that code page, and the CLI forwards the argument bytes unchanged.)md");

    // terminal.create
    // params: {workspace, title?, cwd?, command?, slot?, reuse?, restart?, detach?}
    // result: terminal record + outcome (`created`, `reused`, or `restarted`)
    {
        struct CreateArgs {
            std::string workspace = "active";
            std::string title;
            std::string cwd;
            std::string command;
            std::string slot;
            bool reuse = false;
            bool restart = false;
            bool detach = false;
        };
        auto args = std::make_shared<CreateArgs>();
        auto *sub = family->add_subcommand("create", "Create a terminal in a workspace running a foreground command")
                        ->fallthrough();
        addWorkspaceOption(*sub, args->workspace, "Target workspace id or `active`")->default_val("active");
        sub->add_option("--title", args->title, "Custom title for the terminal tab")->type_name("name");
        sub->add_option("--cwd", args->cwd, "Working directory for the terminal")->type_name("dir");
        sub->add_option("--command", args->command, "Command to run when the terminal starts; omit for an interactive shell")
            ->type_name("cmd");
        sub->add_option("--slot", args->slot, "Stable key identifying this terminal within its workspace")
                ->type_name("name")
                ->check(kNonEmptyValidator);
        auto *reuse = sub->add_flag("--reuse", args->reuse, "Adopt the live terminal matching `--slot` or `--title` instead of creating one");
        auto *restart = sub->add_flag("--restart", args->restart, "Stop the live terminal matching `--slot` or `--title` and start this command in its place");
        reuse->excludes(restart);
        sub->add_flag("--detach", args->detach, "Let the terminal process outlive a `castor-runtime` shutdown");
        sub->footer(R"(Use this for dev servers, watchers, and other long-running foreground services instead of a blocking sub-shell: the process stays visible and interactive, and it is not a child of the requesting agent.

A live terminal is matched by `--slot`, or by a title set through `--title` or `terminal rename` when no slot is given. When that match exists, `--reuse` returns it unchanged and `--restart` stops it and starts the new command in the same tab; without either flag the runtime rejects the request with `ERR_TERMINAL_IN_USE`. `--reuse` and `--restart` require `--slot` or `--title`.

Result: the terminal record, with `outcome` set to `created`, `reused`, or `restarted`.)");
        sub->callback([&plan, args]() {
            checkSlotRequest(args->reuse, args->restart, args->slot, args->title);
            auto params = castor::json::JsonValue::object({{"workspace", args->workspace}});
            if (!args->title.empty()) params["title"] = args->title;
            if (!args->cwd.empty()) params["cwd"] = args->cwd;
            if (!args->command.empty()) params["command"] = args->command;
            setSlotRequest(params, args->slot, args->reuse, args->restart);
            if (args->detach) params["detach"] = true;
            plan.command = "terminal create";
            plan.method = rpc::kCreate;
            plan.params = std::move(params);
        });
    }

    // terminal.split
    // params: {sessionId, direction, title?, command?, slot?, reuse?, restart?}
    // result: terminal record of the new pane + outcome (`created`, `reused`, or `restarted`)
    {
        struct SplitArgs {
            std::string handle;
            std::string direction;
            std::string title;
            std::string command;
            std::string slot;
            bool reuse = false;
            bool restart = false;
        };
        auto args = std::make_shared<SplitArgs>();
        auto *sub = family->add_subcommand("split", "Split a terminal pane and run a command in the new pane")->fallthrough();
        addHandleOption(*sub, args->handle, /*required=*/true);
        sub->add_option("--direction", args->direction, "`vertical` splits left/right; `horizontal` splits top/bottom")
                ->required()
                ->check(CLI::IsMember({"vertical", "horizontal"}));
        sub->add_option("--title", args->title, "Custom title for the new pane")->type_name("name");
        sub->add_option("--command", args->command, "Command to run when the new pane starts")->type_name("cmd");
        sub->add_option("--slot", args->slot, "Stable key identifying the new pane within its workspace")
                ->type_name("name")
                ->check(kNonEmptyValidator);
        auto *reuse = sub->add_flag("--reuse", args->reuse, "Adopt the live terminal matching `--slot` or `--title` instead of splitting");
        auto *restart = sub->add_flag("--restart", args->restart, "Stop the live terminal matching `--slot` or `--title` and start this command in its place");
        reuse->excludes(restart);
        sub->footer(R"(The new pane shares the workspace and detachment mode of the terminal being split. `--slot`, `--reuse`, and `--restart` match a live terminal in that workspace exactly as in `terminal create`, which lets a startup script rebuild a multi-pane layout without duplicating panes.

A timeout does not mean the split failed: the pane may still have opened. Run `castor-cli terminal list` before splitting again.

Result: the terminal record of the new pane, with `outcome` set to `created`, `reused`, or `restarted`.)");
        sub->callback([&plan, args]() {
            checkSlotRequest(args->reuse, args->restart, args->slot, args->title);
            auto params = castor::json::JsonValue::object({{"sessionId", args->handle}, {"direction", args->direction}});
            if (!args->title.empty()) params["title"] = args->title;
            if (!args->command.empty()) params["command"] = args->command;
            setSlotRequest(params, args->slot, args->reuse, args->restart);
            plan.command = "terminal split";
            plan.method = rpc::kSplit;
            plan.params = std::move(params);
        });
    }

    // terminal.list
    // params: {workspace?, includeVisualLayouts?}
    // result: {terminals: [terminal record], workspaces: [{id, name, active}], visualLayouts?}
    {
        struct ListArgs {
            std::string workspace;
            bool includeVisualLayouts = false;
        };
        auto args = std::make_shared<ListArgs>();
        auto *sub = family->add_subcommand("list", "List live runtime-owned terminals")->fallthrough();
        addWorkspaceOption(*sub, args->workspace, "Restrict to one workspace id or `active`; omit to list every workspace");
        sub->add_flag("--include-visual-layouts", args->includeVisualLayouts, "Include tab and pane topology (`visualLayouts`) in the result");
        sub->footer(R"(`visualLayouts` stays out of the payload unless `--include-visual-layouts` is passed, keeping the common result bounded. Re-find a terminal by its handle or slot, not by its title.

Result: `terminals` with the terminal records, `workspaces` with `id`, `name`, and `active` for each workspace, and `visualLayouts` only with `--include-visual-layouts`.)");
        sub->callback([&plan, args]() {
            auto params = castor::json::JsonValue::object();
            if (!args->workspace.empty()) params["workspace"] = args->workspace;
            if (args->includeVisualLayouts) params["includeVisualLayouts"] = true;
            plan.command = "terminal list";
            plan.method = rpc::kList;
            plan.params = std::move(params);
        });
    }

    // terminal.show
    // params: {sessionId}
    // result: terminal record + tail (short output preview, one string per line)
    {
        auto handle = std::make_shared<std::string>();
        auto *sub = family->add_subcommand("show", "Show terminal metadata and a short output preview")->fallthrough();
        addHandleOption(*sub, *handle, /*required=*/true);
        sub->footer("Result: the terminal record plus `tail`, a short output preview with one string per line.");
        sub->callback([&plan, handle]() {
            plan.command = "terminal show";
            plan.method = rpc::kShow;
            plan.params = castor::json::JsonValue::object();
            setSessionId(plan.params, *handle);
        });
    }

    // terminal.read
    // params: {sessionId?, cursor?, limit?, screen?}
    // result: {sessionId, status, tail: [line], truncated, limited, oldestCursor?, nextCursor?,
    //          latestCursor?, source: `stream` | `screen` | `screen-unavailable`}
    {
        struct ReadArgs {
            std::string handle;
            std::uint64_t cursor = 0;
            std::uint32_t limit = 0;
            bool screen = false;
        };
        auto args = std::make_shared<ReadArgs>();
        auto *sub = family->add_subcommand("read", "Read bounded terminal output")->fallthrough();
        addHandleOption(*sub, args->handle, /*required=*/false);
        auto *cursor = sub->add_option("--cursor", args->cursor, "Line cursor from an earlier read; returns only newer output")
                           ->type_name("n");
        auto *limit = sub->add_option("--limit", args->limit, "Maximum number of lines to return")
                          ->type_name("n")
                          ->check(CLI::PositiveNumber);
        auto *screen = sub->add_flag("--screen", args->screen, "Read the rendered screen instead of accumulated output");
        screen->excludes(cursor);
        sub->footer(R"(The result reports `source`: `stream` for accumulated output, `screen` for the rendered screen, and `screen-unavailable` when a screen was requested but could not be rendered and accumulated output is returned instead. `truncated` means requested or older output is no longer retained; `limited` means `--limit` or the size budget cut the response short.

Text mode prints only the output lines. Use `--json` when cursors or `limited` are needed.

Result: `tail` with one string per line, `status`, `truncated`, `limited`, and the cursors `oldestCursor`, `nextCursor`, and `latestCursor`.)");
        sub->callback([&plan, args, cursor, limit]() {
            auto params = castor::json::JsonValue::object();
            setSessionId(params, args->handle);
            if (cursor->count() > 0) params["cursor"] = args->cursor;
            if (limit->count() > 0) params["limit"] = args->limit;
            if (args->screen) params["screen"] = true;
            plan.command = "terminal read";
            plan.method = rpc::kRead;
            plan.params = std::move(params);
        });
    }

    // terminal.send
    // params: {sessionId?, text, enter?, waitSubmitMs?}
    // result: {sessionId, accepted, submitObserved}
    {
        struct SendArgs {
            std::string handle;
            std::string text;
            bool enter = false;
            std::uint32_t waitSubmitSec = 0;
        };
        auto args = std::make_shared<SendArgs>();
        auto *sub = family->add_subcommand("send", "Send input to a live terminal")->fallthrough();
        addHandleOption(*sub, args->handle, /*required=*/false);
        sub->add_option("--text", args->text, "Text to write to the terminal; control bytes pass through verbatim")
                ->required()
                ->type_name("str");
        sub->add_flag("--enter", args->enter, "Press Enter after the text");
        sub->add_option("--wait-submit", args->waitSubmitSec, "Keep the call open up to this many seconds to observe the input being consumed; never resends")
                ->type_name("sec")
                ->check(CLI::Range(0u, kMaxDurationSec));
        sub->footer(R"(`--text "" --enter` presses Enter. Without `--enter`, the text is written to the terminal verbatim, so control bytes pass through (Ctrl+C is byte 0x03). `accepted` proves input acceptance only. `--wait-submit` keeps the call open to observe that the input was consumed and never resends; `submitObserved: false` means unproven, not failed.

Result: `sessionId`, `accepted`, and `submitObserved`.)");
        sub->callback([&plan, args]() {
            auto params = castor::json::JsonValue::object({{"text", args->text}});
            setSessionId(params, args->handle);
            if (args->enter) params["enter"] = true;
            if (args->waitSubmitSec > 0) params["waitSubmitMs"] = static_cast<std::uint64_t>(args->waitSubmitSec) * 1000u;
            plan.command = "terminal send";
            plan.method = rpc::kSend;
            plan.params = std::move(params);
        });
    }

    // terminal.wait
    // params: {sessionId?, for, timeoutMs}
    // result: {sessionId, status, exitCode?, timedOut, wakeReason: `exit` | `tui-idle` | `timeout`}
    {
        struct WaitArgs {
            std::string handle;
            std::string condition;
            std::uint32_t timeoutMs = 0;
        };
        auto args = std::make_shared<WaitArgs>();
        auto *sub = family->add_subcommand("wait", "Wait for a terminal condition")->fallthrough();
        addHandleOption(*sub, args->handle, /*required=*/false);
        sub->add_option("--for", args->condition, "`exit` returns when the process exits; `tui-idle` returns when the screen stops changing")
                ->required()
                ->check(CLI::IsMember({"exit", "tui-idle"}));
        sub->add_option("--timeout-ms", args->timeoutMs, "Maximum time to wait before returning a timeout result")
                ->required()
                ->type_name("ms")
                ->check(CLI::Range(1u, kMaxTimeoutMs));
        sub->footer(R"(Exits with code 124 when `--timeout-ms` elapses first. The exit status of the terminal's own process is reported in `exitCode` and does not change the exit code of this command.

Result: `sessionId`, `status`, `wakeReason` (`exit`, `tui-idle`, or `timeout`), `timedOut`, and `exitCode` once the process has exited.)");
        sub->callback([&plan, args]() {
            auto params = castor::json::JsonValue::object({{"for", args->condition}, {"timeoutMs", args->timeoutMs}});
            setSessionId(params, args->handle);
            plan.command = "terminal wait";
            plan.method = rpc::kWait;
            plan.params = std::move(params);
            plan.isWait = true;
            plan.rpcTimeoutMs = args->timeoutMs + kDeadlineMarginMs;
        });
    }

    // terminal.rename
    // params: {sessionId, title}
    // result: terminal record
    {
        struct RenameArgs {
            std::string handle;
            std::string title;
        };
        auto args = std::make_shared<RenameArgs>();
        auto *sub = family->add_subcommand("rename", "Set the tab title of a terminal")->fallthrough();
        addHandleOption(*sub, args->handle, /*required=*/true);
        sub->add_option("--title", args->title, "New tab title")->required()->type_name("name")->check(kNonEmptyValidator);
        sub->footer("Result: the updated terminal record.");
        sub->callback([&plan, args]() {
            plan.command = "terminal rename";
            plan.method = rpc::kRename;
            plan.params = castor::json::JsonValue::object({{"sessionId", args->handle}, {"title", args->title}});
        });
    }

    // terminal.switch
    // params: {sessionId}
    // result: {sessionId, navigated}
    {
        auto handle = std::make_shared<std::string>();
        auto *sub = family->add_subcommand("switch", "Show a terminal in the Castor window")->fallthrough();
        addHandleOption(*sub, *handle, /*required=*/true);
        sub->footer("Result: `sessionId` and `navigated`, which is `false` when no Castor window could show the terminal.");
        sub->callback([&plan, handle]() {
            plan.command = "terminal switch";
            plan.method = rpc::kSwitch;
            plan.params = castor::json::JsonValue::object();
            setSessionId(plan.params, *handle);
        });
    }

    // terminal.close
    // params: {sessionId} or {workspace, all: true}
    // result: {closed: [sessionId], closedCount}
    {
        struct CloseArgs {
            std::string handle;
            std::string workspace;
            bool all = false;
        };
        auto args = std::make_shared<CloseArgs>();
        auto *sub = family->add_subcommand("close", "Close one terminal, or every terminal in a workspace")->fallthrough();
        auto *handle = sub->add_option("--terminal", args->handle, "Runtime-issued terminal handle")
                           ->type_name("handle")
                           ->check(kNonEmptyValidator);
        auto *workspace = addWorkspaceOption(*sub, args->workspace, "Workspace whose terminals are all closed together with `--all`");
        auto *all = sub->add_flag("--all", args->all, "Close every runtime-owned terminal in `--workspace`");
        handle->excludes(workspace);
        handle->excludes(all);
        workspace->needs(all);
        all->needs(workspace);
        sub->require_option();
        sub->footer(R"(A bulk close fails with `ERR_UNVERIFIED` when the runtime cannot confirm that every process stopped; treat those processes as unknown rather than exited.

Result: `closed` with the handles that were closed, and `closedCount`.)");
        sub->callback([&plan, args]() {
            plan.command = "terminal close";
            plan.method = rpc::kClose;
            plan.params = castor::json::JsonValue::object();
            if (!args->handle.empty()) {
                plan.params["sessionId"] = args->handle;
                return;
            }
            plan.params["workspace"] = args->workspace;
            plan.params["all"] = true;
        });
    }

    return family;
}

} // namespace castor::cli
