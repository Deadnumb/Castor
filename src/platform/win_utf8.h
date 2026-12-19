#pragma once

#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace castor::platform {

#ifdef _WIN32

// Single Win32 UTF-8 / UTF-16 conversion entry point for the repository.
inline std::wstring utf8ToWide(std::string_view utf8)
{
    if (utf8.empty()) {
        return {};
    }
    const int needed = ::MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    ::MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
    return wide;
}

inline std::string wideToUtf8(std::wstring_view wide)
{
    if (wide.empty()) {
        return {};
    }
    const int needed = ::WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string utf8(static_cast<std::size_t>(needed), '\0');
    ::WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
        utf8.data(), needed, nullptr, nullptr);
    return utf8;
}

inline std::wstring toUpperInvariant(std::wstring_view text)
{
    std::wstring out;
    out.reserve(text.size());
    for (wchar_t ch : text) {
        out.push_back(static_cast<wchar_t>(std::towupper(ch)));
    }
    return out;
}

inline std::string getEnvUtf8(const wchar_t *name)
{
    if (!name || *name == L'\0') {
        return {};
    }
    const DWORD needed = ::GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) {
        return {};
    }
    std::wstring buf(static_cast<std::size_t>(needed), L'\0');
    const DWORD written = ::GetEnvironmentVariableW(name, buf.data(), needed);
    if (written == 0) {
        return {};
    }
    buf.resize(written);
    return wideToUtf8(buf);
}

inline std::string formatWin32Error(unsigned long code)
{
    LPWSTR msgBuf = nullptr;
    const DWORD flags =
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD len = ::FormatMessageW(
        flags,
        nullptr,
        static_cast<DWORD>(code),
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&msgBuf),
        0,
        nullptr);
    std::string out = "Win32 error " + std::to_string(code);
    if (len > 0 && msgBuf) {
        std::string msg = wideToUtf8(std::wstring_view(msgBuf, len));
        ::LocalFree(msgBuf);
        while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' ')) {
            msg.pop_back();
        }
        if (!msg.empty()) {
            out += ": " + msg;
        }
    }
    return out;
}

#endif // _WIN32

inline std::filesystem::path utf8ToPath(std::string_view utf8)
{
#ifdef _WIN32
    return std::filesystem::path(utf8ToWide(utf8));
#else
    return std::filesystem::path(std::string(utf8));
#endif
}

inline std::string pathToUtf8(const std::filesystem::path &path)
{
#ifdef _WIN32
    return wideToUtf8(path.wstring());
#else
    return path.string();
#endif
}

inline std::string getEnvUtf8(const char *name)
{
    if (!name || *name == '\0') {
        return {};
    }
#ifdef _WIN32
    return getEnvUtf8(utf8ToWide(name).c_str());
#else
    const char *val = std::getenv(name);
    return val ? std::string(val) : std::string();
#endif
}

} // namespace castor::platform
