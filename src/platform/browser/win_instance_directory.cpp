#include "platform/browser/instance_directory.h"

#include "platform/fs/platform_paths.h"

#include <windows.h>

#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace castor::platform::browser {
namespace {

/// The form of |path| that reaches past MAX_PATH. The engine nests its caches deeper than that
/// limit once the data directory is long, and the file functions of the standard library cannot
/// name a file behind it.
std::filesystem::path extendedForm(const std::filesystem::path &path)
{
    std::filesystem::path normalized = path.lexically_normal().make_preferred();
    const std::wstring text = normalized.native();
    // Only a full path takes the prefix; a path of a UNC share moves behind UNC\.
    if (text.starts_with(L"\\\\?\\")) {
        return normalized;
    }
    if (text.starts_with(L"\\\\")) {
        return std::filesystem::path(L"\\\\?\\UNC\\" + text.substr(2));
    }
    if (text.size() >= 3 && text[1] == L':' && text[2] == L'\\') {
        return std::filesystem::path(L"\\\\?\\" + text);
    }
    return normalized;
}

/// FNV-1a of the lower-case form of |text|, so that a directory keeps its hold when only the
/// case of its path differs.
std::uint64_t hashLowercase(std::wstring_view text) noexcept
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const wchar_t ch : text) {
        const auto lower = static_cast<std::uint16_t>(std::towlower(ch));
        hash ^= static_cast<std::uint64_t>(lower & 0xFFu);
        hash *= 1099511628211ull;
        hash ^= static_cast<std::uint64_t>((lower >> 8) & 0xFFu);
        hash *= 1099511628211ull;
    }
    return hash;
}

std::wstring hexadecimal(std::uint64_t value)
{
    std::wstring digits(16, L'0');
    for (std::size_t index = digits.size(); index-- > 0;) {
        digits[index] = static_cast<wchar_t>(L"0123456789abcdef"[value & 0xFu]);
        value >>= 4;
    }
    return digits;
}

/// Removes |path| and everything below it, one entry at a time, and collects in |left| every
/// entry that refused to go.
void discardTree(const std::filesystem::path &path, std::vector<std::filesystem::path> &left)
{
    std::error_code ec;
    // A link counts as a link: it is removed, never followed into the directory it points to.
    if (std::filesystem::is_directory(std::filesystem::symlink_status(path, ec))) {
        std::filesystem::directory_iterator entry(path, ec);
        const std::filesystem::directory_iterator end;
        while (!ec && entry != end) {
            discardTree(entry->path(), left);
            entry.increment(ec);
        }
    }
    if (!std::filesystem::remove(path, ec)) {
        left.push_back(path);
    }
}

} // namespace

InstanceDirectory::~InstanceDirectory()
{
    close();
}

bool InstanceDirectory::open(const std::filesystem::path &dir, std::string &errorOut)
{
    errorOut.clear();
    close();
    std::error_code ec;
    // A relative directory means a different place for every working directory, so the hold is
    // named after the full path.
    std::filesystem::path full = std::filesystem::absolute(dir, ec);
    if (ec) {
        full = dir;
        ec.clear();
    }
    std::filesystem::create_directories(full, ec);
    if (ec) {
        errorOut = "cannot create " + castor::platform::pathToUtf8(full) + ": " + ec.message();
        return false;
    }
    // The name comes from the directory alone, so the hold is the same for every worker that was
    // pointed at it, whichever control-channel endpoint that worker listens on.
    const std::wstring name =
        L"Local\\castor-browser-worker-" + hexadecimal(hashLowercase(extendedForm(full).native()));
    // The mutex exists as long as a handle refers to it, which is the life of this process.
    HANDLE hold = ::CreateMutexW(nullptr, FALSE, name.c_str());
    if (hold == nullptr) {
        errorOut = "CreateMutexW failed with error " + std::to_string(::GetLastError());
        return false;
    }
    // A mutex whose owner died is handed out as abandoned, so a killed worker releases the hold.
    const DWORD waited = ::WaitForSingleObject(hold, 0);
    if (waited == WAIT_FAILED) {
        errorOut = "WaitForSingleObject failed with error " + std::to_string(::GetLastError());
    } else if (waited != WAIT_OBJECT_0 && waited != WAIT_ABANDONED) {
        errorOut = "another worker of this instance is running";
    } else {
        m_handle = static_cast<std::uint64_t>(reinterpret_cast<UINT_PTR>(hold));
        m_dir = full;
        return true;
    }
    ::CloseHandle(hold);
    return false;
}

std::size_t InstanceDirectory::clear() const
{
    if (m_dir.empty()) {
        return 0;
    }
    const std::filesystem::path root = extendedForm(m_dir);
    std::vector<std::filesystem::path> left;
    std::error_code ec;
    std::filesystem::directory_iterator entry(root, ec);
    const std::filesystem::directory_iterator end;
    while (!ec && entry != end) {
        discardTree(entry->path(), left);
        entry.increment(ec);
    }
    // A directory that cannot be listed counts as an entry that stayed.
    return left.size() + (ec ? 1 : 0);
}

void InstanceDirectory::close() noexcept
{
    if (m_handle == 0) {
        return;
    }
    const HANDLE hold = reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(m_handle));
    m_handle = 0;
    // Only the thread that took the hold ends it this way. From any other thread the call fails,
    // and the hold still ends with the handle below.
    ::ReleaseMutex(hold);
    ::CloseHandle(hold);
    std::error_code ec;
    std::filesystem::remove(extendedForm(m_dir), ec);
    m_dir.clear();
}

} // namespace castor::platform::browser
