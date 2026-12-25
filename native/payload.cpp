#include "payload.h"

#include <windows.h>
#include <zlib.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace payload {
namespace {

// Matches IDR_PAYLOAD in the generated payload resource script.
constexpr int kPayloadId = 102;
constexpr unsigned kFormatVersion = 1;
// Bump when the packing format or the DLL set changes, so an old cache is
// replaced instead of reused.
constexpr wchar_t kCacheTag[] = L"2";

struct Reader {
    const unsigned char *data = nullptr;
    std::size_t size = 0;
    std::size_t pos = 0;

    bool take(void *out, std::size_t n) {
        if (pos + n > size)
            return false;
        std::memcpy(out, data + pos, n);
        pos += n;
        return true;
    }
    bool skip(std::size_t n) {
        if (pos + n > size)
            return false;
        pos += n;
        return true;
    }
};

std::wstring widen(const char *s, int len) {
    if (len <= 0)
        return std::wstring();
    const int need = MultiByteToWideChar(CP_UTF8, 0, s, len, nullptr, 0);
    std::wstring out(std::size_t(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, len, &out[0], need);
    return out;
}

std::wstring cacheDir() {
    wchar_t base[MAX_PATH * 4] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, DWORD(std::size(base)));
    if (n == 0 || n >= std::size(base)) {
        // No profile variable: fall back to a folder beside the executable.
        GetModuleFileNameW(nullptr, base, DWORD(std::size(base)));
        std::wstring path(base);
        const std::size_t slash = path.find_last_of(L"\\/");
        path.resize(slash == std::wstring::npos ? 0 : slash);
        return path + L"\\dllcache\\" + kCacheTag;
    }
    std::wstring path(base);
    path += L"\\GrafEqReborn\\lib\\";
    path += kCacheTag;
    return path;
}

bool writeFile(const std::wstring &path, const std::vector<unsigned char> &bytes) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, bytes.data(), DWORD(bytes.size()), &written, nullptr) != 0 &&
                    written == bytes.size();
    CloseHandle(f);
    return ok;
}

// True when `path` already exists, i.e. an earlier run unpacked it.
// Existing files are deliberately left alone: the runtime DLLs are separate
// libraries and a user may replace one with a modified build (see
// docs/LICENSING.md).  The cache directory is version-tagged, so a new payload
// lands in a fresh directory instead of being overwritten.
bool fileExists(const std::wstring &path) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info))
        return false;
    return (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void makeDirs(const std::wstring &dir) {
    std::wstring partial;
    for (std::size_t i = 0; i < dir.size(); ++i) {
        partial.push_back(dir[i]);
        const bool boundary = dir[i] == L'\\' || dir[i] == L'/';
        if (boundary && partial.size() > 3)
            CreateDirectoryW(partial.c_str(), nullptr);
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

} // namespace

std::wstring prepare() {
    HMODULE self = GetModuleHandleW(nullptr);
    // RT_RCDATA is MAKEINTRESOURCE(10) in the C headers, so spell out the
    // wide form that FindResourceW wants.
    HRSRC res = FindResourceW(self, MAKEINTRESOURCEW(kPayloadId), MAKEINTRESOURCEW(10));
    if (!res)
        return std::wstring(); // side-by-side layout, nothing to unpack
    HGLOBAL handle = LoadResource(self, res);
    const void *data = handle ? LockResource(handle) : nullptr;
    const std::size_t size = DWORD(SizeofResource(self, res));
    if (!data || size < 12)
        return std::wstring();

    Reader in{static_cast<const unsigned char *>(data), size, 0};
    char magic[4] = {};
    std::uint32_t version = 0, count = 0;
    if (!in.take(magic, 4) || std::memcmp(magic, "GQPL", 4) != 0)
        return std::wstring();
    if (!in.take(&version, 4) || !in.take(&count, 4) || version != kFormatVersion)
        return std::wstring();

    struct Entry {
        std::wstring name;
        std::uint32_t rawSize = 0;
        std::uint32_t packedSize = 0;
    };
    std::vector<Entry> entries;
    entries.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t nameLen = 0;
        if (!in.take(&nameLen, 4) || nameLen == 0 || nameLen > 260)
            return std::wstring();
        std::vector<char> name(nameLen);
        if (!in.take(name.data(), nameLen))
            return std::wstring();
        Entry e;
        e.name = widen(name.data(), int(nameLen));
        if (!in.take(&e.rawSize, 4) || !in.take(&e.packedSize, 4))
            return std::wstring();
        entries.push_back(std::move(e));
    }

    const std::wstring dir = cacheDir();
    makeDirs(dir);
    std::vector<unsigned char> raw;
    for (const Entry &e : entries) {
        const std::wstring target = dir + L"\\" + e.name;
        if (!fileExists(target)) {
            raw.resize(e.packedSize);
            if (!in.take(raw.data(), e.packedSize))
                return std::wstring();
            std::vector<unsigned char> out(e.rawSize);
            uLongf outLen = uLongf(e.rawSize);
            if (uncompress(out.data(), &outLen, raw.data(), uLong(e.packedSize)) != Z_OK ||
                outLen != e.rawSize)
                return std::wstring();
            // Two instances starting together used to write the same .tmp
            // file and one could delete the other's in-progress copy.
            const std::wstring temp =
                target + L".tmp." + std::to_wstring(GetCurrentProcessId());
            if (!writeFile(temp, out))
                return std::wstring();
            if (!MoveFileExW(temp.c_str(), target.c_str(), 0)) {
                // Another instance may have published the same DLL between
                // our existence check and the rename.  That is success; the
                // existing file is the same payload.
                if (!fileExists(target)) {
                    DeleteFileW(temp.c_str());
                    return std::wstring();
                }
                DeleteFileW(temp.c_str());
            }
        } else {
            if (!in.skip(e.packedSize))
                return std::wstring();
        }
    }
    // The delay-loaded libflint-24.dll and its own dependencies are looked up
    // here, before the DLL directory used by the application.
    SetDllDirectoryW(dir.c_str());
    return dir;
}

} // namespace payload

extern "C" int gq_payload_prepare(void) {
    return payload::prepare().empty() ? 0 : 1;
}
