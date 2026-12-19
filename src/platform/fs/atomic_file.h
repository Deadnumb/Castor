#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>

namespace castor::platform {

using AtomicWriteSink =
    std::function<bool(const std::uint8_t *data, std::size_t size, std::string &errorOut)>;
using AtomicStreamWriter =
    std::function<bool(const AtomicWriteSink &writeChunk, std::string &errorOut)>;
using AtomicBeforeReplaceHook = std::function<void()>;

// Writes a contiguous byte buffer atomically via temp file + OS flush + atomic replacement.
bool writeFileAtomic(const std::filesystem::path &path,
                     std::span<const std::uint8_t> data,
                     std::string &errorOut,
                     const std::atomic<bool> *cancelFlag = nullptr,
                     std::uint64_t tempTag = 0);

// Streams bytes into a temporary file, flushes and closes it, runs optional beforeReplaceHook
// right before replacement (for example to release read mappings on the target), and atomically
// replaces path.
bool writeFileAtomicStream(const std::filesystem::path &path,
                           const AtomicStreamWriter &writeCallback,
                           const AtomicBeforeReplaceHook &beforeReplaceHook,
                           std::string &errorOut,
                           const std::atomic<bool> *cancelFlag = nullptr,
                           std::uint64_t tempTag = 0);

} // namespace castor::platform
