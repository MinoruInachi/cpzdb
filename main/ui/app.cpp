// SPDX-License-Identifier: MIT
#include "app.hpp"

#include "filter.hpp"
#include "hal_lvgl_bsp.h"
#include "input_keys.h"
#include "keyboard_input.h"

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <sys/stat.h>

namespace cpzdb {

namespace {

volatile std::sig_atomic_t g_quit = 0;

bool ends_with(const std::string &s, const std::string &suffix)
{
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// データベースの拡張子 (.cdx: インデックス付き形式 / .cdb: JSON 形式)
bool is_db_file(const std::string &name)
{
    return ends_with(name, file_format_extension(FileFormat::Indexed)) ||
           ends_with(name, file_format_extension(FileFormat::Json));
}

std::string size_text(uint64_t bytes)
{
    return bytes < 1024 * 1024 ? std::to_string((bytes + 1023) / 1024) + " KB"
                               : std::to_string(bytes / (1024 * 1024)) + " MB";
}

std::string strip_ext(const std::string &name)
{
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

bool file_exists(const std::string &path)
{
    struct stat st{};
    return stat(path.c_str(), &st) == 0;
}

void mkdir_p(const std::string &path)
{
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur += path[i];
        if (path[i] == '/' && i > 0) mkdir(cur.c_str(), 0755);
    }
    mkdir(path.c_str(), 0755);
}

std::string file_mtime(const std::string &path)
{
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return "";
    std::tm tm{};
    localtime_r(&st.st_mtime, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
    return buf;
}


bool is_text_like(FieldType t)
{
    return t == FieldType::Text || t == FieldType::Number || t == FieldType::Date || t == FieldType::Time;
}

std::string type_hint(const Field &f)
{
    switch (f.type) {
    case FieldType::Number: return "Number";
    case FieldType::Date: return "Date  e.g. 2026-12-31, 12/31, today, +7";
    case FieldType::Time: return "Time  e.g. 13:30, 1:30pm, now";
    default: return "";
    }
}

// ランチャーと同じスクリーンショットのキー: SysRq / Print (Fn+J など)、Ctrl+Alt+S。
// 外部アプリの実行中はランチャーがキーを受け取らないので、アプリ側で撮る。
bool is_screenshot_key(const key_item &item)
{
    constexpr uint32_t kKeyPrint = 210; // linux/input-event-codes.h の KEY_PRINT
    if (item.key_state != KBD_KEY_PRESSED) return false;
    if (item.key_code == KEY_SYSRQ || item.key_code == kKeyPrint) return true;
    const bool ctrl = (item.mods & KBD_MOD_CTRL) != 0, alt = (item.mods & KBD_MOD_ALT) != 0;
    return item.key_code == KEY_S && ctrl && alt;
}

Key make_key(const key_item &item)
{
    Key k;
    k.item = &item;
    k.code = item.key_code;
    k.nav = item.semantic_key ? item.semantic_key : item.key_code;
    k.shift = (item.mods & KBD_MOD_SHIFT) != 0;
    k.ctrl = (item.mods & KBD_MOD_CTRL) != 0;
    k.repeat = item.key_state == KBD_KEY_REPEATED;
    if (static_cast<unsigned char>(item.utf8[0]) >= 0x20 && item.utf8[0] != 0x7F) k.text = item.utf8;
    return k;
}

const char *kHelp =
    "■ General\n"
    " Arrow keys: also F X Z C\n"
    " M: Menu  H: Help  Esc: Back\n"
    " Fn+J or Ctrl+Alt+S: screenshot\n"
    "\n"
    "■ List\n"
    " ↑↓ select  ←→ scroll columns\n"
    " Enter/Tab card view   1-9 switch view\n"
    " A add  P duplicate  D delete\n"
    " S find  N find next\n"
    " U undo  Shift+U redo (add, duplicate, delete,\n"
    "   edit; also on card)\n"
    " V select view  E edit view\n"
    " G design fields (L there: form layout)\n"
    " L smart clip   T totals\n"
    " O files  Q quit\n"
    "\n"
    "■ Card\n"
    " ↑↓ select field  ←→ prev/next record\n"
    " Enter edit field\n"
    " Space toggle check / next radio option\n"
    " Tab/Esc back to list (other keys as in list)\n"
    "\n"
    "■ Totals (T in list or card, or Menu)\n"
    " Count, sum, average, min and max of the\n"
    " records in the current view.\n"
    " G or Enter: subtotals by a field's values,\n"
    "   or by month or year of a date\n"
    " N next field (in subtotals)  ←→ scroll columns\n"
    " Esc back  T back to list\n"
    " Blank values are not counted. A record with\n"
    " several categories is counted in each one.\n"
    "\n"
    "■ Form layout (Design > L, or Menu)\n"
    " Place fields anywhere on the card.\n"
    " Arrows move the selected item.\n"
    " -/= or Shift+←→ width, [/] label width\n"
    " ,/. or Shift+↑↓ height (notes, boxes, lines)\n"
    " N/Tab next item  P previous item\n"
    " Enter: sizes, position, add/delete items\n"
    " T add text  B add box  L add line\n"
    " D delete text/box/line  R automatic layout\n"
    " A new box surrounds the selected item.\n"
    " On the card, ↑↓ follows the form top to bottom.\n"
    "\n"
    "■ Input\n"
    " Date: 2026-12-31, 12/31, today, +7, -1\n"
    " Time: 13:30, 1330, 1:30pm, now\n"
    " Category: Space to pick, Enter to accept\n"
    " Default values for new records: Design, Enter\n"
    "   on a field, Default (today, +7 and now are\n"
    "   worked out when you add). Esc before you\n"
    "   enter anything cancels the new record.\n"
    "\n"
    "■ View filter examples\n"
    " [Author] = Nat*      wildcards * ?\n"
    " [Price] >= 1000 AND NOT [Read]\n"
    " [Date] < 1900-01-01 OR [Genre] = Poetry\n"
    " [Title] : rail       substring match\n"
    " cat                  \"cat\" in any field\n"
    "\n"
    "■ Smart clip\n"
    " [Field name] is replaced by the record's value.\n"
    " While shown, W appends it to clip.txt\n"
    " and A writes every record in the view.\n"
    "\n"
    "■ Files\n"
    " Data is saved automatically to ~/cpzdb.\n"
    " *.cdx: indexed format (new files); a change\n"
    " writes only that record.\n"
    " *.cdb: JSON format of earlier versions;\n"
    " stays JSON. Menu converts between the two.\n"
    " Esc cancels a long operation (Working... box).\n"
    " CSV import/export also uses ~/cpzdb.\n"
    " Import CSV (update by key), in the Menu:\n"
    "   rows whose key matches a record update it,\n"
    "   other rows are added. You see the numbers\n"
    "   before anything changes.\n"
    " In the file list, D moves a file to the trash\n"
    " and T shows the trash (restore / delete).\n"
    " B shows the backups made before the first\n"
    " change of each day (the last 5 are kept).\n";

} // namespace

bool DbApp::quit_requested()
{
    return g_quit != 0;
}

void DbApp::request_quit()
{
    g_quit = 1;
}

const char *DbApp::mode_name() const
{
    switch (mode_) {
    case Mode::Files: return "files";
    case Mode::List: return "list";
    case Mode::Card: return "card";
    case Mode::Design: return "design";
    case Mode::FieldProps: return "field";
    case Mode::ViewProps: return "view";
    case Mode::Columns: return "columns";
    case Mode::Clips: return "clips";
    case Mode::Form: return "form";
    case Mode::Totals: return "totals";
    }
    return "?";
}

DbApp::DbApp()
{
    fonts_.init();
    lv_obj_t *container = ui_APP_Container;
    lv_obj_set_style_bg_color(container, lv_color_hex(theme::kLcd), 0);
    panel_.create(container, fonts_);
    form_root_ = lv_obj_create(container);
    lv_obj_remove_style_all(form_root_);
    lv_obj_set_pos(form_root_, 0, kRowH);
    lv_obj_set_size(form_root_, kScreenW, kVisibleRows * kRowH);
    lv_obj_set_style_bg_color(form_root_, lv_color_hex(theme::kLcd), 0);
    lv_obj_set_style_bg_opa(form_root_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(form_root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(form_root_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(form_root_, LV_OBJ_FLAG_HIDDEN);
    // モーダルは本文領域の上に重ねる
    modal_layer_ = lv_obj_create(container);
    lv_obj_remove_style_all(modal_layer_);
    lv_obj_set_size(modal_layer_, kScreenW, kContentH);
    lv_obj_remove_flag(modal_layer_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(modal_layer_, LV_OBJ_FLAG_CLICKABLE);
    modals_ = std::make_unique<ModalHost>(modal_layer_, fonts_);

    // LVGL のキーパッド経路は使わず、LV_EVENT_KEYBOARD だけで操作する
    cp0_keyboard_set_lvgl_keypad_intercept(1);
    lv_obj_add_event_cb(root_screen_, keyboard_cb, LV_EVENT_ALL, this);

    const char *env_dir = std::getenv("CPZDB_DIR");
    const char *home = std::getenv("HOME");
    data_dir_ = env_dir && *env_dir ? env_dir : std::string(home && *home ? home : "/tmp") + "/cpzdb";
    while (data_dir_.size() > 1 && data_dir_.back() == '/') data_dir_.pop_back();
    mkdir_p(data_dir_);
    store_.before_save = [this](const Database &db) { backup_before_change(db, false); };

    // 前回のファイルを開く。初回はサンプルを作る。
    std::string last;
    {
        std::ifstream in(data_dir_ + "/.last");
        std::getline(in, last);
    }
    scan_files();
    if (!last.empty() && open_file(db_path(last), true)) return;
    if (files_.empty()) {
        create_database("Books", make_sample_database());
        if (has_db_) {
            flash("Created sample database  H:Help");
            return;
        }
    }
    set_mode(Mode::Files);
}

DbApp::~DbApp()
{
    // カード表示のまま終了したときも、何も入力していない新規レコードは残さない
    if (has_db_ && mode_ == Mode::Card) {
        if (is_blank_new_record(card_id_)) {
            db_.remove_record(card_id_);
            store_.save(db_);
        }
    }
    if (has_db_) remember_view();
    if (progress_timer_) lv_timer_delete(progress_timer_);
    if (progress_box_) lv_obj_delete(progress_box_);
    lv_obj_remove_event_cb_with_user_data(root_screen_, keyboard_cb, this);
    modals_.reset();
    cp0_keyboard_set_lvgl_keypad_intercept(0);
}

// ---- 共通 -----------------------------------------------------------------

void DbApp::keyboard_cb(lv_event_t *event)
{
    if (LV_EVENT_KEYBOARD == 0 || lv_event_get_code(event) != static_cast<lv_event_code_t>(LV_EVENT_KEYBOARD))
        return;
    auto *self = static_cast<DbApp *>(lv_event_get_user_data(event));
    const auto *item = static_cast<const key_item *>(lv_event_get_param(event));
    if (self && item) self->on_keyboard(*item);
}

void DbApp::on_keyboard(const key_item &item)
{
    if (polling_keys_) {
        // 長い処理の途中 (poll_keys から): Esc で中断を求めるだけで、ほかのキーは捨てる
        if (item.key_state == KBD_KEY_PRESSED && item.key_code == KEY_ESC && polling_cancellable_)
            cancel_requested_ = true;
        return;
    }
    if (item.key_state == KBD_KEY_RELEASED) return;
    // 新しい操作: 前の操作の中断要求は持ち越さない
    cancel_requested_ = false;
    db_.reset_cancel();
    if (is_screenshot_key(item)) {
        take_screenshot();
        return;
    }
    const Key key = make_key(item);
    if (!modals_->dispatch(key)) {
        switch (mode_) {
        case Mode::Files: key_files(key); break;
        case Mode::List: key_list(key); break;
        case Mode::Card: key_card(key); break;
        case Mode::Design: key_design(key); break;
        case Mode::FieldProps: key_field_props(key); break;
        case Mode::ViewProps: key_view_props(key); break;
        case Mode::Columns: key_columns(key); break;
        case Mode::Clips: key_clips(key); break;
        case Mode::Form: key_form(key); break;
        case Mode::Totals: key_totals(key); break;
        }
    }
    modals_->collect_garbage();
    render();
}

void DbApp::take_screenshot()
{
    // 画面はこのキーを受ける前の状態のまま。保存してから結果を表示する。
    const char *home = std::getenv("HOME");
    const std::string dir = std::string(home && *home ? home : "/tmp") + "/Pictures/Screenshots";
    int result = -1;
    std::string saved;
    try {
        cp0_signal_screenshot_api({"Save", dir}, [&](int code, std::string data) {
            result = code;
            if (code == 0) saved = std::move(data);
        });
    } catch (...) {
        result = -1;
    }
    if (result == 0 && !saved.empty()) {
        const size_t slash = saved.find_last_of('/');
        flash("Saved ~/Pictures/Screenshots/" + (slash == std::string::npos ? saved : saved.substr(slash + 1)));
    } else {
        flash("Screenshot failed", true);
    }
    render();
}

void DbApp::set_mode(Mode mode)
{
    if (mode_ != mode) panel_.reset_scroll();
    mode_ = mode;
    render();
}

void DbApp::update_title()
{
    std::string title = (mode_ == Mode::Files || !has_db_ || db_.title.empty()) ? "Database" : db_.title;
    if (mode_ == Mode::Totals) title = totals_title();
    if (title == page_title_) return;
    set_page_title(title);
    // 標準のタイトルは欧文フォントなので、日本語が出るよう本文フォントに替える
    if (AppTopBarComponent *component = top_bar_component("cp0.title"))
        if (lv_obj_t *obj = component->obj())
            if (lv_obj_t *label = lv_obj_get_child(obj, 0)) lv_obj_set_style_text_font(label, fonts_.body(), 0);
}

void DbApp::render()
{
    update_title();
    const bool form = has_db_ && (mode_ == Mode::Form || (mode_ == Mode::Card && db_.custom_form));
    if (form) lv_obj_remove_flag(form_root_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(form_root_, LV_OBJ_FLAG_HIDDEN);
    switch (mode_) {
    case Mode::Files: render_files(); break;
    case Mode::List: render_list(); break;
    case Mode::Card: render_card(); break;
    case Mode::Design: render_design(); break;
    case Mode::FieldProps: render_field_props(); break;
    case Mode::ViewProps: render_view_props(); break;
    case Mode::Columns: render_columns(); break;
    case Mode::Clips: render_clips(); break;
    case Mode::Form: render_form_editor(); break;
    case Mode::Totals: render_totals(); break;
    }
}

void DbApp::show_help()
{
    modals_->push<MessageModal>("Help  (HP 200LX style Database)", kHelp);
}

// ---- ファイル -------------------------------------------------------------

std::string DbApp::db_path(const std::string &name) const
{
    return data_dir_ + "/" + name;
}

void DbApp::scan_files()
{
    files_.clear();
    if (DIR *dir = opendir(data_dir_.c_str())) {
        while (dirent *e = readdir(dir)) {
            const std::string name = e->d_name;
            if (name[0] != '.' && is_db_file(name)) files_.push_back(name);
        }
        closedir(dir);
    }
    std::sort(files_.begin(), files_.end());
    files_sel_ = std::clamp(files_sel_, 0, std::max(0, static_cast<int>(files_.size()) - 1));
}

void DbApp::delete_file(const std::string &name)
{
    std::string error;
    if (!move_to_trash(data_dir_, name, &error)) {
        flash(error, true);
        return;
    }
    // 開いているファイルは移した後で閉じる (閉じるときの書き込みも、移した先のファイルに入る)
    if (has_db_ && db_path(name) == path_) {
        store_.close();
        has_db_ = false;
    }
    scan_files();
    flash("Moved to trash (T:Trash)");
}

void DbApp::show_trash()
{
    const std::vector<StampedFile> files = list_trash(data_dir_);
    if (files.empty()) {
        flash("Trash is empty");
        return;
    }
    std::vector<MenuItem> items;
    for (const auto &f : files) items.push_back({fit_width(f.name, 24), f.time.substr(0, 10)});
    items.push_back({"Empty trash", ""});
    modals_->push<MenuModal>("Trash (Enter: restore or delete)", items, [this, files](int index) {
        if (index < static_cast<int>(files.size())) {
            show_stored_file(files[static_cast<size_t>(index)], "Deleted ", restore_from_trash, delete_from_trash);
            return;
        }
        const std::string what = files.size() == 1 ? "1 file" : "all " + std::to_string(files.size()) + " files";
        modals_->push<ConfirmModal>("Permanently delete " + what + " in the trash?", [this, files] {
            std::string error;
            bool ok = true;
            for (const auto &f : files) ok = delete_from_trash(data_dir_, f.id, &error) && ok;
            flash(ok ? "Trash emptied" : error, !ok);
        });
    });
}

void DbApp::show_backups(bool all)
{
    const std::string name = files_.empty() ? "" : files_[static_cast<size_t>(files_sel_)];
    if (name.empty()) all = true;
    const std::vector<StampedFile> every = list_backups(data_dir_);
    const std::vector<StampedFile> files = all ? every : list_backups(data_dir_, name);
    if (every.empty()) {
        flash(backup_error_.empty() ? "No backups yet" : backup_error_, !backup_error_.empty());
        return;
    }
    std::vector<MenuItem> items;
    for (const auto &f : files) {
        if (all) items.push_back({fit_width(f.name, 24), f.time.substr(0, 10)});
        else items.push_back({f.time, size_text(f.size)});
    }
    const bool others = every.size() > files.size();
    if (others) items.push_back({"Show all files", std::to_string(every.size())});
    modals_->push<MenuModal>(all ? "Backups (all files)" : "Backups: " + fit_width(strip_ext(name), 24), items,
                             [this, files](int index) {
        if (index < static_cast<int>(files.size()))
            show_stored_file(files[static_cast<size_t>(index)], "Made ", restore_backup, delete_backup);
        else show_backups(true);
    });
    if (!backup_error_.empty()) flash(backup_error_, true);
}

void DbApp::show_stored_file(const StampedFile &file, const std::string &when, RestoreFn restore, StoredFileFn erase)
{
    const std::vector<MenuItem> items = {{"Restore", ""},
                                         {"Delete permanently", ""},
                                         {when + file.time, size_text(file.size)}};
    modals_->push<MenuModal>(fit_width(file.name, 34), items, [this, file, when, restore, erase](int index) {
        if (index == 0) {
            std::string error, restored;
            if (!restore(data_dir_, file.id, restored, &error)) {
                flash(error, true);
                return;
            }
            scan_files();
            const auto it = std::find(files_.begin(), files_.end(), restored);
            if (it != files_.end()) files_sel_ = static_cast<int>(it - files_.begin());
            flash("Restored " + restored);
        } else if (index == 1) {
            modals_->push<ConfirmModal>("Permanently delete \"" + fit_width(file.name, 24) + "\" (" + file.time + ")?",
                                        [this, file, erase] {
                std::string error;
                const bool ok = erase(data_dir_, file.id, &error);
                flash(ok ? "Deleted permanently" : error, !ok);
            });
        } else {
            show_stored_file(file, when, restore, erase); // 情報の行
        }
    });
}

void DbApp::backup_before_change(const Database &db, bool force)
{
    if (!has_db_ || path_ != store_.path()) return;
    const std::string today = today_string();
    std::string &done = backup_days_[path_];
    if (done == today || (!force && !store_.has_changes(db))) return;
    done = today; // 失敗しても、保存のたびにはやり直さない
    backup_error_.clear();
    make_daily_backup(data_dir_, path_.substr(path_.find_last_of('/') + 1), &backup_error_);
}

void DbApp::remember_view()
{
    // 大きなデータベースで並べ替え・抽出したビューは、結果を保存して次に開くときに使う
    store_.save(db_);
    if (filter_error_.empty() && !view_incomplete_) store_.save_view(db_, db_.view(), ids_key_, ids_);
}

void DbApp::poll_keys(bool cancellable)
{
    // 処理中はイベントループが回らないので、キーボードの読み出し関数を直接呼んで溜まったキーを
    // 取り出す (cp0 の読み出し関数が LV_EVENT_KEYBOARD を送り、on_keyboard に届く)。
    // lv_indev_read() を入れ子で呼ぶと LVGL の入力処理の状態が崩れるので使わない。
    polling_keys_ = true;
    polling_cancellable_ = cancellable;
    for (lv_indev_t *indev = lv_indev_get_next(nullptr); indev; indev = lv_indev_get_next(indev)) {
        if (lv_indev_get_type(indev) != LV_INDEV_TYPE_KEYPAD) continue;
        const lv_indev_read_cb_t read = lv_indev_get_read_cb(indev);
        if (!read) continue;
        for (int i = 0; i < 64; ++i) {
            lv_indev_data_t data{};
            read(indev, &data);
            if (!data.continue_reading) break;
        }
    }
    polling_keys_ = false;
}

bool DbApp::show_progress(uint64_t done, uint64_t total, bool cancellable)
{
    poll_keys(cancellable);
    // 処理が 0.3 秒を超えたら、0.2 秒ごとに進み具合を表示する
    using clock = std::chrono::steady_clock;
    const auto now = clock::now();
    if (now - progress_last_ > std::chrono::seconds(1)) progress_start_ = now; // 新しい処理
    progress_last_ = now;
    if (cancel_requested_ && cancellable) return false;
    if (now - progress_start_ < std::chrono::milliseconds(300) ||
        now - progress_drawn_ < std::chrono::milliseconds(200))
        return true;
    progress_drawn_ = now;
    const int percent = total ? static_cast<int>(done * 100 / total) : 0;
    // 入力欄などのモーダルの上にも見えるよう、最前面の層に出す
    if (!progress_box_) {
        progress_box_ = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(progress_box_);
        lv_obj_remove_flag(progress_box_, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(progress_box_, 220, kRowH + 12);
        lv_obj_align(progress_box_, LV_ALIGN_CENTER, 0, 10);
        lv_obj_set_style_bg_color(progress_box_, lv_color_hex(theme::kBar), 0);
        lv_obj_set_style_bg_opa(progress_box_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(progress_box_, 2, 0);
        progress_label_ = lv_label_create(progress_box_);
        lv_obj_set_style_text_font(progress_label_, fonts_.body(), 0);
        lv_obj_set_style_text_color(progress_label_, lv_color_hex(theme::kBarInk), 0);
        lv_obj_center(progress_label_);
    }
    const std::string text = "Working... " + std::to_string(std::min(percent, 100)) + "%" +
                             (cancellable ? "  Esc:Cancel" : "");
    lv_label_set_text(progress_label_, text.c_str());
    lv_obj_center(progress_label_);
    lv_obj_remove_flag(progress_box_, LV_OBJ_FLAG_HIDDEN);
    // 処理が終わってイベントループに戻ったら消す (処理中はタイマーが動かない)
    if (!progress_timer_) {
        progress_timer_ = lv_timer_create(
            [](lv_timer_t *timer) {
                auto *self = static_cast<DbApp *>(lv_timer_get_user_data(timer));
                self->progress_timer_ = nullptr;
                if (self->progress_box_) lv_obj_add_flag(self->progress_box_, LV_OBJ_FLAG_HIDDEN);
            },
            0, this);
        lv_timer_set_repeat_count(progress_timer_, 1);
    }
    lv_refr_now(nullptr);
    return true;
}

bool DbApp::open_file(const std::string &path, bool quiet)
{
    if (has_db_ && path != path_) remember_view();
    Database db;
    std::string error;
    if (!store_.open(path, db, &error)) {
        if (!quiet) flash(error, true);
        return false;
    }
    db_ = std::move(db);
    undo_.clear();
    csv_key_field_ = 0;
    new_id_ = 0;
    db_.progress_hook = [this](uint64_t done, uint64_t total, bool cancellable) {
        return show_progress(done, total, cancellable);
    };
    path_ = path;
    has_db_ = true;
    list_sel_ = 0;
    hscroll_ = 0;
    find_text_.clear();
    refresh_ids();
    remember_last();
    set_mode(Mode::List);
    if (!filter_error_.empty()) flash("Filter error: " + filter_error_, true);
    return true;
}

void DbApp::remember_last()
{
    const size_t slash = path_.find_last_of('/');
    write_file_atomic(data_dir_ + "/.last", (slash == std::string::npos ? path_ : path_.substr(slash + 1)) + "\n");
}

void DbApp::save()
{
    if (!has_db_) return;
    std::string error;
    const std::string backup_error = backup_error_;
    if (!store_.save(db_, &error)) flash(error, true);
    else if (!backup_error_.empty() && backup_error_ != backup_error) flash(backup_error_, true);
}


void DbApp::convert_format()
{
    const FileFormat to = store_.format() == FileFormat::Json ? FileFormat::Indexed : FileFormat::Json;
    // 拡張子も形式に合わせる (Books.cdb <-> Books.cdx)
    const std::string new_path = strip_ext(path_) + file_format_extension(to);
    const size_t slash = new_path.find_last_of('/');
    const std::string new_name = slash == std::string::npos ? new_path : new_path.substr(slash + 1);
    if (new_path != path_ && file_exists(new_path)) {
        flash(new_name + " already exists", true);
        return;
    }
    const std::string title = std::string("Convert to ") + (to == FileFormat::Json ? "JSON" : "indexed") +
                              " format (" + new_name + ")?";
    modals_->push<ConfirmModal>(title, [this, to, new_path, new_name] {
        std::string error;
        backup_before_change(db_, true);
        if (!store_.convert(db_, to, new_path, &error)) {
            flash(error, true);
            return;
        }
        path_ = new_path;
        backup_days_[path_] = today_string(); // 変換する前に取った
        remember_last();
        scan_files();
        flash("Saved as " + new_name);
    });
}

bool DbApp::db_exists(const std::string &stem) const
{
    return file_exists(db_path(stem + file_format_extension(FileFormat::Indexed))) ||
           file_exists(db_path(stem + file_format_extension(FileFormat::Json)));
}

std::string DbApp::sanitize_filename(const std::string &title) const
{
    std::string name;
    for (char c : trim(title)) name += (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?') ? '_' : c;
    while (!name.empty() && name[0] == '.') name.erase(0, 1);
    if (name.empty()) name = "database";
    return name;
}

void DbApp::create_database(const std::string &title, Database db)
{
    db.title = title;
    const std::string name = sanitize_filename(title) + file_format_extension(FileFormat::Indexed);
    const std::string path = db_path(name);
    std::string error;
    // 保存先を新しいファイルに切り替える前に、開いているデータベースを書き終えて閉じる
    if (has_db_) {
        remember_view();
        has_db_ = false;
    }
    if (!store_.create(path, db, FileFormat::Indexed, &error)) {
        flash(error, true);
        return;
    }
    backup_days_[path] = today_string(); // 作ったばかりのファイルの控えは要らない
    scan_files();
    open_file(path);
}

void DbApp::prompt_new_database()
{
    modals_->push<PromptModal>("New database name", "", [this](const std::string &text, std::string &error) {
        const std::string title = trim(text);
        if (title.empty()) {
            error = "Enter a name";
            return false;
        }
        if (db_exists(sanitize_filename(title))) {
            error = "A file with that name exists";
            return false;
        }
        create_database(title, make_empty_database(title));
        if (has_db_) {
            design_sel_ = 0;
            set_mode(Mode::Design);
            flash("Now design the fields (A:Add)");
        }
        return true;
    });
}

void DbApp::choose_csv(CsvImport how)
{
    std::vector<std::string> csvs;
    if (DIR *dir = opendir(data_dir_.c_str())) {
        while (dirent *e = readdir(dir)) {
            const std::string name = e->d_name;
            if (name[0] != '.' && (ends_with(name, ".csv") || ends_with(name, ".CSV"))) csvs.push_back(name);
        }
        closedir(dir);
    }
    std::sort(csvs.begin(), csvs.end());
    if (csvs.empty()) {
        flash("No CSV files (" + data_dir_ + ")", true);
        return;
    }
    std::vector<MenuItem> items;
    for (const auto &c : csvs) items.push_back({c, file_mtime(db_path(c)).substr(0, 10)});
    const char *title = how == CsvImport::Append   ? "CSV to import (append)"
                        : how == CsvImport::Update ? "CSV to import (update by key)"
                                                   : "New database from CSV";
    modals_->push<MenuModal>(title, items, [this, csvs, how](int index) {
        const std::string &name = csvs[static_cast<size_t>(index)];
        if (how == CsvImport::Append) import_csv_append(name);
        else if (how == CsvImport::Update) choose_csv_key(name);
        else import_csv_new(name);
    });
}

void DbApp::import_csv_append(const std::string &name)
{
    std::string error;
    const int n = db_.import_csv(db_path(name), &error);
    if (n < 0) {
        flash(error, true);
        return;
    }
    undo_.clear(); // 取り込みは取り消せない。U でその前の操作が戻ると紛らわしい
    const bool cancelled = db_.cancelled();
    save();
    refresh_ids();
    flash((cancelled ? "Cancelled: " : "") + std::to_string(n) + " records imported", cancelled);
}

void DbApp::import_csv_new(const std::string &name)
{
    std::string title = name.substr(0, name.size() - 4);
    if (db_exists(sanitize_filename(title))) title += "_csv";
    // 先に空のデータベースを作って開き、そこへ取り込む (取り込み中も少しずつ書き出すので、
    // CSV がメモリより大きくてもよい)
    Database empty;
    empty.title = title;
    create_database(title, std::move(empty));
    if (!has_db_) return;
    std::string error;
    const int n = db_.import_csv(db_path(name), &error);
    if (n < 0) {
        flash(error, true);
        return;
    }
    const bool cancelled = db_.cancelled();
    save();
    refresh_ids();
    flash((cancelled ? "Cancelled: " : "") + std::to_string(n) + " records imported", cancelled);
}

void DbApp::choose_csv_key(const std::string &name)
{
    std::vector<int> ids;
    std::string error;
    if (!db_.csv_key_fields(db_path(name), ids, &error)) {
        flash(error, true);
        return;
    }
    if (ids.empty()) {
        flash("No column matches a field usable as key", true);
        return;
    }
    std::vector<MenuItem> items;
    int selected = 0;
    for (size_t i = 0; i < ids.size(); ++i) {
        const Field *f = db_.field_by_id(ids[i]);
        items.push_back({f->name, field_type_name(f->type)});
        if (f->id == csv_key_field_) selected = static_cast<int>(i);
    }
    modals_->push<MenuModal>("Key field (same value = same record)", items,
                             [this, name, ids](int index) {
        preview_csv_update(name, ids[static_cast<size_t>(index)]);
    }, selected);
}

// 何件変わるかを示し、Enter で取り込む。ここまではデータベースを変えない。
void DbApp::preview_csv_update(const std::string &name, int key_field)
{
    auto plan = std::make_shared<CsvUpdatePlan>();
    std::string error;
    if (!db_.plan_csv_update(db_path(name), key_field, *plan, &error)) {
        flash(error, true);
        return;
    }
    csv_key_field_ = key_field;
    const auto records = [](int n) { return std::to_string(n) + (n == 1 ? " record" : " records"); };
    // 値が消える・残る欄の数は、スクロールしなくても見える位置に出す
    std::string text = "Update: " + records(plan->updated) + "\n" +
                       "Add: " + records(plan->added) + "\n" +
                       "No change: " + records(plan->unchanged) + "\n";
    if (plan->cleared) text += "Values erased by blank cells: " + std::to_string(plan->cleared) + "\n";
    if (plan->invalid) text += "Invalid cells (old value kept): " + std::to_string(plan->invalid) + "\n";
    if (plan->skipped()) {
        std::string rows;
        for (int r : plan->skipped_rows) rows += (rows.empty() ? "" : ", ") + std::to_string(r);
        if (plan->skipped() > static_cast<int>(plan->skipped_rows.size())) rows += ", ...";
        text += "Skip: " + std::to_string(plan->skipped()) + (plan->skipped() == 1 ? " row (" : " rows (") + rows +
                ")\n";
        if (plan->blank_key) text += "  key is blank: " + std::to_string(plan->blank_key) + "\n";
        if (plan->repeated_in_csv) text += "  key repeated in the CSV: " + std::to_string(plan->repeated_in_csv) + "\n";
        if (plan->repeated_in_db)
            text += "  several records have the key: " + std::to_string(plan->repeated_in_db) + "\n";
    }
    if (!plan->new_fields.empty()) {
        text += "New fields: ";
        for (size_t i = 0; i < plan->new_fields.size(); ++i) text += (i ? ", " : "") + plan->new_fields[i];
        text += "\n";
    }
    const Field *key = db_.field_by_id(key_field);
    const bool changes = plan->has_changes();
    if (!changes) text += "\nThere is nothing to import.\n";
    auto &msg = modals_->push<MessageModal>("Update by " + fit_width(key->name, 14) + ": " + fit_width(name, 20), text,
                                            changes ? "Enter:Import (no undo)  Esc:Cancel  ↑↓:Scroll" : "");
    if (!changes) return;
    auto accepted = std::make_shared<bool>(false);
    msg.extra_keys = [accepted](const Key &key) {
        if (!key.repeat && key.code == KEY_ENTER) *accepted = true;
        return false;
    };
    msg.on_done = [this, name, plan, accepted] {
        if (*accepted) apply_csv_update(name, *plan);
        else flash("Import cancelled");
    };
}

void DbApp::apply_csv_update(const std::string &name, const CsvUpdatePlan &plan)
{
    // 上書きは元に戻せないので、今日の控えがあっても、直前の状態をもう 1 つ写しておく
    save();
    BackupOptions again;
    again.again = true;
    std::string error, backup_error;
    make_daily_backup(data_dir_, path_.substr(path_.find_last_of('/') + 1), &backup_error, again);
    backup_days_[path_] = today_string();

    int updated = 0, added = 0;
    const bool ok = db_.apply_csv_update(db_path(name), plan, updated, added, &error);
    const bool cancelled = db_.cancelled();
    undo_.clear();
    save();
    refresh_ids();
    if (!ok) {
        flash(error, true);
        return;
    }
    std::string message = (cancelled ? "Cancelled: " : "") + std::to_string(updated) + " updated, " +
                          std::to_string(added) + " added";
    if (!cancelled && plan.skipped()) message += ", " + std::to_string(plan.skipped()) + " skipped";
    if (!backup_error.empty()) message += ". " + backup_error;
    flash(message, cancelled || !backup_error.empty());
}

void DbApp::export_csv(bool view_only)
{
    std::string name = sanitize_filename(db_.title);
    if (view_only) name += "_" + sanitize_filename(db_.view().name);
    name += ".csv";
    std::string error;
    if (!db_.export_csv(db_path(name), view_only ? &db_.view() : nullptr, &error)) {
        flash(error, true);
        return;
    }
    flash("Exported: " + name);
}

// ---- レコード ---------------------------------------------------------------

void DbApp::refresh_record(int record_id, bool select)
{
    // 1 件だけ並びに入れ直す (全レコードを読み直さない)
    db_.ensure_view();
    db_.update_view_ids(db_.view(), ids_, record_id);
    if (select) {
        const int index = view_index_of(record_id);
        if (index >= 0) list_sel_ = index;
    }
    list_sel_ = std::clamp(list_sel_, 0, std::max(0, static_cast<int>(ids_.size()) - 1));
}

void DbApp::refresh_ids(int keep_record_id)
{
    if (!keep_record_id) keep_record_id = current_record_id();
    db_.ensure_view();
    ids_key_ = db_.view_cache_key(db_.view());
    ids_ = db_.view_record_ids(db_.view(), &filter_error_);
    view_incomplete_ = db_.cancelled();
    if (view_incomplete_) {
        // 中断したときは抽出・並べ替えをしていない並びを出す
        filter_error_.clear();
        flash("Cancelled: showing all records unsorted", true);
    }
    if (keep_record_id) {
        const int index = view_index_of(keep_record_id);
        if (index >= 0) list_sel_ = index;
    }
    list_sel_ = std::clamp(list_sel_, 0, std::max(0, static_cast<int>(ids_.size()) - 1));
    const int ncols = static_cast<int>(db_.view().columns.size());
    hscroll_ = std::clamp(hscroll_, 0, std::max(0, ncols - 1));
}

int DbApp::current_record_id() const
{
    if (mode_ == Mode::Card) return card_id_;
    if (list_sel_ >= 0 && list_sel_ < static_cast<int>(ids_.size())) return ids_[static_cast<size_t>(list_sel_)];
    return 0;
}

int DbApp::view_index_of(int record_id) const
{
    for (size_t i = 0; i < ids_.size(); ++i)
        if (ids_[i] == record_id) return static_cast<int>(i);
    return -1;
}

void DbApp::add_record()
{
    if (db_.fields.empty()) {
        flash("Design fields first (G)", true);
        return;
    }
    if (mode_ == Mode::Card) drop_blank_record(card_id_);
    const int id = db_.add_record_with_defaults();
    undo_.note_added(id);
    // 初期値が入っていれば保存しておく (空のレコードは、何か入力するまで保存しない)
    const Record *r = db_.record_by_id(id);
    if (r && !r->values.empty()) save();
    refresh_record(id);
    entry_mode_ = true;
    open_card(id);
    new_id_ = id;
    new_entered_ = false;
    card_sel_ = 0;
    const Field &first = db_.fields[0];
    // チェックの編集は切り替えなので、初期値を打ち消さないよう、選ぶだけにする
    if (first.type == FieldType::Check && !first.default_value.empty()) entry_mode_ = false;
    else edit_field(0);
}

void DbApp::duplicate_record()
{
    const int id = current_record_id();
    if (!id) return;
    const int copy = db_.duplicate_record(id);
    if (!copy) return;
    undo_.note_added(copy, true);
    new_id_ = 0; // 写し元にしたレコードは、入力していなくても残す
    save();
    refresh_record(copy);
    if (mode_ == Mode::Card) card_id_ = copy;
    flash("Record duplicated (U:Undo)");
}

void DbApp::delete_record()
{
    const int id = current_record_id();
    if (!id) return;
    std::string label;
    if (const Record *r = db_.record_by_id(id))
        for (const auto &f : db_.fields)
            if (f.type != FieldType::Note && !db_.value(*r, f.id).empty()) {
                label = display_value(f, db_.value(*r, f.id));
                break;
            }
    modals_->push<ConfirmModal>("Delete record \"" + fit_width(label, 24) + "\"?", [this, id] {
        const int index = view_index_of(id);
        undo_.note_delete(db_, id);
        db_.remove_record(id);
        save();
        after_remove(id, index);
        flash("Deleted (U:Undo)");
    });
}

void DbApp::after_remove(int record_id, int view_index)
{
    refresh_record(record_id, false);
    if (view_index < 0) view_index = list_sel_;
    list_sel_ = std::clamp(view_index, 0, std::max(0, static_cast<int>(ids_.size()) - 1));
    if (mode_ == Mode::Card) {
        if (ids_.empty()) set_mode(Mode::List);
        else card_id_ = ids_[static_cast<size_t>(list_sel_)];
    }
}

void DbApp::undo(bool redo)
{
    const int shown = current_record_id();
    UndoHistory::Step step;
    if (!(redo ? undo_.redo(db_, step) : undo_.undo(db_, step))) {
        flash(redo ? "Nothing to redo" : "Nothing to undo", true);
        return;
    }
    entry_mode_ = false;
    // 入力をすべて取り消したら、追加した直後と同じ扱いに戻す
    if (step.record_id == new_id_) new_entered_ = redo || !undo_.last_is_add(new_id_);
    const Field *field = db_.field_by_id(step.field_id);
    std::string message = redo ? "Redone: " : "Undone: ";
    switch (step.action) {
    case UndoHistory::Action::Add: message += "add record"; break;
    case UndoHistory::Action::Duplicate: message += "duplicate record"; break;
    case UndoHistory::Action::Delete: message += "delete record"; break;
    case UndoHistory::Action::Change: message += "edit " + (field ? fit_width(field->name, 16) : ""); break;
    }
    bool in_view = true;
    if (db_.record_by_id(step.record_id)) { // 変わったところを見せる
        refresh_record(step.record_id);
        in_view = view_index_of(step.record_id) >= 0;
        if (mode_ == Mode::Card) {
            card_id_ = step.record_id;
            if (field) card_sel_ = db_.field_index(field->id);
        }
    } else if (shown == step.record_id) {
        after_remove(step.record_id, view_index_of(step.record_id));
    } else { // 別のレコードを見ているなら、そのまま
        refresh_record(step.record_id, false);
        const int keep = view_index_of(shown);
        if (keep >= 0) list_sel_ = keep;
    }
    if (!in_view) message += " (not in this view)";
    else if (!redo) message += " (Shift+U:Redo)";
    flash(message);
    save(); // 失敗したらそのメッセージを出す
}

bool DbApp::is_blank_new_record(int record_id) const
{
    const Record *r = db_.record_by_id(record_id);
    return r && (r->values.empty() || (record_id == new_id_ && !new_entered_));
}

// カードから離れるときに呼ぶ
void DbApp::drop_blank_record(int record_id)
{
    const bool drop = is_blank_new_record(record_id);
    new_id_ = 0;
    if (drop) {
        const Record *r = db_.record_by_id(record_id);
        if (r && !r->values.empty()) flash("New record cancelled (nothing entered)");
        undo_.note_drop_blank(db_, record_id);
        db_.remove_record(record_id);
        save();
        refresh_record(record_id, false);
    }
}

void DbApp::find_prompt()
{
    modals_->push<PromptModal>("Find text (all fields)", find_text_,
                               [this](const std::string &text, std::string &) {
                                   find_text_ = trim(text);
                                   if (!find_text_.empty()) find_next();
                                   return true;
                               });
}

void DbApp::find_next()
{
    if (find_text_.empty()) {
        find_prompt();
        return;
    }
    const int n = static_cast<int>(ids_.size());
    if (n == 0) {
        flash("No records", true);
        return;
    }
    int start = mode_ == Mode::Card ? view_index_of(card_id_) : list_sel_;
    if (start < 0) start = n - 1;
    const int index = db_.find_record(ids_, start, find_text_);
    if (const Record *r = index >= 0 ? db_.record_by_id(ids_[static_cast<size_t>(index)]) : nullptr) {
        list_sel_ = index;
        if (mode_ == Mode::Card) {
            card_id_ = r->id;
            for (size_t i = 0; i < db_.fields.size(); ++i)
                if (contains_ci(db_.value(*r, db_.fields[i].id), find_text_)) {
                    card_sel_ = static_cast<int>(i);
                    break;
                }
        }
        if (index <= start) flash("Wrapped to top: " + find_text_);
        else flash("Found: " + find_text_ + "  (N:Next)");
        return;
    }
    flash(db_.cancelled() ? "Cancelled" : "Not found: " + find_text_, true);
}

void DbApp::run_clip_menu()
{
    if (db_.clips.empty()) {
        flash("No clips (M > Edit clips)", true);
        return;
    }
    if (!current_record_id()) {
        flash("No records", true);
        return;
    }
    std::vector<MenuItem> items;
    for (const auto &c : db_.clips) items.push_back({c.name, ""});
    modals_->push<MenuModal>("Smart clip", items,
                             [this](int index) { show_clip(db_.clips[static_cast<size_t>(index)]); });
}

void DbApp::show_clip(const Clip &clip)
{
    const Record *r = db_.record_by_id(current_record_id());
    if (!r) return;
    const std::string text = db_.render_clip(clip, *r);
    auto &msg = modals_->push<MessageModal>("Clip: " + clip.name, text, "W:Append to clip.txt  A:All records  Enter:Close");
    const Clip copy = clip;
    msg.extra_keys = [this, text, copy](const Key &key) {
        if (key.repeat) return false;
        if (key.code == KEY_W) {
            append_clip_file(text, "1 record");
            return true;
        }
        if (key.code == KEY_A) {
            std::string all;
            if (!db_.for_each_record(ids_, [&](const Record &rec) {
                    all += db_.render_clip(copy, rec) + "\n\n";
                    return true;
                })) {
                flash(db_.cancelled() ? "Cancelled" : "Read error", true);
                return true;
            }
            append_clip_file(all, std::to_string(ids_.size()) + " records");
            return true;
        }
        return false;
    };
}

void DbApp::append_clip_file(const std::string &text, const std::string &label)
{
    const std::string path = data_dir_ + "/clip.txt";
    std::ofstream out(path, std::ios::app | std::ios::binary);
    out << text;
    if (text.empty() || text.back() != '\n') out << '\n';
    out << "----\n";
    if (out) flash("Appended " + label + " to clip.txt");
    else flash("Cannot write clip.txt", true);
}

void DbApp::show_main_menu()
{
    struct Entry
    {
        MenuItem item;
        std::function<void()> action;
    };
    auto entries = std::make_shared<std::vector<Entry>>();
    auto add = [&](const std::string &label, const std::string &hint, std::function<void()> action) {
        entries->push_back({{label, hint}, std::move(action)});
    };
    add("Add record", "A", [this] { add_record(); });
    add("Duplicate record", "P", [this] { duplicate_record(); });
    add("Delete record", "D", [this] { delete_record(); });
    add("Undo", "U", [this] { undo(false); });
    add("Redo", "Shift+U", [this] { undo(true); });
    add("Find", "S", [this] { find_prompt(); });
    add("Find next", "N", [this] { find_next(); });
    add("Select view", "V", [this] { choose_view_menu(); });
    add("Edit view", "E", [this] { view_sel_ = 0; set_mode(Mode::ViewProps); });
    add("New view", "", [this] { new_view(); });
    add("Totals", "T", [this] { open_totals(); });
    add("Design fields", "G", [this] { design_sel_ = 0; set_mode(Mode::Design); });
    add("Form layout", "", [this] { open_form_editor(mode_ == Mode::Card ? card_sel_ : 0); });
    add("Smart clip", "L", [this] { run_clip_menu(); });
    add("Edit clips", "", [this] {
        clips_return_ = mode_;
        clip_sel_ = 0;
        set_mode(Mode::Clips);
    });
    add("Export CSV (this view)", "", [this] { export_csv(true); });
    add("Export CSV (all fields)", "", [this] { export_csv(false); });
    add("Import CSV (append)", "", [this] { choose_csv(CsvImport::Append); });
    add("Import CSV (update by key)", "", [this] { choose_csv(CsvImport::Update); });
    add(store_.format() == FileFormat::Json ? "Convert to indexed format" : "Convert to JSON format",
        std::string("now ") + file_format_name(store_.format()), [this] { convert_format(); });
    add("Rename database", "", [this] {
        modals_->push<PromptModal>("Database name", db_.title, [this](const std::string &t, std::string &e) {
            if (trim(t).empty()) {
                e = "Enter a name";
                return false;
            }
            db_.title = trim(t);
            save();
            return true;
        });
    });
    add("Files", "O", [this] {
        scan_files();
        set_mode(Mode::Files);
    });
    add("Help", "H", [this] { show_help(); });
    add("Quit", "Q", [this] { request_quit(); });
    std::vector<MenuItem> items;
    for (const auto &e : *entries) items.push_back(e.item);
    modals_->push<MenuModal>("Menu", items, [entries](int index) { (*entries)[static_cast<size_t>(index)].action(); });
}

// ---- カード -----------------------------------------------------------------

void DbApp::open_card(int record_id)
{
    if (!db_.record_by_id(record_id)) return;
    card_id_ = record_id;
    new_id_ = 0;
    card_sel_ = std::clamp(card_sel_, 0, std::max(0, static_cast<int>(db_.fields.size()) - 1));
    set_mode(Mode::Card);
}

void DbApp::commit_field(int field_index, const std::string &raw)
{
    const Record *r = db_.record_by_id(card_id_);
    if (!r || field_index < 0 || field_index >= static_cast<int>(db_.fields.size())) return;
    const int field_id = db_.fields[static_cast<size_t>(field_index)].id;
    undo_.note_change(db_, card_id_, field_id, raw);
    db_.set_raw(*r, field_id, raw);
    if (card_id_ == new_id_) new_entered_ = true;
    save();
    refresh_record(card_id_);
}

void DbApp::after_field_commit(int field_index)
{
    if (!entry_mode_) return;
    // フォームの並び (自由配置なら上から・左から) で次の項目へ
    const std::vector<int> order = db_.form_order();
    const auto it = std::find(order.begin(), order.end(), field_index);
    const int next = (it == order.end() || it + 1 == order.end()) ? -1 : *(it + 1);
    if (next < 0) {
        entry_mode_ = false;
        flash("Record entered");
        return;
    }
    card_sel_ = next;
    const FieldType t = db_.fields[static_cast<size_t>(next)].type;
    if (is_text_like(t) || t == FieldType::Radio || t == FieldType::Category) edit_field(next);
    else entry_mode_ = false;
}

void DbApp::toggle_or_cycle(int field_index)
{
    const Record *r = db_.record_by_id(card_id_);
    if (!r || field_index < 0 || field_index >= static_cast<int>(db_.fields.size())) return;
    const Field &f = db_.fields[static_cast<size_t>(field_index)];
    const std::string cur = db_.value(*r, f.id);
    if (f.type == FieldType::Check) {
        commit_field(field_index, cur.empty() ? "1" : "");
    } else if (f.type == FieldType::Radio && !f.options.empty()) {
        auto it = std::find(f.options.begin(), f.options.end(), cur);
        std::string next;
        if (it == f.options.end()) next = f.options.front();
        else if (it + 1 != f.options.end()) next = *(it + 1);
        commit_field(field_index, next);
    }
}

void DbApp::edit_field(int field_index)
{
    const Record *r = db_.record_by_id(card_id_);
    if (!r || field_index < 0 || field_index >= static_cast<int>(db_.fields.size())) return;
    const Field field = db_.fields[static_cast<size_t>(field_index)];
    const std::string cur = db_.value(*r, field.id);
    card_sel_ = field_index;

    switch (field.type) {
    case FieldType::Check:
        toggle_or_cycle(field_index);
        after_field_commit(field_index);
        return;
    case FieldType::Note:
        modals_->push<EditorModal>("Note: " + field.name, cur, [this, field_index](const std::string &text) {
            commit_field(field_index, text);
            entry_mode_ = false;
        });
        return;
    case FieldType::Radio: {
        std::vector<MenuItem> items;
        int selected = static_cast<int>(field.options.size());
        for (size_t i = 0; i < field.options.size(); ++i) {
            items.push_back({field.options[i], ""});
            if (field.options[i] == cur) selected = static_cast<int>(i);
        }
        items.push_back({"(none)", ""});
        auto &menu = modals_->push<MenuModal>(field.name, items, [this, field, field_index](int index) {
            commit_field(field_index, index < static_cast<int>(field.options.size())
                                          ? field.options[static_cast<size_t>(index)] : "");
            after_field_commit(field_index);
        }, selected);
        menu.on_cancel = [this] { entry_mode_ = false; };
        return;
    }
    case FieldType::Category: {
        std::vector<std::string> current = split_categories(cur);
        std::vector<std::string> names = field.options;
        for (const auto &c : current)
            if (std::find(names.begin(), names.end(), c) == names.end()) names.push_back(c);
        std::vector<MenuItem> items;
        for (const auto &n : names)
            items.push_back({n, "", std::find(current.begin(), current.end(), n) != current.end()});
        items.push_back({"Type in…", "Enter"});
        const size_t other = names.size();
        auto &menu = modals_->push<MenuModal>(field.name + " (Space:Pick Enter:OK)", items,
                                              [this, names, field_index](const std::vector<bool> &checked) {
            std::vector<std::string> chosen;
            for (size_t i = 0; i < names.size(); ++i)
                if (checked[i]) chosen.push_back(names[i]);
            commit_field(field_index, join_categories(chosen));
            after_field_commit(field_index);
        });
        MenuModal *menu_ptr = &menu;
        menu.on_cancel = [this] { entry_mode_ = false; };
        menu.on_enter_item = [this, names, field, field_index, other, menu_ptr](int index, const std::vector<bool> &checked) {
            if (static_cast<size_t>(index) != other) return false;
            std::vector<std::string> chosen;
            for (size_t i = 0; i < names.size(); ++i)
                if (checked[i]) chosen.push_back(names[i]);
            modals_->close(menu_ptr);
            auto &p = modals_->push<PromptModal>(field.name + " (separate with ;)", join_categories(chosen),
                                                 [this, field, field_index](const std::string &text, std::string &error) {
                std::string out;
                if (!normalize_value(field, text, out, &error)) return false;
                commit_field(field_index, out);
                after_field_commit(field_index);
                return true;
            });
            p.on_cancel = [this] { entry_mode_ = false; };
            return true;
        };
        return;
    }
    default: break;
    }

    const std::string hint = type_hint(field);
    auto &prompt = modals_->push<PromptModal>(field.name + (hint.empty() ? "" : "  (" + hint + ")"), cur,
                                              [this, field, field_index](const std::string &text, std::string &error) {
        std::string out;
        if (!normalize_value(field, text, out, &error)) return false;
        commit_field(field_index, out);
        after_field_commit(field_index);
        return true;
    }, field.type == FieldType::Text);
    prompt.on_cancel = [this] { entry_mode_ = false; };
    if (entry_mode_) prompt.set_note("Enter:Next field  Esc:Finish");
}

// ---- ビュー -----------------------------------------------------------------

void DbApp::choose_view_menu()
{
    std::vector<MenuItem> items;
    for (size_t i = 0; i < db_.views.size(); ++i)
        items.push_back({db_.views[i].name, i < 9 ? std::to_string(i + 1) : ""});
    items.push_back({"+ New view", ""});
    modals_->push<MenuModal>("Select view", items, [this](int index) {
        if (index >= static_cast<int>(db_.views.size())) {
            new_view();
            return;
        }
        db_.current_view = index;
        hscroll_ = 0;
        save();
        refresh_ids();
        if (!filter_error_.empty()) flash("Filter error: " + filter_error_, true);
    }, db_.current_view);
}

void DbApp::new_view()
{
    modals_->push<PromptModal>("New view name", "", [this](const std::string &text, std::string &error) {
        if (trim(text).empty()) {
            error = "Enter a name";
            return false;
        }
        db_.views.push_back(db_.make_default_view(trim(text)));
        db_.current_view = static_cast<int>(db_.views.size()) - 1;
        hscroll_ = 0;
        save();
        refresh_ids();
        view_sel_ = 0;
        set_mode(Mode::ViewProps);
        return true;
    });
}

void DbApp::edit_sort_key(int key_index)
{
    std::vector<MenuItem> items{{"(none)", ""}};
    for (const auto &f : db_.fields) items.push_back({f.name, field_type_name(f.type)});
    View &view = db_.view();
    int selected = 0;
    if (key_index < static_cast<int>(view.sort.size())) selected = db_.field_index(view.sort[static_cast<size_t>(key_index)].field_id) + 1;
    modals_->push<MenuModal>("Sort key " + std::to_string(key_index + 1), items, [this, key_index](int index) {
        View &v = db_.view();
        if (index == 0) {
            if (key_index < static_cast<int>(v.sort.size())) v.sort.erase(v.sort.begin() + key_index);
            save();
            refresh_ids();
            return;
        }
        const int field_id = db_.fields[static_cast<size_t>(index - 1)].id;
        modals_->push<MenuModal>("Order", std::vector<MenuItem>{{"Ascending (A→Z, 0→9)", ""}, {"Descending (Z→A, 9→0)", ""}},
                                 [this, key_index, field_id](int order) {
            View &vv = db_.view();
            const SortKey key{field_id, order == 1};
            if (key_index < static_cast<int>(vv.sort.size())) vv.sort[static_cast<size_t>(key_index)] = key;
            else vv.sort.push_back(key);
            save();
            refresh_ids();
        });
    }, selected);
}

void DbApp::edit_filter()
{
    auto &p = modals_->push<PromptModal>("Filter", db_.view().filter, [this](const std::string &text, std::string &error) {
        Filter filter;
        if (!filter.compile(db_, text, &error)) return false;
        db_.view().filter = trim(text);
        save();
        refresh_ids();
        flash(std::to_string(ids_.size()) + " records match");
        return true;
    });
    p.set_note("e.g. [Author]=Nat* AND NOT [Read]  (H:Help)");
}

// ---- デザイン -------------------------------------------------------------

void DbApp::add_field_prompt()
{
    modals_->push<PromptModal>("New field name", "", [this](const std::string &text, std::string &error) {
        const std::string name = trim(text);
        if (name.empty() || name.find_first_of("[]") != std::string::npos) {
            error = "Enter a name ([ ] not allowed)";
            return false;
        }
        if (db_.field_by_name(name)) {
            error = "A field with that name exists";
            return false;
        }
        std::vector<MenuItem> items;
        for (FieldType t : all_field_types()) items.push_back({field_type_name(t), ""});
        modals_->push<MenuModal>("Type of \"" + name + "\"", items, [this, name](int index) {
            Field &f = db_.add_field(name, all_field_types()[static_cast<size_t>(index)]);
            const int id = f.id;
            const FieldType type = f.type;
            if (type != FieldType::Note) db_.view().columns.push_back({id, f.width});
            save();
            refresh_ids();
            design_sel_ = db_.field_index(id);
            flash("Added field \"" + name + "\"");
            if (type == FieldType::Radio || type == FieldType::Category) edit_options(*db_.field_by_id(id), false);
        });
        return true;
    });
}

void DbApp::delete_field()
{
    if (design_sel_ < 0 || design_sel_ >= static_cast<int>(db_.fields.size())) return;
    if (db_.fields.size() <= 1) {
        flash("Cannot delete the last field", true);
        return;
    }
    const Field f = db_.fields[static_cast<size_t>(design_sel_)];
    modals_->push<ConfirmModal>("Delete field \"" + f.name + "\" and all its data?", [this, f] {
        db_.remove_field(f.id);
        undo_.clear();
        for (auto &v : db_.views)
            if (v.columns.empty()) v.columns.push_back({db_.fields[0].id, db_.fields[0].width});
        save();
        refresh_ids();
        design_sel_ = std::min(design_sel_, static_cast<int>(db_.fields.size()) - 1);
        flash("Deleted");
    });
}

void DbApp::change_field_type(Field &field, FieldType type)
{
    if (field.type == type) return;
    // 途中でやめると値の型が混ざるので中断させない
    const Database::NoCancelScope no_cancel(db_);
    undo_.clear(); // 前の型の値を戻さない
    const FieldType old_type = field.type;
    field.type = type;
    if (type != FieldType::Note) field.form.h = 1;
    // ラジオ/カテゴリにしたときは既存の値を選択肢にする
    if ((type == FieldType::Radio || type == FieldType::Category) && field.options.empty()) {
        db_.for_each_record([&](const Record &r) {
            for (const auto &v : split_categories(db_.value(r, field.id)))
                if (std::find(field.options.begin(), field.options.end(), v) == field.options.end() &&
                    field.options.size() < 32)
                    field.options.push_back(v);
            return field.options.size() < 32;
        });
    }
    const bool default_ok = convert_default(field, old_type);
    int failed = 0;
    // 1 件ずつ読んで直す。変えたレコードが溜まると途中で書き出される (flush_hook)。
    db_.for_each_record([&](const Record &r) {
        const std::string raw = db_.value(r, field.id);
        if (raw.empty()) return true;
        std::string out;
        if (!normalize_value(field, raw, out)) ++failed;
        else if (out != raw) db_.set_raw(r, field.id, out);
        return true;
    });
    save();
    refresh_ids();
    if (failed) flash(std::to_string(failed) + " values could not be converted (kept as is)", true);
    else flash("Type changed to " + std::string(field_type_name(type)) + (default_ok ? "" : " (default cleared)"));
}

void DbApp::edit_options(Field &field, bool)
{
    std::string joined;
    for (const auto &o : field.options) joined += (joined.empty() ? "" : ";") + o;
    const int id = field.id;
    auto &p = modals_->push<PromptModal>("Options for \"" + field.name + "\" (separate with ;)", joined,
                                         [this, id](const std::string &text, std::string &error) {
        Field *f = db_.field_by_id(id);
        if (!f) return true;
        std::vector<std::string> options = split_categories(text);
        if (f->type == FieldType::Radio && options.empty()) {
            error = "Enter at least one option";
            return false;
        }
        f->options = options;
        save();
        return true;
    });
    p.set_note("e.g. High;Mid;Low");
}

namespace {

// 種類ごとの設定 (選択肢・小数桁数) の行があるか。初期値の行はその次。
bool has_type_prop(FieldType type)
{
    return type == FieldType::Radio || type == FieldType::Category || type == FieldType::Number;
}

int default_prop(FieldType type)
{
    return has_type_prop(type) ? 4 : 3;
}

} // namespace

void DbApp::edit_default_value(const Field &f)
{
    const Field field = f;
    const std::string title = "Default for \"" + field.name + "\"";
    auto commit = [this, id = field.id](const std::string &text, std::string *error) {
        Field *target = db_.field_by_id(id);
        if (!target) return true;
        std::string out;
        if (!normalize_default(*target, text, out, error)) return false;
        target->default_value = out;
        save();
        return true;
    };
    std::vector<MenuItem> items;
    switch (field.type) {
    case FieldType::Check:
        modals_->push<MenuModal>(title, std::vector<MenuItem>{{"(none)", ""}, {"Checked", ""}},
                                 [commit](int index) { commit(index ? "1" : "", nullptr); },
                                 field.default_value.empty() ? 0 : 1);
        return;
    case FieldType::Radio: {
        int selected = 0;
        items.push_back({"(none)", ""});
        for (const std::string &o : field.options) {
            if (o == field.default_value) selected = static_cast<int>(items.size());
            items.push_back({o, ""});
        }
        modals_->push<MenuModal>(title, items, [commit, items](int index) {
            commit(index ? items[static_cast<size_t>(index)].label : "", nullptr);
        }, selected);
        return;
    }
    case FieldType::Category: {
        const std::vector<std::string> current = split_categories(field.default_value);
        std::vector<std::string> names = field.options;
        for (const std::string &c : current)
            if (std::find(names.begin(), names.end(), c) == names.end()) names.push_back(c);
        if (names.empty()) break; // 候補がなければ入力してもらう
        for (const std::string &n : names)
            items.push_back({n, "", std::find(current.begin(), current.end(), n) != current.end()});
        modals_->push<MenuModal>("Default (Space:Pick Enter:OK)", items,
                                 [commit, names](const std::vector<bool> &checked) {
            std::vector<std::string> chosen;
            for (size_t i = 0; i < names.size(); ++i)
                if (checked[i]) chosen.push_back(names[i]);
            commit(join_categories(chosen), nullptr);
        });
        return;
    }
    case FieldType::Note:
        modals_->push<EditorModal>(title, field.default_value,
                                   [commit](const std::string &text) { commit(text, nullptr); });
        return;
    default: break;
    }
    auto &prompt = modals_->push<PromptModal>(title, field.default_value,
                                              [commit](const std::string &text, std::string &error) {
        return commit(text, &error);
    }, field.type == FieldType::Text || field.type == FieldType::Category);
    if (field.type == FieldType::Date) prompt.set_note("today, +7, -1 or a date  (blank: no default)");
    else if (field.type == FieldType::Time) prompt.set_note("now or a time  (blank: no default)");
    else prompt.set_note("Put in new records  (blank: no default)");
}

void DbApp::edit_field_prop(int prop)
{
    Field *field = db_.field_by_id(prop_field_id_);
    if (!field) return;
    if (prop == default_prop(field->type)) {
        edit_default_value(*field);
        return;
    }
    const int id = field->id;
    switch (prop) {
    case 0:
        modals_->push<PromptModal>("Field name", field->name, [this, id](const std::string &text, std::string &error) {
            const std::string name = trim(text);
            const Field *other = db_.field_by_name(name);
            if (name.empty() || name.find_first_of("[]") != std::string::npos) {
                error = "Enter a name ([ ] not allowed)";
                return false;
            }
            if (other && other->id != id) {
                error = "A field with that name exists";
                return false;
            }
            db_.rename_field(id, name); // 抽出条件とクリップの [旧名] も変わる
            save();
            return true;
        });
        break;
    case 1: {
        std::vector<MenuItem> items;
        int selected = 0;
        for (size_t i = 0; i < all_field_types().size(); ++i) {
            items.push_back({field_type_name(all_field_types()[i]), ""});
            if (all_field_types()[i] == field->type) selected = static_cast<int>(i);
        }
        modals_->push<MenuModal>("Type (existing data is converted)", items, [this, id](int index) {
            if (Field *f = db_.field_by_id(id)) change_field_type(*f, all_field_types()[static_cast<size_t>(index)]);
        }, selected);
        break;
    }
    case 2:
        modals_->push<PromptModal>("Default list column width (1-40 chars)", std::to_string(field->width),
                                   [this, id](const std::string &text, std::string &error) {
            const int w = std::atoi(trim(text).c_str());
            if (w < 1 || w > 40) {
                error = "Enter a number from 1 to 40";
                return false;
            }
            db_.field_by_id(id)->width = w;
            save();
            return true;
        }, false);
        break;
    case 3:
        if (field->type == FieldType::Radio || field->type == FieldType::Category) edit_options(*field, false);
        else if (field->type == FieldType::Number)
            modals_->push<PromptModal>("Decimal places (0-6, blank = as typed)",
                                       field->decimals < 0 ? "" : std::to_string(field->decimals),
                                       [this, id](const std::string &text, std::string &error) {
                const std::string t = trim(text);
                int d = -1;
                if (!t.empty()) {
                    d = std::atoi(t.c_str());
                    if (d < 0 || d > 6 || t.find_first_not_of("0123456789") != std::string::npos) {
                        error = "Enter a number from 0 to 6";
                        return false;
                    }
                }
                db_.field_by_id(id)->decimals = d;
                save();
                return true;
            }, false);
        break;
    default: break;
    }
}

// ---- キー処理 ---------------------------------------------------------------

bool DbApp::handle_common_record_keys(const Key &key)
{
    if (key.repeat) return false;
    switch (key.code) {
    case KEY_A: add_record(); return true;
    case KEY_P: duplicate_record(); return true;
    case KEY_U: undo(key.shift); return true;
    case KEY_D:
    case KEY_DELETE: delete_record(); return true;
    case KEY_S:
    case KEY_SLASH: find_prompt(); return true;
    case KEY_N: find_next(); return true;
    case KEY_V: choose_view_menu(); return true;
    case KEY_E:
        view_sel_ = 0;
        set_mode(Mode::ViewProps);
        return true;
    case KEY_G:
        design_sel_ = mode_ == Mode::Card ? card_sel_ : 0;
        set_mode(Mode::Design);
        return true;
    case KEY_L: run_clip_menu(); return true;
    case KEY_T: open_totals(); return true;
    case KEY_M: show_main_menu(); return true;
    case KEY_H:
    case KEY_F1: show_help(); return true;
    case KEY_O:
        scan_files();
        set_mode(Mode::Files);
        return true;
    case KEY_Q: request_quit(); return true;
    // HP 200LX 風のファンクションキー
    case KEY_F2: find_prompt(); return true;
    case KEY_F3: add_record(); return true;
    case KEY_F5: run_clip_menu(); return true;
    case KEY_F6: choose_view_menu(); return true;
    case KEY_F8: delete_record(); return true;
    case KEY_F9:
        design_sel_ = 0;
        set_mode(Mode::Design);
        return true;
    case KEY_F10: show_main_menu(); return true;
    default: return false;
    }
}

void DbApp::key_files(const Key &key)
{
    const int n = static_cast<int>(files_.size());
    if (key.nav == KEY_UP) files_sel_ = std::max(0, files_sel_ - 1);
    else if (key.nav == KEY_DOWN) files_sel_ = std::min(std::max(0, n - 1), files_sel_ + 1);
    else if (key.repeat) return;
    else if (key.code == KEY_ENTER && n) open_file(db_path(files_[static_cast<size_t>(files_sel_)]));
    else if (key.code == KEY_N) prompt_new_database();
    else if (key.code == KEY_I) choose_csv(CsvImport::NewDatabase);
    else if (key.code == KEY_D && n) {
        const std::string name = files_[static_cast<size_t>(files_sel_)];
        modals_->push<ConfirmModal>("Move \"" + name + "\" to trash?", [this, name] { delete_file(name); });
    } else if (key.code == KEY_T) show_trash();
    else if (key.code == KEY_B) show_backups(false);
    else if (key.code == KEY_H || key.code == KEY_F1) show_help();
    else if (key.code == KEY_ESC) {
        if (has_db_) set_mode(Mode::List);
        else request_quit();
    } else if (key.code == KEY_Q) request_quit();
}

void DbApp::key_list(const Key &key)
{
    const int n = static_cast<int>(ids_.size());
    const int ncols = static_cast<int>(db_.view().columns.size());
    if (key.nav == KEY_UP) list_sel_ = std::max(0, list_sel_ - 1);
    else if (key.nav == KEY_DOWN) list_sel_ = std::min(std::max(0, n - 1), list_sel_ + 1);
    else if (key.nav == KEY_PAGEUP) list_sel_ = std::max(0, list_sel_ - kVisibleRows);
    else if (key.nav == KEY_PAGEDOWN) list_sel_ = std::min(std::max(0, n - 1), list_sel_ + kVisibleRows);
    else if (key.nav == KEY_HOME) list_sel_ = 0;
    else if (key.nav == KEY_END) list_sel_ = std::max(0, n - 1);
    else if (key.nav == KEY_LEFT) hscroll_ = std::max(0, hscroll_ - 1);
    else if (key.nav == KEY_RIGHT) hscroll_ = std::min(std::max(0, ncols - 1), hscroll_ + 1);
    else if (handle_common_record_keys(key)) return;
    else if (key.repeat) return;
    else if ((key.code == KEY_ENTER || key.code == KEY_TAB || key.code == KEY_F4) && n)
        open_card(ids_[static_cast<size_t>(list_sel_)]);
    else if (key.code >= KEY_1 && key.code <= KEY_9) {
        const int v = static_cast<int>(key.code - KEY_1);
        if (v < static_cast<int>(db_.views.size())) {
            db_.current_view = v;
            hscroll_ = 0;
            save();
            refresh_ids();
            flash("View: " + db_.view().name);
        }
    } else if (key.code == KEY_ESC) {
        scan_files();
        set_mode(Mode::Files);
    }
}

void DbApp::key_card(const Key &key)
{
    const int nf = static_cast<int>(db_.fields.size());
    const int index = view_index_of(card_id_);
    const int n = static_cast<int>(ids_.size());
    if ((key.nav == KEY_UP || key.nav == KEY_DOWN) && nf) {
        // フォームの並び (自由配置なら上から・左から) で前後の項目へ
        const std::vector<int> order = db_.form_order();
        const auto it = std::find(order.begin(), order.end(), card_sel_);
        int pos = it == order.end() ? 0 : static_cast<int>(it - order.begin());
        pos = std::clamp(pos + (key.nav == KEY_UP ? -1 : 1), 0, nf - 1);
        card_sel_ = order[static_cast<size_t>(pos)];
    } else if (key.nav == KEY_LEFT || key.nav == KEY_PAGEUP || key.nav == KEY_RIGHT || key.nav == KEY_PAGEDOWN) {
        if (!n) return;
        const bool back = key.nav == KEY_LEFT || key.nav == KEY_PAGEUP;
        int next = index < 0 ? (back ? n - 1 : 0) : index + (back ? -1 : 1);
        if (next < 0 || next >= n) {
            flash(back ? "First record" : "Last record");
            return;
        }
        drop_blank_record(card_id_);
        card_id_ = ids_[static_cast<size_t>(std::clamp(next, 0, static_cast<int>(ids_.size()) - 1))];
        list_sel_ = view_index_of(card_id_);
    } else if (key.code == KEY_SPACE && !key.repeat) toggle_or_cycle(card_sel_);
    else if (handle_common_record_keys(key)) return;
    else if (key.repeat) return;
    else if (key.code == KEY_ENTER) edit_field(card_sel_);
    else if (key.code == KEY_F7) {
        for (int i = 0; i < nf; ++i)
            if (db_.fields[static_cast<size_t>(i)].type == FieldType::Note) {
                edit_field(i);
                break;
            }
    } else if (key.code == KEY_ESC || key.code == KEY_TAB || key.code == KEY_F4) {
        const int id = card_id_;
        drop_blank_record(id);
        if (db_.record_by_id(id)) refresh_record(id);
        set_mode(Mode::List);
    }
}

void DbApp::key_design(const Key &key)
{
    const int n = static_cast<int>(db_.fields.size());
    const bool move_up = (key.nav == KEY_UP && key.shift) || key.code == KEY_U;
    const bool move_down = (key.nav == KEY_DOWN && key.shift) || key.code == KEY_J;
    if (move_up || move_down) {
        if (design_sel_ < n && db_.move_field(db_.fields[static_cast<size_t>(design_sel_)].id, move_up ? -1 : 1)) {
            design_sel_ += move_up ? -1 : 1;
            save();
        }
    } else if (key.nav == KEY_UP) design_sel_ = std::max(0, design_sel_ - 1);
    else if (key.nav == KEY_DOWN) design_sel_ = std::min(std::max(0, n - 1), design_sel_ + 1);
    else if (key.repeat) return;
    else if (key.code == KEY_ENTER && n) {
        prop_field_id_ = db_.fields[static_cast<size_t>(design_sel_)].id;
        prop_sel_ = 0;
        set_mode(Mode::FieldProps);
    } else if (key.code == KEY_A) add_field_prompt();
    else if (key.code == KEY_L) open_form_editor(design_sel_);
    else if (key.code == KEY_D || key.code == KEY_DELETE) delete_field();
    else if (key.code == KEY_H || key.code == KEY_F1) show_help();
    else if (key.code == KEY_ESC) {
        refresh_ids();
        set_mode(Mode::List);
    }
}

void DbApp::key_field_props(const Key &key)
{
    const Field *f = db_.field_by_id(prop_field_id_);
    if (!f) {
        set_mode(Mode::Design);
        return;
    }
    const int n = default_prop(f->type) + 1;
    if (key.nav == KEY_UP) prop_sel_ = std::max(0, prop_sel_ - 1);
    else if (key.nav == KEY_DOWN) prop_sel_ = std::min(n - 1, prop_sel_ + 1);
    else if (key.repeat) return;
    else if (key.code == KEY_ENTER) edit_field_prop(std::min(prop_sel_, n - 1));
    else if (key.code == KEY_ESC) {
        design_sel_ = std::max(0, db_.field_index(prop_field_id_));
        set_mode(Mode::Design);
    }
}

void DbApp::key_view_props(const Key &key)
{
    const int n = 7;
    if (key.nav == KEY_UP) view_sel_ = std::max(0, view_sel_ - 1);
    else if (key.nav == KEY_DOWN) view_sel_ = std::min(n - 1, view_sel_ + 1);
    else if (key.repeat) return;
    else if (key.code == KEY_ENTER) {
        switch (view_sel_) {
        case 0:
            modals_->push<PromptModal>("View name", db_.view().name, [this](const std::string &t, std::string &e) {
                if (trim(t).empty()) {
                    e = "Enter a name";
                    return false;
                }
                db_.view().name = trim(t);
                save();
                return true;
            });
            break;
        case 1:
            column_sel_ = 0;
            set_mode(Mode::Columns);
            break;
        case 2:
        case 3:
        case 4: {
            const int k = view_sel_ - 2;
            if (k > static_cast<int>(db_.view().sort.size())) {
                flash("Set sort key " + std::to_string(k) + " first", true);
                break;
            }
            edit_sort_key(k);
            break;
        }
        case 5: edit_filter(); break;
        case 6:
            if (db_.views.size() <= 1) {
                flash("Cannot delete the last view", true);
                break;
            }
            modals_->push<ConfirmModal>("Delete view \"" + db_.view().name + "\"?", [this] {
                db_.views.erase(db_.views.begin() + db_.current_view);
                db_.current_view = 0;
                hscroll_ = 0;
                save();
                refresh_ids();
                set_mode(Mode::List);
            });
            break;
        }
    } else if (key.code == KEY_H || key.code == KEY_F1) show_help();
    else if (key.code == KEY_ESC) {
        refresh_ids();
        set_mode(Mode::List);
        if (!filter_error_.empty()) flash("Filter error: " + filter_error_, true);
    }
}

void DbApp::key_columns(const Key &key)
{
    View &v = db_.view();
    const int n = static_cast<int>(v.columns.size());
    const bool move_up = (key.nav == KEY_UP && key.shift) || key.code == KEY_U;
    const bool move_down = (key.nav == KEY_DOWN && key.shift) || key.code == KEY_J;
    if (move_up || move_down) {
        const int j = column_sel_ + (move_up ? -1 : 1);
        if (column_sel_ < n && j >= 0 && j < n) {
            std::swap(v.columns[static_cast<size_t>(column_sel_)], v.columns[static_cast<size_t>(j)]);
            column_sel_ = j;
            save();
        }
    } else if (key.nav == KEY_UP) column_sel_ = std::max(0, column_sel_ - 1);
    else if (key.nav == KEY_DOWN) column_sel_ = std::min(std::max(0, n - 1), column_sel_ + 1);
    else if ((key.nav == KEY_LEFT || key.nav == KEY_RIGHT) && column_sel_ < n) {
        int &w = v.columns[static_cast<size_t>(column_sel_)].width;
        w = std::clamp(w + (key.nav == KEY_LEFT ? -1 : 1), 1, 40);
        save();
    } else if (key.repeat) return;
    else if (key.code == KEY_ENTER && column_sel_ < n) {
        modals_->push<PromptModal>("Column width (1-40 chars)", std::to_string(v.columns[static_cast<size_t>(column_sel_)].width),
                                   [this](const std::string &text, std::string &error) {
            const int w = std::atoi(trim(text).c_str());
            if (w < 1 || w > 40) {
                error = "Enter a number from 1 to 40";
                return false;
            }
            db_.view().columns[static_cast<size_t>(column_sel_)].width = w;
            save();
            return true;
        }, false);
    } else if (key.code == KEY_A) {
        std::vector<MenuItem> items;
        std::vector<int> ids;
        for (const auto &f : db_.fields) {
            bool used = false;
            for (const auto &c : v.columns) used |= c.field_id == f.id;
            if (used) continue;
            items.push_back({f.name, field_type_name(f.type)});
            ids.push_back(f.id);
        }
        if (items.empty()) {
            flash("All fields are already shown");
            return;
        }
        modals_->push<MenuModal>("Column to add", items, [this, ids](int index) {
            const Field *f = db_.field_by_id(ids[static_cast<size_t>(index)]);
            View &view = db_.view();
            const int at = std::min(column_sel_ + 1, static_cast<int>(view.columns.size()));
            view.columns.insert(view.columns.begin() + at, Column{f->id, f->width});
            column_sel_ = at;
            save();
        });
    } else if ((key.code == KEY_D || key.code == KEY_DELETE) && column_sel_ < n) {
        if (n <= 1) {
            flash("Keep at least one column", true);
            return;
        }
        v.columns.erase(v.columns.begin() + column_sel_);
        column_sel_ = std::min(column_sel_, n - 2);
        save();
    } else if (key.code == KEY_ESC) {
        hscroll_ = 0;
        set_mode(Mode::ViewProps);
    }
}

void DbApp::key_clips(const Key &key)
{
    const int n = static_cast<int>(db_.clips.size());
    auto edit_text = [this](int index) {
        const Clip &c = db_.clips[static_cast<size_t>(index)];
        modals_->push<EditorModal>("Clip \"" + c.name + "\"  [Field] inserts its value", c.text,
                                   [this, index](const std::string &text) {
            if (index < static_cast<int>(db_.clips.size())) db_.clips[static_cast<size_t>(index)].text = text;
            save();
        });
    };
    if (key.nav == KEY_UP) clip_sel_ = std::max(0, clip_sel_ - 1);
    else if (key.nav == KEY_DOWN) clip_sel_ = std::min(std::max(0, n - 1), clip_sel_ + 1);
    else if (key.repeat) return;
    else if (key.code == KEY_ENTER && n) edit_text(clip_sel_);
    else if (key.code == KEY_A) {
        modals_->push<PromptModal>("New clip name", "", [this, edit_text](const std::string &t, std::string &e) {
            if (trim(t).empty()) {
                e = "Enter a name";
                return false;
            }
            std::string tmpl;
            for (const auto &f : db_.fields) tmpl += f.name + ": [" + f.name + "]\n";
            db_.clips.push_back({trim(t), tmpl});
            clip_sel_ = static_cast<int>(db_.clips.size()) - 1;
            save();
            edit_text(clip_sel_);
            return true;
        });
    } else if (key.code == KEY_R && n) {
        modals_->push<PromptModal>("Clip name", db_.clips[static_cast<size_t>(clip_sel_)].name,
                                   [this](const std::string &t, std::string &e) {
            if (trim(t).empty()) {
                e = "Enter a name";
                return false;
            }
            db_.clips[static_cast<size_t>(clip_sel_)].name = trim(t);
            save();
            return true;
        });
    } else if ((key.code == KEY_D || key.code == KEY_DELETE) && n) {
        modals_->push<ConfirmModal>("Delete clip \"" + db_.clips[static_cast<size_t>(clip_sel_)].name + "\"?", [this] {
            db_.clips.erase(db_.clips.begin() + clip_sel_);
            clip_sel_ = std::max(0, std::min(clip_sel_, static_cast<int>(db_.clips.size()) - 1));
            save();
        });
    } else if (key.code == KEY_L && n) {
        show_clip(db_.clips[static_cast<size_t>(clip_sel_)]);
    } else if (key.code == KEY_ESC) {
        set_mode(clips_return_ == Mode::Card && db_.record_by_id(card_id_) ? Mode::Card : Mode::List);
    }
}

// ---- 描画 -------------------------------------------------------------------

void DbApp::render_files()
{
    std::string dir = data_dir_;
    const char *home = std::getenv("HOME");
    if (home && *home && dir.rfind(home, 0) == 0) dir = "~" + dir.substr(std::string(home).size());
    panel_.set_header({{"Database", 200}, {"Modified", 0}}, dir);
    panel_.set_rows(static_cast<int>(files_.size()), [this](int i) {
        const std::string &name = files_[static_cast<size_t>(i)];
        // JSON 形式 (.cdb) のファイルには印を付ける
        const bool json = ends_with(name, file_format_extension(FileFormat::Json));
        return Row{{strip_ext(name) + (json ? " (JSON)" : ""), 200}, {file_mtime(db_path(name)), 0}};
    }, files_sel_, -1, "No databases (N:New)");
    panel_.set_hint("Ent:Open N:New I:CSV D:Delete T:Trash B:Backups Esc:Quit");
}

int DbApp::col_px(const Field &field, int width_chars) const
{
    // 幅は「半角 width_chars 文字 × 6px」。本文のフォントはプロポーショナルで、英字はほぼこれに
    // 収まるが、数字は 1 文字 約 7px あるので、日付・時刻・数値は実際の字幅で測って足りなければ広げる。
    const int chars = std::max(2, width_chars);
    const int base = chars * kCharPx + 6;
    std::string sample;
    switch (field.type) {
    case FieldType::Date: sample = std::string("0000-00-00").substr(0, static_cast<size_t>(chars)); break;
    case FieldType::Time: sample = std::string("00:00").substr(0, static_cast<size_t>(chars)); break;
    case FieldType::Number: sample = std::string(static_cast<size_t>(chars), '0'); break;
    default: return base;
    }
    lv_point_t size{};
    lv_text_get_size(&size, sample.c_str(), fonts_.body(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    // RowPanel::layout_row はセルの幅から左寄せで 4px、右寄せ (数値) で 8px 引いて文字を置く
    const int pad = field.type == FieldType::Number ? 8 : 4;
    return std::max(base, static_cast<int>(size.x) + pad + 1);
}

void DbApp::render_list()
{
    const View &v = db_.view();
    Row header;
    std::vector<const Field *> fields;
    std::vector<int> widths;
    for (size_t c = static_cast<size_t>(hscroll_); c < v.columns.size(); ++c) {
        const Field *f = db_.field_by_id(v.columns[c].field_id);
        if (!f) continue;
        const int w = col_px(*f, v.columns[c].width);
        fields.push_back(f);
        widths.push_back(w);
        header.push_back({f->name, w, f->type == FieldType::Number});
    }
    std::string right = v.name + " " + std::to_string(ids_.empty() ? 0 : list_sel_ + 1) + "/" +
                        std::to_string(ids_.size());
    if (hscroll_ > 0) right = "◀ " + right;
    panel_.set_header(header, right);
    panel_.set_rows(static_cast<int>(ids_.size()), [&](int i) {
        Row row;
        const Record *r = db_.record_by_id(ids_[static_cast<size_t>(i)]);
        for (size_t c = 0; c < fields.size(); ++c) {
            const std::string raw = r ? db_.value(*r, fields[c]->id) : "";
            std::string text = display_value(*fields[c], raw);
            if (fields[c]->type == FieldType::Check) text = raw.empty() ? "" : "✓";
            row.push_back({text, widths[c], fields[c]->type == FieldType::Number});
        }
        return row;
    }, list_sel_, -1, v.filter.empty() ? "No records (A:Add)" : "No matching records");
    panel_.set_hint("Ent:Card A:Add S:Find V:View G:Design M:Menu");
}

void DbApp::render_card()
{
    const Record *r = db_.record_by_id(card_id_);
    if (!r) {
        mode_ = Mode::List;
        render_list();
        return;
    }
    const int index = view_index_of(card_id_);
    const std::string pos = index < 0 ? "New/not in view" : std::to_string(index + 1) + "/" + std::to_string(ids_.size());
    panel_.set_header({{"Card", 60}, {pos, 0}}, db_.view().name);
    std::string hint = "Ent:Edit Spc:Toggle ←→:Prev/Next A:Add Esc:List";
    if (entry_mode_) hint = "New record  Esc:Finish";
    else if (is_blank_new_record(card_id_)) hint = "New record  Ent:Edit Spc:Toggle Esc:Cancel";
    if (db_.custom_form) {
        panel_.set_rows(0, [](int) { return Row{}; }, -1);
        if (card_sel_ >= 0 && card_sel_ < static_cast<int>(db_.fields.size())) {
            const FormPos &p = db_.fields[static_cast<size_t>(card_sel_)].form;
            scroll_form_to(p.y, p.h);
        }
        draw_form(r, false, card_sel_);
        panel_.set_hint(hint);
        return;
    }
    const int label_w = 70;
    panel_.set_rows(static_cast<int>(db_.fields.size()), [&](int i) {
        const Field &f = db_.fields[static_cast<size_t>(i)];
        std::string value = display_value(f, db_.value(*r, f.id));
        if (f.type == FieldType::Note) {
            const std::string raw = db_.value(*r, f.id);
            if (raw.empty()) value = "(no note)";
        }
        return Row{{f.name, label_w}, {value, 0}};
    }, card_sel_, 1);
    panel_.set_hint(hint);
}

void DbApp::render_design()
{
    panel_.set_header({{"Field", 110}, {"Type", 62}, {"Wid", 26, true}, {"Options", 0}}, "");
    panel_.set_rows(static_cast<int>(db_.fields.size()), [&](int i) {
        const Field &f = db_.fields[static_cast<size_t>(i)];
        std::string extra;
        for (const auto &o : f.options) extra += (extra.empty() ? "" : ";") + o;
        if (f.type == FieldType::Number && f.decimals >= 0) extra = std::to_string(f.decimals) + " dec.";
        return Row{{f.name, 110}, {field_type_name(f.type), 62}, {std::to_string(f.width), 26, true}, {" " + extra, 0}};
    }, design_sel_, -1, "No fields (A:Add)");
    panel_.set_hint("Ent:Edit A:Add D:Del U/J:Move L:Form Esc");
}

void DbApp::render_field_props()
{
    const Field *f = db_.field_by_id(prop_field_id_);
    if (!f) return;
    panel_.set_header({{"Field settings", 0}}, f->name);
    std::vector<Row> rows;
    rows.push_back({{"Name", 90}, {f->name, 0}});
    rows.push_back({{"Type", 90}, {field_type_name(f->type), 0}});
    rows.push_back({{"List width", 90}, {std::to_string(f->width) + " chars", 0}});
    if (f->type == FieldType::Radio || f->type == FieldType::Category) {
        std::string opts;
        for (const auto &o : f->options) opts += (opts.empty() ? "" : "; ") + o;
        rows.push_back({{"Options", 90}, {opts.empty() ? "(none)" : opts, 0}});
    } else if (f->type == FieldType::Number) {
        rows.push_back({{"Decimals", 90}, {f->decimals < 0 ? "as typed" : std::to_string(f->decimals), 0}});
    }
    std::string def = "(none)";
    if (f->type == FieldType::Check && !f->default_value.empty()) def = "checked";
    else if (!f->default_value.empty()) {
        // today などは、そのままの形で見せる
        def = f->type == FieldType::Date || f->type == FieldType::Time ? f->default_value
                                                                       : display_value(*f, f->default_value);
        if (initial_value(*f).empty()) def += "  (not valid now)"; // 選択肢から消したものなど
    }
    rows.push_back({{"Default", 90}, {def, 0}});
    prop_sel_ = std::min(prop_sel_, static_cast<int>(rows.size()) - 1);
    panel_.set_rows(rows, prop_sel_, 1);
    panel_.set_hint("Ent:Change  Esc:Field list");
}

void DbApp::render_view_props()
{
    const View &v = db_.view();
    panel_.set_header({{"View settings", 0}}, v.name);
    std::string cols;
    for (const auto &c : v.columns)
        if (const Field *f = db_.field_by_id(c.field_id)) cols += (cols.empty() ? "" : ", ") + f->name;
    std::vector<Row> rows;
    rows.push_back({{"Name", 84}, {v.name, 0}});
    rows.push_back({{"Columns", 84}, {cols, 0}});
    for (int k = 0; k < 3; ++k) {
        std::string s = "(none)";
        if (k < static_cast<int>(v.sort.size()))
            if (const Field *f = db_.field_by_id(v.sort[static_cast<size_t>(k)].field_id))
                s = f->name + (v.sort[static_cast<size_t>(k)].descending ? "  ▼desc" : "  ▲asc");
        rows.push_back({{"Sort " + std::to_string(k + 1), 84}, {s, 0}});
    }
    rows.push_back({{"Filter", 84}, {v.filter.empty() ? "(all)" : v.filter, 0}});
    rows.push_back({{"", 84}, {"Delete this view", 0}});
    panel_.set_rows(rows, view_sel_, 1);
    panel_.set_hint(filter_error_.empty() ? "Ent:Change  Esc:List  (" + std::to_string(ids_.size()) + " records)"
                                          : "Filter error: " + filter_error_);
}

void DbApp::render_columns()
{
    const View &v = db_.view();
    panel_.set_header({{"Columns (left to right)", 200}, {"Width", 50, true}}, v.name);
    panel_.set_rows(static_cast<int>(v.columns.size()), [&](int i) {
        const Column &c = v.columns[static_cast<size_t>(i)];
        const Field *f = db_.field_by_id(c.field_id);
        return Row{{f ? f->name : "?", 200}, {std::to_string(c.width), 50, true}};
    }, column_sel_, 1);
    panel_.set_hint("←→:Width Ent:Set A:Add D:Del U/J:Move Esc:Back");
}

void DbApp::render_clips()
{
    panel_.set_header({{"Smart clip", 110}, {"Text", 0}}, "");
    panel_.set_rows(static_cast<int>(db_.clips.size()), [&](int i) {
        const Clip &c = db_.clips[static_cast<size_t>(i)];
        std::string preview = c.text;
        std::replace(preview.begin(), preview.end(), '\n', ' ');
        return Row{{c.name, 110}, {preview, 0}};
    }, clip_sel_, -1, "No clips (A:Add)");
    panel_.set_hint("Ent:Edit L:Run A:Add R:Rename D:Del Esc:Back");
}

} // namespace cpzdb
