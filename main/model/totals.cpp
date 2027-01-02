// SPDX-License-Identifier: MIT
#include "totals.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

namespace cpzdb {

namespace {

// 保存されている数値 ("12.50", "1.5e-07" など) の小数桁数
int decimals_of(const std::string &raw)
{
    const size_t e = raw.find_first_of("eE");
    const size_t dot = raw.find('.');
    const size_t end = std::min(e, raw.size());
    int digits = dot < end ? static_cast<int>(end - dot - 1) : 0;
    if (e != std::string::npos) digits -= std::atoi(raw.c_str() + e + 1);
    return std::max(0, digits);
}

std::string number_text(double v, int decimals)
{
    // 桁数をそろえると長くなりすぎる値や 0 になってしまう値は、有効数字で出す
    if (decimals > 10 || std::fabs(v) >= 1e15) decimals = -1;
    return format_number(v, decimals);
}

int decimals_for(const Field &field, const FieldTotal &total)
{
    return field.decimals >= 0 ? field.decimals : total.decimals;
}

void add_value(FieldTotal &t, const Field &field, const std::string &raw)
{
    if (raw.empty()) return;
    if (field.type == FieldType::Number) {
        double v = 0;
        if (!parse_number(raw, v)) return;
        if (!t.count || v < t.min_number) {
            t.min_number = v;
            t.min = raw;
        }
        if (!t.count || v > t.max_number) {
            t.max_number = v;
            t.max = raw;
        }
        t.sum += v;
        t.decimals = std::max(t.decimals, decimals_of(raw));
    } else if (field.type == FieldType::Date || field.type == FieldType::Time) {
        // YYYY-MM-DD / HH:MM なので文字列の順が時間の順
        if (!t.count || raw < t.min) t.min = raw;
        if (!t.count || raw > t.max) t.max = raw;
    }
    ++t.count;
}

} // namespace

bool can_total(FieldType type)
{
    return type == FieldType::Number || type == FieldType::Date || type == FieldType::Time ||
           type == FieldType::Check;
}

bool can_group(FieldType type)
{
    return type == FieldType::Text || type == FieldType::Date || type == FieldType::Check ||
           type == FieldType::Radio || type == FieldType::Category;
}

bool compute_totals(const Database &db, const std::vector<int> &ids, const std::vector<int> &field_ids,
                    const GroupBy &group, Totals &out)
{
    Totals result;
    std::vector<const Field *> fields;
    for (int id : field_ids)
        if (const Field *f = db.field_by_id(id)) {
            fields.push_back(f);
            result.field_ids.push_back(id);
        }
    result.all.fields.resize(fields.size());

    const Field *by = group.field_id ? db.field_by_id(group.field_id) : nullptr;
    // 並べ替えキーが同じ値 (大文字小文字・全角半角の違い) は 1 つのグループにする。
    // カテゴリも候補の順に並べるため、選択肢と同じ扱いでキーを作る。
    Field key_field;
    if (by) {
        key_field.type = by->type == FieldType::Category ? FieldType::Radio : by->type;
        key_field.options = by->options;
    }
    std::map<std::string, TotalRow> groups;
    std::vector<std::string> keys;
    const std::string empty;
    auto value = [&](const Record &r, int field_id) -> const std::string & {
        const auto it = r.values.find(field_id);
        return it == r.values.end() ? empty : it->second;
    };

    const bool ok = db.for_each_record(ids, [&](const Record &r) {
        auto add = [&](TotalRow &row) {
            ++row.records;
            for (size_t i = 0; i < fields.size(); ++i) add_value(row.fields[i], *fields[i], value(r, fields[i]->id));
        };
        add(result.all);
        if (!by) return true;

        const std::string &raw = value(r, by->id);
        keys.clear();
        if (by->type == FieldType::Category) {
            keys = split_categories(raw);
            for (std::string &k : keys)
                for (const std::string &o : by->options)
                    if (equals_ci(o, k)) {
                        k = o;
                        break;
                    }
            // 表記の違いをそろえた結果、同じカテゴリが重なっても 1 回だけ数える
            for (size_t i = 0; i < keys.size(); ++i)
                for (size_t j = keys.size() - 1; j > i; --j)
                    if (equals_ci(keys[i], keys[j])) keys.erase(keys.begin() + static_cast<long>(j));
        } else if (by->type == FieldType::Date && group.unit != GroupUnit::Value) {
            keys.push_back(raw.substr(0, group.unit == GroupUnit::Month ? 7 : 4));
        } else {
            keys.push_back(raw);
        }
        if (keys.empty()) keys.emplace_back();
        for (const std::string &k : keys) {
            std::string sort_key(1, k.empty() ? '\2' : '\1'); // 値なしは最後
            append_sort_key(sort_key, key_field, k);
            TotalRow &row = groups[sort_key];
            if (!row.records) {
                row.key = k;
                row.fields.resize(fields.size());
            }
            add(row);
        }
        return true;
    });
    if (!ok) return false;
    result.groups.reserve(groups.size());
    for (auto &g : groups) result.groups.push_back(std::move(g.second));
    out = std::move(result);
    return true;
}

std::string total_sum_text(const Field &field, const FieldTotal &total)
{
    if (field.type != FieldType::Number || !total.count) return "";
    return number_text(total.sum, decimals_for(field, total));
}

std::string total_average_text(const Field &field, const FieldTotal &total)
{
    if (field.type != FieldType::Number || !total.count) return "";
    // 整数だけでも平均は割り切れないので、少なくとも 2 桁は出す
    return number_text(total.sum / static_cast<double>(total.count), std::max(2, decimals_for(field, total)));
}

std::string total_min_text(const Field &field, const FieldTotal &total)
{
    return total.min.empty() ? "" : display_value(field, total.min);
}

std::string total_max_text(const Field &field, const FieldTotal &total)
{
    return total.max.empty() ? "" : display_value(field, total.max);
}

std::string group_name(const Field &field, GroupUnit unit)
{
    switch (unit) {
    case GroupUnit::Month: return field.name + " (month)";
    case GroupUnit::Year: return field.name + " (year)";
    default: return field.name;
    }
}

std::string group_key_text(const Field &field, const std::string &key)
{
    if (field.type == FieldType::Check) return key.empty() ? "No" : "Yes";
    return key.empty() ? "(blank)" : key;
}

} // namespace cpzdb
