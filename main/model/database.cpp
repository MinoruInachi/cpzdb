// SPDX-License-Identifier: MIT
#include "database.hpp"

#include "filter.hpp"
#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>

#include <unistd.h>

namespace cpzdb {

// ---- フィールド型 ---------------------------------------------------------

const char *field_type_name(FieldType type)
{
    switch (type) {
    case FieldType::Text: return "Text";
    case FieldType::Number: return "Number";
    case FieldType::Date: return "Date";
    case FieldType::Time: return "Time";
    case FieldType::Check: return "Check";
    case FieldType::Radio: return "Radio";
    case FieldType::Category: return "Category";
    case FieldType::Note: return "Note";
    }
    return "?";
}

const char *field_type_key(FieldType type)
{
    switch (type) {
    case FieldType::Text: return "text";
    case FieldType::Number: return "number";
    case FieldType::Date: return "date";
    case FieldType::Time: return "time";
    case FieldType::Check: return "check";
    case FieldType::Radio: return "radio";
    case FieldType::Category: return "category";
    case FieldType::Note: return "note";
    }
    return "text";
}

bool field_type_from_key(const std::string &key, FieldType &out)
{
    for (FieldType type : all_field_types()) {
        if (key == field_type_key(type)) {
            out = type;
            return true;
        }
    }
    return false;
}

const std::vector<FieldType> &all_field_types()
{
    static const std::vector<FieldType> types = {
        FieldType::Text, FieldType::Number, FieldType::Date, FieldType::Time,
        FieldType::Check, FieldType::Radio, FieldType::Category, FieldType::Note,
    };
    return types;
}

// ---- 文字列 ---------------------------------------------------------------

namespace {

// UTF-8 を 1 文字ずつ読む。不正バイトは 1 バイトを U+FFFD として扱う。
uint32_t decode_utf8(const std::string &s, size_t &i)
{
    const unsigned char c = static_cast<unsigned char>(s[i]);
    int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (len == 0 || i + len > s.size()) {
        ++i;
        return 0xFFFD;
    }
    uint32_t cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
    for (int k = 1; k < len; ++k) {
        const unsigned char cc = static_cast<unsigned char>(s[i + k]);
        if ((cc >> 6) != 2) {
            ++i;
            return 0xFFFD;
        }
        cp = (cp << 6) | (cc & 0x3F);
    }
    i += len;
    return cp;
}

std::vector<uint32_t> to_codepoints(const std::string &s)
{
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) out.push_back(decode_utf8(s, i));
    return out;
}

uint32_t fold(uint32_t cp)
{
    if (cp >= 'A' && cp <= 'Z') return cp + 32;
    if (cp >= 0xFF21 && cp <= 0xFF3A) return cp - 0xFF21 + 'a'; // 全角英大文字
    if (cp >= 0xFF41 && cp <= 0xFF5A) return cp - 0xFF41 + 'a'; // 全角英小文字
    if (cp >= 0xFF10 && cp <= 0xFF19) return cp - 0xFF10 + '0'; // 全角数字
    return cp;
}

int char_width(uint32_t cp)
{
    if (cp < 0x1100) return 1;
    if (cp >= 0xFF61 && cp <= 0xFF9F) return 1; // 半角カナ
    if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
        (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0xFE30 && cp <= 0xFE4F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
        (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x1F300 && cp <= 0x1FAFF) || cp >= 0x20000)
        return 2;
    return 1;
}

// 全角の英数字・記号を半角にする (数値/日付/時刻の入力用)
std::string to_halfwidth(const std::string &s)
{
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const size_t start = i;
        const uint32_t cp = decode_utf8(s, i);
        if (cp >= 0xFF01 && cp <= 0xFF5E) out += static_cast<char>(cp - 0xFF01 + 0x21);
        else if (cp == 0x3000) out += ' ';
        else if (cp == 0x30FC || cp == 0x2212) out += '-'; // 長音記号・マイナス記号
        else out.append(s, start, i - start);
    }
    return out;
}

bool parse_int(const std::string &s, int &out)
{
    if (s.empty() || s.size() > 9) return false;
    int v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    out = v;
    return true;
}

std::vector<std::string> split_any(const std::string &s, const std::string &seps)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (seps.find(c) != std::string::npos) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

bool valid_date(int y, int m, int d)
{
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (y < 1 || y > 9999 || m < 1 || m > 12 || d < 1) return false;
    int max = days[m - 1];
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) max = 29;
    return d <= max;
}

std::tm local_now()
{
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    return tm;
}

std::string format_date(int y, int m, int d)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
    return buf;
}

bool normalize_date(const std::string &input, std::string &out, std::string *error)
{
    std::string s = to_lower_ascii(trim(to_halfwidth(input)));
    std::tm now = local_now();
    if (s == "t" || s == "today" || s == "今日" || s == "きょう") {
        out = format_date(now.tm_year + 1900, now.tm_mon + 1, now.tm_mday);
        return true;
    }
    if ((s[0] == '+' || s[0] == '-') && s.size() > 1) {
        int days;
        if (parse_int(s.substr(1), days)) {
            std::tm tm = now;
            tm.tm_mday += s[0] == '+' ? days : -days;
            tm.tm_hour = 12;
            std::mktime(&tm);
            out = format_date(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
            return true;
        }
    }
    // 年月日の漢字表記を区切りに置き換える
    std::string t;
    for (size_t i = 0; i < s.size();) {
        const size_t start = i;
        const uint32_t cp = decode_utf8(s, i);
        if (cp == 0x5E74 || cp == 0x6708) t += '/'; // 年 月
        else if (cp == 0x65E5) {}                     // 日
        else t.append(s, start, i - start);
    }
    int y = now.tm_year + 1900, m = 0, d = 0;
    std::vector<std::string> parts = split_any(t, "-/. ");
    parts.erase(std::remove(parts.begin(), parts.end(), std::string()), parts.end());
    bool ok = false;
    if (parts.size() == 1 && parts[0].size() == 8) {
        ok = parse_int(parts[0].substr(0, 4), y) && parse_int(parts[0].substr(4, 2), m) &&
             parse_int(parts[0].substr(6, 2), d);
    } else if (parts.size() == 3) {
        ok = parse_int(parts[0], y) && parse_int(parts[1], m) && parse_int(parts[2], d);
        if (ok && parts[0].size() <= 2) y += y < 70 ? 2000 : 1900;
    } else if (parts.size() == 2) {
        ok = parse_int(parts[0], m) && parse_int(parts[1], d);
    }
    if (!ok || !valid_date(y, m, d)) {
        if (error) *error = "Date: e.g. 2026-12-31, 12/31, today, +7";
        return false;
    }
    out = format_date(y, m, d);
    return true;
}

bool normalize_time(const std::string &input, std::string &out, std::string *error)
{
    std::string s = to_lower_ascii(trim(to_halfwidth(input)));
    if (s == "n" || s == "now" || s == "今" || s == "いま") {
        out = now_time_string();
        return true;
    }
    bool pm = false, am = false;
    auto strip_suffix = [&](const char *suffix) {
        const size_t n = std::strlen(suffix);
        if (s.size() >= n && s.compare(s.size() - n, n, suffix) == 0) {
            s = trim(s.substr(0, s.size() - n));
            return true;
        }
        return false;
    };
    if (strip_suffix("pm") || strip_suffix("p")) pm = true;
    else if (strip_suffix("am") || strip_suffix("a")) am = true;
    // 時・分の漢字表記
    std::string t;
    for (size_t i = 0; i < s.size();) {
        const size_t start = i;
        const uint32_t cp = decode_utf8(s, i);
        if (cp == 0x6642) t += ':';       // 時
        else if (cp == 0x5206) {}         // 分
        else t.append(s, start, i - start);
    }
    int h = -1, m = 0;
    bool ok = false;
    std::vector<std::string> parts = split_any(t, ":.");
    if (parts.size() == 2) {
        ok = parse_int(parts[0], h) && (parts[1].empty() ? (m = 0, true) : parse_int(parts[1], m));
    } else if (parts.size() == 1) {
        if (parts[0].size() <= 2) ok = parse_int(parts[0], h);
        else if (parts[0].size() <= 4) {
            const std::string &p = parts[0];
            ok = parse_int(p.substr(0, p.size() - 2), h) && parse_int(p.substr(p.size() - 2), m);
        }
    }
    if (ok && (pm || am)) {
        if (h < 1 || h > 12) ok = false;
        else if (pm && h != 12) h += 12;
        else if (am && h == 12) h = 0;
    }
    if (!ok || h < 0 || h > 23 || m < 0 || m > 59) {
        if (error) *error = "Time: e.g. 13:30, 1:30pm, 1330, now";
        return false;
    }
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", h, m);
    out = buf;
    return true;
}

std::string format_number(double v, int decimals)
{
    char buf[64];
    if (decimals >= 0) std::snprintf(buf, sizeof(buf), "%.*f", std::min(decimals, 10), v);
    else std::snprintf(buf, sizeof(buf), "%.15g", v);
    std::string s = buf;
    if (s == "-0") s = "0";
    return s;
}

bool parse_number(const std::string &input, double &out)
{
    std::string s;
    for (char c : to_halfwidth(input))
        if (c != ',' && c != ' ' && c != '_') s += c;
    if (s.empty()) return false;
    errno = 0;
    char *end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && errno == 0 && std::isfinite(out);
}

} // namespace

std::string to_lower_ascii(const std::string &s)
{
    std::string out = s;
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return out;
}

std::string trim(const std::string &s)
{
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool contains_ci(const std::string &haystack, const std::string &needle)
{
    if (needle.empty()) return true;
    std::vector<uint32_t> h = to_codepoints(haystack), n = to_codepoints(needle);
    for (auto &c : h) c = fold(c);
    for (auto &c : n) c = fold(c);
    return std::search(h.begin(), h.end(), n.begin(), n.end()) != h.end();
}

bool equals_ci(const std::string &a, const std::string &b)
{
    std::vector<uint32_t> x = to_codepoints(a), y = to_codepoints(b);
    if (x.size() != y.size()) return false;
    for (size_t i = 0; i < x.size(); ++i)
        if (fold(x[i]) != fold(y[i])) return false;
    return true;
}

bool wildcard_match_ci(const std::string &pattern, const std::string &text)
{
    std::vector<uint32_t> p = to_codepoints(pattern), t = to_codepoints(text);
    for (auto &c : p) c = fold(c);
    for (auto &c : t) c = fold(c);
    size_t pi = 0, ti = 0, star = std::string::npos, mark = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
            ++pi;
            ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star = pi++;
            mark = ti;
        } else if (star != std::string::npos) {
            pi = star + 1;
            ti = ++mark;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

int display_width(const std::string &s)
{
    int w = 0;
    for (size_t i = 0; i < s.size();) w += char_width(decode_utf8(s, i));
    return w;
}

std::string fit_width(const std::string &s, int width)
{
    int w = 0;
    size_t i = 0;
    while (i < s.size()) {
        size_t start = i;
        const int cw = char_width(decode_utf8(s, i));
        if (w + cw > width) return s.substr(0, start);
        w += cw;
    }
    return s;
}

std::string today_string()
{
    std::tm now = local_now();
    return format_date(now.tm_year + 1900, now.tm_mon + 1, now.tm_mday);
}

std::string now_time_string()
{
    std::tm now = local_now();
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", now.tm_hour, now.tm_min);
    return buf;
}

std::vector<std::string> split_categories(const std::string &value)
{
    std::vector<std::string> out;
    // ";" "," と全角の "；" "，" "、" を区切りとして扱う
    std::string normalized;
    for (size_t i = 0; i < value.size();) {
        const size_t start = i;
        const uint32_t cp = decode_utf8(value, i);
        if (cp == 0xFF1B || cp == 0xFF0C || cp == 0x3001) normalized += ';';
        else normalized.append(value, start, i - start);
    }
    for (const std::string &part : split_any(normalized, ";,")) {
        const std::string t = trim(part);
        if (t.empty()) continue;
        bool dup = false;
        for (const auto &e : out)
            if (to_lower_ascii(e) == to_lower_ascii(t)) dup = true;
        if (!dup) out.push_back(t);
    }
    return out;
}

std::string join_categories(const std::vector<std::string> &values)
{
    std::string out;
    for (const auto &v : values) {
        if (!out.empty()) out += ';';
        out += v;
    }
    return out;
}

// ---- 値の変換 -------------------------------------------------------------

bool normalize_value(const Field &field, const std::string &input, std::string &out, std::string *error)
{
    switch (field.type) {
    case FieldType::Note: {
        // 改行は LF にそろえる (CSV の CRLF など)
        out.clear();
        for (size_t i = 0; i < input.size(); ++i) {
            if (input[i] == '\r') {
                out += '\n';
                if (i + 1 < input.size() && input[i + 1] == '\n') ++i;
            } else {
                out += input[i];
            }
        }
        return true;
    }
    case FieldType::Text: {
        std::string s = input;
        std::replace(s.begin(), s.end(), '\n', ' ');
        std::replace(s.begin(), s.end(), '\r', ' ');
        out = trim(s);
        return true;
    }
    default: break;
    }

    const std::string s = trim(input);
    if (s.empty()) {
        out.clear();
        return true;
    }
    switch (field.type) {
    case FieldType::Number: {
        double v;
        if (!parse_number(s, v)) {
            if (error) *error = "Enter a number";
            return false;
        }
        out = format_number(v, field.decimals);
        return true;
    }
    case FieldType::Date: return normalize_date(s, out, error);
    case FieldType::Time: return normalize_time(s, out, error);
    case FieldType::Check: {
        const std::string l = to_lower_ascii(to_halfwidth(s));
        static const char *yes[] = {"1", "y", "yes", "x", "on", "true", "*", "はい", "済", "o"};
        static const char *no[] = {"0", "n", "no", "off", "false", "-", "いいえ", "[ ]"};
        for (const char *w : yes)
            if (l == w || l == "[x]") {
                out = "1";
                return true;
            }
        for (const char *w : no)
            if (l == w) {
                out.clear();
                return true;
            }
        if (error) *error = "Enter y or n";
        return false;
    }
    case FieldType::Radio: {
        const std::string l = to_lower_ascii(s);
        for (const auto &o : field.options)
            if (to_lower_ascii(o) == l) {
                out = o;
                return true;
            }
        const std::string *found = nullptr;
        int hits = 0;
        for (const auto &o : field.options)
            if (to_lower_ascii(o).rfind(l, 0) == 0) {
                found = &o;
                ++hits;
            }
        if (hits == 1) {
            out = *found;
            return true;
        }
        if (error) {
            std::string list;
            for (const auto &o : field.options) list += (list.empty() ? "" : " / ") + o;
            *error = "Choose one of: " + list;
        }
        return false;
    }
    case FieldType::Category: {
        // 候補と大小文字だけ違うものは候補の表記にそろえる
        std::vector<std::string> values = split_categories(s);
        for (auto &v : values)
            for (const auto &o : field.options)
                if (to_lower_ascii(o) == to_lower_ascii(v)) v = o;
        out = join_categories(values);
        return true;
    }
    default:
        out = s;
        return true;
    }
}

std::string display_value(const Field &field, const std::string &raw)
{
    switch (field.type) {
    case FieldType::Check: return raw.empty() ? "[ ]" : "[x]";
    case FieldType::Number: {
        if (raw.empty() || field.decimals < 0) return raw;
        double v;
        return parse_number(raw, v) ? format_number(v, field.decimals) : raw;
    }
    case FieldType::Category: {
        std::string out;
        for (const auto &v : split_categories(raw)) out += (out.empty() ? "" : "; ") + v;
        return out;
    }
    case FieldType::Note: {
        const size_t nl = raw.find('\n');
        return nl == std::string::npos ? raw : raw.substr(0, nl) + " …";
    }
    default: return raw;
    }
}

int compare_values(const Field &field, const std::string &a, const std::string &b)
{
    if (a.empty() || b.empty()) return a.empty() == b.empty() ? 0 : (a.empty() ? -1 : 1);
    switch (field.type) {
    case FieldType::Number: {
        double x = 0, y = 0;
        const bool ox = parse_number(a, x), oy = parse_number(b, y);
        if (ox && oy) return x < y ? -1 : (x > y ? 1 : 0);
        break;
    }
    case FieldType::Radio: {
        // 選択肢の並び順で比較する
        auto index = [&](const std::string &v) {
            for (size_t i = 0; i < field.options.size(); ++i)
                if (field.options[i] == v) return static_cast<int>(i);
            return -1;
        };
        const int ia = index(a), ib = index(b);
        if (ia >= 0 && ib >= 0) return ia - ib;
        break;
    }
    default: break;
    }
    std::vector<uint32_t> x = to_codepoints(a), y = to_codepoints(b);
    for (auto &c : x) c = fold(c);
    for (auto &c : y) c = fold(c);
    if (x < y) return -1;
    if (y < x) return 1;
    return 0;
}

// ---- Database -------------------------------------------------------------

Field *Database::field_by_id(int id)
{
    for (auto &f : fields)
        if (f.id == id) return &f;
    return nullptr;
}

const Field *Database::field_by_id(int id) const
{
    for (const auto &f : fields)
        if (f.id == id) return &f;
    return nullptr;
}

int Database::field_index(int id) const
{
    for (size_t i = 0; i < fields.size(); ++i)
        if (fields[i].id == id) return static_cast<int>(i);
    return -1;
}

const Field *Database::field_by_name(const std::string &name) const
{
    const std::string key = trim(name);
    for (const auto &f : fields)
        if (equals_ci(f.name, key)) return &f;
    return nullptr;
}

Field &Database::add_field(const std::string &name, FieldType type)
{
    Field f;
    f.id = next_field_id++;
    f.name = name;
    f.type = type;
    switch (type) {
    case FieldType::Number: f.width = 8; break;
    case FieldType::Date: f.width = 10; break;
    case FieldType::Time: f.width = 5; break;
    case FieldType::Check: f.width = 3; break;
    case FieldType::Note: f.width = 16; break;
    default: f.width = 12; break;
    }
    if (custom_form) f.form = next_free_form_pos(f);
    fields.push_back(f);
    return fields.back();
}

void clamp_form_pos(FormPos &pos, bool allow_height)
{
    pos.label_w = std::clamp(pos.label_w, 0, kFormCols - 1);
    pos.w = std::clamp(pos.w, 1, kFormCols - pos.label_w);
    pos.h = allow_height ? std::clamp(pos.h, 1, kFormMaxHeight) : 1;
    pos.x = std::clamp(pos.x, 0, kFormCols - pos.label_w - pos.w);
    pos.y = std::clamp(pos.y, 0, kFormMaxRows - pos.h);
}

const char *shape_kind_key(ShapeKind kind)
{
    switch (kind) {
    case ShapeKind::HLine: return "hline";
    case ShapeKind::VLine: return "vline";
    default: return "box";
    }
}

bool shape_kind_from_key(const std::string &key, ShapeKind &out)
{
    for (ShapeKind k : {ShapeKind::Box, ShapeKind::HLine, ShapeKind::VLine})
        if (key == shape_kind_key(k)) {
            out = k;
            return true;
        }
    return false;
}

void clamp_form_shape(FormShape &s)
{
    if (s.kind == ShapeKind::HLine) s.h = 1;
    if (s.kind == ShapeKind::VLine) s.w = 1;
    s.w = std::clamp(s.w, s.kind == ShapeKind::Box ? 2 : 1, kFormCols);
    s.x = std::clamp(s.x, 0, kFormCols - s.w);
    s.h = std::clamp(s.h, 1, kFormMaxRows);
    s.y = std::clamp(s.y, 0, kFormMaxRows - s.h);
}

int Database::default_label_width() const
{
    int w = 4;
    for (const auto &f : fields) w = std::max(w, display_width(f.name) + 1);
    return std::min(w, 14);
}

void Database::auto_layout_form()
{
    const int label_w = default_label_width();
    int y = 0;
    for (auto &f : fields) {
        f.form = FormPos{0, y, label_w, kFormCols - label_w, 1};
        y = std::min(y + 1, kFormMaxRows - 1);
    }
}

int Database::form_rows() const
{
    int rows = 0;
    for (const auto &f : fields) rows = std::max(rows, f.form.y + f.form.h);
    for (const auto &t : form_texts) rows = std::max(rows, t.y + 1);
    for (const auto &sh : form_shapes) rows = std::max(rows, sh.y + sh.h);
    return rows;
}

FormPos Database::next_free_form_pos(const Field &field) const
{
    const int label_w = std::min(14, std::max(4, display_width(field.name) + 1));
    FormPos pos{0, form_rows(), label_w, kFormCols - label_w, 1};
    clamp_form_pos(pos, false);
    return pos;
}

std::vector<int> Database::form_order() const
{
    std::vector<int> order(fields.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
    if (custom_form) {
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            const FormPos &pa = fields[static_cast<size_t>(a)].form;
            const FormPos &pb = fields[static_cast<size_t>(b)].form;
            return pa.y != pb.y ? pa.y < pb.y : pa.x < pb.x;
        });
    }
    return order;
}

void Database::remove_field(int id)
{
    fields.erase(std::remove_if(fields.begin(), fields.end(), [&](const Field &f) { return f.id == id; }),
                 fields.end());
    for (auto &r : records) r.values.erase(id);
    for (auto &v : views) {
        v.columns.erase(std::remove_if(v.columns.begin(), v.columns.end(),
                                       [&](const Column &c) { return c.field_id == id; }),
                        v.columns.end());
        v.sort.erase(std::remove_if(v.sort.begin(), v.sort.end(),
                                    [&](const SortKey &k) { return k.field_id == id; }),
                     v.sort.end());
    }
}

bool Database::move_field(int id, int delta)
{
    const int i = field_index(id);
    const int j = i + delta;
    if (i < 0 || j < 0 || j >= static_cast<int>(fields.size())) return false;
    std::swap(fields[i], fields[j]);
    return true;
}

Record &Database::add_record()
{
    Record r;
    r.id = next_record_id++;
    records.push_back(r);
    return records.back();
}

Record *Database::record_by_id(int id)
{
    for (auto &r : records)
        if (r.id == id) return &r;
    return nullptr;
}

const Record *Database::record_by_id(int id) const
{
    for (const auto &r : records)
        if (r.id == id) return &r;
    return nullptr;
}

int Database::duplicate_record(int id)
{
    const Record *src = record_by_id(id);
    if (!src) return 0;
    Record copy = *src;
    copy.id = next_record_id++;
    records.push_back(copy);
    return copy.id;
}

bool Database::remove_record(int id)
{
    const size_t before = records.size();
    records.erase(std::remove_if(records.begin(), records.end(), [&](const Record &r) { return r.id == id; }),
                  records.end());
    return records.size() != before;
}

std::string Database::value(const Record &record, int field_id) const
{
    auto it = record.values.find(field_id);
    return it == record.values.end() ? std::string() : it->second;
}

void Database::set_raw(Record &record, int field_id, const std::string &value)
{
    if (value.empty()) record.values.erase(field_id);
    else record.values[field_id] = value;
}

View &Database::view()
{
    ensure_view();
    return views[static_cast<size_t>(current_view)];
}

const View &Database::view() const
{
    static const View empty;
    if (views.empty()) return empty;
    const int i = std::clamp(current_view, 0, static_cast<int>(views.size()) - 1);
    return views[static_cast<size_t>(i)];
}

View Database::make_default_view(const std::string &name) const
{
    View v;
    v.name = name;
    int total = 0;
    for (const auto &f : fields) {
        if (f.type == FieldType::Note) continue;
        if (total >= 40) break; // 画面幅 (約 45 半角) に収まる分だけ
        v.columns.push_back({f.id, f.width});
        total += f.width + 1;
    }
    if (v.columns.empty() && !fields.empty()) v.columns.push_back({fields[0].id, fields[0].width});
    return v;
}

void Database::ensure_view()
{
    if (views.empty()) views.push_back(make_default_view("All"));
    current_view = std::clamp(current_view, 0, static_cast<int>(views.size()) - 1);
}

std::vector<int> Database::view_record_ids(const View &v, std::string *error) const
{
    Filter filter;
    std::string err;
    if (!filter.compile(*this, v.filter, &err)) {
        if (error) *error = err;
    } else if (error) {
        error->clear();
    }
    std::vector<const Record *> list;
    for (const auto &r : records)
        if (filter.matches(*this, r)) list.push_back(&r);
    if (!v.sort.empty()) {
        std::stable_sort(list.begin(), list.end(), [&](const Record *a, const Record *b) {
            for (const auto &key : v.sort) {
                const Field *f = field_by_id(key.field_id);
                if (!f) continue;
                int c = compare_values(*f, value(*a, f->id), value(*b, f->id));
                if (c != 0) return key.descending ? c > 0 : c < 0;
            }
            return false;
        });
    }
    std::vector<int> ids;
    ids.reserve(list.size());
    for (const Record *r : list) ids.push_back(r->id);
    return ids;
}

bool Database::record_contains(const Record &record, const std::string &text) const
{
    for (const auto &f : fields) {
        const std::string raw = value(record, f.id);
        if (raw.empty()) continue;
        if (contains_ci(raw, text)) return true;
        if (f.type != FieldType::Check && f.type != FieldType::Note &&
            contains_ci(display_value(f, raw), text))
            return true;
    }
    return false;
}

std::string Database::render_clip(const Clip &clip, const Record &record) const
{
    std::string out;
    const std::string &t = clip.text;
    for (size_t i = 0; i < t.size();) {
        if (t[i] == '[') {
            if (i + 1 < t.size() && t[i + 1] == '[') {
                out += '[';
                i += 2;
                continue;
            }
            const size_t end = t.find(']', i + 1);
            if (end != std::string::npos) {
                const std::string name = t.substr(i + 1, end - i - 1);
                const std::string lname = to_lower_ascii(trim(name));
                if (lname == "today" || name == "今日") {
                    out += today_string();
                    i = end + 1;
                    continue;
                }
                if (const Field *f = field_by_name(name)) {
                    const std::string raw = value(record, f->id);
                    out += f->type == FieldType::Note ? raw : display_value(*f, raw);
                    i = end + 1;
                    continue;
                }
            }
        }
        out += t[i++];
    }
    return out;
}

// ---- JSON -----------------------------------------------------------------

std::string Database::to_json(bool with_records) const
{
    Json root = Json::object();
    root.set("format", "cpzdb");
    root.set("version", 1);
    root.set("title", title);
    root.set("current_view", current_view);
    root.set("next_field_id", next_field_id);
    if (with_records) root.set("next_record_id", next_record_id);

    Json jfields = Json::array();
    for (const auto &f : fields) {
        Json jf = Json::object();
        jf.set("id", f.id);
        jf.set("name", f.name);
        jf.set("type", field_type_key(f.type));
        jf.set("width", f.width);
        if (!f.options.empty()) {
            Json opts = Json::array();
            for (const auto &o : f.options) opts.push(o);
            jf.set("options", opts);
        }
        if (f.decimals >= 0) jf.set("decimals", f.decimals);
        if (custom_form) {
            Json jp = Json::object();
            jp.set("x", f.form.x);
            jp.set("y", f.form.y);
            jp.set("lw", f.form.label_w);
            jp.set("w", f.form.w);
            jp.set("h", f.form.h);
            jf.set("form", jp);
        }
        jfields.push(jf);
    }
    root.set("fields", jfields);

    if (custom_form) {
        Json jform = Json::object();
        Json texts = Json::array();
        for (const auto &t : form_texts) {
            Json jt = Json::object();
            jt.set("x", t.x);
            jt.set("y", t.y);
            jt.set("text", t.text);
            texts.push(jt);
        }
        jform.set("texts", texts);
        Json shapes = Json::array();
        for (const auto &sh : form_shapes) {
            Json js = Json::object();
            js.set("k", shape_kind_key(sh.kind));
            js.set("x", sh.x);
            js.set("y", sh.y);
            js.set("w", sh.w);
            js.set("h", sh.h);
            shapes.push(js);
        }
        jform.set("shapes", shapes);
        root.set("form", jform);
    }

    Json jviews = Json::array();
    for (const auto &v : views) {
        Json jv = Json::object();
        jv.set("name", v.name);
        Json cols = Json::array();
        for (const auto &c : v.columns) {
            Json jc = Json::object();
            jc.set("field", c.field_id);
            jc.set("width", c.width);
            cols.push(jc);
        }
        jv.set("columns", cols);
        Json sort = Json::array();
        for (const auto &k : v.sort) {
            Json jk = Json::object();
            jk.set("field", k.field_id);
            jk.set("desc", k.descending);
            sort.push(jk);
        }
        jv.set("sort", sort);
        jv.set("filter", v.filter);
        jviews.push(jv);
    }
    root.set("views", jviews);

    Json jclips = Json::array();
    for (const auto &c : clips) {
        Json jc = Json::object();
        jc.set("name", c.name);
        jc.set("text", c.text);
        jclips.push(jc);
    }
    root.set("clips", jclips);
    if (!with_records) return root.dump(1);

    Json jrecords = Json::array();
    for (const auto &r : records) {
        Json jr = Json::object();
        jr.set("id", r.id);
        Json values = Json::object();
        for (const auto &f : fields) {
            auto it = r.values.find(f.id);
            if (it != r.values.end() && !it->second.empty()) values.set(std::to_string(f.id), it->second);
        }
        jr.set("v", values);
        jrecords.push(jr);
    }
    root.set("records", jrecords);
    return root.dump(1);
}

bool Database::from_json(const std::string &text, std::string *error)
{
    Json root;
    if (!Json::parse(text, root, error)) return false;
    if (!root.is_object() || root.get("format").as_string() != "cpzdb") {
        if (error) *error = "Not a cpzdb file";
        return false;
    }
    Database db;
    db.title = root.get("title").as_string();
    db.current_view = root.get("current_view").as_int(0);
    int max_field = 0, max_record = 0;
    for (const auto &jf : root.get("fields").items()) {
        Field f;
        f.id = jf.get("id").as_int();
        f.name = jf.get("name").as_string();
        if (!field_type_from_key(jf.get("type").as_string(), f.type)) f.type = FieldType::Text;
        f.width = std::clamp(jf.get("width").as_int(10), 1, 80);
        for (const auto &o : jf.get("options").items()) f.options.push_back(o.as_string());
        f.decimals = jf.has("decimals") ? jf.get("decimals").as_int(-1) : -1;
        if (jf.has("form")) {
            const Json &jp = jf.get("form");
            f.form = FormPos{jp.get("x").as_int(0), jp.get("y").as_int(0), jp.get("lw").as_int(0),
                             jp.get("w").as_int(20), jp.get("h").as_int(1)};
            clamp_form_pos(f.form, f.type == FieldType::Note);
        } else {
            f.form.w = 0; // 配置なし (自由配置なら下で空いた行に置く)
        }
        if (f.id <= 0 || db.field_by_id(f.id)) continue;
        max_field = std::max(max_field, f.id);
        db.fields.push_back(f);
    }
    for (const auto &jv : root.get("views").items()) {
        View v;
        v.name = jv.get("name").as_string();
        for (const auto &jc : jv.get("columns").items()) {
            Column c{jc.get("field").as_int(), std::clamp(jc.get("width").as_int(10), 1, 80)};
            if (db.field_by_id(c.field_id)) v.columns.push_back(c);
        }
        for (const auto &jk : jv.get("sort").items()) {
            SortKey k{jk.get("field").as_int(), jk.get("desc").as_bool()};
            if (db.field_by_id(k.field_id)) v.sort.push_back(k);
        }
        v.filter = jv.get("filter").as_string();
        db.views.push_back(v);
    }
    if (root.has("form")) {
        db.custom_form = true;
        for (const auto &jt : root.get("form").get("texts").items()) {
            FormText t{jt.get("x").as_int(0), jt.get("y").as_int(0), jt.get("text").as_string()};
            if (t.text.empty()) continue;
            t.x = std::clamp(t.x, 0, kFormCols - 1);
            t.y = std::clamp(t.y, 0, kFormMaxRows - 1);
            db.form_texts.push_back(t);
        }
        for (const auto &js : root.get("form").get("shapes").items()) {
            FormShape sh;
            if (!shape_kind_from_key(js.get("k").as_string(), sh.kind)) continue;
            sh.x = js.get("x").as_int(0);
            sh.y = js.get("y").as_int(0);
            sh.w = js.get("w").as_int(1);
            sh.h = js.get("h").as_int(1);
            clamp_form_shape(sh);
            db.form_shapes.push_back(sh);
        }
        // 位置を持たないフィールド (古い版で足したものなど) は空いた行に置く
        for (auto &f : db.fields)
            if (!f.form.w) f.form = db.next_free_form_pos(f);
    }
    for (const auto &jc : root.get("clips").items())
        db.clips.push_back({jc.get("name").as_string(), jc.get("text").as_string()});
    for (const auto &jr : root.get("records").items()) {
        Record r;
        r.id = jr.get("id").as_int();
        if (r.id <= 0) r.id = max_record + 1;
        for (const auto &m : jr.get("v").members()) {
            const int fid = std::atoi(m.first.c_str());
            if (db.field_by_id(fid) && !m.second.as_string().empty()) r.values[fid] = m.second.as_string();
        }
        max_record = std::max(max_record, r.id);
        db.records.push_back(r);
    }
    db.next_field_id = std::max(root.get("next_field_id").as_int(1), max_field + 1);
    db.next_record_id = std::max(root.get("next_record_id").as_int(1), max_record + 1);
    db.ensure_view();
    *this = std::move(db);
    return true;
}

bool read_file(const std::string &path, std::string &out, std::string *error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) *error = "Cannot open: " + path;
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    return true;
}

bool write_file_atomic(const std::string &path, const std::string &data, std::string *error)
{
    const std::string tmp = path + ".tmp";
    FILE *fp = std::fopen(tmp.c_str(), "wb");
    if (!fp) {
        if (error) *error = std::string("Cannot write: ") + std::strerror(errno);
        return false;
    }
    const bool ok = std::fwrite(data.data(), 1, data.size(), fp) == data.size() && std::fflush(fp) == 0 &&
                    fsync(fileno(fp)) == 0;
    std::fclose(fp);
    if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) {
        if (error) *error = std::string("Save failed: ") + std::strerror(errno);
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

bool Database::save(const std::string &path, std::string *error) const
{
    return write_file_atomic(path, to_json(), error);
}

bool Database::load(const std::string &path, std::string *error)
{
    std::string text;
    if (!read_file(path, text, error)) return false;
    return from_json(text, error);
}

// ---- CSV ------------------------------------------------------------------

std::string csv_escape(const std::string &value)
{
    if (value.find_first_of(",\"\r\n") == std::string::npos) return value;
    std::string out = "\"";
    for (char c : value) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
    return out;
}

std::vector<std::vector<std::string>> parse_csv(const std::string &input)
{
    std::string text = input;
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3); // BOM
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string cell;
    bool quoted = false, any = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        any = true;
        if (quoted) {
            if (c == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    cell += '"';
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                cell += c;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == ',') {
            row.push_back(cell);
            cell.clear();
        } else if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            row.push_back(cell);
            cell.clear();
            rows.push_back(row);
            row.clear();
            any = false;
        } else {
            cell += c;
        }
    }
    if (any) {
        row.push_back(cell);
        rows.push_back(row);
    }
    // 完全な空行は捨てる
    rows.erase(std::remove_if(rows.begin(), rows.end(),
                              [](const std::vector<std::string> &r) { return r.size() == 1 && r[0].empty(); }),
               rows.end());
    return rows;
}

std::string Database::to_csv(const View *v) const
{
    std::vector<const Field *> cols;
    if (v) {
        for (const auto &c : v->columns)
            if (const Field *f = field_by_id(c.field_id)) cols.push_back(f);
    } else {
        for (const auto &f : fields) cols.push_back(&f);
    }
    std::string out = "\xEF\xBB\xBF"; // Excel で文字化けしないよう BOM を付ける
    for (size_t i = 0; i < cols.size(); ++i) out += (i ? "," : "") + csv_escape(cols[i]->name);
    out += "\r\n";
    std::vector<int> ids;
    if (v) ids = view_record_ids(*v);
    else
        for (const auto &r : records) ids.push_back(r.id);
    for (int id : ids) {
        const Record *r = record_by_id(id);
        for (size_t i = 0; i < cols.size(); ++i) out += (i ? "," : "") + csv_escape(value(*r, cols[i]->id));
        out += "\r\n";
    }
    return out;
}

bool Database::export_csv(const std::string &path, const View *v, std::string *error) const
{
    return write_file_atomic(path, to_csv(v), error);
}

int Database::import_csv_text(const std::string &text, std::string *error)
{
    auto rows = parse_csv(text);
    if (rows.empty()) {
        if (error) *error = "CSV is empty";
        return -1;
    }
    const auto &header = rows[0];
    std::vector<int> map(header.size(), 0);
    std::vector<bool> created(header.size(), false);
    for (size_t c = 0; c < header.size(); ++c) {
        std::string name = trim(header[c]);
        if (name.empty()) name = "Field" + std::to_string(c + 1);
        if (const Field *f = field_by_name(name)) {
            map[c] = f->id;
        } else {
            map[c] = add_field(name, FieldType::Text).id;
            created[c] = true;
        }
    }
    // 新しく作ったフィールドは中身から型を推定する (日付 → 数値 → テキスト)
    for (size_t c = 0; c < header.size(); ++c) {
        if (!created[c]) continue;
        bool any = false, all_date = true, all_number = true;
        for (size_t r = 1; r < rows.size(); ++r) {
            if (c >= rows[r].size()) continue;
            const std::string v = trim(rows[r][c]);
            if (v.empty()) continue;
            any = true;
            Field probe;
            std::string out;
            probe.type = FieldType::Date;
            const bool looks_date = v.size() >= 8 && v.find_first_of("-/") != std::string::npos;
            if (!looks_date || !normalize_value(probe, v, out)) all_date = false;
            double d;
            if (!parse_number(v, d)) all_number = false;
        }
        Field *f = field_by_id(map[c]);
        if (any && all_date) f->type = FieldType::Date, f->width = 10;
        else if (any && all_number) f->type = FieldType::Number, f->width = 8;
        else if (f->type == FieldType::Text) {
            // 改行を含む列はノートにする
            for (size_t r = 1; r < rows.size(); ++r)
                if (c < rows[r].size() && rows[r][c].find('\n') != std::string::npos) {
                    f->type = FieldType::Note;
                    f->width = 16;
                    break;
                }
        }
    }
    int count = 0;
    for (size_t r = 1; r < rows.size(); ++r) {
        Record &rec = add_record();
        for (size_t c = 0; c < header.size() && c < rows[r].size(); ++c) {
            const Field *f = field_by_id(map[c]);
            std::string out;
            if (!normalize_value(*f, rows[r][c], out)) out = trim(rows[r][c]); // 変換できなければ原文のまま
            set_raw(rec, f->id, out);
        }
        ++count;
    }
    // 新しい列を既定ビューにも出す
    if (views.empty()) {
        ensure_view();
    } else if (views.size() == 1) {
        for (size_t c = 0; c < header.size(); ++c) {
            if (!created[c]) continue;
            const Field *f = field_by_id(map[c]);
            if (f->type != FieldType::Note) views[0].columns.push_back({f->id, f->width});
        }
    }
    return count;
}

int Database::import_csv(const std::string &path, std::string *error)
{
    std::string text;
    if (!read_file(path, text, error)) return -1;
    return import_csv_text(text, error);
}

// ---- 初期データ -----------------------------------------------------------

Database make_empty_database(const std::string &title)
{
    Database db;
    db.title = title;
    db.add_field("Name", FieldType::Text).width = 16;
    db.add_field("Notes", FieldType::Note);
    db.ensure_view();
    db.clips.push_back({"All fields", "[Name]\n[Notes]"});
    return db;
}

Database make_sample_database()
{
    Database db;
    db.title = "Books";
    const int title = db.add_field("Title", FieldType::Text).id;
    db.field_by_id(title)->width = 16;
    const int author = db.add_field("Author", FieldType::Text).id;
    db.field_by_id(author)->width = 12;
    Field &cat = db.add_field("Genre", FieldType::Category);
    cat.options = {"Novel", "Essay", "Poetry", "Technical", "Children"};
    cat.width = 7;
    const int category = cat.id;
    const int published = db.add_field("Published", FieldType::Date).id;
    Field &price_field = db.add_field("Price", FieldType::Number);
    price_field.width = 6;
    const int price = price_field.id;
    const int read = db.add_field("Read", FieldType::Check).id;
    Field &rating_field = db.add_field("Rating", FieldType::Radio);
    rating_field.options = {"★", "★★", "★★★", "★★★★", "★★★★★"};
    rating_field.width = 10;
    const int rating = rating_field.id;
    const int memo = db.add_field("Notes", FieldType::Note).id;

    struct Row { const char *t, *a, *c, *d, *p, *r, *s, *m; };
    const Row rows[] = {
        {"The Call of the Wild", "Jack London", "Novel", "1903-08-01", "780", "1", "★★★★", "A dog's life in the Klondike gold rush.\nBuck learns to survive in the North."},
        {"White Fang", "Jack London", "Novel", "1906-05-01", "450", "1", "★★★★★", "Half wolf, he finds his way to a home."},
        {"Treasure Island", "Robert Louis Stevenson", "Novel;Children", "1883-11-14", "520", "1", "★★★★★", ""},
        {"A Child's Garden of Verses", "Robert Louis Stevenson", "Poetry", "1885-03-06", "900", "", "", "Poems of childhood."},
        {"The Metamorphosis", "Franz Kafka", "Novel", "1915-10-01", "380", "1", "★★★", ""},
        {"Essays", "Michel de Montaigne", "Essay", "1580-03-01", "1200", "", "★★★", "Of friendship, of cannibals, and more."},
        {"Walden", "Henry David Thoreau", "Essay", "1854-08-09", "600", "", "", ""},
        {"The Great Gatsby", "F. Scott Fitzgerald", "Novel", "1925-04-10", "400", "1", "★★★★", "Jazz Age dreams and a green light."},
    };
    for (const Row &row : rows) {
        Record &r = db.add_record();
        db.set_raw(r, title, row.t);
        db.set_raw(r, author, row.a);
        db.set_raw(r, category, row.c);
        db.set_raw(r, published, row.d);
        db.set_raw(r, price, row.p);
        db.set_raw(r, read, row.r);
        db.set_raw(r, rating, row.s);
        db.set_raw(r, memo, row.m);
    }

    View all;
    all.name = "All";
    all.columns = {{title, 16}, {author, 12}, {read, 5}, {rating, 10}};
    all.sort = {};
    db.views.push_back(all);

    View unread;
    unread.name = "Unread";
    unread.columns = {{title, 20}, {author, 15}, {price, 6}};
    unread.sort = {{author, false}};
    unread.filter = "NOT [Read]";
    db.views.push_back(unread);

    View by_date;
    by_date.name = "By date";
    by_date.columns = {{published, 11}, {title, 20}, {author, 14}};
    by_date.sort = {{published, false}};
    db.views.push_back(by_date);

    // HP 200LX らしく、カードは自由配置のフォームにしておく
    db.custom_form = true;
    auto place = [&](int id, int x, int y, int lw, int w, int h = 1) { db.field_by_id(id)->form = FormPos{x, y, lw, w, h}; };
    place(title, 0, 0, 7, 46);
    place(author, 0, 1, 7, 22);
    place(published, 30, 1, 10, 11);
    place(category, 0, 2, 7, 22);
    place(price, 30, 2, 10, 8);
    place(read, 0, 3, 7, 4);
    place(rating, 30, 3, 10, 11);
    place(memo, 0, 4, 7, 46, 3);
    db.form_shapes.push_back({ShapeKind::Box, 0, 1, kFormCols, 3}); // 2 段組みの部分を枠で囲む

    db.clips.push_back({"Citation", "[Author]. [Title] ([Published])\nGenre: [Genre]  Price: [Price]"});
    db.clips.push_back({"Review", "[Title] / [Author]\nRating: [Rating]\n[Notes]"});
    db.current_view = 0;
    return db;
}

} // namespace cpzdb
