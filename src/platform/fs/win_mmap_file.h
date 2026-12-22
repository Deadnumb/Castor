#pragma once

#include "platform/fs/mmap_file.h"

#include <vector>

namespace castor::fs {

/**
 * Win32 file reader with line-offset indexing powered by memchr.
 * Snapshots files up to 32 MiB into an owned buffer and releases OS handles
 * immediately so external editors can overwrite or rename-replace without lock
 * errors; larger files remain mapped read-only until releaseMapping()/close().
 */
class WinMmapFile final : public MmapFile {
public:
    static constexpr std::uint64_t kMaxSnapshotBytes = 32ull * 1024ull * 1024ull;

    WinMmapFile() = default;
    ~WinMmapFile() override;

    WinMmapFile(const WinMmapFile &) = delete;
    WinMmapFile &operator=(const WinMmapFile &) = delete;
    WinMmapFile(WinMmapFile &&other) noexcept;
    WinMmapFile &operator=(WinMmapFile &&other) noexcept;

    bool open(const std::filesystem::path &path, std::string *errorOut = nullptr) override;
    bool open(const std::filesystem::path &path, bool keepMapped, std::string *errorOut = nullptr) override;
    void releaseMapping() override;
    void close() override;

    bool isOpen() const override { return m_isOpen; }
    bool isBinary() const override { return m_isBinary; }
    bool hasActiveMapping() const override { return m_mappingHandle != nullptr || m_fileHandle != nullptr; }
    bool hasCrLf() const override { return m_hasCrLf; }
    bool endsWithNewline() const override { return m_endsWithNewline; }
    std::uint64_t sizeBytes() const override { return m_sizeBytes; }
    std::size_t lineCount() const override { return m_lineOffsets.size(); }
    std::string_view lineView(std::size_t lineIndex) const override;
    std::string_view contentView() const override;
    const std::filesystem::path &path() const override { return m_path; }

private:
    const char *activeData() const;
    void indexLines(const char *data);

    void *m_fileHandle = nullptr;
    void *m_mappingHandle = nullptr;
    const char *m_data = nullptr;
    std::vector<char> m_buffer;
    std::uint64_t m_sizeBytes = 0;
    bool m_isOpen = false;
    bool m_isBinary = false;
    bool m_hasCrLf = false;
    bool m_endsWithNewline = false;
    std::filesystem::path m_path;
    std::vector<std::uint64_t> m_lineOffsets;
};

} // namespace castor::fs
