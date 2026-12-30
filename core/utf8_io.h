#pragma once

// UTF-8 path handling for stdio.  Every path this project accepts from a user
// is UTF-8; on Windows the CRT interprets narrow paths in the ANSI code page,
// so a Chinese, Japanese or Cyrillic directory name would fail to open.
// gq_fopen_utf8 converts to UTF-16 and calls _wfopen; elsewhere it is fopen.

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <string>

#ifndef _WIN32
#include <unistd.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

inline std::wstring gq_utf8_to_wide(const char *s) {
    if (!s)
        return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0)
        return std::wstring();
    std::wstring w(std::size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    return w;
}

inline std::FILE *gq_fopen_utf8(const char *path, const char *mode) {
    if (!path || !mode)
        return nullptr;
    const std::wstring wpath = gq_utf8_to_wide(path);
    const std::wstring wmode = gq_utf8_to_wide(mode);
    if (wpath.empty() || wmode.empty())
        return nullptr;
    return _wfopen(wpath.c_str(), wmode.c_str());
}

// Replace `to` with `from` in one step.  Callers write the new bytes to a
// temporary path and then rename, so the final path either keeps its old
// contents or holds the complete new file; a crash or a full disk never
// leaves a truncated file there.
inline bool gq_replace_utf8(const char *from, const char *to) {
    const std::wstring wf = gq_utf8_to_wide(from);
    const std::wstring wt = gq_utf8_to_wide(to);
    if (wf.empty() || wt.empty())
        return false;
    return MoveFileExW(wf.c_str(), wt.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

// Remove a file this program just created (the temporary path of a failed
// write); returns false when it was already gone.
inline bool gq_remove_utf8(const char *path) {
    const std::wstring w = gq_utf8_to_wide(path);
    if (w.empty())
        return false;
    return DeleteFileW(w.c_str()) != 0;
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
inline bool gq_replace_utf8(const char *from, const char *to) {
    return std::rename(from, to) == 0;
}
inline bool gq_remove_utf8(const char *path) {
    return std::remove(path) == 0;
}
#endif

// Process id plus a per-process serial number makes the temporary path unique
// even when two saves target the same file, or two processes save different
// files in the same directory.
inline unsigned long gq_process_id() {
#ifdef _WIN32
    return static_cast<unsigned long>(GetCurrentProcessId());
#else
    return static_cast<unsigned long>(getpid());
#endif
}

// Write `data` to a temporary file beside `path`, flush it, then replace
// `path` in one step.  A crash, full disk or failed rename leaves the old
// file intact and removes the incomplete temporary file.
inline bool gq_write_file_atomic_utf8(const char *path, const void *data,
                                      std::size_t size) {
    if (!path || (!data && size != 0))
        return false;
    static std::atomic<unsigned long long> serial{0};
    const std::string temp = std::string(path) + ".tmp." +
        std::to_string(gq_process_id()) + "." +
        std::to_string(serial.fetch_add(1, std::memory_order_relaxed));
    std::FILE *f = gq_fopen_utf8(temp.c_str(), "wb");
    if (!f)
        return false;
    const bool wrote = size == 0 || std::fwrite(data, 1, size, f) == size;
    const bool flushed = std::fflush(f) == 0;
    const bool closed = std::fclose(f) == 0;
    if (!wrote || !flushed || !closed) {
        gq_remove_utf8(temp.c_str());
        return false;
    }
    if (!gq_replace_utf8(temp.c_str(), path)) {
        gq_remove_utf8(temp.c_str());
        return false;
    }
    return true;
}
