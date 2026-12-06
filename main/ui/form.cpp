// SPDX-License-Identifier: MIT
// フォームの自由配置: カードの描画とフォーム設計画面 (HP 200LX の Form Design に相当)
//
// フォーム上の「項目」は 1 つの通し番号で扱う:
//   0 .. nf-1             フィールド
//   nf .. nf+nt-1         固定の文字
//   nf+nt .. nf+nt+ns-1   枠と罫線
#include "app.hpp"

#include "input_keys.h"

#include <algorithm>
#include <cstdlib>

namespace cpzdb {

namespace {

constexpr int kFormVisible = kVisibleRows;      // 表示できる行数
constexpr uint32_t kFieldBg = 0xDDE5CB;         // 値の欄 (少し明るく)
constexpr uint32_t kFieldBgEdit = 0xB7C2A3;     // 設計中の値の欄

lv_obj_t *form_label(lv_obj_t *parent, const lv_font_t *font, const std::string &text, int x, int y, int w, int h,
                     bool wrap)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_label_set_long_mode(label, wrap ? LV_LABEL_LONG_MODE_WRAP : LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_size(label, std::max(1, w), h);
    lv_obj_set_style_pad_left(label, 1, 0);
    lv_label_set_text(label, text.c_str());
    return label;
}

void paint(lv_obj_t *label, uint32_t ink, uint32_t bg, bool filled)
{
    lv_obj_set_style_text_color(label, lv_color_hex(ink), 0);
    lv_obj_set_style_bg_color(label, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(label, filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
}

lv_obj_t *plain_obj(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, std::max(1, w), std::max(1, h));
    return obj;
}

// 枠・罫線を描く。top は表示中の先頭行。
void draw_shape(lv_obj_t *parent, const FormShape &s, int top, bool selected)
{
    const uint32_t color = selected ? theme::kError : theme::kInk;
    const int thick = selected ? 2 : 1;
    const int px = s.x * kCharPx;
    const int py = (s.y - top) * kRowH;
    if (s.kind == ShapeKind::Box) {
        lv_obj_t *box = plain_obj(parent, px, py, s.w * kCharPx, s.h * kRowH);
        lv_obj_set_style_border_width(box, thick, 0);
        lv_obj_set_style_border_color(box, lv_color_hex(color), 0);
        lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
        return;
    }
    lv_obj_t *line = s.kind == ShapeKind::HLine
                         ? plain_obj(parent, px, py + kRowH / 2 - 1, s.w * kCharPx, thick)
                         : plain_obj(parent, px + kCharPx / 2 - 1, py, thick, s.h * kRowH);
    lv_obj_set_style_bg_color(line, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
}

const char *shape_name(ShapeKind kind)
{
    switch (kind) {
    case ShapeKind::HLine: return "Line";
    case ShapeKind::VLine: return "V-line";
    default: return "Box";
    }
}

bool parse_int(const std::string &text, int &out)
{
    const std::string t = trim(text);
    if (t.empty()) return false;
    char *end = nullptr;
    const long v = std::strtol(t.c_str(), &end, 10);
    if (!end || *end != '\0') return false;
    out = static_cast<int>(v);
    return true;
}

} // namespace

// ---- 項目 -----------------------------------------------------------------

int DbApp::form_item_count() const
{
    return static_cast<int>(db_.fields.size() + db_.form_texts.size() + db_.form_shapes.size());
}

int DbApp::form_text_index(int item) const
{
    const int t = item - static_cast<int>(db_.fields.size());
    return t >= 0 && t < static_cast<int>(db_.form_texts.size()) ? t : -1;
}

int DbApp::form_shape_index(int item) const
{
    const int s = item - static_cast<int>(db_.fields.size() + db_.form_texts.size());
    return s >= 0 && s < static_cast<int>(db_.form_shapes.size()) ? s : -1;
}

std::vector<int> DbApp::form_items_in_order() const
{
    const int n = form_item_count();
    std::vector<int> items(static_cast<size_t>(n));
    std::vector<std::pair<int, int>> pos(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        items[static_cast<size_t>(i)] = i;
        int x = 0, y = 0, w = 0, h = 0;
        form_item_rect(i, x, y, w, h);
        pos[static_cast<size_t>(i)] = {y, x};
    }
    std::stable_sort(items.begin(), items.end(),
                     [&](int a, int b) { return pos[static_cast<size_t>(a)] < pos[static_cast<size_t>(b)]; });
    return items;
}

bool DbApp::form_item_rect(int item, int &x, int &y, int &w, int &h) const
{
    const int nf = static_cast<int>(db_.fields.size());
    if (item >= 0 && item < nf) {
        const FormPos &p = db_.fields[static_cast<size_t>(item)].form;
        x = p.x;
        y = p.y;
        w = p.label_w + p.w;
        h = p.h;
        return true;
    }
    if (const int t = form_text_index(item); t >= 0) {
        const FormText &ft = db_.form_texts[static_cast<size_t>(t)];
        x = ft.x;
        y = ft.y;
        w = std::max(1, std::min(display_width(ft.text), kFormCols - ft.x));
        h = 1;
        return true;
    }
    if (const int s = form_shape_index(item); s >= 0) {
        const FormShape &sh = db_.form_shapes[static_cast<size_t>(s)];
        x = sh.x;
        y = sh.y;
        w = sh.w;
        h = sh.h;
        return true;
    }
    return false;
}

std::string DbApp::form_item_name(int item) const
{
    const int nf = static_cast<int>(db_.fields.size());
    if (item >= 0 && item < nf) return db_.fields[static_cast<size_t>(item)].name;
    if (const int t = form_text_index(item); t >= 0)
        return "\"" + fit_width(db_.form_texts[static_cast<size_t>(t)].text, 16) + "\"";
    if (const int s = form_shape_index(item); s >= 0) return shape_name(db_.form_shapes[static_cast<size_t>(s)].kind);
    return "";
}

// item と重なっている別の項目の名前 (無ければ空)。枠と罫線は重ねて使うものなので数えない。
std::string DbApp::form_overlap(int item) const
{
    if (form_shape_index(item) >= 0) return "";
    int x, y, w, h;
    if (!form_item_rect(item, x, y, w, h)) return "";
    const int n = static_cast<int>(db_.fields.size() + db_.form_texts.size());
    for (int other = 0; other < n; ++other) {
        if (other == item) continue;
        int ox, oy, ow, oh;
        if (!form_item_rect(other, ox, oy, ow, oh)) continue;
        if (x < ox + ow && ox < x + w && y < oy + oh && oy < y + h) return form_item_name(other);
    }
    return "";
}

void DbApp::scroll_form_to(int y, int h)
{
    if (y < form_top_) form_top_ = y;
    if (y + h > form_top_ + kFormVisible) form_top_ = std::min(y, y + h - kFormVisible);
    form_top_ = std::clamp(form_top_, 0, std::max(0, kFormMaxRows - kFormVisible));
}

// ---- 描画 -----------------------------------------------------------------

void DbApp::draw_form(const Record *record, bool editor, int selected_item)
{
    lv_obj_clean(form_root_);
    const lv_font_t *font = fonts_.body();
    const int nf = static_cast<int>(db_.fields.size());
    const int nt = static_cast<int>(db_.form_texts.size());
    auto visible = [&](int y, int h) { return y + h > form_top_ && y < form_top_ + kFormVisible; };

    for (int t = 0; t < nt; ++t) {
        const FormText &ft = db_.form_texts[static_cast<size_t>(t)];
        if (!visible(ft.y, 1)) continue;
        const bool sel = editor && selected_item == nf + t;
        int x, y, w, h;
        form_item_rect(nf + t, x, y, w, h);
        lv_obj_t *l = form_label(form_root_, font, ft.text, ft.x * kCharPx, (ft.y - form_top_) * kRowH,
                                 (sel ? w : kFormCols - ft.x) * kCharPx, kRowH, false);
        paint(l, sel ? theme::kSelectInk : theme::kInk, theme::kSelect, sel);
    }

    for (int i = 0; i < nf; ++i) {
        const Field &f = db_.fields[static_cast<size_t>(i)];
        const FormPos &p = f.form;
        if (!visible(p.y, p.h)) continue;
        const bool sel = selected_item == i;
        const int py = (p.y - form_top_) * kRowH;
        if (p.label_w > 0) {
            // 枠の左辺と重ならないよう 1px 右から。内側の余白は付けない。
            lv_obj_t *l = form_label(form_root_, font, f.name, p.x * kCharPx + 1, py, p.label_w * kCharPx - 2, kRowH, false);
            lv_obj_set_style_pad_left(l, 0, 0);
            if (editor && sel) paint(l, theme::kSelectInk, theme::kSelect, true);
            else paint(l, editor ? theme::kInk : theme::kDim, theme::kLcd, false);
        }
        std::string text;
        if (record) {
            const std::string raw = db_.value(*record, f.id);
            text = (f.type == FieldType::Note && p.h > 1) ? raw : display_value(f, raw);
        } else if (editor) {
            text = field_type_name(f.type);
        }
        lv_obj_t *v = form_label(form_root_, font, text, (p.x + p.label_w) * kCharPx, py, p.w * kCharPx - 1,
                                 p.h * kRowH - 1, p.h > 1);
        if (sel) paint(v, theme::kSelectInk, editor ? theme::kCell : theme::kSelect, true);
        else paint(v, theme::kInk, editor ? kFieldBgEdit : kFieldBg, true);
    }

    // 枠と罫線は欄の縁に重なるので最後に描く
    for (size_t s = 0; s < db_.form_shapes.size(); ++s) {
        const FormShape &sh = db_.form_shapes[s];
        if (!visible(sh.y, sh.h)) continue;
        draw_shape(form_root_, sh, form_top_, editor && selected_item == nf + nt + static_cast<int>(s));
    }

    // 縦に収まらないときはスクロール位置を右端に出す
    const int rows = std::max(db_.form_rows(), form_top_ + kFormVisible);
    if (rows > kFormVisible) {
        const int area = kFormVisible * kRowH;
        const int h = std::max(6, area * kFormVisible / rows);
        const int y = (area - h) * form_top_ / std::max(1, rows - kFormVisible);
        lv_obj_t *bar = plain_obj(form_root_, kScreenW - 2, y, 2, h);
        lv_obj_set_style_bg_color(bar, lv_color_hex(theme::kDim), 0);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    }
}

void DbApp::render_form_editor()
{
    const int nf = static_cast<int>(db_.fields.size());
    form_sel_ = std::clamp(form_sel_, 0, std::max(0, form_item_count() - 1));
    int x = 0, y = 0, w = 0, h = 0;
    form_item_rect(form_sel_, x, y, w, h);
    std::string info = form_item_name(form_sel_) + "  " + std::to_string(x) + "," + std::to_string(y);
    if (form_sel_ < nf) {
        const FormPos &p = db_.fields[static_cast<size_t>(form_sel_)].form;
        info += " L" + std::to_string(p.label_w) + " W" + std::to_string(p.w);
        if (p.h > 1) info += " H" + std::to_string(p.h);
    } else if (const int s = form_shape_index(form_sel_); s >= 0) {
        const FormShape &sh = db_.form_shapes[static_cast<size_t>(s)];
        if (sh.kind != ShapeKind::VLine) info += " W" + std::to_string(sh.w);
        if (sh.kind != ShapeKind::HLine) info += " H" + std::to_string(sh.h);
    }
    panel_.set_header({{"Form", 40}, {info, 0}}, db_.custom_form ? "" : "auto");
    panel_.set_rows(0, [](int) { return Row{}; }, -1);
    scroll_form_to(y, h);
    // 見本として、カードから来たならそのレコード、それ以外は一覧で選んでいるレコードを表示する
    int id = form_return_ == Mode::Card ? card_id_ : 0;
    if (!db_.record_by_id(id) && list_sel_ >= 0 && list_sel_ < static_cast<int>(ids_.size()))
        id = ids_[static_cast<size_t>(list_sel_)];
    draw_form(db_.record_by_id(id), true, form_sel_);
    const std::string overlap = form_overlap(form_sel_);
    if (!overlap.empty()) panel_.set_hint("Overlaps " + overlap);
    else panel_.set_hint("Arrows:Move -=:Width ,.:Height N:Next Ent:More");
}

// ---- 操作 -----------------------------------------------------------------

void DbApp::open_form_editor(int select_field_index)
{
    if (!db_.custom_form) {
        db_.auto_layout_form();
        db_.form_texts.clear();
        db_.form_shapes.clear();
    }
    form_return_ = mode_;
    form_sel_ = std::max(0, select_field_index);
    form_top_ = 0;
    set_mode(Mode::Form);
}

void DbApp::form_changed()
{
    db_.custom_form = true;
    save();
}

void DbApp::move_form_item(int item, int dx, int dy)
{
    const int nf = static_cast<int>(db_.fields.size());
    if (item >= 0 && item < nf) {
        Field &f = db_.fields[static_cast<size_t>(item)];
        f.form.x += dx;
        f.form.y += dy;
        clamp_form_pos(f.form, f.type == FieldType::Note);
    } else if (const int t = form_text_index(item); t >= 0) {
        FormText &ft = db_.form_texts[static_cast<size_t>(t)];
        ft.x = std::clamp(ft.x + dx, 0, kFormCols - 1);
        ft.y = std::clamp(ft.y + dy, 0, kFormMaxRows - 1);
    } else if (const int s = form_shape_index(item); s >= 0) {
        FormShape &sh = db_.form_shapes[static_cast<size_t>(s)];
        sh.x += dx;
        sh.y += dy;
        clamp_form_shape(sh);
    } else {
        return;
    }
    form_changed();
}

void DbApp::resize_form_item(int item, int dlabel, int dw, int dh)
{
    if (const int s = form_shape_index(item); s >= 0) {
        FormShape &sh = db_.form_shapes[static_cast<size_t>(s)];
        if (dlabel) return;
        if ((dw && sh.kind == ShapeKind::VLine) || (dh && sh.kind == ShapeKind::HLine)) {
            flash(dw ? "Change a vertical line's height (,/.)" : "Change a line's width (-/=)", true);
            return;
        }
        // 右端・下端に当たったら左・上へずらして広げる
        if (dw > 0 && sh.x + sh.w + dw > kFormCols) sh.x -= dw;
        if (dh > 0 && sh.y + sh.h + dh > kFormMaxRows) sh.y -= dh;
        sh.w += dw;
        sh.h += dh;
        clamp_form_shape(sh);
        form_changed();
        return;
    }
    if (item < 0 || item >= static_cast<int>(db_.fields.size())) {
        flash("Text has no size (edit it with Enter)", true);
        return;
    }
    Field &f = db_.fields[static_cast<size_t>(item)];
    if (dh && f.type != FieldType::Note) {
        flash("Only notes can be taller", true);
        return;
    }
    FormPos &p = f.form;
    // 右端に当たったら左へずらして広げる
    if (dw > 0 && p.x + p.label_w + p.w + dw > kFormCols && p.x > 0) p.x -= dw;
    if (dlabel > 0 && p.x + p.label_w + p.w + dlabel > kFormCols && p.x > 0) p.x -= dlabel;
    p.label_w += dlabel;
    p.w += dw;
    p.h += dh;
    clamp_form_pos(p, f.type == FieldType::Note);
    form_changed();
}

// which: 0 見出し幅, 1 幅, 2 高さ
void DbApp::prompt_form_number(int item, int which)
{
    if (const int s = form_shape_index(item); s >= 0) {
        const FormShape &sh = db_.form_shapes[static_cast<size_t>(s)];
        const int cur = which == 2 ? sh.h : sh.w;
        modals_->push<PromptModal>(std::string(which == 2 ? "Height (rows)" : "Width (columns)") + " - " +
                                       shape_name(sh.kind),
                                   std::to_string(cur), [this, s, which](const std::string &text, std::string &error) {
            if (s >= static_cast<int>(db_.form_shapes.size())) return true;
            FormShape sh = db_.form_shapes[static_cast<size_t>(s)];
            const int min = which != 2 && sh.kind == ShapeKind::Box ? 2 : 1;
            const int max = which == 2 ? kFormMaxRows : kFormCols;
            int v = 0;
            if (!parse_int(text, v) || v < min || v > max) {
                error = "Enter a number from " + std::to_string(min) + " to " + std::to_string(max);
                return false;
            }
            (which == 2 ? sh.h : sh.w) = v;
            clamp_form_shape(sh);
            db_.form_shapes[static_cast<size_t>(s)] = sh;
            form_changed();
            return true;
        }, false);
        return;
    }
    if (item < 0 || item >= static_cast<int>(db_.fields.size())) return;
    const Field &f = db_.fields[static_cast<size_t>(item)];
    static const char *titles[] = {"Label width (0 hides the label)", "Value width", "Height (rows)"};
    const int cur = which == 0 ? f.form.label_w : which == 1 ? f.form.w : f.form.h;
    const int id = f.id;
    modals_->push<PromptModal>(std::string(titles[which]) + " - " + f.name, std::to_string(cur),
                               [this, id, which](const std::string &text, std::string &error) {
        Field *fp = db_.field_by_id(id);
        if (!fp) return true;
        FormPos p = fp->form;
        const int max = which == 0 ? kFormCols - 1 : which == 1 ? kFormCols - p.label_w : kFormMaxHeight;
        const int min = which == 0 ? 0 : 1;
        int v = 0;
        if (!parse_int(text, v) || v < min || v > max) {
            error = "Enter a number from " + std::to_string(min) + " to " + std::to_string(max);
            return false;
        }
        (which == 0 ? p.label_w : which == 1 ? p.w : p.h) = v;
        if (p.x + p.label_w + p.w > kFormCols) p.x = kFormCols - p.label_w - p.w;
        clamp_form_pos(p, fp->type == FieldType::Note);
        fp->form = p;
        form_changed();
        return true;
    }, false);
}

void DbApp::prompt_form_position(int item)
{
    int x, y, w, h;
    if (!form_item_rect(item, x, y, w, h)) return;
    modals_->push<PromptModal>("Position: column, row - " + form_item_name(item),
                               std::to_string(x) + "," + std::to_string(y),
                               [this, item](const std::string &text, std::string &error) {
        const size_t comma = text.find(',');
        int nx = 0, ny = 0;
        if (comma == std::string::npos || !parse_int(text.substr(0, comma), nx) || !parse_int(text.substr(comma + 1), ny) ||
            nx < 0 || ny < 0) {
            error = "Enter column,row  e.g. 10,3";
            return false;
        }
        int cx, cy, cw, ch;
        form_item_rect(item, cx, cy, cw, ch);
        move_form_item(item, nx - cx, ny - cy);
        return true;
    }, false);
}

void DbApp::add_form_text()
{
    modals_->push<PromptModal>("New text on the form", "", [this](const std::string &text, std::string &error) {
        const std::string t = trim(text);
        if (t.empty()) {
            error = "Enter some text";
            return false;
        }
        // 選んでいる項目の下 (無ければ末尾) に置く
        int x = 0, y = db_.form_rows(), w = 0, h = 0;
        if (form_item_rect(form_sel_, x, y, w, h)) y += h;
        db_.form_texts.push_back({x, std::min(y, kFormMaxRows - 1), t});
        // 固定文字の末尾 = 枠・罫線の直前の番号
        form_sel_ = static_cast<int>(db_.fields.size() + db_.form_texts.size()) - 1;
        form_changed();
        flash("Move it with the arrow keys");
        return true;
    });
}

void DbApp::add_form_shape(ShapeKind kind)
{
    // 選んでいる項目を基準に置く: 枠はそれを囲み、横線はその下、縦線はその右
    int x = 0, y = db_.form_rows(), w = kFormCols, h = 1;
    const bool has_sel = form_item_rect(form_sel_, x, y, w, h);
    if (!has_sel) y = std::min(y, kFormMaxRows - 1);
    FormShape s{kind, x, y, w, h};
    if (kind == ShapeKind::Box) {
        s.x = x - 1;
        s.w = w + 2;
    } else if (kind == ShapeKind::HLine) {
        if (has_sel) s.y = y + h;
    } else {
        s.x = x + w;
    }
    clamp_form_shape(s);
    db_.form_shapes.push_back(s);
    form_sel_ = form_item_count() - 1;
    form_changed();
    flash(kind == ShapeKind::Box ? "Arrows:Move -=:Width ,.:Height" : "Arrows:Move -=,.:Length");
}

void DbApp::add_form_line_menu()
{
    modals_->push<MenuModal>("Add line", std::vector<MenuItem>{{"Horizontal line", ""}, {"Vertical line", ""}},
                             [this](int index) { add_form_shape(index == 0 ? ShapeKind::HLine : ShapeKind::VLine); });
}

void DbApp::delete_form_item(int item)
{
    if (const int t = form_text_index(item); t >= 0) {
        db_.form_texts.erase(db_.form_texts.begin() + t);
    } else if (const int s = form_shape_index(item); s >= 0) {
        db_.form_shapes.erase(db_.form_shapes.begin() + s);
    } else {
        flash("Fields stay on the form (delete them in Design)", true);
        return;
    }
    form_sel_ = std::max(0, item - 1);
    form_changed();
    flash("Deleted");
}

void DbApp::edit_form_text(int text_index)
{
    if (text_index < 0 || text_index >= static_cast<int>(db_.form_texts.size())) return;
    modals_->push<PromptModal>("Text", db_.form_texts[static_cast<size_t>(text_index)].text,
                               [this, text_index](const std::string &text, std::string &error) {
        const std::string t = trim(text);
        if (t.empty()) {
            error = "Enter some text (D deletes it)";
            return false;
        }
        db_.form_texts[static_cast<size_t>(text_index)].text = t;
        form_changed();
        return true;
    });
}

void DbApp::reset_form_layout()
{
    modals_->push<ConfirmModal>("Go back to the automatic layout? Text, boxes and lines are removed.", [this] {
        db_.custom_form = false;
        db_.form_texts.clear();
        db_.form_shapes.clear();
        db_.auto_layout_form();
        save();
        form_sel_ = 0;
        form_top_ = 0;
        flash("Automatic layout");
    });
}

void DbApp::form_item_menu(int item)
{
    const int nf = static_cast<int>(db_.fields.size());
    struct Entry
    {
        std::string label;
        std::function<void()> action;
    };
    auto entries = std::make_shared<std::vector<Entry>>();
    const int t = form_text_index(item);
    const int s = form_shape_index(item);
    if (item >= 0 && item < nf) {
        const Field &f = db_.fields[static_cast<size_t>(item)];
        entries->push_back({"Label width: " + std::to_string(f.form.label_w), [this, item] { prompt_form_number(item, 0); }});
        entries->push_back({"Value width: " + std::to_string(f.form.w), [this, item] { prompt_form_number(item, 1); }});
        if (f.type == FieldType::Note)
            entries->push_back({"Height: " + std::to_string(f.form.h), [this, item] { prompt_form_number(item, 2); }});
    } else if (t >= 0) {
        entries->push_back({"Edit text", [this, t] { edit_form_text(t); }});
    } else if (s >= 0) {
        const FormShape &sh = db_.form_shapes[static_cast<size_t>(s)];
        if (sh.kind != ShapeKind::VLine)
            entries->push_back({"Width: " + std::to_string(sh.w), [this, item] { prompt_form_number(item, 1); }});
        if (sh.kind != ShapeKind::HLine)
            entries->push_back({"Height: " + std::to_string(sh.h), [this, item] { prompt_form_number(item, 2); }});
    }
    entries->push_back({"Position...", [this, item] { prompt_form_position(item); }});
    if (t >= 0 || s >= 0) entries->push_back({"Delete", [this, item] { delete_form_item(item); }});
    entries->push_back({"Add text", [this] { add_form_text(); }});
    entries->push_back({"Add box", [this] { add_form_shape(ShapeKind::Box); }});
    entries->push_back({"Add line", [this] { add_form_line_menu(); }});
    entries->push_back({"Automatic layout", [this] { reset_form_layout(); }});
    std::vector<MenuItem> items;
    for (const auto &e : *entries) items.push_back({e.label, ""});
    modals_->push<MenuModal>(form_item_name(item), items,
                             [entries](int index) { (*entries)[static_cast<size_t>(index)].action(); });
}

void DbApp::key_form(const Key &key)
{
    const int nf = static_cast<int>(db_.fields.size());
    const int n = form_item_count();
    if (!n) return;
    const bool arrow = key.nav == KEY_UP || key.nav == KEY_DOWN || key.nav == KEY_LEFT || key.nav == KEY_RIGHT;
    if (arrow && key.shift) {
        if (key.nav == KEY_LEFT || key.nav == KEY_RIGHT) resize_form_item(form_sel_, 0, key.nav == KEY_RIGHT ? 1 : -1, 0);
        else resize_form_item(form_sel_, 0, 0, key.nav == KEY_DOWN ? 1 : -1);
    } else if (arrow) {
        move_form_item(form_sel_, key.nav == KEY_LEFT ? -1 : key.nav == KEY_RIGHT ? 1 : 0,
                       key.nav == KEY_UP ? -1 : key.nav == KEY_DOWN ? 1 : 0);
    } else if (key.code == KEY_MINUS || key.code == KEY_EQUAL) {
        resize_form_item(form_sel_, 0, key.code == KEY_EQUAL ? 1 : -1, 0);
    } else if (key.code == KEY_COMMA || key.code == KEY_DOT) {
        resize_form_item(form_sel_, 0, 0, key.code == KEY_DOT ? 1 : -1);
    } else if (key.code == KEY_LEFTBRACE || key.code == KEY_RIGHTBRACE) {
        if (form_sel_ < nf) resize_form_item(form_sel_, key.code == KEY_RIGHTBRACE ? 1 : -1, 0, 0);
    } else if (key.code == KEY_N || key.code == KEY_P || key.code == KEY_TAB) {
        const auto order = form_items_in_order();
        const auto it = std::find(order.begin(), order.end(), form_sel_);
        int pos = it == order.end() ? 0 : static_cast<int>(it - order.begin());
        pos = (pos + (key.code == KEY_P ? n - 1 : 1)) % n;
        form_sel_ = order[static_cast<size_t>(pos)];
    } else if (key.repeat) {
        return;
    } else if (key.code == KEY_ENTER) {
        form_item_menu(form_sel_);
    } else if (key.code == KEY_T) {
        add_form_text();
    } else if (key.code == KEY_B) {
        add_form_shape(ShapeKind::Box);
    } else if (key.code == KEY_L) {
        add_form_line_menu();
    } else if (key.code == KEY_D || key.code == KEY_DELETE) {
        if (form_text_index(form_sel_) >= 0) {
            const int item = form_sel_;
            modals_->push<ConfirmModal>("Delete text " + form_item_name(item) + "?",
                                        [this, item] { delete_form_item(item); });
        } else {
            delete_form_item(form_sel_); // 枠・罫線はすぐ消す (フィールドは消せない旨を表示)
        }
    } else if (key.code == KEY_R) {
        reset_form_layout();
    } else if (key.code == KEY_H || key.code == KEY_F1) {
        show_help();
    } else if (key.code == KEY_ESC) {
        if (form_return_ == Mode::Card && form_sel_ < nf) card_sel_ = form_sel_;
        if (form_return_ == Mode::Design && form_sel_ < nf) design_sel_ = form_sel_;
        set_mode(form_return_ == Mode::Form ? Mode::Design : form_return_);
    }
}

} // namespace cpzdb
