#include "platform/process/process_tree.h"

namespace castor::platform {

std::unique_ptr<ScopedChildWorker> spawnScopedChildWorker(const ScopedWorkerRequest &,
                                                          std::string &errorOut)
{
    errorOut = "Child worker spawning is not implemented on this platform";
    return nullptr;
}

} // namespace castor::platform
