#pragma once

#include "runtime/ipc_server.h"
#include "runtime/scheduler.h"
#include "runtime/session_registry.h"

namespace castor::runtime {

// Registers the runtime-owned foreground terminal RPC family:
// terminal.create, terminal.split, terminal.list, terminal.show, terminal.read,
// terminal.send, terminal.wait, terminal.rename, terminal.switch, terminal.close.
void registerTerminalRpc(IpcServer &server, Scheduler &scheduler, SessionRegistry &sessions);

} // namespace castor::runtime
