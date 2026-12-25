#include "relation_utils.h"

#include "gq_c.h"

#include <regex>

namespace gu {

namespace {

std::string replaceWord(std::string text, const std::string &word,
                        const std::string &replacement) {
    const std::regex rx("\\b" + word + "\\b", std::regex::icase);
    return std::regex_replace(text, rx, replacement);
}

void replaceAll(std::string &s, const std::string &from, const std::string &to) {
    if (from.empty())
        return;
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

} // namespace

std::string normalizeRelationInput(const std::string &input) {
    std::string s = input;
    replaceAll(s, "\xCF\x80", "pi");       // U+03C0
    replaceAll(s, "\xCE\xB8", "theta");    // U+03B8
    replaceAll(s, "\xE2\x88\x9A", "sqrt"); // U+221A
    replaceAll(s, "\xE2\x89\xA4", "<=");
    replaceAll(s, "\xE2\x89\xA5", ">=");
    replaceAll(s, "\xE2\x89\xA0", "!=");
    replaceAll(s, "\xE2\x88\x92", "-");
    replaceAll(s, "\xC3\x97", "*");
    replaceAll(s, "\xC3\xB7", "/");
    replaceAll(s, "\xE2\x88\xA7", "&&");
    replaceAll(s, "\xE2\x88\xA8", "||");
    replaceAll(s, "\xC2\xAC", "!");
    replaceAll(s, "\xE2\x89\x88", "=");

    s = replaceWord(s, "and", "&&");
    s = replaceWord(s, "or", "||");
    s = replaceWord(s, "not", "!");

    // Do not rewrite implicit function arguments here.  The core parser
    // already distinguishes sin(pi*x), sin(2x), sin(x)cos(x) and
    // sin(pi/2*sqrt(...)) correctly.  In particular, rewriting "sinpi"
    // unconditionally to "sin(pi)" corrupts the "sinpi/2sqrt(...)"
    // notation used by Fourscribed Moons.
    s = std::regex_replace(s, std::regex("\\s+"), " ");
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    std::size_t start = 0;
    while (start < s.size() && s[start] == ' ')
        ++start;
    return s.substr(start);
}

int relationPolarPreference(const std::string &input) {
    // Digits are separators because implicit products such as 3r, 2theta
    // and sin2x must still read as "uses r".  Letters are not separators (sqrt/arc/gamma must
    // not be mistaken for the variable r).
    const std::regex cart("(^|[^A-Za-z])(x|y)([^A-Za-z]|$)");
    const std::regex polar("theta|(^|[^A-Za-z])r([^A-Za-z]|$)");
    const bool hasCart = std::regex_search(input, cart);
    const bool hasPolar = std::regex_search(input, polar);
    if (hasCart)
        return 0;
    if (hasPolar)
        return 1;
    return -1;
}

bool validateRelation(const std::string &input, std::string *normalized,
                      std::string *error, std::string *type) {
    const std::string cleaned = normalizeRelationInput(input);
    char errBuf[512] = {};
    char typeBuf[64] = {};
    if (!gq_parse(cleaned.c_str(), errBuf, int(sizeof(errBuf)),
                  typeBuf, int(sizeof(typeBuf)))) {
        if (error)
            *error = errBuf;
        return false;
    }
    if (normalized)
        *normalized = cleaned;
    if (type)
        *type = typeBuf;
    if (error)
        error->clear();
    return true;
}

} // namespace gu
