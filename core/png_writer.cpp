#include "png_writer.h"
#include "utf8_io.h"

#include <zlib.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct TextChunk {
    const char *key;
    const char *value;
};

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

unsigned char paeth(unsigned char a, unsigned char b, unsigned char c) {
    const int p = int(a) + int(b) - int(c);
    const int pa = std::abs(p - int(a));
    const int pb = std::abs(p - int(b));
    const int pc = std::abs(p - int(c));
    if (pa <= pb && pa <= pc)
        return a;
    return pb <= pc ? b : c;
}

// Sum of absolute signed residuals, the standard heuristic for picking a
// per-row PNG filter.
long long rowCost(const std::vector<unsigned char> &row) {
    long long cost = 0;
    for (unsigned char v : row)
        cost += v < 128 ? v : 256 - v;
    return cost;
}

} // namespace

const char *gq_png_result_name(int result) {
    switch (result) {
    case GQ_PNG_OK: return "ok";
    case GQ_PNG_INVALID_ARGUMENT: return "invalid image or size";
    case GQ_PNG_COMPRESSION_FAILED: return "PNG compression failed";
    case GQ_PNG_OPEN_FAILED: return "could not open the file for writing";
    case GQ_PNG_WRITE_FAILED: return "could not write the file";
    default: return "unknown PNG error";
    }
}

static int writePngCore(const char *path, const unsigned char *rgba,
                        int width, int height, const TextChunk *texts,
                        int textCount) {
    if (!path || !rgba || width <= 0 || height <= 0)
        return GQ_PNG_INVALID_ARGUMENT;
    const std::size_t pixels = static_cast<std::size_t>(width) *
                               static_cast<std::size_t>(height);
    bool opaque = true;
    for (std::size_t i = 0; i < pixels && opaque; ++i)
        if (rgba[i * 4 + 3] != 255)
            opaque = false;
    const int channels = opaque ? 3 : 4;
    const std::size_t rowBytes = static_cast<std::size_t>(width) * channels;

    // Build filtered scanlines.  Each row picks the filter with the smallest
    // residual cost; for line art this is worth ~2-4x over the old unfiltered
    // Z_BEST_SPEED stream at the same or better speed.
    std::vector<unsigned char> raw;
    raw.reserve((rowBytes + 1) * static_cast<std::size_t>(height));
    std::vector<unsigned char> prev(rowBytes, 0);
    std::vector<unsigned char> cur(rowBytes, 0);
    std::vector<unsigned char> cand(rowBytes, 0);
    std::vector<unsigned char> best(rowBytes, 0);
    for (int y = 0; y < height; ++y) {
        const unsigned char *src = rgba +
            static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
        if (opaque) {
            for (int x = 0; x < width; ++x) {
                cur[std::size_t(x) * 3 + 0] = src[std::size_t(x) * 4 + 0];
                cur[std::size_t(x) * 3 + 1] = src[std::size_t(x) * 4 + 1];
                cur[std::size_t(x) * 3 + 2] = src[std::size_t(x) * 4 + 2];
            }
        } else {
            std::memcpy(cur.data(), src, rowBytes);
        }
        unsigned char bestType = 0;
        long long bestCost = 0;
        for (int type = 0; type <= 4; ++type) {
            for (std::size_t i = 0; i < rowBytes; ++i) {
                const int a = i >= std::size_t(channels) ? cur[i - channels] : 0;
                const int b = prev[i];
                const int c = i >= std::size_t(channels) ? prev[i - channels] : 0;
                int v = 0;
                switch (type) {
                case 0: v = cur[i]; break;
                case 1: v = cur[i] - a; break;
                case 2: v = cur[i] - b; break;
                case 3: v = cur[i] - ((a + b) / 2); break;
                default: v = cur[i] - paeth(static_cast<unsigned char>(a),
                                            static_cast<unsigned char>(b),
                                            static_cast<unsigned char>(c)); break;
                }
                cand[i] = static_cast<unsigned char>(v & 0xFF);
            }
            const long long cost = rowCost(cand);
            if (type == 0 || cost < bestCost) {
                bestCost = cost;
                bestType = static_cast<unsigned char>(type);
                best = cand;
            }
        }
        raw.push_back(bestType);
        raw.insert(raw.end(), best.begin(), best.end());
        prev.swap(cur);
    }
    uLongf compressedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<unsigned char> compressed(compressedSize);
    if (compress2(compressed.data(), &compressedSize, raw.data(),
                  static_cast<uLong>(raw.size()), Z_DEFAULT_COMPRESSION) != Z_OK)
        return GQ_PNG_COMPRESSION_FAILED;
    compressed.resize(compressedSize);

    std::vector<unsigned char> out;
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    out.insert(out.end(), sig, sig + 8);
    std::vector<unsigned char> ihdr;
    putBe32(ihdr, static_cast<std::uint32_t>(width));
    putBe32(ihdr, static_cast<std::uint32_t>(height));
    ihdr.push_back(8);                        // bit depth
    ihdr.push_back(static_cast<unsigned char>(opaque ? 2 : 6)); // RGB / RGBA
    ihdr.push_back(0);                        // compression
    ihdr.push_back(0);                        // filter
    ihdr.push_back(0);                        // interlace
    addChunk(out, "IHDR", ihdr.data(), ihdr.size());
    // 96 DPI: pHYs is in pixels per metre.  Printers honour it when the
    // image is placed at its natural size.
    std::vector<unsigned char> phys;
    putBe32(phys, 3780);
    putBe32(phys, 3780);
    phys.push_back(1);                        // unit: metre
    addChunk(out, "pHYs", phys.data(), phys.size());
    // Provenance: tEXt chunks keep the parameters that produced the image
    // with the image.  They are pure metadata; any PNG reader ignores them.
    for (int i = 0; i < textCount; ++i) {
        const std::size_t klen = std::strlen(texts[i].key);
        const std::size_t vlen = std::strlen(texts[i].value);
        if (klen == 0 || klen > 79 || vlen == 0)
            continue;
        std::vector<unsigned char> text;
        text.reserve(klen + 1 + vlen);
        text.insert(text.end(), texts[i].key, texts[i].key + klen);
        text.push_back(0);
        text.insert(text.end(), texts[i].value, texts[i].value + vlen);
        addChunk(out, "tEXt", text.data(), text.size());
    }
    addChunk(out, "IDAT", compressed.data(), compressed.size());
    addChunk(out, "IEND", nullptr, 0);

    // Write to a temporary path and rename it into place, so a failed or
    // interrupted write never leaves a truncated PNG at the target path and
    // never destroys the previous image there.
    const std::string tempPath = std::string(path) + ".tmp";
    std::FILE *f = gq_fopen_utf8(tempPath.c_str(), "wb");
    if (!f)
        return GQ_PNG_OPEN_FAILED;
    const bool ok = std::fwrite(out.data(), 1, out.size(), f) == out.size();
    // Buffered writes can fail at close time only, so the close result is
    // part of the answer; a full disk is the usual reason.
    const bool closed = std::fclose(f) == 0;
    if (!ok || !closed) {
        gq_remove_utf8(tempPath.c_str());
        return GQ_PNG_WRITE_FAILED;
    }
    if (!gq_replace_utf8(tempPath.c_str(), path)) {
        gq_remove_utf8(tempPath.c_str());
        return GQ_PNG_WRITE_FAILED;
    }
    return GQ_PNG_OK;
}

extern "C" int gq_write_png_ex(const char *path, const unsigned char *rgba,
                               int width, int height) {
    return writePngCore(path, rgba, width, height, nullptr, 0);
}

extern "C" int gq_write_png_meta(const char *path, const unsigned char *rgba,
                                  int width, int height, const char *const *keys,
                                  const char *const *values, int count) {
    if (!path || !rgba || width <= 0 || height <= 0)
        return GQ_PNG_INVALID_ARGUMENT;
    std::vector<TextChunk> texts;
    if (keys && values && count > 0) {
        texts.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i)
            if (keys[i] && values[i])
                texts.push_back(TextChunk{keys[i], values[i]});
    }
    return writePngCore(path, rgba, width, height,
                        texts.empty() ? nullptr : texts.data(),
                        static_cast<int>(texts.size()));
}

extern "C" int gq_write_png(const char *path, const unsigned char *rgba,
                            int width, int height) {
    return gq_write_png_ex(path, rgba, width, height) == GQ_PNG_OK ? 1 : 0;
}
