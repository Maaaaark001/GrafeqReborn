#include "mini_json.h"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

void check(bool cond, const char *name) {
    if (cond)
        std::printf("ok    %s\n", name);
    else {
        std::printf("FAIL  %s\n", name);
        ++failures;
    }
}

bool parses(const std::string &text, mj::Value *out = nullptr,
            std::string *error = nullptr) {
    mj::Value value;
    std::string localError;
    const bool ok = mj::parse(text, value, &localError);
    if (out)
        *out = std::move(value);
    if (error)
        *error = localError;
    return ok;
}

} // namespace

int main() {
    mj::Value value;
    check(parses("{\"s\":\"\\uD83D\\uDE00\"}", &value) &&
              value.find("s") &&
              value.find("s")->string == "\xF0\x9F\x98\x80",
          "surrogate pair decodes to one UTF-8 code point");
    check(parses("\"\\u00E9\"", &value) &&
              value.string == "\xC3\xA9",
          "BMP escape decodes correctly");

    std::string error;
    check(!parses("\"\\uD83D\"", nullptr, &error) &&
              error.find("surrogate") != std::string::npos,
          "lone high surrogate is rejected");
    check(!parses("\"\\uDE00\"", nullptr, &error) &&
              error.find("surrogate") != std::string::npos,
          "lone low surrogate is rejected");
    check(!parses("\"\\u0000\"", nullptr, &error) &&
              error.find("NUL") != std::string::npos,
          "escaped NUL is rejected");
    std::string raw = "\"a";
    raw.push_back('\0');
    raw += "b\"";
    check(!parses(raw, nullptr, &error) && error.find("NUL") != std::string::npos,
          "raw NUL is rejected");

    std::string deep(200, '[');
    deep += "0";
    deep += std::string(200, ']');
    check(!parses(deep, nullptr, &error) &&
              error.find("nesting too deep") != std::string::npos,
          "deeply nested arrays are rejected");

    std::string shallow(64, '[');
    shallow += "0";
    shallow += std::string(64, ']');
    check(parses(shallow), "ordinary nesting is accepted");

    return failures == 0 ? 0 : 1;
}
