// SPDX-License-Identifier: MIT
#include "filter.hpp"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace cpzdb {

struct Filter::Node
{
    enum class Kind { And, Or, Not, Compare, Exists, Text } kind = Kind::Text;
    enum class Op { Eq, Ne, Lt, Le, Gt, Ge, Contains } op = Op::Eq;
    std::unique_ptr<Node> left;
    std::unique_ptr<Node> right;
    int field_id = 0;
    std::string value; // 比較値 (型に応じて正規化済み) / 検索語
    bool value_normalized = false;
};

namespace {

using Node = Filter::Node;

enum class Tok { End, LParen, RParen, Field, Op, Word, And, Or, Not };

struct Token
{
    Tok type = Tok::End;
    std::string text;
    Node::Op op = Node::Op::Eq;
    size_t pos = 0; // Field のとき、式の中の [ ] の内側の位置と長さ
    size_t len = 0;
};

// IME をオンにしたまま打った全角の記号・空白も、対応する半角の記号として扱う。
// 位置 i の文字が記号なら半角の記号 (≦ などは 2 文字) を返し、len にバイト数を入れる。
// 記号でなければ空文字列 (len はその文字のバイト数)。
std::string symbol_at(const std::string &s, size_t i, size_t &len)
{
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
        len = 1;
        switch (c) {
        case ' ': case '\t': case '\n': case '\r': case '(': case ')': case '[': case ']': case '"':
        case '=': case '<': case '>': case '!': case '&': case '|': case ':':
            return std::string(1, static_cast<char>(c));
        default: return "";
        }
    }
    len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (i + len > s.size()) len = s.size() - i;
    if (len != 3) return "";
    const uint32_t cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                        (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
    switch (cp) {
    case 0x3000: return " ";
    case 0x201C: case 0x201D: return "\"";
    case 0x2266: return "<=";
    case 0x2267: return ">=";
    case 0x2260: return "<>";
    default: break;
    }
    if (cp >= 0xFF01 && cp <= 0xFF5E) {
        const char a = static_cast<char>(cp - 0xFF01 + 0x21);
        if (std::strchr("()[]\"=<>!&|:", a)) return std::string(1, a);
    }
    return "";
}

bool is_space(const std::string &sym)
{
    return sym == " " || sym == "\t" || sym == "\n" || sym == "\r";
}

bool is_word_break(const std::string &sym)
{
    return !sym.empty() && sym != "]";
}

bool tokenize(const std::string &s, std::vector<Token> &out, std::string &error)
{
    size_t i = 0;
    while (i < s.size()) {
        size_t len = 1;
        const std::string sym = symbol_at(s, i, len);
        if (is_space(sym)) {
            i += len;
            continue;
        }
        Token t;
        if (sym == "(") { t.type = Tok::LParen; i += len; }
        else if (sym == ")") { t.type = Tok::RParen; i += len; }
        else if (sym == "&") { t.type = Tok::And; i += len; }
        else if (sym == "|") { t.type = Tok::Or; i += len; }
        else if (sym == "[") {
            size_t j = i + len, n = 1;
            while (j < s.size() && symbol_at(s, j, n) != "]") j += n;
            if (j >= s.size()) {
                error = "missing ]";
                return false;
            }
            t.type = Tok::Field;
            t.pos = i + len;
            t.len = j - t.pos;
            t.text = trim(s.substr(t.pos, t.len));
            i = j + n;
        } else if (sym == "\"") {
            size_t j = i + len, n = 1;
            while (j < s.size() && symbol_at(s, j, n) != "\"") j += n;
            if (j >= s.size()) {
                error = "unclosed \"";
                return false;
            }
            t.type = Tok::Word;
            t.text = s.substr(i + len, j - i - len);
            i = j + n;
        } else if (sym == "<=" || sym == ">=" || sym == "<>") {
            t.type = Tok::Op;
            t.op = sym == "<=" ? Node::Op::Le : sym == ">=" ? Node::Op::Ge : Node::Op::Ne;
            i += len;
        } else if (sym == "=" || sym == "<" || sym == ">" || sym == "!" || sym == ":") {
            t.type = Tok::Op;
            const char c = sym[0];
            size_t nlen = 0;
            const std::string next = i + len < s.size() ? symbol_at(s, i + len, nlen) : "";
            const char n = next.size() == 1 ? next[0] : '\0';
            if (c == '=') { t.op = Node::Op::Eq; i += len + (n == '=' ? nlen : 0); }
            else if (c == ':') { t.op = Node::Op::Contains; i += len; }
            else if (c == '!' && n == '=') { t.op = Node::Op::Ne; i += len + nlen; }
            else if (c == '!') { t.type = Tok::Not; i += len; }
            else if (c == '<' && n == '>') { t.op = Node::Op::Ne; i += len + nlen; }
            else if (c == '<' && n == '=') { t.op = Node::Op::Le; i += len + nlen; }
            else if (c == '<') { t.op = Node::Op::Lt; i += len; }
            else if (c == '>' && n == '=') { t.op = Node::Op::Ge; i += len + nlen; }
            else { t.op = Node::Op::Gt; i += len; }
        } else {
            // 語 (] 単独も語の一部として扱う)
            const size_t start = i;
            while (i < s.size()) {
                size_t n = 1;
                if (is_word_break(symbol_at(s, i, n))) break;
                i += n;
            }
            t.text = s.substr(start, i - start);
            // 全角の ＊ ？ もワイルドカードにする (引用符で囲んだ語はそのまま)
            for (const auto &[wide, ascii] : {std::pair<const char *, char>{"\xEF\xBC\x8A", '*'},
                                              std::pair<const char *, char>{"\xEF\xBC\x9F", '?'}}) {
                for (size_t p = t.text.find(wide); p != std::string::npos; p = t.text.find(wide, p + 1))
                    t.text.replace(p, 3, 1, ascii);
            }
            if (equals_ci(t.text, "and")) t.type = Tok::And;
            else if (equals_ci(t.text, "or")) t.type = Tok::Or;
            else if (equals_ci(t.text, "not")) t.type = Tok::Not;
            else t.type = Tok::Word;
        }
        out.push_back(std::move(t));
    }
    out.push_back(Token{});
    return true;
}

class Parser
{
public:
    Parser(const Database &db, std::vector<Token> tokens) : db_(db), t_(std::move(tokens)) {}

    std::unique_ptr<Node> parse(std::string &error)
    {
        auto node = parse_or();
        if (node && peek().type != Tok::End) {
            error_ = "unexpected text at end";
            node.reset();
        }
        if (!node) error = error_;
        return node;
    }

private:
    const Token &peek() const { return t_[pos_]; }
    Token next() { return t_[pos_ < t_.size() - 1 ? pos_++ : pos_]; }

    static std::unique_ptr<Node> binary(Node::Kind kind, std::unique_ptr<Node> l, std::unique_ptr<Node> r)
    {
        auto n = std::make_unique<Node>();
        n->kind = kind;
        n->left = std::move(l);
        n->right = std::move(r);
        return n;
    }

    std::unique_ptr<Node> parse_or()
    {
        auto left = parse_and();
        while (left && peek().type == Tok::Or) {
            next();
            auto right = parse_and();
            if (!right) return nullptr;
            left = binary(Node::Kind::Or, std::move(left), std::move(right));
        }
        return left;
    }

    bool starts_primary() const
    {
        Tok t = peek().type;
        return t == Tok::LParen || t == Tok::Field || t == Tok::Word || t == Tok::Not;
    }

    std::unique_ptr<Node> parse_and()
    {
        auto left = parse_not();
        while (left) {
            if (peek().type == Tok::And) next();
            else if (!starts_primary()) break; // 並べただけの語も AND とみなす
            auto right = parse_not();
            if (!right) return nullptr;
            left = binary(Node::Kind::And, std::move(left), std::move(right));
        }
        return left;
    }

    std::unique_ptr<Node> parse_not()
    {
        if (peek().type == Tok::Not) {
            next();
            auto inner = parse_not();
            if (!inner) return nullptr;
            auto n = std::make_unique<Node>();
            n->kind = Node::Kind::Not;
            n->left = std::move(inner);
            return n;
        }
        return parse_primary();
    }

    std::unique_ptr<Node> parse_primary()
    {
        Token t = next();
        if (t.type == Tok::LParen) {
            auto inner = parse_or();
            if (!inner) return nullptr;
            if (next().type != Tok::RParen) {
                error_ = "missing )";
                return nullptr;
            }
            return inner;
        }
        if (t.type == Tok::Word) {
            auto n = std::make_unique<Node>();
            n->kind = Node::Kind::Text;
            n->value = t.text;
            return n;
        }
        if (t.type == Tok::Field) {
            const Field *field = db_.field_by_name(t.text);
            if (!field) {
                error_ = "no field [" + t.text + "]";
                return nullptr;
            }
            auto n = std::make_unique<Node>();
            n->field_id = field->id;
            if (peek().type != Tok::Op) {
                n->kind = Node::Kind::Exists;
                return n;
            }
            n->kind = Node::Kind::Compare;
            n->op = next().op;
            Token v = next();
            if (v.type != Tok::Word) {
                error_ = "missing value for [" + t.text + "]";
                return nullptr;
            }
            n->value = v.text;
            // 型付きフィールドは比較値も正規化しておく (today, 1,000 など)
            if (n->op != Node::Op::Contains && v.text.find_first_of("*?") == std::string::npos &&
                (field->type == FieldType::Number || field->type == FieldType::Date ||
                 field->type == FieldType::Time || field->type == FieldType::Check)) {
                std::string normalized, err;
                if (!normalize_value(*field, v.text, normalized, &err)) {
                    error_ = "value for [" + t.text + "]: " + err;
                    return nullptr;
                }
                n->value = normalized;
                n->value_normalized = true;
            }
            return n;
        }
        if (t.type == Tok::End) error_ = "expression ends too early";
        else if (t.type == Tok::Op) error_ = "operator needs a [Field] before it";
        else error_ = "invalid expression";
        return nullptr;
    }

    const Database &db_;
    std::vector<Token> t_;
    size_t pos_ = 0;
    std::string error_;
};

bool eval_compare(const Node &n, const Field &field, const std::string &raw)
{
    if (n.op == Node::Op::Contains) return contains_ci(display_value(field, raw), n.value) ||
                                           contains_ci(raw, n.value);

    std::vector<std::string> candidates;
    if (field.type == FieldType::Category) candidates = split_categories(raw);
    if (candidates.empty()) candidates.push_back(raw);

    const bool wildcard = !n.value_normalized && n.value.find_first_of("*?") != std::string::npos;
    for (const std::string &value : candidates) {
        bool result;
        if (n.op == Node::Op::Eq || n.op == Node::Op::Ne) {
            bool equal = wildcard ? wildcard_match_ci(n.value, value)
                                  : (n.value_normalized ? compare_values(field, value, n.value) == 0
                                                        : equals_ci(value, n.value));
            // 空値と比較値の比較: compare_values は空を先頭扱いにするだけなので明示的に
            if (n.value_normalized && value.empty() != n.value.empty()) equal = false;
            result = equal;
        } else {
            if (value.empty()) {
                result = false;
            } else {
                const int c = compare_values(field, value, n.value);
                switch (n.op) {
                case Node::Op::Lt: result = c < 0; break;
                case Node::Op::Le: result = c <= 0; break;
                case Node::Op::Gt: result = c > 0; break;
                default: result = c >= 0; break;
                }
            }
        }
        if (n.op == Node::Op::Ne) {
            // カテゴリの <> は「どれも一致しない」
            if (result) return false;
            continue;
        }
        if (result) return true;
    }
    return n.op == Node::Op::Ne;
}

void collect_resolved(const Node &n, std::vector<std::string> &out)
{
    if (n.left) collect_resolved(*n.left, out);
    if (n.right) collect_resolved(*n.right, out);
    if (n.value_normalized) out.push_back(n.value);
}

bool eval(const Node &n, const Database &db, const Record &record)
{
    switch (n.kind) {
    case Node::Kind::And: return eval(*n.left, db, record) && eval(*n.right, db, record);
    case Node::Kind::Or: return eval(*n.left, db, record) || eval(*n.right, db, record);
    case Node::Kind::Not: return !eval(*n.left, db, record);
    case Node::Kind::Text: return db.record_contains(record, n.value);
    case Node::Kind::Exists: return !db.value(record, n.field_id).empty();
    case Node::Kind::Compare: {
        const Field *field = db.field_by_id(n.field_id);
        if (!field) return false;
        return eval_compare(n, *field, db.value(record, n.field_id));
    }
    }
    return false;
}

} // namespace

Filter::Filter() = default;
Filter::~Filter() = default;
Filter::Filter(Filter &&) noexcept = default;
Filter &Filter::operator=(Filter &&) noexcept = default;

bool Filter::compile(const Database &db, const std::string &expression, std::string *error)
{
    root_.reset();
    if (trim(expression).empty()) return true;
    std::vector<Token> tokens;
    std::string err;
    if (!tokenize(expression, tokens, err)) {
        if (error) *error = err;
        return false;
    }
    Parser parser(db, std::move(tokens));
    root_ = parser.parse(err);
    if (!root_) {
        if (error) *error = err;
        return false;
    }
    return true;
}

bool Filter::matches(const Database &db, const Record &record) const
{
    return !root_ || eval(*root_, db, record);
}

std::vector<std::string> Filter::resolved_values() const
{
    std::vector<std::string> out;
    if (root_) collect_resolved(*root_, out);
    return out;
}

std::string rename_field_in_filter(const std::string &expression, const std::string &old_name,
                                   const std::string &new_name)
{
    std::vector<Token> tokens;
    std::string err;
    if (!tokenize(expression, tokens, err)) return expression;
    std::string out = expression;
    // 位置がずれないよう後ろから置き換える
    for (auto it = tokens.rbegin(); it != tokens.rend(); ++it)
        if (it->type == Tok::Field && equals_ci(it->text, trim(old_name))) out.replace(it->pos, it->len, new_name);
    return out;
}

} // namespace cpzdb
