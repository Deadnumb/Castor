#pragma once

#include <string>

namespace castor::platform::browser {

/// Makes every process that this process starts from now on end together with it. A worker that
/// is killed from outside would otherwise leave processes of its engine behind for a while, where
/// they hold memory and files of the worker. Returns false with a reason in |errorOut| when the
/// operating system refuses; the caller then runs on without the protection.
bool takeChildProcessesDownTogether(std::string &errorOut);

} // namespace castor::platform::browser
