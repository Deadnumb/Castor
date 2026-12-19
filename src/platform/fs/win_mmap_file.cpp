#include "platform/fs/win_mmap_file.h"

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
#include <cstring>
#include <limits>
#include <utility>

namespace castor::fs {

namespace {

constexpr std::uint64_t kBinaryProbeBytes = 8192;

#ifdef _WIN32
HANDLE toHandle(void *p) { return static_cast<HANDLE>(p); }

std::string formatWin32Error(DWORD code, const char *op)
{
    char *msgBuf = nullptr;
    const DWORD len = ::FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&msgBuf),
        0,
        nullptr);
    std::string result(op);
    result += " failed (err=";
    result += std::to_string(code);
    result += ')';
    if (len > 0 && msgBuf) {
        std::string sysMsg(msgBuf, len);
        while (!sysMsg.empty() && (sysMsg.back() == '\r' || sysMsg.back() == '\n' || sysMsg.back() == ' ')) {
            sysMsg.pop_back();
        }
        if (!sysMsg.empty()) {
            result += ": ";
            result += sysMsg;
        }
        ::LocalFree(msgBuf);
    }
    return result;
}
#endif

} // namespace

WinMmapFile::~WinMmapFile()
{
    close();
}

WinMmapFile::WinMmapFile(WinMmapFile &&other) noexcept
    : m_fileHandle(std::exchange(other.m_fileHandle, nullptr))
    , m_mappingHandle(std::exchange(other.m_mappingHandle, nullptr))
    , m_data(std::exchange(other.m_data, nullptr))
    , m_sizeBytes(std::exchange(other.m_sizeBytes, 0))
    , m_isOpen(std::exchange(other.m_isOpen, false))
    , m_isBinary(std::exchange(other.m_isBinary, false))
    , m_path(std::move(other.m_path))
    , m_lineOffsets(std::move(other.m_lineOffsets))
{
}

WinMmapFile &WinMmapFile::operator=(WinMmapFile &&other) noexcept
{
    if (this != &other) {
        close();
        m_fileHandle = std::exchange(other.m_fileHandle, nullptr);
        m_mappingHandle = std::exchange(other.m_mappingHandle, nullptr);
        m_data = std::exchange(other.m_data, nullptr);
        m_sizeBytes = std::exchange(other.m_sizeBytes, 0);
        m_isOpen = std::exchange(other.m_isOpen, false);
        m_isBinary = std::exchange(other.m_isBinary, false);
        m_path = std::move(other.m_path);
        m_lineOffsets = std::move(other.m_lineOffsets);
    }
    return *this;
}

bool WinMmapFile::open(const std::filesystem::path &path, std::string *errorOut)
{
    close();

#ifdef _WIN32
    const std::wstring widePath = path.wstring();
    HANDLE file = ::CreateFileW(
        widePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (errorOut) *errorOut = formatWin32Error(::GetLastError(), "CreateFileW");
        return false;
    }

    LARGE_INTEGER fileSize{};
    if (!::GetFileSizeEx(file, &fileSize)) {
        if (errorOut) *errorOut = formatWin32Error(::GetLastError(), "GetFileSizeEx");
        ::CloseHandle(file);
        return false;
    }

    if (fileSize.QuadPart < 0) {
        if (errorOut) *errorOut = "Negative file size returned by GetFileSizeEx";
        ::CloseHandle(file);
        return false;
    }

    m_fileHandle = file;
    m_sizeBytes = static_cast<std::uint64_t>(fileSize.QuadPart);
    m_path = path;

    // Empty files cannot be passed to CreateFileMappingW with zero length.
    if (m_sizeBytes == 0) {
        m_isOpen = true;
        m_isBinary = false;
        return true;
    }

    HANDLE mapping = ::CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) {
        if (errorOut) *errorOut = formatWin32Error(::GetLastError(), "CreateFileMappingW");
        close();
        return false;
    }

    void *view = ::MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        if (errorOut) *errorOut = formatWin32Error(::GetLastError(), "MapViewOfFile");
        ::CloseHandle(mapping);
        close();
        return false;
    }

    m_mappingHandle = mapping;
    m_data = static_cast<const char *>(view);
    m_isOpen = true;

    const std::size_t probeLen = static_cast<std::size_t>(std::min<std::uint64_t>(m_sizeBytes, kBinaryProbeBytes));
    m_isBinary = (std::memchr(m_data, '\0', probeLen) != nullptr);
    if (!m_isBinary) {
        indexLines();
    }
    return true;
#else
    (void)path;
    if (errorOut) *errorOut = "WinMmapFile is only supported on Windows";
    return false;
#endif
}

void WinMmapFile::close()
{
#ifdef _WIN32
    if (m_data) {
        ::UnmapViewOfFile(m_data);
        m_data = nullptr;
    }
    if (m_mappingHandle) {
        ::CloseHandle(toHandle(m_mappingHandle));
        m_mappingHandle = nullptr;
    }
    if (m_fileHandle) {
        ::CloseHandle(toHandle(m_fileHandle));
        m_fileHandle = nullptr;
    }
#endif
    m_sizeBytes = 0;
    m_isOpen = false;
    m_isBinary = false;
    m_path.clear();
    m_lineOffsets.clear();
}

void WinMmapFile::indexLines()
{
    m_lineOffsets.clear();
    if (!m_data || m_sizeBytes == 0) {
        return;
    }

    // Reserve a modest initial estimate to avoid repeated vector growth on large text files.
    const std::size_t estimatedLines = static_cast<std::size_t>(std::min<std::uint64_t>(m_sizeBytes / 48 + 1, 1u << 20));
    m_lineOffsets.reserve(estimatedLines);
    m_lineOffsets.push_back(0);

    const char *cursor = m_data;
    const char *const end = m_data + m_sizeBytes;
    while (cursor < end) {
        const std::size_t remaining = static_cast<std::size_t>(end - cursor);
        const void *found = std::memchr(cursor, '\n', remaining);
        if (!found) {
            break;
        }
        const char *nl = static_cast<const char *>(found);
        const char *next = nl + 1;
        if (next < end) {
            m_lineOffsets.push_back(static_cast<std::uint64_t>(next - m_data));
        }
        cursor = next;
    }
}

std::string_view WinMmapFile::lineView(std::size_t lineIndex) const
{
    if (!m_isOpen || !m_data || m_isBinary || lineIndex >= m_lineOffsets.size()) {
        return {};
    }

    const std::uint64_t start = m_lineOffsets[lineIndex];
    std::uint64_t end = (lineIndex + 1 < m_lineOffsets.size()) ? m_lineOffsets[lineIndex + 1] : m_sizeBytes;

    if (end > start && m_data[end - 1] == '\n') {
        --end;
    }
    if (end > start && m_data[end - 1] == '\r') {
        --end;
    }

    return std::string_view(m_data + start, static_cast<std::size_t>(end - start));
}

std::string_view WinMmapFile::contentView() const
{
    if (!m_isOpen || !m_data || m_sizeBytes == 0) {
        return {};
    }
    if (m_sizeBytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return {};
    }
    return std::string_view(m_data, static_cast<std::size_t>(m_sizeBytes));
}

} // namespace castor::fs
