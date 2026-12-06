// SPDX-License-Identifier: MIT
#include "filter.hpp"

#include <cctype>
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
};

bool is_word_break(char c)
{
    return c == ' ' || c == '\t' || c == '(' || c == ')' || c == '[' || c == '"' || c == '=' ||
           c == '<' || c == '>' || c == '!' || c == '&' || c == '|' || c == ':';
}

bool tokenize(const std::string &s, std::vector<Token> &out, std::string &error)
{
    size_t i = 0;
    while (i < s.size()) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++i;
            continue;
        }
        Token t;
        if (c == '(') { t.type = Tok::LParen; ++i; }
        else if (c == ')') { t.type = Tok::RParen; ++i; }
        else if (c == '&') { t.type = Tok::And; ++i; }
        else if (c == '|') { t.type = Tok::Or; ++i; }
        else if (c == '[') {
            size_t end = s.find(']', i + 1);
            if (end == std::string::npos) {
                error = "missing ]";
                return false;
            }
            t.type = Tok::Field;
            t.text = trim(s.substr(i + 1, end - i - 1));
            i = end + 1;
        } else if (c == '"') {
            std::string text;
            ++i;
            while (i < s.size() && s[i] != '"') text += s[i++];
            if (i >= s.size()) {
                error = "unclosed \"";
                return false;
            }
            ++i;
            t.type = Tok::Word;
            t.text = text;
        } else if (c == '=' || c == '<' || c == '>' || c == '!' || c == ':') {
            t.type = Tok::Op;
            char n = i + 1 < s.size() ? s[i + 1] : '\0';
            if (c == '=') { t.op = Node::Op::Eq; i += (n == '=') ? 2 : 1; }
            else if (c == ':') { t.op = Node::Op::Contains; ++i; }
            else if (c == '!' && n == '=') { t.op = Node::Op::Ne; i += 2; }
            else if (c == '!') { t.type = Tok::Not; ++i; }
            else if (c == '<' && n == '>') { t.op = Node::Op::Ne; i += 2; }
            else if (c == '<' && n == '=') { t.op = Node::Op::Le; i += 2; }
            else if (c == '<') { t.op = Node::Op::Lt; ++i; }
            else if (c == '>' && n == '=') { t.op = Node::Op::Ge; i += 2; }
            else { t.op = Node::Op::Gt; ++i; }
        } else {
            size_t start = i;
            while (i < s.size() && !is_word_break(s[i])) ++i;
            t.text = s.substr(start, i - start);
            const std::string upper = [&] {
                std::string u = t.text;
                for (char &ch : u) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                return u;
            }();
            if (upper == "AND") t.type = Tok::And;
            else if (upper == "OR") t.type = Tok::Or;
            else if (upper == "NOT") t.type = Tok::Not;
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
                                                        : to_lower_ascii(value) == to_lower_ascii(n.value));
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

} // namespace cpzdb
