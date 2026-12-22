#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace castor::fs {

/**
 * Zero-copy read-only memory-mapped file abstraction indexed by line offsets.
 * Implementations avoid copying file contents when serving line slices and
 * report binary files after checking the leading byte window for NUL bytes.
 */
class MmapFile {
public:
    virtual ~MmapFile() = default;

    /** Maps the file at path read-only and indexes line start offsets. */
    virtual bool open(const std::filesystem::path &path, std::string *errorOut = nullptr) = 0;

    /** Opens the file, optionally keeping an active read mapping on large files. */
    virtual bool open(const std::filesystem::path &path, bool keepMapped, std::string *errorOut = nullptr)
    {
        (void)keepMapped;
        return open(path, errorOut);
    }

    /** Releases any persistent OS mapping while retaining snapshot metadata if cached. */
    virtual void releaseMapping() {}

    /** Unmaps the file view and releases all OS handles. */
    virtual void close() = 0;

    virtual bool isOpen() const = 0;
    virtual bool isBinary() const = 0;
    virtual bool hasActiveMapping() const { return false; }
    virtual bool hasCrLf() const { return false; }
    virtual bool endsWithNewline() const { return false; }
    virtual std::uint64_t sizeBytes() const = 0;
    virtual std::size_t lineCount() const = 0;

    /** Returns an O(1) zero-copy UTF-8 view of lineIndex with trailing CR/LF stripped. */
    virtual std::string_view lineView(std::size_t lineIndex) const = 0;

    /** Returns a zero-copy view over the entire mapped byte range. */
    virtual std::string_view contentView() const = 0;

    virtual const std::filesystem::path &path() const = 0;
};

std::unique_ptr<MmapFile> createMmapFile();

} // namespace castor::fs
