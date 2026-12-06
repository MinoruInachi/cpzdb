// SPDX-License-Identifier: MIT
// cpzdb の画面部品: テーマ、フォント、行パネル、モーダル (メニュー/入力/確認/メッセージ/エディタ)
#pragma once

#include "cp0_text_input.hpp"
#include "keyboard_input.h"
#include "lvgl/lvgl.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cpzdb {

// HP 200LX の反転表示 LCD を思わせる配色
namespace theme {
inline constexpr uint32_t kLcd = 0xC9D3B6;      // 背景
inline constexpr uint32_t kInk = 0x1E2418;      // 文字
inline constexpr uint32_t kDim = 0x5C6650;      // 補助文字
inline constexpr uint32_t kHeader = 0xA9B596;   // 見出し行
inline constexpr uint32_t kSelect = 0x26301E;   // 選択行 (反転)
inline constexpr uint32_t kSelectInk = 0xE4EBD4;
inline constexpr uint32_t kCell = 0x56653F;     // 選択セル
inline constexpr uint32_t kBar = 0x26301E;      // ヒントバー
inline constexpr uint32_t kBarInk = 0xD7E0C4;
inline constexpr uint32_t kError = 0x9A1C10;
} // namespace theme

constexpr int kScreenW = 320;
constexpr int kContentH = 150; // 上部バー 20px を除いた高さ
constexpr int kRowH = 16;
constexpr int kHintH = 16;
constexpr int kVisibleRows = (kContentH - kRowH - kHintH) / kRowH; // 見出し・ヒントを除く行数 = 7
constexpr int kCharPx = 6;  // 半角 1 文字あたりの列幅 (px)

class Fonts
{
public:
    ~Fonts();
    void init();
    const lv_font_t *body() const { return body_ ? body_ : fallback(); }
    const lv_font_t *small() const { return small_ ? small_ : body(); }

private:
    static const lv_font_t *fallback();
    lv_font_t *body_ = nullptr;
    lv_font_t *small_ = nullptr;
};

// 押されたキーの解釈 (ナビゲーション時は F/X/Z/C が矢印になる)
struct Key
{
    const key_item *item = nullptr;
    uint32_t code = 0;     // 物理キー (KEY_*)
    uint32_t nav = 0;      // 矢印などの意味キー (KEY_*)
    bool shift = false;
    bool ctrl = false;
    bool repeat = false;
    std::string text;      // 印字可能文字
};

struct Cell
{
    std::string text;
    int width = 0; // px
    bool right = false;
};
using Row = std::vector<Cell>;

// 見出し行 + 本体行 (固定数) + ヒントバーの汎用表示
class RowPanel
{
public:
    static constexpr int kMaxCols = 10;
    ~RowPanel();

    void create(lv_obj_t *parent, const Fonts &fonts);
    void set_header(const Row &cells, const std::string &right_text = "");
    using RowFn = std::function<Row(int index)>;
    // selected 行が見えるよう自動でスクロールする。selected_col >= 0 ならそのセルを強調。
    // 表示する行だけ make で作るので件数が多くても軽い。
    void set_rows(int count, const RowFn &make, int selected, int selected_col = -1,
                  const std::string &empty_text = "");
    void set_rows(const std::vector<Row> &rows, int selected, int selected_col = -1,
                  const std::string &empty_text = "");
    void set_hint(const std::string &hint);
    void flash(const std::string &message, bool error = false); // 一定時間ヒント欄に表示
    void reset_scroll() { top_ = 0; }
    lv_obj_t *root() const { return root_; }

private:
    struct RowObjs
    {
        lv_obj_t *bg = nullptr;
        lv_obj_t *labels[kMaxCols] = {};
    };
    static void flash_timer_cb(lv_timer_t *timer);
    void layout_row(RowObjs &row, const Row &cells, bool selected, int selected_col);
    void restore_hint();

    lv_obj_t *root_ = nullptr;
    RowObjs header_;
    lv_obj_t *header_right_ = nullptr;
    RowObjs rows_[kVisibleRows];
    lv_obj_t *empty_label_ = nullptr;
    lv_obj_t *scrollbar_ = nullptr;
    lv_obj_t *hint_ = nullptr;
    std::string hint_text_;
    lv_timer_t *flash_timer_ = nullptr;
    int top_ = 0;
    const Fonts *fonts_ = nullptr;
};

// ---- モーダル -------------------------------------------------------------

class ModalHost;

class Modal
{
public:
    explicit Modal(ModalHost &host) : host_(host) {}
    virtual ~Modal();
    virtual void on_key(const Key &key) = 0;
    virtual void on_close() {}
    lv_obj_t *box() const { return box_; }

protected:
    lv_obj_t *make_box(int w, int h, lv_align_t align = LV_ALIGN_CENTER, int y = 0);
    lv_obj_t *make_label(lv_obj_t *parent, const std::string &text, int x, int y, int w);
    void close();

    ModalHost &host_;
    lv_obj_t *box_ = nullptr;
};

class ModalHost
{
public:
    ModalHost(lv_obj_t *layer, const Fonts &fonts) : layer_(layer), fonts_(fonts) {}
    ~ModalHost();
    lv_obj_t *layer() const { return layer_; }
    const Fonts &fonts() const { return fonts_; }

    template <class T, class... Args>
    T &push(Args &&...args)
    {
        auto modal = std::make_unique<T>(*this, std::forward<Args>(args)...);
        T &ref = *modal;
        stack_.push_back(std::move(modal));
        return ref;
    }
    void close(Modal *modal);
    bool empty() const { return stack_.empty(); }
    // 最前面のモーダルにキーを渡す。モーダルが無ければ false。
    bool dispatch(const Key &key);
    void collect_garbage();
    void close_all();

private:
    lv_obj_t *layer_;
    const Fonts &fonts_;
    std::vector<std::unique_ptr<Modal>> stack_;
    std::vector<std::unique_ptr<Modal>> graveyard_;
};

struct MenuItem
{
    std::string label;
    std::string hint;  // 右側に薄く表示 (ショートカットなど)
    bool checked = false;
};

// 選択メニュー。multi なら Space で複数選択し Enter で確定。
class MenuModal : public Modal
{
public:
    using SelectFn = std::function<void(int index)>;
    using MultiFn = std::function<void(const std::vector<bool> &checked)>;
    MenuModal(ModalHost &host, std::string title, std::vector<MenuItem> items, SelectFn on_select,
              int selected = 0);
    MenuModal(ModalHost &host, std::string title, std::vector<MenuItem> items, MultiFn on_done);
    void on_key(const Key &key) override;
    std::function<void()> on_cancel;
    // multi メニューで「その他」行など Enter で別処理したい行
    std::function<bool(int index, const std::vector<bool> &checked)> on_enter_item;

private:
    void build();
    void render();
    std::string title_;
    std::vector<MenuItem> items_;
    SelectFn on_select_;
    MultiFn on_multi_;
    bool multi_ = false;
    int selected_ = 0;
    int top_ = 0;
    int rows_ = 0;
    std::vector<lv_obj_t *> row_bg_;
    std::vector<lv_obj_t *> row_label_;
    std::vector<lv_obj_t *> row_hint_;
};

// 1 行入力。validate が false を返すとエラーを表示して閉じない。
class PromptModal : public Modal
{
public:
    using SubmitFn = std::function<bool(const std::string &text, std::string &error)>;
    PromptModal(ModalHost &host, std::string title, std::string initial, SubmitFn on_submit,
                bool ime = true);
    void on_key(const Key &key) override;
    void on_close() override;
    std::function<void()> on_cancel;
    void set_note(const std::string &note);

private:
    void submit();
    lv_obj_t *textarea_ = nullptr;
    lv_obj_t *error_ = nullptr;
    cp0::TextInput input_;
    SubmitFn on_submit_;
};

class ConfirmModal : public Modal
{
public:
    ConfirmModal(ModalHost &host, std::string message, std::function<void()> on_yes);
    void on_key(const Key &key) override;
    std::function<void()> on_no;

private:
    std::function<void()> on_yes_;
};

// 複数行のメッセージ (↑↓ でスクロール)。extra_keys で追加のキー処理。
class MessageModal : public Modal
{
public:
    MessageModal(ModalHost &host, std::string title, std::string text, std::string footer = "");
    void on_key(const Key &key) override;
    std::function<bool(const Key &key)> extra_keys;
    std::function<void()> on_done;

private:
    lv_obj_t *scroll_ = nullptr;
};

// ノートなど複数行の編集 (Esc で確定)
class EditorModal : public Modal
{
public:
    using DoneFn = std::function<void(const std::string &text)>;
    EditorModal(ModalHost &host, std::string title, std::string text, DoneFn on_done);
    void on_key(const Key &key) override;
    void on_close() override;

private:
    lv_obj_t *textarea_ = nullptr;
    cp0::TextInput input_;
    DoneFn on_done_;
};

} // namespace cpzdb
