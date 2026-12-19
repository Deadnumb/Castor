#pragma once

#include "runtime/ipc_server.h"
#include "runtime/orchestration/child_worker_registry.h"
#include "runtime/orchestration/orchestrator.h"
#include "runtime/session_registry.h"

#include <string>

namespace castor::orchestration {

// Builds the TaskBackend wiring orchestration task lifecycle hooks to runtime
// chat sessions and optional scoped child worker processes.
TaskBackend makeRuntimeTaskBackend(castor::runtime::SessionRegistry &sessions,
                                   ChildWorkerRegistry &childWorkers,
                                   std::string pipeEndpoint);

// Registers token validation, disconnect cleanup, and all orch.* JSON-RPC
// handlers (including non-blocking async orch.wait) on the IPC server.
void registerOrchestratorRpc(castor::runtime::IpcServer &server,
                             Orchestrator &orchestrator,
                             const std::string &rootToken);

} // namespace castor::orchestration
