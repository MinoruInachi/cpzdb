// SPDX-License-Identifier: MIT
#include "json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace cpzdb {

namespace {

const Json &null_json()
{
    static const Json value;
    return value;
}

const std::string &empty_string()
{
    static const std::string value;
    return value;
}

void append_utf8(std::string &out, unsigned cp)
{
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

void dump_string(std::string &out, const std::string &s)
{
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    out += '"';
}

class Parser
{
public:
    explicit Parser(const std::string &text) : s_(text) {}

    bool parse(Json &out, std::string *error)
    {
        skip_ws();
        if (!value(out, 0)) {
            if (error) *error = error_ + " at " + std::to_string(pos_);
            return false;
        }
        skip_ws();
        if (pos_ != s_.size()) {
            if (error) *error = "trailing data at " + std::to_string(pos_);
            return false;
        }
        return true;
    }

private:
    bool fail(const char *message)
    {
        error_ = message;
        return false;
    }

    void skip_ws()
    {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\n' || s_[pos_] == '\r' || s_[pos_] == '\t'))
            ++pos_;
    }

    bool literal(const char *word)
    {
        size_t n = 0;
        while (word[n]) ++n;
        if (s_.compare(pos_, n, word) != 0) return false;
        pos_ += n;
        return true;
    }

    bool hex4(unsigned &value)
    {
        if (pos_ + 4 > s_.size()) return false;
        value = 0;
        for (int i = 0; i < 4; ++i) {
            char c = s_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= c - '0';
            else if (c >= 'a' && c <= 'f') value |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') value |= c - 'A' + 10;
            else return false;
        }
        return true;
    }

    bool string(std::string &out)
    {
        if (s_[pos_] != '"') return fail("expected string");
        ++pos_;
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= s_.size()) break;
            char e = s_[pos_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned cp;
                if (!hex4(cp)) return fail("bad \\u escape");
                if (cp >= 0xD800 && cp < 0xDC00 && pos_ + 6 <= s_.size() && s_[pos_] == '\\' &&
                    s_[pos_ + 1] == 'u') {
                    pos_ += 2;
                    unsigned low;
                    if (!hex4(low)) return fail("bad \\u escape");
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                }
                append_utf8(out, cp);
                break;
            }
            default: return fail("bad escape");
            }
        }
        return fail("unterminated string");
    }

    bool value(Json &out, int depth)
    {
        if (depth > 64) return fail("too deep");
        if (pos_ >= s_.size()) return fail("unexpected end");
        char c = s_[pos_];
        if (c == '{') {
            ++pos_;
            out = Json::object();
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            while (true) {
                skip_ws();
                if (pos_ >= s_.size()) return fail("unexpected end");
                std::string key;
                if (!string(key)) return false;
                skip_ws();
                if (pos_ >= s_.size() || s_[pos_] != ':') return fail("expected ':'");
                ++pos_;
                skip_ws();
                Json member;
                if (!value(member, depth + 1)) return false;
                out.set(key, std::move(member));
                skip_ws();
                if (pos_ >= s_.size()) return fail("unexpected end");
                if (s_[pos_] == ',') { ++pos_; continue; }
                if (s_[pos_] == '}') { ++pos_; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            ++pos_;
            out = Json::array();
            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            while (true) {
                skip_ws();
                Json item;
                if (!value(item, depth + 1)) return false;
                out.push(std::move(item));
                skip_ws();
                if (pos_ >= s_.size()) return fail("unexpected end");
                if (s_[pos_] == ',') { ++pos_; continue; }
                if (s_[pos_] == ']') { ++pos_; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            std::string text;
            if (!string(text)) return false;
            out = Json(std::move(text));
            return true;
        }
        if (literal("true")) { out = Json(true); return true; }
        if (literal("false")) { out = Json(false); return true; }
        if (literal("null")) { out = Json(); return true; }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char *begin = s_.c_str() + pos_;
            char *end = nullptr;
            double number = std::strtod(begin, &end);
            if (end == begin) return fail("bad number");
            pos_ += static_cast<size_t>(end - begin);
            out = Json(number);
            return true;
        }
        return fail("unexpected character");
    }

    const std::string &s_;
    size_t pos_ = 0;
    std::string error_;
};

} // namespace

const std::string &Json::as_string() const
{
    return type_ == Type::String ? string_ : empty_string();
}

void Json::push(Json value)
{
    if (type_ != Type::Array) {
        *this = array();
    }
    items_.push_back(std::move(value));
}

const Json &Json::at(size_t index) const
{
    if (type_ != Type::Array || index >= items_.size()) return null_json();
    return items_[index];
}

void Json::set(const std::string &key, Json value)
{
    if (type_ != Type::Object) *this = object();
    for (auto &member : members_) {
        if (member.first == key) {
            member.second = std::move(value);
            return;
        }
    }
    members_.emplace_back(key, std::move(value));
}

const Json &Json::get(const std::string &key) const
{
    if (type_ != Type::Object) return null_json();
    for (const auto &member : members_)
        if (member.first == key) return member.second;
    return null_json();
}

bool Json::has(const std::string &key) const
{
    if (type_ != Type::Object) return false;
    for (const auto &member : members_)
        if (member.first == key) return true;
    return false;
}

std::string Json::dump(int indent) const
{
    std::string out;
    dump_to(out, indent, 0);
    out += '\n';
    return out;
}

void Json::dump_to(std::string &out, int indent, int depth) const
{
    auto newline = [&](int d) {
        if (indent <= 0) return;
        out += '\n';
        out.append(static_cast<size_t>(d * indent), ' ');
    };
    switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Number: {
        char buf[32];
        if (std::isfinite(number_) && number_ == std::floor(number_) && std::fabs(number_) < 1e15)
            std::snprintf(buf, sizeof(buf), "%.0f", number_);
        else
            std::snprintf(buf, sizeof(buf), "%.17g", number_);
        out += buf;
        break;
    }
    case Type::String: dump_string(out, string_); break;
    case Type::Array: {
        // 文字列/数値だけの配列は 1 行にまとめて読みやすくする
        bool flat = true;
        for (const auto &item : items_)
            if (item.is_array() || item.is_object()) flat = false;
        out += '[';
        for (size_t i = 0; i < items_.size(); ++i) {
            if (i) out += flat ? ", " : ",";
            if (!flat) newline(depth + 1);
            items_[i].dump_to(out, indent, depth + 1);
        }
        if (!flat && !items_.empty()) newline(depth);
        out += ']';
        break;
    }
    case Type::Object: {
        out += '{';
        for (size_t i = 0; i < members_.size(); ++i) {
            if (i) out += ',';
            newline(depth + 1);
            dump_string(out, members_[i].first);
            out += indent > 0 ? ": " : ":";
            members_[i].second.dump_to(out, indent, depth + 1);
        }
        if (!members_.empty()) newline(depth);
        out += '}';
        break;
    }
    }
}

bool Json::parse(const std::string &text, Json &out, std::string *error)
{
    Parser parser(text);
    Json result;
    if (!parser.parse(result, error)) return false;
    out = std::move(result);
    return true;
}

} // namespace cpzdb
