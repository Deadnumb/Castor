#include "platform/fs/win_dir_watcher.h"
#include "platform/win_utf8.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <unordered_map>
#include <vector>

namespace castor::fs {

namespace {

constexpr DWORD kNotifyBufferBytes = 64 * 1024;
constexpr DWORD kNotifyFilter =
    FILE_NOTIFY_CHANGE_FILE_NAME |
    FILE_NOTIFY_CHANGE_DIR_NAME |
    FILE_NOTIFY_CHANGE_SIZE |
    FILE_NOTIFY_CHANGE_LAST_WRITE |
    FILE_NOTIFY_CHANGE_CREATION;

std::wstring toLowerWide(std::wstring_view input)
{
    std::wstring out;
    out.reserve(input.size());
    for (wchar_t ch : input) {
        out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    return out;
}

bool shouldIgnoreRelativePath(std::wstring_view relPath)
{
    std::size_t pos = 0;
    while (pos < relPath.size()) {
        std::size_t sep = relPath.find_first_of(L"\\/", pos);
        const std::size_t end = (sep == std::wstring_view::npos) ? relPath.size() : sep;
        const std::wstring seg = toLowerWide(relPath.substr(pos, end - pos));
        if (seg == L".git" || seg == L"build" || seg == L".xmake" || seg == L"node_modules") {
            return true;
        }
        if (sep == std::wstring_view::npos) {
            break;
        }
        pos = sep + 1;
    }
    return false;
}

#ifdef _WIN32
HANDLE toHandle(void *p) { return static_cast<HANDLE>(p); }

ChangeKind mapNotifyAction(DWORD action)
{
    switch (action) {
    case FILE_ACTION_ADDED:
        return ChangeKind::Added;
    case FILE_ACTION_REMOVED:
        return ChangeKind::Removed;
    case FILE_ACTION_RENAMED_OLD_NAME:
    case FILE_ACTION_RENAMED_NEW_NAME:
        return ChangeKind::Renamed;
    case FILE_ACTION_MODIFIED:
    default:
        return ChangeKind::Modified;
    }
}

std::string formatWin32Error(DWORD code, const char *op)
{
    return std::string(op) + " failed: " + castor::platform::formatWin32Error(code);
}
#endif

} // namespace

WinDirWatcher::WinDirWatcher(std::uint32_t debounceMs)
    : m_debounceMs(std::max<std::uint32_t>(10, debounceMs))
{
}

WinDirWatcher::~WinDirWatcher()
{
    stop();
}

void WinDirWatcher::setErrorCallback(WatcherErrorCallback callback)
{
    std::lock_guard<std::mutex> lock(m_errorCallbackMutex);
    m_errorCallback = std::move(callback);
}

void WinDirWatcher::reportError(const std::string &message)
{
    WatcherErrorCallback cb;
    {
        std::lock_guard<std::mutex> lock(m_errorCallbackMutex);
        cb = m_errorCallback;
    }
    if (cb) {
        cb(message);
    }
}

bool WinDirWatcher::start(const std::filesystem::path &rootDir,
                          FileChangeCallback callback,
                          std::string *errorOut,
                          bool recursive)
{
    stop();

#ifdef _WIN32
    if (!callback) {
        if (errorOut) *errorOut = "FileChangeCallback must not be empty";
        return false;
    }

    const std::wstring wideRoot = rootDir.wstring();
    HANDLE dirHandle = ::CreateFileW(
        wideRoot.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
        nullptr);
    if (dirHandle == INVALID_HANDLE_VALUE) {
        if (errorOut) *errorOut = formatWin32Error(::GetLastError(), "CreateFileW");
        return false;
    }

    HANDLE notifyEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE stopEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!notifyEvent || !stopEvent) {
        if (errorOut) *errorOut = formatWin32Error(::GetLastError(), "CreateEventW");
        if (notifyEvent) ::CloseHandle(notifyEvent);
        if (stopEvent) ::CloseHandle(stopEvent);
        ::CloseHandle(dirHandle);
        return false;
    }

    m_rootDir = rootDir;
    m_recursive = recursive;
    m_callback = std::move(callback);
    m_dirHandle = dirHandle;
    m_notifyEvent = notifyEvent;
    m_stopEvent = stopEvent;
    m_stopRequested.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);
    m_worker = std::thread([this]() { workerLoop(); });
    return true;
#else
    (void)rootDir;
    (void)callback;
    (void)recursive;
    if (errorOut) *errorOut = "WinDirWatcher is only supported on Windows";
    return false;
#endif
}

void WinDirWatcher::stop()
{
    if (!m_running.load(std::memory_order_acquire) && !m_worker.joinable()) {
#ifdef _WIN32
        if (m_notifyEvent) {
            ::CloseHandle(toHandle(m_notifyEvent));
            m_notifyEvent = nullptr;
        }
        if (m_stopEvent) {
            ::CloseHandle(toHandle(m_stopEvent));
            m_stopEvent = nullptr;
        }
        if (m_dirHandle) {
            ::CloseHandle(toHandle(m_dirHandle));
            m_dirHandle = nullptr;
        }
#endif
        m_callback = nullptr;
        return;
    }

    m_stopRequested.store(true, std::memory_order_release);
#ifdef _WIN32
    if (m_stopEvent) {
        ::SetEvent(toHandle(m_stopEvent));
    }
    if (m_dirHandle) {
        ::CancelIoEx(toHandle(m_dirHandle), nullptr);
    }
#endif
    if (m_worker.joinable()) {
        if (m_worker.get_id() == std::this_thread::get_id()) {
            // Defer join and handle cleanup when stop() is called from inside the callback thread.
            m_running.store(false, std::memory_order_release);
            return;
        }
        m_worker.join();
    }

#ifdef _WIN32
    if (m_notifyEvent) {
        ::CloseHandle(toHandle(m_notifyEvent));
        m_notifyEvent = nullptr;
    }
    if (m_stopEvent) {
        ::CloseHandle(toHandle(m_stopEvent));
        m_stopEvent = nullptr;
    }
    if (m_dirHandle) {
        ::CloseHandle(toHandle(m_dirHandle));
        m_dirHandle = nullptr;
    }
#endif
    m_callback = nullptr;
    m_running.store(false, std::memory_order_release);
}

void WinDirWatcher::workerLoop()
{
#ifdef _WIN32
    HANDLE dirHandle = toHandle(m_dirHandle);
    HANDLE notifyEvent = toHandle(m_notifyEvent);
    HANDLE stopEvent = toHandle(m_stopEvent);
    HANDLE waitHandles[2] = {stopEvent, notifyEvent};

    alignas(DWORD) std::vector<std::uint8_t> buffer(kNotifyBufferBytes);
    OVERLAPPED overlapped{};
    overlapped.hEvent = notifyEvent;

    auto issueRead = [&](DWORD *errOut) -> bool {
        ::ResetEvent(notifyEvent);
        overlapped = OVERLAPPED{};
        overlapped.hEvent = notifyEvent;
        const BOOL ok = ::ReadDirectoryChangesW(
            dirHandle,
            buffer.data(),
            static_cast<DWORD>(buffer.size()),
            m_recursive ? TRUE : FALSE,
            kNotifyFilter,
            nullptr,
            &overlapped,
            nullptr);
        if (ok != FALSE) {
            if (errOut) *errOut = ERROR_SUCCESS;
            return true;
        }
        const DWORD err = ::GetLastError();
        if (errOut) *errOut = err;
        return err == ERROR_IO_PENDING;
    };

    std::unordered_map<std::wstring, FileChangeEvent> pending;
    auto flushDeadline = std::chrono::steady_clock::time_point::max();

    auto scheduleRescan = [&]() {
        FileChangeEvent ev;
        ev.path = m_rootDir;
        ev.kind = ChangeKind::Modified;
        pending[L"*"] = std::move(ev);
        if (flushDeadline == std::chrono::steady_clock::time_point::max()) {
            flushDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(m_debounceMs);
        }
    };

    auto flushPending = [&]() {
        if (pending.empty()) {
            flushDeadline = std::chrono::steady_clock::time_point::max();
            return;
        }
        std::vector<FileChangeEvent> batch;
        batch.reserve(pending.size());
        for (auto &kv : pending) {
            batch.push_back(std::move(kv.second));
        }
        pending.clear();
        flushDeadline = std::chrono::steady_clock::time_point::max();
        if (!m_stopRequested.load(std::memory_order_acquire) && m_callback) {
            m_callback(batch);
        }
    };

    DWORD readErr = ERROR_SUCCESS;
    if (!issueRead(&readErr)) {
        m_running.store(false, std::memory_order_release);
        if (!m_stopRequested.load(std::memory_order_acquire) && readErr != ERROR_OPERATION_ABORTED) {
            reportError(formatWin32Error(readErr, "ReadDirectoryChangesW"));
        }
        return;
    }

    while (!m_stopRequested.load(std::memory_order_acquire)) {
        DWORD timeout = INFINITE;
        if (!pending.empty()) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= flushDeadline) {
                flushPending();
                continue;
            }
            const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(flushDeadline - now);
            timeout = static_cast<DWORD>(std::max<std::int64_t>(1, remain.count()));
        }

        const DWORD waitRes = ::WaitForMultipleObjects(2, waitHandles, FALSE, timeout);
        if (waitRes == WAIT_OBJECT_0 || m_stopRequested.load(std::memory_order_acquire)) {
            break;
        }
        if (waitRes == WAIT_TIMEOUT) {
            flushPending();
            continue;
        }
        if (waitRes != WAIT_OBJECT_0 + 1) {
            const DWORD err = ::GetLastError();
            if (!m_stopRequested.load(std::memory_order_acquire)) {
                reportError(formatWin32Error(err, "WaitForMultipleObjects"));
            }
            break;
        }

        DWORD bytesReturned = 0;
        if (!::GetOverlappedResult(dirHandle, &overlapped, &bytesReturned, FALSE)) {
            const DWORD err = ::GetLastError();
            if (err == ERROR_OPERATION_ABORTED || m_stopRequested.load(std::memory_order_acquire)) {
                break;
            }
            if (err == ERROR_NOTIFY_ENUM_DIR) {
                scheduleRescan();
                if (!issueRead(&readErr)) {
                    if (!m_stopRequested.load(std::memory_order_acquire) && readErr != ERROR_OPERATION_ABORTED) {
                        reportError(formatWin32Error(readErr, "ReadDirectoryChangesW"));
                    }
                    break;
                }
                continue;
            }
            if (err == ERROR_ACCESS_DENIED || err == ERROR_DELETE_PENDING ||
                err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ||
                err == ERROR_INVALID_HANDLE) {
                reportError(formatWin32Error(err, "GetOverlappedResult"));
                break;
            }
            if (!issueRead(&readErr)) {
                if (!m_stopRequested.load(std::memory_order_acquire) && readErr != ERROR_OPERATION_ABORTED) {
                    reportError(formatWin32Error(readErr, "ReadDirectoryChangesW"));
                }
                break;
            }
            continue;
        }

        if (bytesReturned == 0) {
            // Overlapped notification overflow reports success with zero bytes; emit a rescan event.
            scheduleRescan();
        } else {
            const std::uint8_t *ptr = buffer.data();
            const std::uint8_t *const limit = buffer.data() + bytesReturned;
            while (ptr < limit) {
                const auto *info = reinterpret_cast<const FILE_NOTIFY_INFORMATION *>(ptr);
                const std::size_t charCount = info->FileNameLength / sizeof(wchar_t);
                const std::wstring_view relName(info->FileName, charCount);
                if (!relName.empty() && !shouldIgnoreRelativePath(relName)) {
                    const std::wstring key = toLowerWide(relName);
                    const ChangeKind kind = mapNotifyAction(info->Action);
                    FileChangeEvent ev;
                    ev.path = m_rootDir / std::filesystem::path(relName);
                    ev.kind = kind;
                    pending[key] = std::move(ev);
                }
                if (info->NextEntryOffset == 0) {
                    break;
                }
                ptr += info->NextEntryOffset;
            }
            if (!pending.empty() && flushDeadline == std::chrono::steady_clock::time_point::max()) {
                flushDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(m_debounceMs);
            }
        }

        if (!issueRead(&readErr)) {
            if (!m_stopRequested.load(std::memory_order_acquire) && readErr != ERROR_OPERATION_ABORTED) {
                reportError(formatWin32Error(readErr, "ReadDirectoryChangesW"));
            }
            break;
        }
    }

    ::CancelIoEx(dirHandle, &overlapped);
    m_running.store(false, std::memory_order_release);
#endif
}

std::unique_ptr<DirWatcher> createDirWatcher(std::uint32_t debounceMs)
{
    return std::make_unique<WinDirWatcher>(debounceMs);
}

} // namespace castor::fs
