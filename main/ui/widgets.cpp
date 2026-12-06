// SPDX-License-Identifier: MIT
#include "widgets.hpp"

#include "input_keys.h"

#if LV_USE_FREETYPE
#include "lvgl/src/libs/freetype/lv_freetype.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace cpzdb {

namespace {

void plain(lv_obj_t *obj)
{
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
}

lv_obj_t *make_rect(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, lv_opa_t opa = LV_OPA_COVER)
{
    lv_obj_t *obj = lv_obj_create(parent);
    plain(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, opa, 0);
    return obj;
}

lv_obj_t *make_text(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, "");
    return label;
}

bool file_exists(const std::string &path)
{
    std::ifstream f(path);
    return f.good();
}

} // namespace

// ---- Fonts ----------------------------------------------------------------

Fonts::~Fonts()
{
#if LV_USE_FREETYPE
    if (body_) lv_freetype_font_delete(body_);
    if (small_) lv_freetype_font_delete(small_);
#endif
}

const lv_font_t *Fonts::fallback()
{
#if defined(LV_FONT_SOURCE_HAN_SANS_SC_14_CJK) && LV_FONT_SOURCE_HAN_SANS_SC_14_CJK
    return &lv_font_source_han_sans_sc_14_cjk;
#else
    return &lv_font_montserrat_12;
#endif
}

void Fonts::init()
{
#if LV_USE_FREETYPE
    std::vector<std::string> candidates;
    if (const char *env = std::getenv("CPZDB_FONT")) candidates.push_back(env);
    candidates.insert(candidates.end(), {
        "/usr/share/APPLaunch/share/font/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJKjp-Regular.otf",
        "./APPLaunch/share/font/NotoSansCJK-Regular.ttc",
    });
    for (const auto &path : candidates) {
        if (path.empty() || !file_exists(path)) continue;
        body_ = lv_freetype_font_create(path.c_str(), LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 12,
                                        LV_FREETYPE_FONT_STYLE_NORMAL);
        small_ = lv_freetype_font_create(path.c_str(), LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 11,
                                         LV_FREETYPE_FONT_STYLE_NORMAL);
        if (body_) {
            LV_LOG_USER("cpzdb font: %s", path.c_str());
            break;
        }
    }
    // 字形が無い文字は内蔵フォントで補う
    if (body_) body_->fallback = &lv_font_montserrat_12;
    if (small_) small_->fallback = &lv_font_montserrat_10;
#endif
}

// ---- RowPanel -------------------------------------------------------------

RowPanel::~RowPanel()
{
    if (flash_timer_) lv_timer_delete(flash_timer_);
}

void RowPanel::create(lv_obj_t *parent, const Fonts &fonts)
{
    fonts_ = &fonts;
    root_ = make_rect(parent, 0, 0, kScreenW, kContentH, theme::kLcd);

    auto init_row = [&](RowObjs &row, int y, uint32_t color, lv_opa_t opa) {
        row.bg = make_rect(root_, 0, y, kScreenW, kRowH, color, opa);
        for (auto &label : row.labels) {
            label = make_text(row.bg, fonts.body(), theme::kInk);
            lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS); // 英字は幅が一定でないので末尾を … にする
            lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
        }
    };
    init_row(header_, 0, theme::kHeader, LV_OPA_COVER);
    header_right_ = lv_label_create(header_.bg);
    lv_obj_set_style_text_font(header_right_, fonts.small(), 0);
    lv_obj_set_style_text_color(header_right_, lv_color_hex(theme::kDim), 0);
    lv_obj_set_style_bg_color(header_right_, lv_color_hex(theme::kHeader), 0);
    lv_obj_set_style_bg_opa(header_right_, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(header_right_, 4, 0);
    lv_obj_set_style_pad_right(header_right_, 3, 0);
    lv_obj_set_height(header_right_, kRowH);
    lv_obj_align(header_right_, LV_ALIGN_TOP_RIGHT, 0, 1);
    lv_label_set_text(header_right_, "");
    for (int i = 0; i < kVisibleRows; ++i) init_row(rows_[i], kRowH * (i + 1), theme::kLcd, LV_OPA_TRANSP);

    empty_label_ = make_text(root_, fonts.body(), theme::kDim);
    lv_obj_set_width(empty_label_, kScreenW);
    lv_obj_set_style_text_align(empty_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(empty_label_, 0, kRowH * 3);

    scrollbar_ = make_rect(root_, kScreenW - 2, kRowH, 2, 10, theme::kDim);
    lv_obj_add_flag(scrollbar_, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *bar = make_rect(root_, 0, kContentH - kHintH, kScreenW, kHintH, theme::kBar);
    hint_ = make_text(bar, fonts.small(), theme::kBarInk);
    lv_obj_set_size(hint_, kScreenW - 4, kHintH);
    lv_obj_set_pos(hint_, 2, 1);
}

void RowPanel::layout_row(RowObjs &row, const Row &cells, bool selected, int selected_col)
{
    int x = 2;
    for (int i = 0; i < kMaxCols; ++i) {
        lv_obj_t *label = row.labels[i];
        if (i >= static_cast<int>(cells.size()) || x >= kScreenW) {
            lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const Cell &cell = cells[i];
        int w = cell.width > 0 ? cell.width : kScreenW - x - 2;
        w = std::min(w, kScreenW - x);
        lv_obj_remove_flag(label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(label, x, 0);
        lv_obj_set_size(label, w - (cell.right ? 8 : 4), kRowH);
        lv_obj_set_style_text_align(label, cell.right ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_text(label, cell.text.c_str());
        const bool cell_sel = selected && selected_col == i;
        lv_obj_set_style_bg_opa(label, cell_sel ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(label, lv_color_hex(theme::kCell), 0);
        lv_obj_set_style_text_color(label, lv_color_hex(selected ? theme::kSelectInk : theme::kInk), 0);
        x += w;
    }
    lv_obj_set_style_bg_opa(row.bg, selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(row.bg, lv_color_hex(theme::kSelect), 0);
}

void RowPanel::set_header(const Row &cells, const std::string &right_text)
{
    layout_row(header_, cells, false, -1);
    lv_obj_set_style_bg_opa(header_.bg, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(header_.bg, lv_color_hex(theme::kHeader), 0);
    lv_label_set_text(header_right_, right_text.c_str());
    if (right_text.empty()) lv_obj_add_flag(header_right_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(header_right_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(header_right_);
}

void RowPanel::set_rows(const std::vector<Row> &rows, int selected, int selected_col, const std::string &empty_text)
{
    set_rows(static_cast<int>(rows.size()), [&](int i) { return rows[static_cast<size_t>(i)]; }, selected,
             selected_col, empty_text);
}

void RowPanel::set_rows(int n, const RowFn &make, int selected, int selected_col, const std::string &empty_text)
{
    if (selected >= 0) {
        if (selected < top_) top_ = selected;
        if (selected >= top_ + kVisibleRows) top_ = selected - kVisibleRows + 1;
    }
    top_ = std::max(0, std::min(top_, n - kVisibleRows));
    static const Row kEmpty;
    for (int i = 0; i < kVisibleRows; ++i) {
        const int index = top_ + i;
        layout_row(rows_[i], index < n ? make(index) : kEmpty, index == selected && index < n, selected_col);
    }
    if (n == 0 && !empty_text.empty()) {
        lv_label_set_text(empty_label_, empty_text.c_str());
        lv_obj_remove_flag(empty_label_, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(empty_label_, LV_OBJ_FLAG_HIDDEN);
    }
    if (n > kVisibleRows) {
        const int area = kRowH * kVisibleRows;
        const int h = std::max(6, area * kVisibleRows / n);
        const int y = kRowH + (area - h) * top_ / std::max(1, n - kVisibleRows);
        lv_obj_set_pos(scrollbar_, kScreenW - 2, y);
        lv_obj_set_height(scrollbar_, h);
        lv_obj_remove_flag(scrollbar_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(scrollbar_);
    } else {
        lv_obj_add_flag(scrollbar_, LV_OBJ_FLAG_HIDDEN);
    }
}

void RowPanel::set_hint(const std::string &hint)
{
    hint_text_ = hint;
    if (!flash_timer_) restore_hint();
}

void RowPanel::restore_hint()
{
    lv_label_set_text(hint_, hint_text_.c_str());
    lv_obj_set_style_text_color(hint_, lv_color_hex(theme::kBarInk), 0);
}

void RowPanel::flash(const std::string &message, bool error)
{
    lv_label_set_text(hint_, message.c_str());
    lv_obj_set_style_text_color(hint_, lv_color_hex(error ? 0xFFB0A0 : 0xFFFFFF), 0);
    if (flash_timer_) lv_timer_delete(flash_timer_);
    flash_timer_ = lv_timer_create(flash_timer_cb, error ? 3500 : 2000, this);
    lv_timer_set_repeat_count(flash_timer_, 1);
}

void RowPanel::flash_timer_cb(lv_timer_t *timer)
{
    auto *self = static_cast<RowPanel *>(lv_timer_get_user_data(timer));
    self->flash_timer_ = nullptr; // repeat_count 1 なので LVGL が削除する
    self->restore_hint();
}

// ---- Modal ----------------------------------------------------------------

Modal::~Modal()
{
    if (box_) lv_obj_delete(box_);
}

lv_obj_t *Modal::make_box(int w, int h, lv_align_t align, int y)
{
    box_ = lv_obj_create(host_.layer());
    plain(box_);
    lv_obj_set_size(box_, w, h);
    lv_obj_align(box_, align, 0, y);
    lv_obj_set_style_bg_color(box_, lv_color_hex(theme::kLcd), 0);
    lv_obj_set_style_bg_opa(box_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box_, lv_color_hex(theme::kInk), 0);
    lv_obj_set_style_border_width(box_, 2, 0);
    lv_obj_set_style_radius(box_, 2, 0);
    lv_obj_set_style_shadow_width(box_, 6, 0);
    lv_obj_set_style_shadow_color(box_, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_opa(box_, LV_OPA_40, 0);
    return box_;
}

lv_obj_t *Modal::make_label(lv_obj_t *parent, const std::string &text, int x, int y, int w)
{
    lv_obj_t *label = make_text(parent, host_.fonts().body(), theme::kInk);
    lv_label_set_text(label, text.c_str());
    lv_obj_set_pos(label, x, y);
    lv_obj_set_size(label, w, kRowH);
    return label;
}

void Modal::close()
{
    host_.close(this);
}

ModalHost::~ModalHost()
{
    close_all();
    collect_garbage();
}

void ModalHost::close(Modal *modal)
{
    for (auto it = stack_.begin(); it != stack_.end(); ++it) {
        if (it->get() != modal) continue;
        modal->on_close();
        if (modal->box()) lv_obj_add_flag(modal->box(), LV_OBJ_FLAG_HIDDEN);
        graveyard_.push_back(std::move(*it));
        stack_.erase(it);
        return;
    }
}

void ModalHost::close_all()
{
    while (!stack_.empty()) close(stack_.back().get());
}

bool ModalHost::dispatch(const Key &key)
{
    if (stack_.empty()) return false;
    stack_.back()->on_key(key);
    return true;
}

void ModalHost::collect_garbage()
{
    graveyard_.clear();
}

// ---- MenuModal ------------------------------------------------------------

MenuModal::MenuModal(ModalHost &host, std::string title, std::vector<MenuItem> items, SelectFn on_select,
                     int selected)
    : Modal(host), title_(std::move(title)), items_(std::move(items)), on_select_(std::move(on_select)),
      selected_(std::clamp(selected, 0, std::max(0, static_cast<int>(items_.size()) - 1)))
{
    build();
}

MenuModal::MenuModal(ModalHost &host, std::string title, std::vector<MenuItem> items, MultiFn on_done)
    : Modal(host), title_(std::move(title)), items_(std::move(items)), on_multi_(std::move(on_done)), multi_(true)
{
    build();
}

void MenuModal::build()
{
    rows_ = std::min<int>(static_cast<int>(items_.size()), 7);
    rows_ = std::max(rows_, 1);
    const int w = 232;
    const int h = kRowH * (rows_ + 1) + 10;
    make_box(w, h);
    lv_obj_t *title = make_label(box_, title_, 6, 3, w - 12);
    lv_obj_set_style_text_color(title, lv_color_hex(theme::kDim), 0);
    for (int i = 0; i < rows_; ++i) {
        lv_obj_t *bg = make_rect(box_, 3, 5 + kRowH * (i + 1), w - 6, kRowH, theme::kSelect, LV_OPA_TRANSP);
        lv_obj_t *label = make_text(bg, host_.fonts().body(), theme::kInk);
        lv_obj_set_pos(label, 4, 0);
        lv_obj_set_size(label, w - 14, kRowH);
        lv_obj_t *hint = make_text(bg, host_.fonts().small(), theme::kDim);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(hint, w - 80, 1);
        lv_obj_set_size(hint, 70, kRowH);
        row_bg_.push_back(bg);
        row_label_.push_back(label);
        row_hint_.push_back(hint);
    }
    render();
}

void MenuModal::render()
{
    const int n = static_cast<int>(items_.size());
    if (selected_ < top_) top_ = selected_;
    if (selected_ >= top_ + rows_) top_ = selected_ - rows_ + 1;
    for (int i = 0; i < rows_; ++i) {
        const int index = top_ + i;
        const bool sel = index == selected_;
        std::string text;
        std::string hint;
        if (index < n) {
            text = multi_ ? std::string(items_[index].checked ? "[x] " : "[ ] ") + items_[index].label
                          : items_[index].label;
            hint = items_[index].hint;
        } else if (n == 0 && i == 0) {
            text = "(no items)";
        }
        lv_label_set_text(row_label_[i], text.c_str());
        lv_label_set_text(row_hint_[i], hint.c_str());
        lv_obj_set_style_bg_opa(row_bg_[i], sel && index < n ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(row_label_[i], lv_color_hex(sel ? theme::kSelectInk : theme::kInk), 0);
        lv_obj_set_style_text_color(row_hint_[i], lv_color_hex(sel ? theme::kBarInk : theme::kDim), 0);
    }
    // スクロール位置を題名の右に表示
    if (n > rows_) {
        lv_obj_t *title = lv_obj_get_child(box_, 0);
        lv_label_set_text_fmt(title, "%s  (%d/%d)", title_.c_str(), selected_ + 1, n);
    }
}

void MenuModal::on_key(const Key &key)
{
    const int n = static_cast<int>(items_.size());
    if (key.nav == KEY_UP) {
        if (n) selected_ = (selected_ + n - 1) % n;
    } else if (key.nav == KEY_DOWN) {
        if (n) selected_ = (selected_ + 1) % n;
    } else if (key.nav == KEY_PAGEUP || key.nav == KEY_LEFT) {
        selected_ = std::max(0, selected_ - rows_);
    } else if (key.nav == KEY_PAGEDOWN || key.nav == KEY_RIGHT) {
        selected_ = std::max(0, std::min(n - 1, selected_ + rows_));
    } else if (key.code == KEY_ESC) {
        if (key.repeat) return;
        auto cancel = on_cancel;
        close();
        if (cancel) cancel();
        return;
    } else if (multi_ && key.code == KEY_SPACE) {
        if (n) items_[selected_].checked = !items_[selected_].checked;
    } else if (key.code == KEY_ENTER) {
        if (key.repeat) return;
        if (multi_) {
            std::vector<bool> checked;
            for (const auto &item : items_) checked.push_back(item.checked);
            if (on_enter_item && n && on_enter_item(selected_, checked)) return;
            auto done = on_multi_;
            close();
            if (done) done(checked);
        } else {
            if (!n) return;
            auto select = on_select_;
            const int index = selected_;
            close();
            if (select) select(index);
        }
        return;
    } else if (!multi_ && key.code >= KEY_1 && key.code <= KEY_9) {
        // 数字キーで直接選択
        const int index = static_cast<int>(key.code - KEY_1);
        if (index < n) {
            auto select = on_select_;
            close();
            if (select) select(index);
            return;
        }
    } else {
        return;
    }
    render();
}

// ---- PromptModal ----------------------------------------------------------

PromptModal::PromptModal(ModalHost &host, std::string title, std::string initial, SubmitFn on_submit, bool ime)
    : Modal(host), on_submit_(std::move(on_submit))
{
    const int w = kScreenW - 8;
    make_box(w, 62, LV_ALIGN_BOTTOM_MID, -2);
    make_label(box_, title, 6, 2, w - 12);
    textarea_ = lv_textarea_create(box_);
    lv_obj_set_pos(textarea_, 4, 19);
    lv_obj_set_size(textarea_, w - 12, 22);
    lv_obj_set_style_text_font(textarea_, host_.fonts().body(), 0);
    lv_obj_set_style_text_color(textarea_, lv_color_hex(theme::kInk), 0);
    lv_obj_set_style_bg_color(textarea_, lv_color_hex(0xE8EEDC), 0);
    lv_obj_set_style_bg_opa(textarea_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(textarea_, lv_color_hex(theme::kDim), 0);
    lv_obj_set_style_border_width(textarea_, 1, 0);
    lv_obj_set_style_radius(textarea_, 0, 0);
    lv_obj_set_style_pad_all(textarea_, 2, 0);
    lv_obj_set_style_pad_left(textarea_, 4, 0);
    cp0::TextInput::style_cursor(textarea_, lv_color_hex(theme::kInk));
    error_ = make_label(box_, "Enter:OK  Esc:Cancel", 6, 42, w - 12);
    lv_obj_set_style_text_font(error_, host_.fonts().small(), 0);
    lv_obj_set_style_text_color(error_, lv_color_hex(theme::kDim), 0);

    cp0::TextInputOptions options;
    options.multiline = false;
    options.ime = ime;
    options.on_submit = [this] { submit(); };
    options.on_cancel = [this] {
        auto cancel = on_cancel;
        close();
        if (cancel) cancel();
    };
    // 画面 (screen) ではなく自分の箱に結び付け、キーは on_key から転送する
    input_.attach(box_, textarea_, options);
    input_.set_text(initial);
    input_.activate();
}

void PromptModal::set_note(const std::string &note)
{
    lv_label_set_text(error_, note.c_str());
}

void PromptModal::submit()
{
    std::string error;
    const std::string text = input_.text();
    auto fn = on_submit_;
    // コールバックが次の入力欄を開くことがある。その入力欄がキーボードの文脈
    // (テキスト入力/IME) を正しく引き継げるよう、先にこちらの入力を解除しておく。
    input_.deactivate();
    if (fn && !fn(text, error)) {
        input_.activate();
        lv_label_set_text(error_, error.c_str());
        lv_obj_set_style_text_color(error_, lv_color_hex(theme::kError), 0);
        return;
    }
    // fn の中で close 済みのこともある
    close();
}

void PromptModal::on_key(const Key &key)
{
    if (key.item) input_.handle_key(*key.item);
}

void PromptModal::on_close()
{
    input_.deactivate();
}

// ---- ConfirmModal ---------------------------------------------------------

ConfirmModal::ConfirmModal(ModalHost &host, std::string message, std::function<void()> on_yes)
    : Modal(host), on_yes_(std::move(on_yes))
{
    const int w = 260;
    make_box(w, 64);
    lv_obj_t *label = make_label(box_, message, 8, 6, w - 16);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(label, 34);
    lv_obj_t *keys = make_label(box_, "Y / Enter: Yes     N / Esc: No", 8, 42, w - 16);
    lv_obj_set_style_text_font(keys, host_.fonts().small(), 0);
    lv_obj_set_style_text_color(keys, lv_color_hex(theme::kDim), 0);
}

void ConfirmModal::on_key(const Key &key)
{
    if (key.repeat) return;
    if (key.code == KEY_Y || key.code == KEY_ENTER) {
        auto yes = on_yes_;
        close();
        if (yes) yes();
    } else if (key.code == KEY_N || key.code == KEY_ESC) {
        auto no = on_no;
        close();
        if (no) no();
    }
}

// ---- MessageModal ---------------------------------------------------------

MessageModal::MessageModal(ModalHost &host, std::string title, std::string text, std::string footer)
    : Modal(host)
{
    const int w = kScreenW - 8;
    const int h = kContentH - 6;
    make_box(w, h, LV_ALIGN_BOTTOM_MID, -2);
    lv_obj_t *t = make_label(box_, title, 6, 2, w - 12);
    lv_obj_set_style_text_color(t, lv_color_hex(theme::kDim), 0);
    scroll_ = lv_obj_create(box_);
    plain(scroll_);
    lv_obj_add_flag(scroll_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(scroll_, 6, 19);
    lv_obj_set_size(scroll_, w - 12, h - 19 - 24);
    lv_obj_set_scrollbar_mode(scroll_, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_t *body = lv_label_create(scroll_);
    lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(body, w - 18);
    lv_obj_set_style_text_font(body, host_.fonts().body(), 0);
    lv_obj_set_style_text_color(body, lv_color_hex(theme::kInk), 0);
    lv_label_set_text(body, text.c_str());
    lv_obj_t *f = make_label(box_, footer.empty() ? "↑↓:Scroll  Enter/Esc:Close" : footer, 6, h - 18, w - 12);
    lv_obj_set_style_text_font(f, host_.fonts().small(), 0);
    lv_obj_set_style_text_color(f, lv_color_hex(theme::kDim), 0);
}

void MessageModal::on_key(const Key &key)
{
    if (extra_keys && extra_keys(key)) return;
    if (key.nav == KEY_UP) lv_obj_scroll_by_bounded(scroll_, 0, kRowH * 2, LV_ANIM_OFF);
    else if (key.nav == KEY_DOWN) lv_obj_scroll_by_bounded(scroll_, 0, -kRowH * 2, LV_ANIM_OFF);
    else if (key.nav == KEY_LEFT || key.nav == KEY_PAGEUP)
        lv_obj_scroll_by_bounded(scroll_, 0, kRowH * 6, LV_ANIM_OFF);
    else if (key.nav == KEY_RIGHT || key.nav == KEY_PAGEDOWN || key.code == KEY_SPACE)
        lv_obj_scroll_by_bounded(scroll_, 0, -kRowH * 6, LV_ANIM_OFF);
    else if (!key.repeat && (key.code == KEY_ENTER || key.code == KEY_ESC)) {
        auto done = on_done;
        close();
        if (done) done();
    }
}

// ---- EditorModal ----------------------------------------------------------

EditorModal::EditorModal(ModalHost &host, std::string title, std::string text, DoneFn on_done)
    : Modal(host), on_done_(std::move(on_done))
{
    const int w = kScreenW;
    const int h = kContentH;
    make_box(w, h, LV_ALIGN_BOTTOM_MID, 0);
    lv_obj_set_style_border_width(box_, 0, 0);
    lv_obj_set_style_shadow_width(box_, 0, 0);
    lv_obj_t *head = make_rect(box_, 0, 0, w, kRowH, theme::kHeader);
    lv_obj_t *t = make_text(head, host_.fonts().body(), theme::kInk);
    lv_obj_set_pos(t, 4, 0);
    lv_obj_set_size(t, w - 8, kRowH);
    lv_label_set_text(t, title.c_str());
    textarea_ = lv_textarea_create(box_);
    lv_obj_set_pos(textarea_, 0, kRowH);
    lv_obj_set_size(textarea_, w, h - kRowH - kHintH);
    lv_obj_set_style_text_font(textarea_, host_.fonts().body(), 0);
    lv_obj_set_style_text_color(textarea_, lv_color_hex(theme::kInk), 0);
    lv_obj_set_style_bg_color(textarea_, lv_color_hex(0xE0E7D2), 0);
    lv_obj_set_style_bg_opa(textarea_, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(textarea_, 0, 0);
    lv_obj_set_style_radius(textarea_, 0, 0);
    lv_obj_set_style_pad_all(textarea_, 3, 0);
    lv_obj_set_style_text_line_space(textarea_, 0, 0);
    cp0::TextInput::style_cursor(textarea_, lv_color_hex(theme::kInk));
    lv_obj_t *bar = make_rect(box_, 0, h - kHintH, w, kHintH, theme::kBar);
    lv_obj_t *hint = make_text(bar, host_.fonts().small(), theme::kBarInk);
    lv_obj_set_pos(hint, 2, 1);
    lv_obj_set_size(hint, w - 4, kHintH);
    lv_label_set_text(hint, "Enter:New line  Esc:Save & back");

    cp0::TextInputOptions options;
    options.multiline = true;
    options.on_cancel = [this] {
        const std::string value = input_.text();
        auto done = on_done_;
        close();
        if (done) done(value);
    };
    input_.attach(box_, textarea_, options);
    input_.set_text(text);
    input_.activate();
}

void EditorModal::on_key(const Key &key)
{
    if (key.item) input_.handle_key(*key.item);
}

void EditorModal::on_close()
{
    input_.deactivate();
}

} // namespace cpzdb
