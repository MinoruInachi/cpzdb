// SPDX-License-Identifier: MIT
// HP 200LX Database 相当のカード型データベースのデータモデル。
// LVGL に依存しないので tests/ で単体テストできる。
#pragma once

#include <map>
#include <string>
#include <vector>

namespace cpzdb {

enum class FieldType {
    Text,     // 1 行テキスト
    Number,   // 数値
    Date,     // 日付 (YYYY-MM-DD で保存)
    Time,     // 時刻 (HH:MM で保存)
    Check,    // チェックボックス ("1" / "")
    Radio,    // ラジオボタン (options の中から 1 つ)
    Category, // カテゴリ (options からの複数選択 + 自由入力, ";" 区切り)
    Note,     // 複数行のノート
};

const char *field_type_name(FieldType type);          // 表示名
const char *field_type_key(FieldType type);           // 保存用キー
bool field_type_from_key(const std::string &key, FieldType &out);
const std::vector<FieldType> &all_field_types();

// フォーム (カード) 上の配置。単位は半角 1 文字 x 1 行。
// 見出し (フィールド名) を x から label_w 文字分、その右に値を w 文字分 x h 行で表示する。
constexpr int kFormCols = 53;    // 320px / 6px
constexpr int kFormMaxRows = 60;
constexpr int kFormMaxHeight = 10;

struct FormPos
{
    int x = 0;
    int y = 0;
    int label_w = 0; // 0 なら見出しを出さない
    int w = 20;      // 値の幅
    int h = 1;       // 値の行数 (ノートのみ 2 以上可)
};

// フォーム上の固定の文字 (見出しや区切り)
struct FormText
{
    int x = 0;
    int y = 0;
    std::string text;
};

// フォーム上の枠と罫線。枠は x..x+w-1 列 / y..y+h-1 行の升目の外周に線を引く。
// 横線は y 行の上下中央に w 列分、縦線は x 列の左右中央に h 行分。
enum class ShapeKind { Box, HLine, VLine };
const char *shape_kind_key(ShapeKind kind);
bool shape_kind_from_key(const std::string &key, ShapeKind &out);

struct FormShape
{
    ShapeKind kind = ShapeKind::Box;
    int x = 0;
    int y = 0;
    int w = 1;
    int h = 1;
};
void clamp_form_shape(FormShape &shape);

// 範囲内に収める (幅を優先して縮め、それでもはみ出す分は x を詰める)
void clamp_form_pos(FormPos &pos, bool allow_height);

struct Field
{
    int id = 0;
    std::string name;
    FieldType type = FieldType::Text;
    int width = 10;                   // 一覧表示の既定列幅 (半角文字数)
    std::vector<std::string> options; // Radio の選択肢 / Category の候補
    int decimals = -1;                // Number の小数桁数 (-1 は入力どおり)
    FormPos form;                     // custom_form のときのフォーム上の配置
};

struct Record
{
    int id = 0;
    std::map<int, std::string> values; // field id -> 正規化済みの値
};

struct Column
{
    int field_id = 0;
    int width = 10; // 半角文字数
};

struct SortKey
{
    int field_id = 0;
    bool descending = false;
};

// HP 200LX の「ビュー」(サブセット) : 表示列・並べ替え・抽出条件の組
struct View
{
    std::string name;
    std::vector<Column> columns;
    std::vector<SortKey> sort; // 最大 3 キー
    std::string filter;        // 抽出条件式 (空なら全件)
};

// HP 200LX の「スマートクリップ」: レコードを書式化するテンプレート
struct Clip
{
    std::string name;
    std::string text; // [フィールド名] がその値に置き換わる
};

// ---- 値の変換 -------------------------------------------------------------

// 入力文字列を型に合わせて正規化する。失敗時は false と error。
bool normalize_value(const Field &field, const std::string &input, std::string &out,
                     std::string *error = nullptr);
// 一覧/カードでの表示用文字列
std::string display_value(const Field &field, const std::string &raw);
// 並べ替え用比較 (<0, 0, >0)。空値は常に先頭。
int compare_values(const Field &field, const std::string &a, const std::string &b);

std::vector<std::string> split_categories(const std::string &value);
std::string join_categories(const std::vector<std::string> &values);

// ---- 文字列ユーティリティ -------------------------------------------------

std::string to_lower_ascii(const std::string &s);
std::string trim(const std::string &s);
bool contains_ci(const std::string &haystack, const std::string &needle);
// 大文字小文字・全角半角の英数字を区別せずに等しいか
bool equals_ci(const std::string &a, const std::string &b);
// * と ? のワイルドカード照合 (大文字小文字を区別しない, UTF-8 対応)
bool wildcard_match_ci(const std::string &pattern, const std::string &text);
// 表示幅 (半角=1, 全角=2) と、その幅に収まるよう切り詰めた文字列
int display_width(const std::string &s);
std::string fit_width(const std::string &s, int width);

std::string today_string();
std::string now_time_string();

// ---- データベース ---------------------------------------------------------

class Database
{
public:
    std::string title;
    std::vector<Field> fields;
    std::vector<Record> records;
    std::vector<View> views;
    std::vector<Clip> clips;
    int current_view = 0;
    bool custom_form = false;        // true ならカードを fields[].form の配置で表示する
    std::vector<FormText> form_texts; // custom_form のときの固定文字
    std::vector<FormShape> form_shapes; // custom_form のときの枠と罫線
    int next_field_id = 1;
    int next_record_id = 1;

    // フィールド
    Field *field_by_id(int id);
    const Field *field_by_id(int id) const;
    int field_index(int id) const;
    const Field *field_by_name(const std::string &name) const; // 大小無視
    Field &add_field(const std::string &name, FieldType type);
    void remove_field(int id); // 全レコード・ビューからも削除
    bool move_field(int id, int delta);

    // フォーム (自由配置)
    // 縦一列の既定配置を fields[].form に書き込む (custom_form は変えない)
    void auto_layout_form();
    // 見出し・値の既定幅 (縦一列配置で使う)
    int default_label_width() const;
    // 既存の項目の下の空いた行に置く位置
    FormPos next_free_form_pos(const Field &field) const;
    // 使っている行数
    int form_rows() const;
    // カードでの項目の移動順 (フィールドの添字)。自由配置なら上から・左から。
    std::vector<int> form_order() const;

    // レコード
    Record &add_record();
    Record *record_by_id(int id);
    const Record *record_by_id(int id) const;
    int duplicate_record(int id); // 新しいレコード id、失敗時 0
    bool remove_record(int id);
    std::string value(const Record &record, int field_id) const;
    void set_raw(Record &record, int field_id, const std::string &value);

    // ビュー
    View &view();
    const View &view() const;
    View make_default_view(const std::string &name) const;
    void ensure_view();
    // ビューの抽出・並べ替え結果 (レコード id の列)。条件式の誤りは error に入れ全件を返す。
    std::vector<int> view_record_ids(const View &view, std::string *error = nullptr) const;
    // レコードのいずれかのフィールドに text が含まれるか (検索 / F2 Find)
    bool record_contains(const Record &record, const std::string &text) const;

    std::string render_clip(const Clip &clip, const Record &record) const;

    // 保存 / 読み込み (JSON)。with_records=false ならレコード以外 (スキーマ) だけを書く。
    // インデックス付き形式 (storage.hpp) はスキーマ部分にこの JSON を使う。
    std::string to_json(bool with_records = true) const;
    bool from_json(const std::string &text, std::string *error = nullptr);
    bool save(const std::string &path, std::string *error = nullptr) const;
    bool load(const std::string &path, std::string *error = nullptr);

    // CSV
    std::string to_csv(const View *view) const; // view が null なら全フィールド
    bool export_csv(const std::string &path, const View *view, std::string *error = nullptr) const;
    // CSV の 1 行目を見出しとして取り込む。見出しに一致しない列はフィールドを作る。
    // 戻り値は取り込んだ件数、失敗時 -1。
    int import_csv_text(const std::string &text, std::string *error = nullptr);
    int import_csv(const std::string &path, std::string *error = nullptr);
};

Database make_sample_database();
Database make_empty_database(const std::string &title);

std::vector<std::vector<std::string>> parse_csv(const std::string &text);
std::string csv_escape(const std::string &value);

bool read_file(const std::string &path, std::string &out, std::string *error = nullptr);
bool write_file_atomic(const std::string &path, const std::string &data, std::string *error = nullptr);

} // namespace cpzdb
