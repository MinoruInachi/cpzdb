// SPDX-License-Identifier: MIT
// 集計の画面: 今のビュー全体の集計と、グループ別の小計
#include "app.hpp"

#include "input_keys.h"

#include <algorithm>

namespace cpzdb {

namespace {

constexpr int kNameW = 88;       // 名前の列 (横にずらしても残す)
constexpr int kTableW = kScreenW - 4; // 右端のスクロールバーにかからない幅

int text_px(const std::string &text, const lv_font_t *font)
{
    lv_point_t size{};
    lv_text_get_size(&size, text.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return static_cast<int>(size.x);
}

} // namespace

const Field *DbApp::totals_row_field(int row) const
{
    if (row < 1 || row > static_cast<int>(totals_.field_ids.size())) return nullptr;
    return db_.field_by_id(totals_.field_ids[static_cast<size_t>(row - 1)]);
}

std::string DbApp::totals_title() const
{
    if (!totals_grouped_) return "Totals: " + db_.view().name;
    const Field *by = db_.field_by_id(totals_group_.field_id);
    const Field *field = db_.field_by_id(totals_field_);
    return (field ? field->name : "Records") + " by " + (by ? group_name(*by, totals_group_.unit) : "");
}

void DbApp::open_totals()
{
    if (mode_ == Mode::Card) {
        // 入力していない新規レコードは数えない。編集して条件に合わなくなったものも並びから外す
        const int id = card_id_;
        drop_blank_record(id);
        if (db_.record_by_id(id)) refresh_record(id);
    }
    if (view_incomplete_) {
        // 中断したため抽出していない並びを集計すると、ビューの集計にならない
        refresh_ids();
        if (view_incomplete_) return;
    }
    std::vector<int> field_ids;
    for (const Field &f : db_.fields)
        if (can_total(f.type)) field_ids.push_back(f.id);
    if (!compute_totals(db_, ids_, field_ids, GroupBy{}, totals_)) {
        flash(db_.cancelled() ? "Cancelled" : "Read error", true);
        return;
    }
    totals_return_ = mode_ == Mode::Card ? Mode::Card : Mode::List;
    totals_sel_ = 0;
    show_totals_table(false);
    if (!filter_error_.empty()) flash("Filter error: totals of all records", true);
}

void DbApp::close_totals()
{
    const Mode back = totals_return_ == Mode::Card && db_.record_by_id(card_id_) ? Mode::Card : Mode::List;
    totals_ = Totals{};
    totals_groups_ = Totals{};
    totals_grouped_ = false;
    set_mode(back);
}

// 表示する表を切り替え、列の幅を決める
void DbApp::show_totals_table(bool grouped)
{
    totals_grouped_ = grouped;
    totals_scroll_ = 0;
    totals_columns_.clear();
    std::vector<TotalsColumnSpec> columns;
    if (grouped) {
        const Field *by = db_.field_by_id(totals_group_.field_id);
        const Field *field = db_.field_by_id(totals_field_);
        columns = {{TotalsColumn::Name, by ? by->name : "", kNameW}, {TotalsColumn::Records, "Records", 0}};
        // 値が空のレコードがあるときだけ、値のある件数も出す (平均はこの件数で割る)。
        // なければどのグループでもレコード数と同じなので、合計や平均の場所を空ける
        const TotalRow &all = totals_groups_.all;
        const bool some_blank = !all.fields.empty() && all.fields[0].count != all.records;
        if (field && field->type == FieldType::Check) columns.push_back({TotalsColumn::Count, "Checked", 0});
        else if (field && some_blank) columns.push_back({TotalsColumn::Count, "Count", 0});
        if (field && field->type == FieldType::Number) {
            columns.push_back({TotalsColumn::Sum, "Sum", 0});
            columns.push_back({TotalsColumn::Average, "Average", 0});
        }
        if (field && field->type != FieldType::Check) {
            columns.push_back({TotalsColumn::Min, "Min", 0});
            columns.push_back({TotalsColumn::Max, "Max", 0});
        }
    } else {
        columns = {{TotalsColumn::Name, "Field", kNameW}, {TotalsColumn::Count, "Count", 0},
                   {TotalsColumn::Sum, "Sum", 0},         {TotalsColumn::Average, "Average", 0},
                   {TotalsColumn::Min, "Min", 0},         {TotalsColumn::Max, "Max", 0}};
    }
    const int rows = 1 + static_cast<int>(grouped ? totals_groups_.groups.size() : totals_.field_ids.size());
    for (size_t c = 1; c < columns.size(); ++c) {
        // 数字は同じ字幅なので、いちばん長い値の文字数で測る
        size_t longest = 0;
        for (int r = 0; r < rows; ++r) longest = std::max(longest, totals_cell(columns[c].kind, r).size());
        columns[c].width = 10 + std::max(text_px(std::string(longest, '0'), fonts_.body()),
                                         text_px(columns[c].title, fonts_.body()));
    }
    totals_columns_ = std::move(columns);
    set_mode(Mode::Totals);
    panel_.reset_scroll();
}

// 1 行目は全体、2 行目からはフィールドまたはグループ
std::string DbApp::totals_cell(TotalsColumn column, int row) const
{
    const Field *field = nullptr;
    const FieldTotal *total = nullptr;
    if (totals_grouped_) {
        const TotalRow &r = row ? totals_groups_.groups[static_cast<size_t>(row - 1)] : totals_groups_.all;
        if (column == TotalsColumn::Name) {
            const Field *by = db_.field_by_id(totals_group_.field_id);
            return !row || !by ? "(Total)" : group_key_text(*by, r.key);
        }
        if (column == TotalsColumn::Records) return std::to_string(r.records);
        field = db_.field_by_id(totals_field_);
        if (!r.fields.empty()) total = &r.fields[0];
    } else {
        field = totals_row_field(row);
        if (column == TotalsColumn::Name) return field ? field->name : "(Records)";
        if (!row) return column == TotalsColumn::Count ? std::to_string(totals_.all.records) : "";
        total = &totals_.all.fields[static_cast<size_t>(row - 1)];
    }
    if (!field || !total) return "";
    switch (column) {
    case TotalsColumn::Count: return std::to_string(total->count);
    case TotalsColumn::Sum: return total_sum_text(*field, *total);
    case TotalsColumn::Average: return total_average_text(*field, *total);
    case TotalsColumn::Min: return total_min_text(*field, *total);
    case TotalsColumn::Max: return total_max_text(*field, *total);
    default: return "";
    }
}

bool DbApp::group_totals(int field_id, const GroupBy &group)
{
    Totals result;
    std::vector<int> field_ids;
    if (field_id) field_ids.push_back(field_id);
    if (!compute_totals(db_, ids_, field_ids, group, result)) {
        flash(db_.cancelled() ? "Cancelled" : "Read error", true);
        return false;
    }
    if (!totals_grouped_) totals_overall_sel_ = totals_sel_;
    totals_groups_ = std::move(result);
    totals_field_ = field_id;
    totals_group_ = group;
    return true;
}

void DbApp::choose_totals_group()
{
    std::vector<MenuItem> items;
    std::vector<GroupBy> choices;
    int selected = 0;
    auto add = [&](const Field &f, GroupUnit unit) {
        if (totals_group_.field_id == f.id && totals_group_.unit == unit) selected = static_cast<int>(items.size());
        items.push_back({group_name(f, unit), field_type_name(f.type)});
        choices.push_back({f.id, unit});
    };
    for (const Field &f : db_.fields) {
        if (!can_group(f.type)) continue;
        if (f.type == FieldType::Date) {
            add(f, GroupUnit::Month);
            add(f, GroupUnit::Year);
        }
        add(f, GroupUnit::Value);
    }
    if (items.empty()) {
        flash("No field to group by", true);
        return;
    }
    int field_id = totals_field_;
    if (!totals_grouped_) {
        // レコード数の行なら、最初の数値のフィールドを集計する (なければレコード数だけ)
        const Field *f = totals_row_field(totals_sel_);
        for (size_t i = 0; !f && i < totals_.field_ids.size(); ++i) {
            const Field *candidate = totals_row_field(static_cast<int>(i) + 1);
            if (candidate && candidate->type == FieldType::Number) f = candidate;
        }
        field_id = f ? f->id : 0;
    }
    modals_->push<MenuModal>("Group by", items, [this, choices, field_id](int index) {
        if (!group_totals(field_id, choices[static_cast<size_t>(index)])) return;
        totals_sel_ = 0;
        show_totals_table(true);
    }, selected);
}

void DbApp::key_totals(const Key &key)
{
    const int last = static_cast<int>(totals_grouped_ ? totals_groups_.groups.size() : totals_.field_ids.size());
    if (key.nav == KEY_UP) totals_sel_ = std::max(0, totals_sel_ - 1);
    else if (key.nav == KEY_DOWN) totals_sel_ = std::min(last, totals_sel_ + 1);
    else if (key.nav == KEY_PAGEUP) totals_sel_ = std::max(0, totals_sel_ - kVisibleRows);
    else if (key.nav == KEY_PAGEDOWN) totals_sel_ = std::min(last, totals_sel_ + kVisibleRows);
    else if (key.nav == KEY_HOME) totals_sel_ = 0;
    else if (key.nav == KEY_END) totals_sel_ = last;
    else if (key.nav == KEY_LEFT) totals_scroll_ = std::max(0, totals_scroll_ - 1);
    else if (key.nav == KEY_RIGHT) ++totals_scroll_; // 上限は render_totals で決める
    else if (key.repeat) return;
    else if (key.code == KEY_G || key.code == KEY_ENTER) choose_totals_group();
    else if (key.code == KEY_N && totals_grouped_) {
        const std::vector<int> &ids = totals_.field_ids;
        if (ids.size() < 2 && (ids.empty() || totals_field_ == ids[0])) {
            flash("No other field to total");
            return;
        }
        const auto it = std::find(ids.begin(), ids.end(), totals_field_);
        const int next = it == ids.end() || it + 1 == ids.end() ? ids[0] : *(it + 1);
        // グループの並びは変わらないので、選んでいる行はそのまま
        if (group_totals(next, totals_group_)) show_totals_table(true);
    } else if (key.code == KEY_H || key.code == KEY_F1) show_help();
    else if (key.code == KEY_ESC && totals_grouped_) {
        totals_groups_ = Totals{};
        totals_sel_ = totals_overall_sel_;
        show_totals_table(false);
    } else if (key.code == KEY_ESC || key.code == KEY_T) close_totals();
}

void DbApp::render_totals()
{
    // 数字が途中で切れて別の値に見えないよう、全部が入る列だけを出す
    const int ncols = static_cast<int>(totals_columns_.size());
    auto fit_from = [&](int first) {
        int x = kNameW, c = first;
        while (c < ncols && (c == first || x + totals_columns_[static_cast<size_t>(c)].width <= kTableW))
            x += totals_columns_[static_cast<size_t>(c++)].width;
        return c; // 入らない最初の列
    };
    int max_scroll = 0;
    while (max_scroll < ncols - 2 && fit_from(1 + max_scroll) < ncols) ++max_scroll;
    totals_scroll_ = std::clamp(totals_scroll_, 0, max_scroll);
    const int first = 1 + totals_scroll_, end = fit_from(first);

    Row header;
    header.push_back({totals_columns_[0].title, kNameW});
    for (int c = first; c < end; ++c)
        header.push_back({totals_columns_[static_cast<size_t>(c)].title, totals_columns_[static_cast<size_t>(c)].width, true});
    panel_.set_header(header);
    const int rows = 1 + static_cast<int>(totals_grouped_ ? totals_groups_.groups.size() : totals_.field_ids.size());
    panel_.set_rows(rows, [&](int i) {
        Row row;
        row.push_back({totals_cell(TotalsColumn::Name, i), kNameW});
        for (int c = first; c < end; ++c) {
            const TotalsColumnSpec &column = totals_columns_[static_cast<size_t>(c)];
            row.push_back({totals_cell(column.kind, i), column.width, true});
        }
        return row;
    }, totals_sel_);
    std::string hint = totals_grouped_ ? "G:Group by N:Next field " : "G:Group by ";
    if (max_scroll) hint += "←→:More columns ";
    panel_.set_hint(hint + (totals_grouped_ ? "Esc:Back" : "Esc:List"));
}

} // namespace cpzdb
