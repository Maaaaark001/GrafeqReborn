#include "gqs_import.h"

#include "relation_utils.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace {

struct Tlv {
    std::uint8_t tag = 0;
    std::uint8_t type = 0;
    std::string data;
};

std::uint32_t readBe32(const std::string &data, std::size_t offset) {
    const auto *p = reinterpret_cast<const unsigned char *>(data.data() + offset);
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
           (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
}

std::vector<Tlv> parseRecords(const std::string &data, bool skipPrefix) {
    std::vector<Tlv> out;
    std::size_t off = 0;
    if (skipPrefix && !data.empty() && data[0] == '\0')
        off = 1;
    while (off + 6 <= data.size()) {
        Tlv item;
        item.tag = static_cast<std::uint8_t>(data[off]);
        item.type = static_cast<std::uint8_t>(data[off + 1]);
        const std::uint32_t len = readBe32(data, off + 2);
        if (len > data.size() - off - 6)
            break;
        item.data = data.substr(off + 6, len);
        out.push_back(std::move(item));
        off += 6 + len;
        // GrafEq ends a record with one NUL, but when records are nested the
        // last child shares the parent's terminator, so a run of NULs can
        // appear between siblings.  Skipping the whole run keeps the reader
        // aligned with both layouts.
        while (off < data.size() && data[off] == '\0')
            ++off;
    }
    return out;
}

std::string trim(std::string s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' ||
                     s[b - 1] == '\r' || s[b - 1] == '\n'))
        --b;
    return s.substr(a, b - a);
}

bool decodeFixed12(const std::string &data, std::size_t offset, double *value) {
    if (offset + 12 > data.size())
        return false;
    const auto *p = reinterpret_cast<const unsigned char *>(data.data() + offset);
    const bool negative = (p[0] & 0x40) != 0;
    // The 0x20 bit of p[0] marks a negative exponent; in that case p[3] holds
    // a four-bit two's-complement value in its low nibble (0x0E -> -2,
    // 0x0B -> -5).  Otherwise p[3] is the full unsigned exponent byte, which
    // covers the large view ranges in the JT and Happy enumerations
    // (0x13 -> 485546..485551, 0x18 -> 13299369..13299375).  Treating p[3] as
    // a signed byte in every case turned values below 1/64 into huge numbers.
    const bool negativeExponent = (p[0] & 0x20) != 0;
    int exponent;
    if (negativeExponent) {
        const int rawExponent = static_cast<int>(p[3] & 0x0f);
        exponent = (rawExponent & 0x08) ? rawExponent - 16 : rawExponent;
    } else {
        exponent = static_cast<int>(p[3]);
    }
    std::uint64_t mantissa = 0;
    for (int i = 4; i < 12; ++i)
        mantissa = (mantissa << 8) | p[i];
    const double fraction = double(mantissa) / 18446744073709551616.0;
    double v = std::ldexp(fraction, exponent);
    if (negative)
        v = -v;
    if (!std::isfinite(v))
        return false;
    *value = v;
    return true;
}

bool decodeRange24(const std::string &data, double *lo, double *hi) {
    return data.size() == 24 &&
           decodeFixed12(data, 0, lo) &&
           decodeFixed12(data, 12, hi) &&
           *lo != *hi;
}

void parseView(const std::string &payload, GqsView *view) {
    if (!view || payload.size() < 2)
        return;
    const std::vector<Tlv> level1 = parseRecords(payload, true);
    for (const Tlv &l1 : level1) {
        if (l1.tag == 8 && l1.type == 6 && l1.data.size() >= 6) {
            const auto *p = reinterpret_cast<const unsigned char *>(l1.data.data());
            view->backgroundRed = p[0];
            view->backgroundGreen = p[2];
            view->backgroundBlue = p[4];
            view->hasBackground = true;
            continue;
        }
        if (l1.tag == 11 && l1.type == 3 && !l1.data.empty())
            view->blendColors = l1.data[0] != 0;
        if (l1.tag == 15 && l1.type == 5) {
            view->extraJson = l1.data;
            continue;
        }
        if (l1.tag != 1 || l1.type != 2)
            continue;
        const std::vector<Tlv> fields = parseRecords(l1.data, true);
        for (const Tlv &axis : fields) {
            if (axis.type != 2 || (axis.tag != 2 && axis.tag != 3))
                continue;
            const std::vector<Tlv> inner = parseRecords(axis.data, true);
            for (const Tlv &item : inner) {
                if (item.tag == 1 && item.type == 12) {
                    double lo = 0.0, hi = 0.0;
                    if (decodeRange24(item.data, &lo, &hi)) {
                        if (axis.tag == 2) {
                            view->xmin = lo;
                            view->xmax = hi;
                        } else {
                            view->ymin = lo;
                            view->ymax = hi;
                        }
                    }
                }
            }
        }
    }
    view->present = view->xmin < view->xmax && view->ymin < view->ymax;
}

} // namespace

std::vector<GqsRelation> importGqsFile(const std::string &path, std::string *error,
                                       GqsView *view) {
    const std::filesystem::path fsPath(
        std::u8string(reinterpret_cast<const char8_t *>(path.data()), path.size()));
    // A corrupt or hostile file must not be slurped whole: refuse anything
    // past a sane ceiling before allocating the byte buffer.
    constexpr std::uintmax_t kMaxGqsBytes = 64u * 1024u * 1024u;
    std::error_code sizeError;
    const std::uintmax_t fileSize = std::filesystem::file_size(fsPath, sizeError);
    if (!sizeError && fileSize > kMaxGqsBytes) {
        if (error)
            *error = "GrafEq graph file is too large (limit 64 MiB)";
        return {};
    }
    std::ifstream f(fsPath, std::ios::binary);
    if (!f) {
        if (error)
            *error = "Cannot open file: " + path;
        return {};
    }
    std::string bytes((std::istreambuf_iterator<char>(f)),
                      std::istreambuf_iterator<char>());
    if (bytes.size() < 16 || bytes.compare(0, 6, "GrafEq") != 0) {
        if (error)
            *error = "Not a GrafEq graph file";
        return {};
    }
    std::size_t pos = 0;
    while (pos < bytes.size()) {
        const std::size_t nul = bytes.find('\0', pos);
        if (nul == std::string::npos) {
            if (error)
                *error = "Truncated GrafEq header";
            return {};
        }
        pos = nul + 1;
        if (pos < bytes.size() && bytes[pos] == '\0') {
            ++pos;
            break;
        }
    }
    const std::string stream = bytes.substr(pos);
    const std::vector<Tlv> records = parseRecords(stream, false);
    std::vector<GqsRelation> relations;
    for (const Tlv &record : records) {
        if (record.tag == 3 && record.type == 2) {
            parseView(record.data, view);
            continue;
        }
        if (record.tag != 1 || record.type != 2)
            continue;
        const std::vector<Tlv> fields = parseRecords(record.data, true);
        std::string name;
        std::string expression;
        GqsRelation rel;
        for (const Tlv &field : fields) {
            if (field.tag == 1 && field.type == 5)
                name = trim(field.data);
            else if (field.tag == 2 && field.type == 5)
                expression = trim(gu::decodeGrafEqText(field.data));
            else if (field.tag == 3 && field.type == 3 && !field.data.empty())
                rel.active = field.data[0] != 0;
            else if (field.tag == 4 && field.type == 2) {
                const std::vector<Tlv> color = parseRecords(field.data, true);
                for (const Tlv &item : color) {
                    if (item.tag == 1 && item.type == 6 && item.data.size() >= 6) {
                        // The palette stores 3 x big-endian 16-bit channels;
                        // the high bytes are the 8-bit RGB used for display.
                        const auto *p = reinterpret_cast<const unsigned char *>(
                            item.data.data());
                        rel.red = p[0];
                        rel.green = p[2];
                        rel.blue = p[4];
                        rel.hasColor = true;
                    }
                }
            }
        }
        if (!expression.empty()) {
            rel.name = name.empty() ? "Relation" : name;
            rel.expression = expression;
            relations.push_back(std::move(rel));
        }
    }
    if (relations.empty()) {
        if (error)
            *error = "No relation records found in the GrafEq file";
        return {};
    }
    return relations;
}
