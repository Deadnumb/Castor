#include "platform/fs/mmap_file.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <vector>

namespace castor::fs {

namespace {

constexpr std::uint64_t kBinaryProbeBytes = 8192;

class PosixMmapFile final : public MmapFile {
public:
    bool open(const std::filesystem::path &path, std::string *errorOut = nullptr) override
    {
        close();
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in.is_open()) {
            if (errorOut) *errorOut = "Failed to open file: " + path.string();
            return false;
        }
        const std::streampos endPos = in.tellg();
        const std::size_t size = (endPos > 0) ? static_cast<std::size_t>(endPos) : 0;
        m_buffer.resize(size);
        in.seekg(0, std::ios::beg);
        if (size > 0 && !in.read(m_buffer.data(), static_cast<std::streamsize>(size))) {
            m_buffer.clear();
            if (errorOut) *errorOut = "Failed to read file: " + path.string();
            return false;
        }
        m_path = path;
        m_sizeBytes = static_cast<std::uint64_t>(size);
        m_isOpen = true;
        const std::size_t probe = static_cast<std::size_t>(std::min<std::uint64_t>(m_sizeBytes, kBinaryProbeBytes));
        m_isBinary = (probe > 0 && std::memchr(m_buffer.data(), '\0', probe) != nullptr);
        if (!m_isBinary) {
            indexLines();
        }
        return true;
    }

    void close() override
    {
        m_buffer.clear();
        m_lineOffsets.clear();
        m_path.clear();
        m_sizeBytes = 0;
        m_isOpen = false;
        m_isBinary = false;
        m_hasCrLf = false;
        m_endsWithNewline = false;
    }

    bool isOpen() const override { return m_isOpen; }
    bool isBinary() const override { return m_isBinary; }
    bool hasCrLf() const override { return m_hasCrLf; }
    bool endsWithNewline() const override { return m_endsWithNewline; }
    std::uint64_t sizeBytes() const override { return m_sizeBytes; }
    std::size_t lineCount() const override { return m_lineOffsets.size(); }

    std::string_view lineView(std::size_t lineIndex) const override
    {
        if (!m_isOpen || m_isBinary || lineIndex >= m_lineOffsets.size()) {
            return {};
        }
        const std::uint64_t start = m_lineOffsets[lineIndex];
        std::uint64_t end = (lineIndex + 1 < m_lineOffsets.size()) ? m_lineOffsets[lineIndex + 1] : m_sizeBytes;
        while (end > start && (m_buffer[static_cast<std::size_t>(end - 1)] == '\n' ||
                               m_buffer[static_cast<std::size_t>(end - 1)] == '\r')) {
            --end;
        }
        return std::string_view(m_buffer.data() + start, static_cast<std::size_t>(end - start));
    }

    std::string_view contentView() const override
    {
        if (!m_isOpen || m_sizeBytes == 0) {
            return {};
        }
        return std::string_view(m_buffer.data(), m_buffer.size());
    }

    const std::filesystem::path &path() const override { return m_path; }

private:
    void indexLines()
    {
        m_lineOffsets.clear();
        m_hasCrLf = false;
        m_endsWithNewline = false;
        if (m_buffer.empty()) {
            m_lineOffsets.push_back(0);
            return;
        }
        m_lineOffsets.push_back(0);
        const char *begin = m_buffer.data();
        const char *end = begin + m_buffer.size();
        const char *cur = begin;
        while (cur < end) {
            const void *hit = std::memchr(cur, '\n', static_cast<std::size_t>(end - cur));
            if (!hit) break;
            const char *nl = static_cast<const char *>(hit);
            if (nl > begin && nl[-1] == '\r') m_hasCrLf = true;
            cur = nl + 1;
            if (cur < end) {
                m_lineOffsets.push_back(static_cast<std::uint64_t>(cur - begin));
            } else {
                m_endsWithNewline = true;
            }
        }
    }

    std::vector<char> m_buffer;
    std::uint64_t m_sizeBytes = 0;
    bool m_isOpen = false;
    bool m_isBinary = false;
    bool m_hasCrLf = false;
    bool m_endsWithNewline = false;
    std::filesystem::path m_path;
    std::vector<std::uint64_t> m_lineOffsets;
};

} // namespace

std::unique_ptr<MmapFile> createMmapFile()
{
    return std::make_unique<PosixMmapFile>();
}

} // namespace castor::fs
