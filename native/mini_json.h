#pragma once

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace mj {

struct Value {
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type = Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    const Value *find(const std::string &key) const {
        for (const auto &kv : object)
            if (kv.first == key)
                return &kv.second;
        return nullptr;
    }
    bool isObject() const { return type == Object; }
    bool isArray() const { return type == Array; }
    bool isString() const { return type == String; }
    bool isNumber() const { return type == Number; }
    bool isBool() const { return type == Bool; }
};

class Parser {
public:
    explicit Parser(const std::string &text) : text_(text) {}

    bool parse(Value &out, std::string *error = nullptr) {
        skip();
        if (!value(out)) {
            if (error)
                *error = error_ + " at byte " + std::to_string(pos_);
            return false;
        }
        skip();
        if (pos_ != text_.size()) {
            if (error)
                *error = "trailing characters at byte " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    const std::string &text_;
    std::size_t pos_ = 0;
    int depth_ = 0;
    std::string error_;

    static constexpr int kMaxDepth = 128;

    void skip() {
        while (pos_ < text_.size() &&
               (text_[pos_] == ' ' || text_[pos_] == '\t' ||
                text_[pos_] == '\r' || text_[pos_] == '\n'))
            ++pos_;
    }

    bool fail(const char *msg) {
        error_ = msg;
        return false;
    }

    bool value(Value &out) {
        skip();
        if (pos_ >= text_.size())
            return fail("unexpected end of JSON");
        const char c = text_[pos_];
        if (c == '{' || c == '[') {
            if (depth_ >= kMaxDepth)
                return fail("nesting too deep");
            ++depth_;
            const bool ok = (c == '{') ? object(out) : array(out);
            --depth_;
            return ok;
        }
        if (c == '"') {
            out = Value{};
            out.type = Value::String;
            return string(out.string);
        }
        if (c == 't' && text_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out = Value{};
            out.type = Value::Bool;
            out.boolean = true;
            return true;
        }
        if (c == 'f' && text_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out = Value{};
            out.type = Value::Bool;
            return true;
        }
        if (c == 'n' && text_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out = Value{};
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            const char *start = text_.c_str() + pos_;
            char *end = nullptr;
            errno = 0;
            const double d = std::strtod(start, &end);
            if (end == start || errno == ERANGE)
                return fail("invalid number");
            pos_ = static_cast<std::size_t>(end - text_.c_str());
            out = Value{};
            out.type = Value::Number;
            out.number = d;
            return true;
        }
        return fail("unexpected character");
    }

    bool string(std::string &out) {
        if (text_[pos_] != '"')
            return fail("expected string");
        ++pos_;
        out.clear();
        while (pos_ < text_.size()) {
            const unsigned char c = static_cast<unsigned char>(text_[pos_++]);
            if (c == '"')
                return true;
            if (c == '\\') {
                if (pos_ >= text_.size())
                    return fail("truncated escape");
                const char e = text_[pos_++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > text_.size())
                        return fail("truncated unicode escape");
                    unsigned code = 0;
                    auto readHex4 = [&](unsigned &value) {
                        if (pos_ + 4 > text_.size())
                            return false;
                        value = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = text_[pos_++];
                            value <<= 4;
                            if (h >= '0' && h <= '9') value |= unsigned(h - '0');
                            else if (h >= 'a' && h <= 'f') value |= unsigned(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') value |= unsigned(h - 'A' + 10);
                            else return false;
                        }
                        return true;
                    };
                    if (!readHex4(code))
                        return fail("bad unicode escape");
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        if (pos_ + 6 > text_.size() || text_[pos_] != '\\' ||
                            text_[pos_ + 1] != 'u')
                            return fail("unpaired high surrogate");
                        pos_ += 2;
                        unsigned low = 0;
                        if (!readHex4(low))
                            return fail("bad unicode escape");
                        if (low < 0xDC00 || low > 0xDFFF)
                            return fail("unpaired high surrogate");
                        code = 0x10000 + ((code - 0xD800) << 10) +
                               (low - 0xDC00);
                    } else if (code >= 0xDC00 && code <= 0xDFFF) {
                        return fail("unpaired low surrogate");
                    }
                    if (code == 0)
                        return fail("NUL character in string");
                    if (code < 0x80) {
                        out.push_back(char(code));
                    } else if (code < 0x800) {
                        out.push_back(char(0xC0 | (code >> 6)));
                        out.push_back(char(0x80 | (code & 0x3F)));
                    } else if (code < 0x10000) {
                        out.push_back(char(0xE0 | (code >> 12)));
                        out.push_back(char(0x80 | ((code >> 6) & 0x3F)));
                        out.push_back(char(0x80 | (code & 0x3F)));
                    } else {
                        out.push_back(char(0xF0 | (code >> 18)));
                        out.push_back(char(0x80 | ((code >> 12) & 0x3F)));
                        out.push_back(char(0x80 | ((code >> 6) & 0x3F)));
                        out.push_back(char(0x80 | (code & 0x3F)));
                    }
                    break;
                }
                default:
                    return fail("unknown escape");
                }
            } else {
                if (c == 0)
                    return fail("NUL character in string");
                out.push_back(char(c));
            }
        }
        return fail("unterminated string");
    }

    bool array(Value &out) {
        ++pos_;
        out = Value{};
        out.type = Value::Array;
        skip();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            Value item;
            if (!value(item))
                return false;
            out.array.push_back(std::move(item));
            skip();
            if (pos_ >= text_.size())
                return fail("unterminated array");
            if (text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (text_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool object(Value &out) {
        ++pos_;
        out = Value{};
        out.type = Value::Object;
        skip();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            skip();
            std::string key;
            if (!string(key))
                return false;
            skip();
            if (pos_ >= text_.size() || text_[pos_] != ':')
                return fail("expected ':'");
            ++pos_;
            Value item;
            if (!value(item))
                return false;
            out.object.emplace_back(std::move(key), std::move(item));
            skip();
            if (pos_ >= text_.size())
                return fail("unterminated object");
            if (text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }
};

inline bool parse(const std::string &text, Value &out, std::string *error = nullptr) {
    Parser p(text);
    return p.parse(out, error);
}

inline std::string quote(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                static const char hex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(hex[c >> 4]);
                out.push_back(hex[c & 15]);
            } else {
                out.push_back(char(c));
            }
        }
    }
    out.push_back('"');
    return out;
}

} // namespace mj
