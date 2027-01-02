// SPDX-License-Identifier: MIT
// cpzdb アプリ本体: 画面モードの切り替えとキー操作
#pragma once

#include "backup.hpp"
#include "database.hpp"
#include "storage.hpp"
#include "totals.hpp"
#include "trash.hpp"
#include "ui_app_page.hpp"
#include "undo.hpp"
#include "widgets.hpp"

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace cpzdb {

class DbApp : public AppPage
{
public:
    DbApp();
    ~DbApp() override;

    static bool quit_requested();
    // テスト用: 現在のモード名
    const char *mode_name() const;

private:
    enum class Mode { Files, List, Card, Design, FieldProps, ViewProps, Columns, Clips, Form, Totals };

    // ---- 共通 ----
    static void keyboard_cb(lv_event_t *event);
    void on_keyboard(const key_item &item);
    void take_screenshot();
    void set_mode(Mode mode);
    void render();
    void update_title();
    void flash(const std::string &message, bool error = false) { panel_.flash(message, error); }
    void request_quit();
    void show_help();

    // ---- ファイル ----
    std::string db_path(const std::string &name) const;
    void scan_files();
    void delete_file(const std::string &name); // ごみ箱に移す
    void show_trash();
    void show_backups(bool all);
    // ごみ箱・控えのファイルを選んだときのメニュー
    using StoredFileFn = bool (*)(const std::string &data_dir, const std::string &id, std::string *error);
    using RestoreFn = bool (*)(const std::string &data_dir, const std::string &id, std::string &restored,
                               std::string *error);
    void show_stored_file(const StampedFile &file, const std::string &when, RestoreFn restore, StoredFileFn erase);
    void backup_before_change(const Database &db, bool force);
    bool open_file(const std::string &path, bool quiet = false);
    void save();
    void remember_view();
    bool show_progress(uint64_t done, uint64_t total, bool cancellable);
    void poll_keys(bool cancellable);
    void convert_format();
    void remember_last();
    void create_database(const std::string &title, Database db);
    void prompt_new_database();
    enum class CsvImport { NewDatabase, Append, Update };
    void choose_csv(CsvImport how);
    void import_csv_new(const std::string &name);
    void import_csv_append(const std::string &name);
    void choose_csv_key(const std::string &name);
    void preview_csv_update(const std::string &name, int key_field);
    void apply_csv_update(const std::string &name, const CsvUpdatePlan &plan);
    void export_csv(bool view_only);
    std::string sanitize_filename(const std::string &title) const;
    bool db_exists(const std::string &stem) const; // .cdx か .cdb がある

    // ---- レコード ----
    void refresh_ids(int keep_record_id = 0);
    void refresh_record(int record_id, bool select = true);
    int current_record_id() const;
    int view_index_of(int record_id) const;
    void add_record();
    void duplicate_record();
    void delete_record();
    bool is_blank_new_record(int record_id) const; // 空のまま、または初期値だけで何も入力していない
    void drop_blank_record(int record_id);
    void undo(bool redo); // true ならやり直し
    void after_remove(int record_id, int view_index); // 消した後の一覧・カードの選択を直す
    void find_prompt();
    void find_next();
    void show_main_menu();
    void run_clip_menu();
    void show_clip(const Clip &clip);
    void append_clip_file(const std::string &text, const std::string &label);

    // ---- カード (フォーム) ----
    void open_card(int record_id);
    void edit_field(int field_index);
    void commit_field(int field_index, const std::string &raw);
    void after_field_commit(int field_index);
    void toggle_or_cycle(int field_index);

    // ---- フォーム (自由配置) : form.cpp ----
    void open_form_editor(int select_field_index);
    void form_changed();
    int form_item_count() const;
    int form_text_index(int item) const;  // 固定文字でなければ -1
    int form_shape_index(int item) const; // 枠・罫線でなければ -1
    std::vector<int> form_items_in_order() const; // フィールド, 固定文字, 枠・罫線 の通し番号
    bool form_item_rect(int item, int &x, int &y, int &w, int &h) const;
    std::string form_item_name(int item) const;
    std::string form_overlap(int item) const;
    void move_form_item(int item, int dx, int dy);
    void resize_form_item(int item, int dlabel, int dw, int dh);
    void form_item_menu(int item);
    void prompt_form_number(int item, int which);
    void prompt_form_position(int item);
    void add_form_text();
    void add_form_shape(ShapeKind kind);
    void add_form_line_menu();
    void delete_form_item(int item);
    void edit_form_text(int text_index);
    void reset_form_layout();
    void scroll_form_to(int y, int h);
    void draw_form(const Record *record, bool editor, int selected_item);
    void key_form(const Key &key);
    void render_form_editor();

    // ---- ビュー ----
    void choose_view_menu();
    void new_view();
    void edit_sort_key(int key_index);
    void edit_filter();

    // ---- 集計 : totals_view.cpp ----
    void open_totals();
    void close_totals();
    void choose_totals_group();
    bool group_totals(int field_id, const GroupBy &group);
    void show_totals_table(bool grouped);
    const Field *totals_row_field(int row) const; // 全体の集計の行のフィールド。レコード数の行なら null
    std::string totals_title() const;

    // ---- デザイン ----
    void add_field_prompt();
    void delete_field();
    void edit_field_prop(int prop);
    void edit_default_value(const Field &field);
    void change_field_type(Field &field, FieldType type);
    void edit_options(Field &field, bool then_back);

    // ---- キー処理 (モード別) ----
    bool handle_common_record_keys(const Key &key);
    void key_files(const Key &key);
    void key_list(const Key &key);
    void key_card(const Key &key);
    void key_design(const Key &key);
    void key_field_props(const Key &key);
    void key_view_props(const Key &key);
    void key_columns(const Key &key);
    void key_clips(const Key &key);
    void key_totals(const Key &key);

    // ---- 描画 (モード別) ----
    void render_files();
    // 一覧の列の幅 (px)
    int col_px(const Field &field, int width_chars) const;
    void render_list();
    void render_card();
    void render_design();
    void render_field_props();
    void render_view_props();
    void render_columns();
    void render_clips();
    void render_totals();

    Fonts fonts_;
    RowPanel panel_;
    std::unique_ptr<ModalHost> modals_;
    lv_obj_t *modal_layer_ = nullptr;
    lv_obj_t *form_root_ = nullptr; // 自由配置のフォームを描く領域 (行パネルの本文の上に重ねる)

    std::string data_dir_;
    std::string path_;
    Database db_;
    DbStorage store_;
    std::map<std::string, std::string> backup_days_; // ファイルごとの、控えを取ったか調べた日
    std::string backup_error_; // 控えを取れなかった理由
    UndoHistory undo_; // 開いているファイルのレコードの変更
    std::chrono::steady_clock::time_point progress_start_, progress_last_, progress_drawn_;
    lv_obj_t *progress_box_ = nullptr;
    lv_obj_t *progress_label_ = nullptr;
    lv_timer_t *progress_timer_ = nullptr;
    bool polling_keys_ = false;        // poll_keys の中 (長い処理の途中)
    bool polling_cancellable_ = false;
    bool cancel_requested_ = false;    // Esc で中断を求められた
    bool view_incomplete_ = false;     // ids_ は中断したため抽出・並べ替えをしていない
    int csv_key_field_ = 0; // 前回の CSV の更新で使ったキー (次に選ぶときの初期値)
    bool has_db_ = false;
    Mode mode_ = Mode::Files;
    Mode clips_return_ = Mode::List;

    std::vector<int> ids_;  // 現在のビューのレコード id
    std::string ids_key_;   // ids_ を計算したときの view_cache_key()
    std::string filter_error_;
    int list_sel_ = 0;
    int hscroll_ = 0;       // 一覧の先頭列
    int card_id_ = 0;
    int card_sel_ = 0;
    int new_id_ = 0;           // 追加してカードを開いたままのレコード
    bool new_entered_ = false; // new_id_ の項目を 1 つでも確定した (初期値のままの確定も含む)
    bool entry_mode_ = false; // 新規入力中 (Enter で次の項目へ)
    int design_sel_ = 0;
    int prop_field_id_ = 0;
    int prop_sel_ = 0;
    int view_sel_ = 0;
    int column_sel_ = 0;
    int clip_sel_ = 0;
    int form_sel_ = 0;          // フォーム設計で選んでいる項目
    int form_top_ = 0;          // フォームの先頭に表示している行
    Mode form_return_ = Mode::Design;

    // 集計の表の列。幅は全部の行の値が切れずに入る大きさにする
    enum class TotalsColumn { Name, Records, Count, Sum, Average, Min, Max };
    struct TotalsColumnSpec
    {
        TotalsColumn kind;
        std::string title;
        int width; // px
    };
    std::string totals_cell(TotalsColumn column, int row) const;
    Totals totals_;        // ビュー全体。fields は集計できるフィールドすべて
    Totals totals_groups_; // グループ別。fields は totals_field_ だけ
    bool totals_grouped_ = false;
    GroupBy totals_group_;  // グループ別のときの分け方 (次に選ぶときの初期値にもする)
    int totals_field_ = 0;  // グループ別で集計しているフィールドの id。0 ならレコード数だけ
    std::vector<TotalsColumnSpec> totals_columns_;
    int totals_sel_ = 0;
    int totals_overall_sel_ = 0; // グループ別から戻ったときに選ぶ行
    int totals_scroll_ = 0;      // 名前の次に表示する列
    Mode totals_return_ = Mode::List;
    std::vector<std::string> files_;
    int files_sel_ = 0;
    std::string find_text_;
};

} // namespace cpzdb
