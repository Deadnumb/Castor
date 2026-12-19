#include "platform/fs/atomic_file.h"
#include "platform/win_utf8.h"

#include <algorithm>
#include <chrono>
#include <system_error>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace castor::platform {

namespace {

constexpr std::size_t kStreamBufferBytes = 64u * 1024u;
constexpr std::size_t kMaxWriteChunkBytes = 1u << 24;
std::atomic<std::uint64_t> g_tempCounter{1};

bool writeAllToHandle(HANDLE hFile,
                      const std::uint8_t *data,
                      std::size_t size,
                      std::string &errorOut)
{
    std::size_t offset = 0;
    while (offset < size) {
        const std::size_t remaining = size - offset;
        const DWORD chunk =
            static_cast<DWORD>(remaining > kMaxWriteChunkBytes ? kMaxWriteChunkBytes : remaining);
        DWORD written = 0;
        if (!::WriteFile(hFile, data + offset, chunk, &written, nullptr) || written == 0) {
            errorOut = "WriteFile failed: " + formatWin32Error(::GetLastError());
            return false;
        }
        offset += written;
    }
    return true;
}

bool replaceTempFileAtomic(const std::wstring &tmpW,
                           const std::wstring &dstW,
                           const std::atomic<bool> *cancelFlag,
                           std::string &errorOut)
{
    // Exponential backoff handles transient sharing locks from indexers or concurrent readers.
    static constexpr int kBackoffMs[] = {5, 10, 20, 40, 80, 160, 285};
    constexpr int kMaxAttempts = static_cast<int>(sizeof(kBackoffMs) / sizeof(kBackoffMs[0])) + 1;
    DWORD lastErr = 0;
    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        if (::ReplaceFileW(dstW.c_str(),
                           tmpW.c_str(),
                           nullptr,
                           REPLACEFILE_IGNORE_MERGE_ERRORS,
                           nullptr,
                           nullptr)) {
            return true;
        }
        lastErr = ::GetLastError();
        if (lastErr == ERROR_FILE_NOT_FOUND) {
            if (::MoveFileExW(tmpW.c_str(),
                              dstW.c_str(),
                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                return true;
            }
            lastErr = ::GetLastError();
        }
        if (lastErr != ERROR_ACCESS_DENIED &&
            lastErr != ERROR_SHARING_VIOLATION &&
            lastErr != ERROR_UNABLE_TO_REMOVE_REPLACED) {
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

    ::DeleteFileW(tmpW.c_str());
    errorOut = "ReplaceFileW failed: " + formatWin32Error(lastErr);
    return false;
}

} // namespace

bool writeFileAtomicStream(const std::filesystem::path &path,
                           const AtomicStreamWriter &writeCallback,
                           const AtomicBeforeReplaceHook &beforeReplaceHook,
                           std::string &errorOut,
                           const std::atomic<bool> *cancelFlag,
                           std::uint64_t tempTag)
{
    errorOut.clear();
    if (path.empty()) {
        errorOut = "Destination path is empty";
        return false;
    }

    const std::wstring dstW = path.wstring();
    const DWORD dstAttrs = ::GetFileAttributesW(dstW.c_str());
    if (dstAttrs != INVALID_FILE_ATTRIBUTES && (dstAttrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        errorOut = "Destination path is a directory";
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

    const std::uint64_t uniq =
        (tempTag != 0) ? tempTag : g_tempCounter.fetch_add(1, std::memory_order_relaxed);
    std::filesystem::path tmpPath = path;
    tmpPath += ".tmp." + std::to_string(::GetCurrentProcessId()) + "." + std::to_string(uniq);
    const std::wstring tmpW = tmpPath.wstring();

    HANDLE hFile = ::CreateFileW(tmpW.c_str(),
                                 GENERIC_WRITE,
                                 FILE_SHARE_READ,
                                 nullptr,
                                 CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL,
                                 nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        errorOut = "CreateFileW failed: " + formatWin32Error(::GetLastError());
        return false;
    }

    std::vector<std::uint8_t> buffer;
    auto flushBuffer = [&](std::string &err) -> bool {
        if (buffer.empty()) {
            return true;
        }
        const bool ok = writeAllToHandle(hFile, buffer.data(), buffer.size(), err);
        buffer.clear();
        return ok;
    };

    const AtomicWriteSink sink = [&](const std::uint8_t *data,
                                     std::size_t size,
                                     std::string &err) -> bool {
        if (!data || size == 0) {
            return true;
        }
        if (buffer.empty() && size >= kStreamBufferBytes) {
            return writeAllToHandle(hFile, data, size, err);
        }
        if (buffer.capacity() < kStreamBufferBytes) {
            buffer.reserve(kStreamBufferBytes);
        }
        std::size_t offset = 0;
        while (offset < size) {
            if (buffer.size() == kStreamBufferBytes && !flushBuffer(err)) {
                return false;
            }
            const std::size_t take = std::min(kStreamBufferBytes - buffer.size(), size - offset);
            buffer.insert(buffer.end(), data + offset, data + offset + take);
            offset += take;
        }
        return true;
    };

    bool writeOk = writeCallback ? writeCallback(sink, errorOut) : true;
    if (writeOk && !flushBuffer(errorOut)) {
        writeOk = false;
    }
    if (writeOk && !::FlushFileBuffers(hFile)) {
        errorOut = "FlushFileBuffers failed: " + formatWin32Error(::GetLastError());
        writeOk = false;
    }
    ::CloseHandle(hFile);

    if (!writeOk) {
        ::DeleteFileW(tmpW.c_str());
        return false;
    }

    if (beforeReplaceHook) {
        beforeReplaceHook();
    }
    return replaceTempFileAtomic(tmpW, dstW, cancelFlag, errorOut);
}

bool writeFileAtomic(const std::filesystem::path &path,
                     std::span<const std::uint8_t> data,
                     std::string &errorOut,
                     const std::atomic<bool> *cancelFlag,
                     std::uint64_t tempTag)
{
    return writeFileAtomicStream(
        path,
        [data](const AtomicWriteSink &writeChunk, std::string &err) -> bool {
            return data.empty() || writeChunk(data.data(), data.size(), err);
        },
        {},
        errorOut,
        cancelFlag,
        tempTag);
}

} // namespace castor::platform
