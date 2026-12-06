// SPDX-License-Identifier: MIT
// ビューの抽出条件式 (HP 200LX の SMART 条件に相当)。
//
//   式      := or
//   or      := and ( ("OR" | "|") and )*
//   and     := not ( ("AND" | "&") not )*        ※ 並べただけでも AND
//   not     := ("NOT" | "!") not | primary
//   primary := "(" 式 ")" | 比較 | 語
//   比較    := [フィールド名] ( "=" | "<>" | "!=" | "<" | "<=" | ">" | ">=" | ":" ) 値
//            | [フィールド名]                     ※ 値が空でない (チェック済み)
//   語      := "文字列" | 単語                     ※ どれかのフィールドに含む
//
// "=" と "<>" は * ? のワイルドカードが使え、大文字小文字を区別しない。
// ":" は部分一致。数値/日付/時刻のフィールドは型に応じて大小比較する。
// 日付の値には today なども使える (例: [期限] <= today)。
#pragma once

#include "database.hpp"

#include <memory>
#include <string>

namespace cpzdb {

class Filter
{
public:
    Filter();
    ~Filter();
    Filter(Filter &&) noexcept;
    Filter &operator=(Filter &&) noexcept;

    // 空文字列は「全件一致」としてコンパイルに成功する。
    bool compile(const Database &db, const std::string &expression, std::string *error = nullptr);
    bool matches(const Database &db, const Record &record) const;
    bool empty() const { return !root_; }

    struct Node;

private:
    std::unique_ptr<Node> root_;
};

} // namespace cpzdb
