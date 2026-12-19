#include "platform/fs/atomic_file.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace castor::platform {

namespace {

constexpr std::size_t kStreamBufferBytes = 64u * 1024u;
std::atomic<std::uint64_t> g_tempCounter{1};

bool writeAllToFd(int fd, const std::uint8_t *data, std::size_t size, std::string &errorOut)
{
    std::size_t offset = 0;
    while (offset < size) {
        const ssize_t n = ::write(fd, data + offset, size - offset);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            errorOut = std::string("write failed: ") + std::strerror(errno);
            return false;
        }
        offset += static_cast<std::size_t>(n);
    }
    return true;
}

} // namespace

bool writeFileAtomicStream(const std::filesystem::path &path,
                           const AtomicStreamWriter &writeCallback,
                           const AtomicBeforeReplaceHook &beforeReplaceHook,
                           std::string &errorOut,
                           const std::atomic<bool> *cancelFlag,
                           std::uint64_t tempTag)
{
    (void)cancelFlag;
    errorOut.clear();
    if (path.empty()) {
        errorOut = "Destination path is empty";
        return false;
    }

    std::error_code ec;
    if (std::filesystem::is_directory(path, ec) && !ec) {
        errorOut = "Destination path is a directory";
        return false;
    }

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
    tmpPath += ".tmp." + std::to_string(static_cast<std::uint64_t>(::getpid())) + "." +
               std::to_string(uniq);
    const std::string tmpStr = tmpPath.string();
    const std::string dstStr = path.string();

    const int fd = ::open(tmpStr.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        errorOut = std::string("open failed: ") + std::strerror(errno);
        return false;
    }

    std::vector<std::uint8_t> buffer;
    auto flushBuffer = [&](std::string &err) -> bool {
        if (buffer.empty()) {
            return true;
        }
        const bool ok = writeAllToFd(fd, buffer.data(), buffer.size(), err);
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
            return writeAllToFd(fd, data, size, err);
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
    if (writeOk && ::fsync(fd) != 0) {
        errorOut = std::string("fsync failed: ") + std::strerror(errno);
        writeOk = false;
    }
    ::close(fd);

    if (!writeOk) {
        ::unlink(tmpStr.c_str());
        return false;
    }

    if (beforeReplaceHook) {
        beforeReplaceHook();
    }
    if (::rename(tmpStr.c_str(), dstStr.c_str()) != 0) {
        errorOut = std::string("rename failed: ") + std::strerror(errno);
        ::unlink(tmpStr.c_str());
        return false;
    }
    return true;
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
