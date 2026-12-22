#include "platform/browser/parent_process.h"

#include <windows.h>

namespace castor::platform::browser {

ParentProcessWatch::~ParentProcessWatch()
{
    close();
}

bool ParentProcessWatch::open(std::uint32_t pid, std::string &errorOut)
{
    errorOut.clear();
    close();
    if (pid == 0) {
        errorOut = "no parent process identifier was given";
        return false;
    }
    // SYNCHRONIZE is all that WaitForSingleObject needs, and it asks for no query rights.
    HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        errorOut = "OpenProcess(" + std::to_string(pid) +
                   ") failed with error " + std::to_string(::GetLastError());
        return false;
    }
    m_handle = static_cast<std::uint64_t>(reinterpret_cast<UINT_PTR>(process));
    return true;
}

bool ParentProcessWatch::hasExited() const noexcept
{
    if (m_handle == 0) {
        return false;
    }
    const HANDLE process = reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(m_handle));
    return ::WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
}

void ParentProcessWatch::close() noexcept
{
    if (m_handle == 0) {
        return;
    }
    ::CloseHandle(reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(m_handle)));
    m_handle = 0;
}

} // namespace castor::platform::browser
