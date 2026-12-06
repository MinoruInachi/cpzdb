// SPDX-License-Identifier: MIT
// 小さな JSON 値型と読み書き (データベースファイル用)。外部依存なし。
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace cpzdb {

class Json
{
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    Json(bool value) : type_(Type::Bool), bool_(value) {}
    Json(int value) : type_(Type::Number), number_(value) {}
    Json(double value) : type_(Type::Number), number_(value) {}
    Json(const char *value) : type_(Type::String), string_(value) {}
    Json(std::string value) : type_(Type::String), string_(std::move(value)) {}

    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool is_null() const { return type_ == Type::Null; }
    bool is_array() const { return type_ == Type::Array; }
    bool is_object() const { return type_ == Type::Object; }
    bool is_string() const { return type_ == Type::String; }

    bool as_bool(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }
    double as_number(double fallback = 0) const { return type_ == Type::Number ? number_ : fallback; }
    int as_int(int fallback = 0) const { return type_ == Type::Number ? static_cast<int>(number_) : fallback; }
    const std::string &as_string() const;

    // Array
    void push(Json value);
    size_t size() const { return type_ == Type::Array ? items_.size() : members_.size(); }
    const Json &at(size_t index) const;
    const std::vector<Json> &items() const { return items_; }

    // Object (キーの挿入順を保持する)
    void set(const std::string &key, Json value);
    const Json &get(const std::string &key) const;
    bool has(const std::string &key) const;
    const std::vector<std::pair<std::string, Json>> &members() const { return members_; }

    std::string dump(int indent = 1) const;
    // 失敗時は false を返し error に理由を入れる。
    static bool parse(const std::string &text, Json &out, std::string *error = nullptr);

private:
    void dump_to(std::string &out, int indent, int depth) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0;
    std::string string_;
    std::vector<Json> items_;
    std::vector<std::pair<std::string, Json>> members_;
};

} // namespace cpzdb
