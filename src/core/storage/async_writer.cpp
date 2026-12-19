#include "core/storage/async_writer.h"

#include <atomic>
#include <chrono>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace castor::core {

namespace {

std::atomic<std::uint64_t> g_tempCounter{1};

std::string formatOsError(unsigned long code)
{
#ifdef _WIN32
    char *buf = nullptr;
    const DWORD len = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        static_cast<DWORD>(code),
        0,
        reinterpret_cast<LPSTR>(&buf),
        0,
        nullptr);
    std::string out = "Win32 error " + std::to_string(code);
    if (len > 0 && buf) {
        std::string msg(buf, len);
        while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' ')) {
            msg.pop_back();
        }
        if (!msg.empty()) {
            out += ": " + msg;
        }
        LocalFree(buf);
    }
    return out;
#else
    return std::strerror(static_cast<int>(code));
#endif
}

std::uint64_t currentProcessId() noexcept
{
#ifdef _WIN32
    return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

} // namespace

AsyncFileWriter::AsyncFileWriter()
    : m_worker(&AsyncFileWriter::workerLoop, this)
{
}

AsyncFileWriter::~AsyncFileWriter()
{
    stop();
}

std::uint64_t AsyncFileWriter::enqueue(std::filesystem::path path, std::vector<std::uint8_t> bytes)
{
    std::uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopping) {
            return 0;
        }
        seq = m_nextSeq++;
        m_queue.push_back(WriteTask{seq, std::move(path), std::move(bytes)});
    }
    m_cvWork.notify_one();
    return seq;
}

std::uint64_t AsyncFileWriter::enqueue(std::filesystem::path path, std::string_view text)
{
    std::vector<std::uint8_t> bytes(
        reinterpret_cast<const std::uint8_t *>(text.data()),
        reinterpret_cast<const std::uint8_t *>(text.data()) + text.size());
    return enqueue(std::move(path), std::move(bytes));
}

bool AsyncFileWriter::flush()
{
    std::unique_lock<std::mutex> lock(m_mutex);
    const std::uint64_t target = (m_nextSeq > 0) ? (m_nextSeq - 1) : 0;
    m_cvDone.wait(lock, [this, target]() {
        return m_doneSeq >= target || (m_stopping && m_queue.empty());
    });
    return m_doneSeq >= target && m_failedCount.load(std::memory_order_acquire) == 0;
}

void AsyncFileWriter::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = true;
        m_stoppingFlag.store(true, std::memory_order_release);
    }
    m_cvWork.notify_all();
    if (m_worker.joinable()) {
        m_worker.join();
    }
    m_cvDone.notify_all();
}

std::string AsyncFileWriter::lastError() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastError;
}

bool AsyncFileWriter::writeFileAtomic(const std::filesystem::path &path,
                                      const std::uint8_t *data,
                                      std::size_t size,
                                      std::uint64_t tempTag,
                                      std::string &errorOut)
{
    return writeFileAtomicImpl(path, data, size, tempTag, nullptr, errorOut);
}

bool AsyncFileWriter::writeFileAtomicImpl(const std::filesystem::path &path,
                                          const std::uint8_t *data,
                                          std::size_t size,
                                          std::uint64_t tempTag,
                                          const std::atomic<bool> *cancelFlag,
                                          std::string &errorOut)
{
    errorOut.clear();
    if (path.empty()) {
        errorOut = "Destination path is empty";
        return false;
    }

    std::error_code ec;
    const std::filesystem::path parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            errorOut = "Failed to create directory: " + ec.message();
            return false;
        }
    }

    const std::uint64_t uniq = (tempTag != 0) ? tempTag : g_tempCounter.fetch_add(1, std::memory_order_relaxed);
    std::filesystem::path tmpPath = path;
    tmpPath += ".tmp." + std::to_string(currentProcessId()) + "." + std::to_string(uniq);

#ifdef _WIN32
    const std::wstring tmpW = tmpPath.wstring();
    const std::wstring dstW = path.wstring();

    HANDLE hFile = CreateFileW(
        tmpW.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        errorOut = "CreateFileW failed: " + formatOsError(GetLastError());
        return false;
    }

    std::size_t offset = 0;
    bool writeOk = true;
    while (offset < size) {
        const std::size_t remaining = size - offset;
        const DWORD chunk = static_cast<DWORD>(remaining > (1u << 24) ? (1u << 24) : remaining);
        DWORD written = 0;
        if (!WriteFile(hFile, data + offset, chunk, &written, nullptr) || written == 0) {
            errorOut = "WriteFile failed: " + formatOsError(GetLastError());
            writeOk = false;
            break;
        }
        offset += written;
    }

    if (writeOk && !FlushFileBuffers(hFile)) {
        errorOut = "FlushFileBuffers failed: " + formatOsError(GetLastError());
        writeOk = false;
    }
    CloseHandle(hFile);

    if (!writeOk) {
        DeleteFileW(tmpW.c_str());
        return false;
    }

    // Exponential backoff handles transient sharing locks from indexers or concurrent readers.
    static constexpr int kBackoffMs[] = {5, 10, 20, 40, 80, 160, 285};
    bool moved = false;
    DWORD lastErr = 0;
    constexpr int kMaxAttempts = static_cast<int>(sizeof(kBackoffMs) / sizeof(kBackoffMs[0])) + 1;
    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        if (MoveFileExW(tmpW.c_str(), dstW.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            moved = true;
            break;
        }
        lastErr = GetLastError();
        if (lastErr != ERROR_ACCESS_DENIED && lastErr != ERROR_SHARING_VIOLATION) {
            break;
        }
        if (attempt >= kMaxAttempts - 1) {
            break;
        }
        if (attempt >= 3 && cancelFlag && cancelFlag->load(std::memory_order_acquire)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kBackoffMs[attempt]));
    }

    if (!moved) {
        DeleteFileW(tmpW.c_str());
        errorOut = "MoveFileExW failed: " + formatOsError(lastErr);
        return false;
    }
    return true;
#else
    const std::string tmpStr = tmpPath.string();
    const std::string dstStr = path.string();
    const int fd = ::open(tmpStr.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        errorOut = "open failed: " + formatOsError(static_cast<unsigned long>(errno));
        return false;
    }

    std::size_t offset = 0;
    bool writeOk = true;
    while (offset < size) {
        const ssize_t n = ::write(fd, data + offset, size - offset);
        if (n < 0) {
            if (errno == EINTR) continue;
            errorOut = "write failed: " + formatOsError(static_cast<unsigned long>(errno));
            writeOk = false;
            break;
        }
        offset += static_cast<std::size_t>(n);
    }

    if (writeOk && ::fsync(fd) != 0) {
        errorOut = "fsync failed: " + formatOsError(static_cast<unsigned long>(errno));
        writeOk = false;
    }
    ::close(fd);

    if (!writeOk) {
        ::unlink(tmpStr.c_str());
        return false;
    }

    if (::rename(tmpStr.c_str(), dstStr.c_str()) != 0) {
        errorOut = "rename failed: " + formatOsError(static_cast<unsigned long>(errno));
        ::unlink(tmpStr.c_str());
        return false;
    }
    return true;
#endif
}

void AsyncFileWriter::workerLoop()
{
    while (true) {
        WriteTask task;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cvWork.wait(lock, [this]() { return m_stopping || !m_queue.empty(); });
            if (m_queue.empty() && m_stopping) {
                break;
            }
            task = std::move(m_queue.front());
            m_queue.pop_front();
        }

        std::string err;
        const bool ok = writeFileAtomicImpl(
            task.path,
            task.bytes.empty() ? nullptr : task.bytes.data(),
            task.bytes.size(),
            task.seq,
            &m_stoppingFlag,
            err);

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!ok) {
                m_lastError = std::move(err);
                m_failedCount.fetch_add(1, std::memory_order_release);
            } else {
                m_completedCount.fetch_add(1, std::memory_order_release);
            }
            if (task.seq > m_doneSeq) {
                m_doneSeq = task.seq;
            }
        }
        m_cvDone.notify_all();
    }
}

AsyncFileWriter &sharedAsyncFileWriter()
{
    static AsyncFileWriter instance;
    return instance;
}

} // namespace castor::core
