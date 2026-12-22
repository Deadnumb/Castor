#include "platform/browser/child_processes.h"

#include <windows.h>

#include <string>

namespace castor::platform::browser {

bool takeChildProcessesDownTogether(std::string &errorOut)
{
    errorOut.clear();
    HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    if (job == nullptr) {
        errorOut = "CreateJobObjectW failed with error " + std::to_string(::GetLastError());
        return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        errorOut = "SetInformationJobObject failed with error " + std::to_string(::GetLastError());
        ::CloseHandle(job);
        return false;
    }
    // A process may sit in more than one job, so this works inside a job of the shell as well.
    if (!::AssignProcessToJobObject(job, ::GetCurrentProcess())) {
        errorOut = "AssignProcessToJobObject failed with error " + std::to_string(::GetLastError());
        ::CloseHandle(job);
        return false;
    }
    // Closing the handle is what ends the processes inside, so it stays open until the process is
    // gone. Every process the engine starts is born inside the job.
    return true;
}

} // namespace castor::platform::browser
