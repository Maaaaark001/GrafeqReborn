#include "gqs_export.h"
#include "utf8_io.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace {

std::string be32(std::uint32_t v) {
    std::string s(4, '\0');
    s[0] = char((v >> 24) & 0xff);
    s[1] = char((v >> 16) & 0xff);
    s[2] = char((v >> 8) & 0xff);
    s[3] = char(v & 0xff);
    return s;
}

/* One TLV record: tag, type, big-endian length, payload, NUL terminator.
   The length counts the payload only.  Every record this function returns is
   terminated; object() below strips the terminator of the final child so the
   enclosing record's terminator is the only one, which is how GrafEq stores
   nested objects. */
std::string record(std::uint8_t tag, std::uint8_t type, const std::string &payload) {
    std::string s;
    s.push_back(char(tag));
    s.push_back(char(type));
    s += be32(static_cast<std::uint32_t>(payload.size()));
    s += payload;
    s.push_back('\0');
    return s;
}

/* A GrafEq sub-object: a leading 0 byte, then the child records with the
   trailing terminator of the last child removed (the parent record supplies
   it).  The importer's parseRecords(payload, true) skips that leading byte. */
std::string object(const std::string &terminatedChildren) {
    std::string inner = terminatedChildren;
    if (!inner.empty() && inner.back() == '\0')
        inner.pop_back();
    return std::string(1, '\0') + inner;
}

/* Concatenate sibling records: each already carries its own terminator, so
   adjacent siblings end up separated by exactly one NUL as in GrafEq. */
std::string joinRecords(const std::string &a, const std::string &b) {
    return a + b;
}

/* Inverse of decodeFixed12() in gqs_import.cpp:
     value = sign * (mantissa / 2^64) * 2^exponent
   with the mantissa in [2^63, 2^64).  Writing a = f * 2^k with f in
   [0.5, 1) (std::frexp) gives k = exponent and mantissa = a * 2^(64-k). */
bool encodeFixed12(double value, std::string &out) {
    out.assign(12, '\0');
    if (!std::isfinite(value))
        return false;
    if (value == 0.0)
        return true;
    const bool negative = value < 0.0;
    const double a = std::fabs(value);
    int exponent = 0;
    (void)std::frexp(a, &exponent); // a = f * 2^exponent
    // The mantissa is in [2^63, 2^64), which does not fit in a signed
    // long long, so convert the double directly to uint64_t (values in that
    // range are exactly representable).
    std::uint64_t mantissa =
        static_cast<std::uint64_t>(std::ldexp(a, 64 - exponent));
    if (mantissa < (std::uint64_t(1) << 63)) {
        // Rounding can fall just below the range; bump the exponent.
        ++exponent;
        mantissa = static_cast<std::uint64_t>(std::ldexp(a, 64 - exponent));
    }
    // The on-disk format stores a four-bit two's-complement exponent; the
    // 0x20 bit of the flag byte marks a negative exponent.  Clamping here
    // would silently change the number (a view of 1000 would reload as 125),
    // so report the value as unrepresentable and let the caller fail.
    if (exponent < -8 || exponent > 7)
        return false;
    std::string s(12, '\0');
    if (negative)
        s[0] = char(std::uint8_t(0x40));
    if (exponent < 0)
        s[0] = char(std::uint8_t(static_cast<unsigned char>(s[0]) | 0x20));
    s[3] = char(std::uint8_t(exponent & 0x0f));
    for (int i = 0; i < 8; ++i)
        s[4 + i] = char(std::uint8_t((mantissa >> (56 - 8 * i)) & 0xff));
    out = s;
    return true;
}

bool encodeRange24(double lo, double hi, std::string &out) {
    std::string a, b;
    if (!encodeFixed12(lo, a) || !encodeFixed12(hi, b))
        return false;
    out = a + b;
    return true;
}

/* Classic GrafEq stores a bound as a 12-byte float with a four-bit
   exponent, so only about 0.002..128 in magnitude is representable.  A view
   zoomed past that still needs a file: clamp the bounds into the representable
   window, keeping lo < hi, and rely on the extra JSON record for the exact
   numbers when this program reads the file back. */
double clampRepresentableBound(double v, double loLimit, double hiLimit) {
    if (v == 0.0)
        return 0.0;
    if (v > 0.0)
        return std::min(std::max(v, loLimit), hiLimit);
    return -std::min(std::max(-v, loLimit), hiLimit);
}

bool encodeRangeOrFallback(double lo, double hi, std::string &out) {
    if (encodeRange24(lo, hi, out))
        return true;
    if (!std::isfinite(lo) || !std::isfinite(hi) || !(lo < hi))
        return false;
    const double loLimit = std::ldexp(1.0, -9); // 0.001953125
    const double hiLimit = std::nextafter(128.0, 0.0);
    double a = clampRepresentableBound(lo, loLimit, hiLimit);
    double b = clampRepresentableBound(hi, loLimit, hiLimit);
    if (!(a < b)) {
        if (b <= 0.0) {
            a = -hiLimit;
            b = -loLimit;
        } else {
            a = loLimit;
            b = hiLimit;
        }
    }
    return encodeRange24(a, b, out);
}

/* Colours are three big-endian 16-bit channels whose high byte is the 8-bit
   RGB component; the importer reads bytes 0/2/4.  GrafEq writes both bytes of
   each channel, so duplicate the component. */
std::string encodeColor6(unsigned char r, unsigned char g, unsigned char b) {
    std::string s(6, '\0');
    s[0] = char(r);
    s[1] = char(r);
    s[2] = char(g);
    s[3] = char(g);
    s[4] = char(b);
    s[5] = char(b);
    return s;
}

/* GrafEq expression text.  Every substitution here is the exact inverse of a
   rule in decodeGrafEqText()/normalizeRelationInput(). */
std::string encodeExpressionText(const std::string &expression) {
    std::string out = "$f24$";
    for (char c : expression) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u == '*')
            out.push_back(char(0xab)); // importer maps 0xAB back to '*'
        else if (u == '\t')
            out.push_back(char(0x09)); // conjunct separator
        else
            out.push_back(c);
    }
    out.push_back(char(0x1b)); // end marker
    return out;
}

/* Replace `&&` / ` and ` with GrafEq's \t conjunct separator.  The word form
   only counts when it stands alone between non-identifier characters, so an
   identifier or literal that happens to contain " and " is left untouched. */
std::string joinConjuncts(const std::string &expression) {
    std::string joined;
    joined.reserve(expression.size());
    const std::size_t n = expression.size();
    const auto isIdent = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_';
    };
    for (std::size_t i = 0; i < n;) {
        if (i + 1 < n && expression[i] == '&' && expression[i + 1] == '&') {
            joined.push_back('\t');
            i += 2;
            continue;
        }
        if (expression.compare(i, 5, " and ") == 0) {
            const bool beforeOk =
                i == 0 || !isIdent(static_cast<unsigned char>(expression[i - 1]));
            const bool afterOk =
                i + 5 >= n ||
                !isIdent(static_cast<unsigned char>(expression[i + 5]));
            if (beforeOk && afterOk) {
                joined.push_back('\t');
                i += 5;
                continue;
            }
        }
        joined.push_back(expression[i]);
        ++i;
    }
    return joined;
}

/* Per-relation formatting/geometry sub-objects.  The importer ignores them,
   but GrafEq expects them, so a fixed set copied from the example files is
   written to keep the file loadable by the original application. */
std::string relationStyleSubObject() {
    std::string inner = record(1, 9, std::string{char(0), char(0x0b), char(0), char(0x2f)});
    inner = joinRecords(inner,
                        record(2, 9, std::string{char(0), char(0xff), char(0), char(0x3c)}));
    inner = joinRecords(inner, record(3, 3, std::string{char(1)}));
    inner = joinRecords(inner, record(4, 3, std::string{char(0)}));
    return object(record(1, 2, object(inner)));
}

std::string relationExtraSubObject() {
    std::string style = record(3, 3, std::string{char(0)});
    style = joinRecords(style, record(4, 3, std::string{char(0)}));
    std::string inner = record(1, 2, object(style));
    inner = joinRecords(inner, record(2, 3, std::string{char(0)}));
    inner = joinRecords(inner, record(3, 4, std::string{char(0), char(0x12)}));
    std::string fill = record(1, 6, std::string{char(0xff), char(0xff), char(0xff),
                                                char(0xff), char(0xaa), char(0xaa)});
    fill = joinRecords(fill, record(2, 7, std::string{char(0), char(0x15)}));
    inner = joinRecords(inner, record(4, 2, object(fill)));
    return object(inner);
}

} // namespace

bool exportGqsFile(const std::string &path,
                   const std::vector<GqsRelation> &relations,
                   const GqsView &view,
                   std::string *error) {
    if (relations.empty()) {
        if (error)
            *error = "No relations to export";
        return false;
    }

    std::string xRange, yRange;
    if (!encodeRangeOrFallback(view.xmin, view.xmax, xRange) ||
        !encodeRangeOrFallback(view.ymin, view.ymax, yRange)) {
        if (error)
            *error = "View range cannot be represented in the .gqs format "
                     "(each bound must be 0 or about 0.002 to 128 in magnitude)";
        return false;
    }

    std::string body;

    for (std::size_t i = 0; i < relations.size(); ++i) {
        const GqsRelation &rel = relations[i];
        std::string inner = record(1, 5, rel.name);
        inner = joinRecords(
            inner,
            record(2, 5, encodeExpressionText(joinConjuncts(rel.expression))));
        inner = joinRecords(inner, record(3, 3, std::string{char(rel.active ? 1 : 0)}));
        const unsigned char r = rel.hasColor ? rel.red : 0;
        const unsigned char g = rel.hasColor ? rel.green : 0;
        const unsigned char b = rel.hasColor ? rel.blue : 0;
        std::string color = record(1, 6, encodeColor6(r, g, b));
        color = joinRecords(color, record(2, 7, std::string{char(0), char(1)}));
        inner = joinRecords(inner, record(4, 2, object(color)));
        inner = joinRecords(inner, record(5, 2, relationStyleSubObject()));
        inner = joinRecords(inner, record(6, 2, relationExtraSubObject()));
        body += record(1, 2, object(inner));
    }

    {
        // GrafEq nests the view's axes inside a tag1/type2 "view kind" object;
        // the axis ranges live in its tag2 (domain) and tag3 (range) children.
        std::string axes = record(1, 13, std::string{char(1)});
        std::string xAxis = record(1, 12, xRange);
        xAxis = joinRecords(xAxis, record(2, 4, std::string{char(0), char('x')}));
        std::string yAxis = record(1, 12, yRange);
        yAxis = joinRecords(yAxis, record(2, 4, std::string{char(0), char('y')}));
        axes = joinRecords(axes, record(2, 2, object(xAxis)));
        axes = joinRecords(axes, record(3, 2, object(yAxis)));
        std::string polar = record(1, 13, std::string{char(2)});
        polar = joinRecords(polar, record(2, 4, std::string{char(0), char('r')}));
        polar = joinRecords(polar, record(3, 4, std::string{char(0), char(0xf1)}));
        axes = joinRecords(axes, record(4, 2, object(polar)));
        std::string extents = record(1, 4, std::string{char(1), char(0xc0)});
        extents = joinRecords(extents, record(2, 4, std::string{char(1), char(0xc0)}));
        extents = joinRecords(extents, record(3, 4, std::string{char(0), char(6)}));
        extents = joinRecords(extents, record(4, 12, xRange));
        extents = joinRecords(extents, record(5, 12, yRange));
        extents = joinRecords(extents, record(6, 3, std::string{char(1)}));
        extents = joinRecords(extents, record(7, 3, std::string{char(1)}));
        axes = joinRecords(axes, record(5, 2, object(extents)));
        std::string page = record(1, 4, std::string{char(1), char(0xcd)});
        page = joinRecords(page, record(2, 4, std::string{char(1), char(0xcd)}));
        axes = joinRecords(axes, record(6, 2, object(page)));

        std::string viewInner = record(1, 2, object(axes));
        viewInner = joinRecords(viewInner, record(2, 5, "View #1"));
        std::string state = record(1, 9, std::string{char(0), char(0x25), char(0), char(0x53)});
        state = joinRecords(state, record(2, 9, std::string{char(1), char(0xc2), char(1), char(0xd7)}));
        state = joinRecords(state, record(3, 3, std::string{char(1)}));
        state = joinRecords(state, record(4, 3, std::string{char(0)}));
        viewInner = joinRecords(viewInner, record(3, 2, object(state)));
        viewInner = joinRecords(viewInner, record(4, 3, std::string{char(1)}));
        std::string display = record(1, 8, std::string{char(0), char(0x7f), char(3), char(0xff)});
        display = joinRecords(display, record(2, 13, std::string{char(0)}));
        display = joinRecords(display, record(3, 13, std::string{char(1)}));
        display = joinRecords(display, record(4, 13, std::string{char(10)}));
        display = joinRecords(display, record(5, 6, encodeColor6(255, 255, 255)));
        display = joinRecords(display, record(6, 6, encodeColor6(0, 0, 0)));
        display = joinRecords(display, record(7, 3, std::string{char(0)}));
        viewInner = joinRecords(viewInner, record(5, 2, object(display)));
        viewInner = joinRecords(viewInner, record(6, 2, object(record(1, 2, std::string()))));
        viewInner = joinRecords(viewInner, record(8, 6,
                                                 encodeColor6(view.hasBackground ? view.backgroundRed : 255,
                                                              view.hasBackground ? view.backgroundGreen : 255,
                                                              view.hasBackground ? view.backgroundBlue : 255)));
        viewInner = joinRecords(viewInner, record(9, 6, encodeColor6(255, 255, 255)));
        viewInner = joinRecords(viewInner, record(10, 3, std::string{char(1)}));
        if (view.blendColors)
            viewInner = joinRecords(viewInner, record(11, 3, std::string{char(1)}));
        if (!view.extraJson.empty())
            viewInner = joinRecords(viewInner, record(15, 5, view.extraJson));
        body += record(3, 2, object(viewInner));
    }

    /* Header: four NUL-terminated strings plus a final empty string.  A string
       literal would stop at the first NUL, so use an explicit byte array. */
    static const char kHeader[] = "GrafEq\0Graph\0GrafEq 2.04\0GrafEq 2.05b\0\0";
    const std::string header(kHeader, sizeof(kHeader) - 1);

    std::string fileData;
    fileData.reserve(header.size() + body.size());
    fileData += header;
    fileData += body;
    if (!gq_write_file_atomic_utf8(path.c_str(), fileData.data(),
                                   fileData.size())) {
        if (error)
            *error = "Cannot write file: " + path;
        return false;
    }
    return true;
}
