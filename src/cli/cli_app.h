#pragma once

#include "core/json/json_value.h"

#include <CLI/CLI.hpp>

#include <cstdint>
#include <functional>
#include <string>

namespace castor::cli {

// Canonical process exit codes. The entrypoint returns them and `castor-cli skill` renders the same
// table, so the documented contract cannot drift from the executable that enforces it.
inline constexpr int kExitOk = 0;
inline constexpr int kExitError = 1;
inline constexpr int kExitInvalidArgs = 2;
inline constexpr int kExitTimeout = 124;

struct ExitCodeDoc {
    int code;
    const char *meaning;
};

inline constexpr ExitCodeDoc kExitCodes[] = {
    {kExitOk, "command succeeded"},
    {kExitError, "connection, authentication, RPC, or runtime error"},
    {kExitInvalidArgs, "invalid CLI arguments"},
    {kExitTimeout, "deadline elapsed before the awaited condition was met"},
};

// Flags accepted before or after any subcommand, because every subcommand falls through to the root.
struct GlobalOptions {
    bool jsonOutput = false;
    std::string instance = "default";
    std::string pipePath;
    std::string token;
};

// One parsed invocation reduced to either a single runtime request or a local handler.
struct RpcPlan {
    using LocalHandler = std::function<int(bool jsonOutput)>;

    std::string command;                 // Subcommand path ("spawn", "terminal create") selecting the text renderer.
    std::string method;                  // JSON-RPC method; ignored when `local` is set.
    castor::json::JsonValue params = castor::json::JsonValue::object();
    LocalHandler local;                  // When set, the command completes in-process without a runtime connection.
    bool isWait = false;                 // Deadline-bounded wait whose timeout maps to kExitTimeout.
    std::uint32_t rpcTimeoutMs = 30000;  // IPC deadline; 0 blocks without a CLI-level deadline.
};

// Rejects empty option values while leaving surrounding whitespace intact.
inline const CLI::Validator kNonEmptyValidator(
    [](std::string &value) { return value.empty() ? "value must not be empty" : ""; }, "NONEMPTY");

// Registers the root flags. The footer doubles as the endpoint-resolution guide: `--help` prints it and
// `castor-cli skill` copies it into the generated document, so the two cannot disagree.
inline CLI::Option *addGlobalOptions(CLI::App &app, GlobalOptions &opts)
{
    app.footer(R"(Global flags work with every subcommand, before or after it.

The runtime endpoint is resolved per field; the first source that provides a value wins:
1. Explicit flags (`--instance`, `--pipe`, `--token`).
2. Environment variables: `CASTOR_INSTANCE` (while `--instance` stays `default`), `CASTOR_IPC_PIPE`, `CASTOR_IPC_TOKEN`.
3. The runtime manifest `%LOCALAPPDATA%\Castor\runtime-<instance>.json`.
4. The default per-user endpoint path.)");
    auto *jsonFlag = app.add_flag("--json", opts.jsonOutput, "Emit JSON: results on stdout and structured errors on stderr");
    app.add_option("--instance", opts.instance, "Runtime instance name")->default_val("default")->type_name("name");
    app.add_option("--pipe", opts.pipePath, "Explicit named pipe path")->type_name("path");
    app.add_option("--token", opts.token, "Explicit capability token")->type_name("hex");
    return jsonFlag;
}

} // namespace castor::cli
