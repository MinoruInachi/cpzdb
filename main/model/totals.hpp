// SPDX-License-Identifier: MIT
// 集計: レコードの並び (ビューの結果) について、フィールドごとの件数・合計・平均・最小・最大と、
// あるフィールドの値ごとの小計を求める。レコードは 1 件ずつ読んで捨てる。
#pragma once

#include "database.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace cpzdb {

// 1 つのフィールドの集計。空の値は数えない。
struct FieldTotal
{
    size_t count = 0;
    double sum = 0;       // 以下 Number のみ
    double min_number = 0;
    double max_number = 0;
    int decimals = 0;     // 値の小数桁数の最大
    std::string min, max; // 保存されている形の値 (Number / Date / Time)
};

struct TotalRow
{
    std::string key;    // グループの値。空なら値なし
    size_t records = 0;
    std::vector<FieldTotal> fields; // Totals::field_ids と同じ並び
};

// 日付は月ごと・年ごとにまとめる
enum class GroupUnit { Value, Month, Year };

struct GroupBy
{
    int field_id = 0; // 0 ならグループに分けない
    GroupUnit unit = GroupUnit::Value;
};

struct Totals
{
    std::vector<int> field_ids;
    TotalRow all;
    // 選択肢の順、それ以外は値の順。値なしは最後。複数のカテゴリを持つレコードはそれぞれの
    // グループに入るので、グループの合計が all より大きくなることがある。
    std::vector<TotalRow> groups;
};

bool can_total(FieldType type); // Number / Date / Time / Check
bool can_group(FieldType type); // Text / Date / Check / Radio / Category

// 中断または読み込みに失敗したら false (out は変えない)
bool compute_totals(const Database &db, const std::vector<int> &ids, const std::vector<int> &field_ids,
                    const GroupBy &group, Totals &out);

// 表示用の文字列。値がない、または型に合わないものは空。
std::string total_sum_text(const Field &field, const FieldTotal &total);
std::string total_average_text(const Field &field, const FieldTotal &total);
std::string total_min_text(const Field &field, const FieldTotal &total);
std::string total_max_text(const Field &field, const FieldTotal &total);
std::string group_name(const Field &field, GroupUnit unit); // "Date (month)" など
std::string group_key_text(const Field &field, const std::string &key);

} // namespace cpzdb
