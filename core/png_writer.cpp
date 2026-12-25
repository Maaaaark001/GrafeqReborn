#include "png_writer.h"

#include <zlib.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

void putBe32(std::vector<unsigned char> &out, std::uint32_t v) {
    out.push_back(static_cast<unsigned char>(v >> 24));
    out.push_back(static_cast<unsigned char>(v >> 16));
    out.push_back(static_cast<unsigned char>(v >> 8));
    out.push_back(static_cast<unsigned char>(v));
}

void addChunk(std::vector<unsigned char> &out, const char type[4],
              const unsigned char *data, std::size_t len) {
    putBe32(out, static_cast<std::uint32_t>(len));
    const std::size_t typePos = out.size();
    out.insert(out.end(), type, type + 4);
    if (len)
        out.insert(out.end(), data, data + len);
    const uLong crc = crc32(0L, Z_NULL, 0);
    const uLong c = crc32(crc, out.data() + typePos,
                          static_cast<uInt>(4 + len));
    putBe32(out, static_cast<std::uint32_t>(c));
}

} // namespace

extern "C" int gq_write_png(const char *path, const unsigned char *rgba,
                            int width, int height) {
    if (!path || !rgba || width <= 0 || height <= 0)
        return 0;
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4;
    std::vector<unsigned char> raw;
    raw.reserve((rowBytes + 1) * static_cast<std::size_t>(height));
    for (int y = 0; y < height; ++y) {
        raw.push_back(0); // filter type 0
        const unsigned char *row = rgba + static_cast<std::size_t>(y) * rowBytes;
        raw.insert(raw.end(), row, row + rowBytes);
    }
    uLongf compressedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<unsigned char> compressed(compressedSize);
    if (compress2(compressed.data(), &compressedSize, raw.data(),
                  static_cast<uLong>(raw.size()), Z_BEST_SPEED) != Z_OK)
        return 0;
    compressed.resize(compressedSize);

    std::vector<unsigned char> out;
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    out.insert(out.end(), sig, sig + 8);
    std::vector<unsigned char> ihdr;
    putBe32(ihdr, static_cast<std::uint32_t>(width));
    putBe32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8); // bit depth
    ihdr.push_back(6); // RGBA
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
    addChunk(out, "IHDR", ihdr.data(), ihdr.size());
    addChunk(out, "IDAT", compressed.data(), compressed.size());
    addChunk(out, "IEND", nullptr, 0);

    std::FILE *f = std::fopen(path, "wb");
    if (!f)
        return 0;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok ? 1 : 0;
}
