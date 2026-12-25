#pragma once

// UTF-8 path handling for stdio.  Every path this project accepts from a user
// is UTF-8; on Windows the CRT interprets narrow paths in the ANSI code page,
// so a Chinese, Japanese or Cyrillic directory name would fail to open.
// gq_fopen_utf8 converts to UTF-16 and calls _wfopen; elsewhere it is fopen.

#include <cstdio>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

inline std::FILE *gq_fopen_utf8(const char *path, const char *mode) {
    if (!path || !mode)
        return nullptr;
    const int n = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
    if (n <= 0)
        return nullptr;
    std::wstring wpath(std::size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath.data(), n);
    const int m = MultiByteToWideChar(CP_UTF8, 0, mode, -1, nullptr, 0);
    if (m <= 0)
        return nullptr;
    std::wstring wmode(std::size_t(m), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode.data(), m);
    return _wfopen(wpath.c_str(), wmode.c_str());
}

// Convert a UTF-16 argument (as delivered by wmain) to UTF-8.
inline std::string gq_wide_to_utf8(const wchar_t *w) {
    if (!w)
        return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr,
                                      nullptr);
    if (n <= 0)
        return std::string();
    std::string s(std::size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    while (!s.empty() && s.back() == '\0')
        s.pop_back();
    return s;
}
#else
inline std::FILE *gq_fopen_utf8(const char *path, const char *mode) {
    return std::fopen(path, mode);
}
#endif
