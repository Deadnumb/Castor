#pragma once

#include "platform/fs/mmap_file.h"

#include <vector>

namespace castor::fs {

/**
 * Win32 CreateFileW / CreateFileMappingW / MapViewOfFile read-only file mapper.
 * Handles empty (0-byte) files without creating a zero-length mapping object and
 * indexes line offsets with memchr so lineCount() and lineView() run in O(1).
 */
class WinMmapFile final : public MmapFile {
public:
    WinMmapFile() = default;
    ~WinMmapFile() override;

    WinMmapFile(const WinMmapFile &) = delete;
    WinMmapFile &operator=(const WinMmapFile &) = delete;
    WinMmapFile(WinMmapFile &&other) noexcept;
    WinMmapFile &operator=(WinMmapFile &&other) noexcept;

    bool open(const std::filesystem::path &path, std::string *errorOut = nullptr) override;
    void close() override;

    bool isOpen() const override { return m_isOpen; }
    bool isBinary() const override { return m_isBinary; }
    std::uint64_t sizeBytes() const override { return m_sizeBytes; }
    std::size_t lineCount() const override { return m_lineOffsets.size(); }
    std::string_view lineView(std::size_t lineIndex) const override;
    std::string_view contentView() const override;
    const std::filesystem::path &path() const override { return m_path; }

private:
    void indexLines();

    void *m_fileHandle = nullptr;
    void *m_mappingHandle = nullptr;
    const char *m_data = nullptr;
    std::uint64_t m_sizeBytes = 0;
    bool m_isOpen = false;
    bool m_isBinary = false;
    std::filesystem::path m_path;
    std::vector<std::uint64_t> m_lineOffsets;
};

} // namespace castor::fs
