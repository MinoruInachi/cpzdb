// SPDX-License-Identifier: MIT
// HP 200LX Database 相当のカード型データベースのデータモデル。
// LVGL に依存しないので tests/ で単体テストできる。
#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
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
    std::string default_value;        // 新規レコードに入れる値。normalize_default() の形 (空ならなし)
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
// 新規レコードの初期値の入力を検査して、覚えておく形にする。today / now / +7 のような日によって
// 変わるものはそのまま残し、それ以外は normalize_value() と同じ。空なら初期値なし。
bool normalize_default(const Field &field, const std::string &input, std::string &out,
                       std::string *error = nullptr);
// 今レコードを作るときに入れる値。選択肢から消えたものなど、今の型に合わない初期値なら空。
std::string initial_value(const Field &field);
// 型を old_type から変えた後に、初期値も新しい型に合わせる。合わなければ消して false。
bool convert_default(Field &field, FieldType old_type);
// 一覧/カードでの表示用文字列
std::string display_value(const Field &field, const std::string &raw);
// 並べ替え用比較 (<0, 0, >0)。空値は常に先頭。
int compare_values(const Field &field, const std::string &a, const std::string &b);
// バイト列の比較 (memcmp 順) が compare_values の順になるキー。
// 複数を連結しても前の値の比較が優先されるよう、終端付きで符号化する。descending なら順を逆にする。
void append_sort_key(std::string &out, const Field &field, const std::string &raw, bool descending = false);

// 数値の読み取り (桁区切り・全角も可) と書式化 (decimals が負なら有効数字 15 桁まで)
bool parse_number(const std::string &input, double &out);
std::string format_number(double v, int decimals);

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

// レコードの読み出し元 (インデックス付き形式のファイル)。Database はレコードを全部は持たず、
// 必要になったときにここから読む。
class RecordSource
{
public:
    virtual ~RecordSource() = default;
    virtual bool has_record(int id) const = 0;
    virtual bool read_record(int id, Record &out, std::string *error = nullptr) const = 0;
    // ids の順に out へ読む。読む順はファイル上の位置順にしてよい。
    virtual bool read_records(const std::vector<int> &ids, std::vector<Record> &out,
                              std::string *error = nullptr) const = 0;
    // 保存してあるビューの結果。key が一致し、その後レコードが変わっていなければ ids に入れて true。
    virtual bool cached_view(const std::string &key, std::vector<int> &ids) const
    {
        (void)key;
        (void)ids;
        return false;
    }
};

// CSV を 1 行ずつ読む。read は buf に最大 size バイト読み、読んだバイト数 (終わりなら 0) を返す。
class CsvReader
{
public:
    explicit CsvReader(std::function<size_t(char *buf, size_t size)> read);
    // 次の行。完全な空行は読み飛ばす。終わりなら false。
    bool next(std::vector<std::string> &row);
    uint64_t bytes_read() const { return consumed_; }

private:
    int get();
    int peek();
    std::function<size_t(char *, size_t)> read_;
    std::string buf_;
    size_t pos_ = 0;
    uint64_t consumed_ = 0;
    bool eof_ = false;
    bool started_ = false;
};

// CSV のキー照合更新の下調べの結果。キーが同じレコードがあれば更新し、なければ追加する。
struct CsvUpdatePlan
{
    int key_field = 0;
    int updated = 0;   // 値が変わるレコード
    int added = 0;     // 追加するレコード
    int unchanged = 0; // キーが一致し、値がすべて同じレコード
    int cleared = 0;   // CSV の空欄で消える値
    int invalid = 0;   // 型に合わないので、今の値を残す欄
    // 取り込まない行。どのレコードのことか決められないもの
    int blank_key = 0;
    int repeated_in_csv = 0; // 同じキーの行が CSV に 2 つ以上ある
    int repeated_in_db = 0;  // 同じキーのレコードが 2 つ以上ある
    std::vector<int> skipped_rows;       // その行番号 (見出しが 1 行目)。小さい順に kMaxSkippedRows まで
    std::vector<std::string> new_fields; // 新しく作るフィールド
    int skipped() const { return blank_key + repeated_in_csv + repeated_in_db; }
    bool has_changes() const { return updated || added || !new_fields.empty(); }
    static constexpr size_t kMaxSkippedRows = 10;

private:
    friend class Database;
    struct Column
    {
        int field_id = 0; // 0 なら new_name で作る。作らない列は use = false
        std::string new_name;
        FieldType type = FieldType::Text;
        bool use = true;
    };
    struct Match
    {
        int record_id = 0; // 0 なら追加
        int first_row = 0; // CSV で最初に出た行番号
        int rows = 0;      // CSV での行数
        bool repeated = false; // 同じキーのレコードが複数ある
    };
    std::vector<Column> columns;
    std::unordered_map<std::string, Match> matches;
    std::string file_state; // 下調べしたときのファイルの大きさと日時
};

class Database
{
public:
    std::string title;
    std::vector<Field> fields;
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
    // 名前を変え、ビューの抽出条件とクリップの [旧名] も書き換える。
    // 名前が使えるか (空・[ ]・重複) は呼び出し側で確かめておく。
    bool rename_field(int id, const std::string &name);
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
    //
    // 読み出し元 (RecordSource) がないときは全レコードをメモリに持つ (JSON 形式・新規作成直後)。
    // あるときは id の並びだけを持ち、レコードは読んだものを一定数だけキャッシュする。
    // record_by_id() の返すポインタは、その後 record_by_id() で別のレコードを多数
    // (キャッシュ上限の 1/4 以上) 読むと無効になりうるので、長く持ち続けないこと。
    // 値の変更は必ず set_raw() で行う (未保存の印が付き、保存までキャッシュに残る)。
    size_t record_count() const { return order_.size(); }
    const std::vector<int> &record_ids() const { return order_; } // 並び順
    const Record &add_record();
    int add_record_with_defaults(); // フィールドの初期値を入れて追加する。戻り値は id
    const Record *record_by_id(int id) const;
    int duplicate_record(int id); // 新しいレコード id、失敗時 0
    bool remove_record(int id);
    // 消したレコードを元の id のまま、並びの position 番目に戻す。同じ id があれば false。
    bool restore_record(const Record &record, size_t position);
    size_t record_position(int id) const { return order_index(id); } // 並びの何番目か (なければ件数)
    std::string value(const Record &record, int field_id) const;
    void set_raw(const Record &record, int field_id, const std::string &value);
    // 全レコード (または ids の順に) を 1 件ずつ fn に渡す。キャッシュは使うが増やさない。
    // fn が false を返したら中断して false を返す。読み込みに失敗しても false。
    bool for_each_record(const std::function<bool(const Record &)> &fn) const;
    bool for_each_record(const std::vector<int> &ids, const std::function<bool(const Record &)> &fn) const;
    // ids の start の次から (末尾の次は先頭へ) text を含むレコードを探す。見つからなければ -1。
    int find_record(const std::vector<int> &ids, int start, const std::string &text) const;

    // ---- 保存先との連携 (storage.cpp が使う) ----
    // 読み出し元を付ける。ids を渡せばレコードの並びをそれに置き換える (開いたとき)。
    // 渡さなければ今のレコードはすべて保存済みとして扱う (書き出した直後)。
    void attach_source(std::shared_ptr<const RecordSource> source, const std::vector<int> *ids = nullptr);
    // 読み出し元を外し、全レコードをメモリに読み込む (JSON 形式にするとき)
    bool detach_source(std::string *error = nullptr);
    bool has_source() const { return source_ != nullptr; }
    const RecordSource *source() const { return source_.get(); }
    // 未保存の変更 (読み出し元があるときだけ記録する)。dirty は id の昇順。
    std::vector<int> dirty_record_ids() const;
    const std::vector<int> &removed_record_ids() const { return removed_; }
    void mark_saved();
    // 未保存のレコードが多くなったら呼ぶ (一括変更でメモリを使い切らないよう、保存先が書き出す)
    std::function<void(Database &)> flush_hook;
    // 全件を読む処理の進み具合 (done / total)。数千件以上のときだけ、一定間隔で呼ぶ。
    // false を返すと中断する (cancellable が false の間は戻り値を無視する)。
    // 中断した処理は false / -1 / 途中までの結果を返し、cancelled() が true になる。
    std::function<bool(uint64_t done, uint64_t total, bool cancellable)> progress_hook;
    bool cancelled() const { return cancelled_; }
    void reset_cancel() { cancelled_ = false; }
    // この範囲では中断を受け付けない (保存・コンパクション・型変換など、途中でやめると困る処理)
    class NoCancelScope
    {
    public:
        explicit NoCancelScope(const Database &db) : db_(db), was_(db.cancelled_)
        {
            ++db_.no_cancel_depth_;
            db_.cancelled_ = false;
        }
        ~NoCancelScope()
        {
            --db_.no_cancel_depth_;
            db_.cancelled_ = was_;
        }
        NoCancelScope(const NoCancelScope &) = delete;
        NoCancelScope &operator=(const NoCancelScope &) = delete;

    private:
        const Database &db_;
        bool was_;
    };
    bool has_unsaved_records() const { return dirty_count_ != 0 || !removed_.empty(); }
    // 読み出し元から読んだレコードの累計 (テスト・計測用)
    uint64_t records_read() const { return records_read_; }
    // ビューの結果を保存しておくときの鍵 (フィールド定義・抽出条件・並べ替えが同じなら同じ)。
    // today などを使う抽出条件では、日付が変わると鍵も変わる。
    std::string view_cache_key(const View &view) const;
    size_t cache_limit = 512;
    size_t cached_records() const { return cache_.size(); }

    // ビュー
    View &view();
    const View &view() const;
    View make_default_view(const std::string &name) const;
    void ensure_view();
    // ビューの抽出・並べ替え結果 (レコード id の列)。条件式の誤りは error に入れ全件を返す。
    // 抽出条件も並べ替えもなければレコードを読まない。あれば全件を順に読む。
    std::vector<int> view_record_ids(const View &view, std::string *error = nullptr) const;
    // 1 件の追加・変更・削除を view_record_ids() の結果 ids に反映する (全件は読まない)
    void update_view_ids(const View &view, std::vector<int> &ids, int record_id) const;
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
    // CSV を 1 行ずつ out に渡す (大きなデータベースでも全体をメモリに作らない)
    bool write_csv(const View *view, const std::function<bool(const std::string &)> &out) const;
    bool export_csv(const std::string &path, const View *view, std::string *error = nullptr) const;
    // CSV の 1 行目を見出しとして取り込む。見出しに一致しない列はフィールドを作る。
    // 戻り値は取り込んだ件数、失敗時 -1。取り込み中に中断したら、そこまでの件数を返す
    // (cancelled() が true)。型の推定中に中断したら、作ったフィールドを消して -1。
    int import_csv_text(const std::string &text, std::string *error = nullptr);
    // ファイルは 2 回 (型の推定と取り込み) 先頭から読む。全体をメモリに読み込まない。
    int import_csv(const std::string &path, std::string *error = nullptr);

    // CSV のキー照合更新: plan で調べて件数を示し、確認を得てから apply で書き込む。
    // キーは型に合わせて比べる (数値の 1 と 1.0、文字の大小・全角半角は区別しない)。
    // キーにできるのは、CSV の見出しにあるフィールドのうちテキスト・数値・日付・時刻。列の順に返す。
    bool csv_key_fields(const std::string &path, std::vector<int> &field_ids, std::string *error = nullptr) const;
    // データベースは変えない。中断したら false (cancelled() が true)。
    bool plan_csv_update(const std::string &path, int key_field, CsvUpdatePlan &plan,
                         std::string *error = nullptr) const;
    // plan の後でデータベースを変えないこと。CSV が変わっていたら何もせず false。
    // 途中で中断したら、そこまでの分を残して true (cancelled() が true)。もう一度行えば残りを取り込める。
    bool apply_csv_update(const std::string &path, const CsvUpdatePlan &plan, int &updated, int &added,
                          std::string *error = nullptr);

private:
    int import_csv_from(const std::function<std::unique_ptr<CsvReader>()> &open, uint64_t total_bytes,
                        std::string *error);
    void show_new_fields(const std::vector<int> &field_ids);
    // 進み具合を知らせ、続けてよければ true。中断を求められたら cancelled_ を立てて false。
    bool report_progress(uint64_t done, uint64_t total) const;
    struct CacheEntry
    {
        Record record;
        uint64_t used = 0;
        bool dirty = false;
    };
    CacheEntry *cached(int id) const;
    CacheEntry &touch_for_write(const Record &record);
    void trim_cache() const;
    void drop_unknown_values(Record &record) const;
    void maybe_flush();
    size_t order_index(int id) const;

    std::vector<int> order_;
    // 要素への参照は rehash しても無効にならない (erase したものだけ無効)
    mutable std::unordered_map<int, CacheEntry> cache_;
    mutable uint64_t tick_ = 0;
    std::shared_ptr<const RecordSource> source_;
    std::vector<int> removed_;
    size_t dirty_count_ = 0;
    mutable uint64_t records_read_ = 0;
    mutable bool cancelled_ = false;
    mutable int no_cancel_depth_ = 0;
};

Database make_sample_database();
Database make_empty_database(const std::string &title);

std::vector<std::vector<std::string>> parse_csv(const std::string &text);
std::string csv_escape(const std::string &value);

bool read_file(const std::string &path, std::string &out, std::string *error = nullptr);
bool write_file_atomic(const std::string &path, const std::string &data, std::string *error = nullptr);

// 一時ファイルに少しずつ書き、commit() で fsync して置き換える。commit しなければ一時ファイルを消す。
class AtomicFileWriter
{
public:
    AtomicFileWriter() = default;
    ~AtomicFileWriter();
    AtomicFileWriter(const AtomicFileWriter &) = delete;
    AtomicFileWriter &operator=(const AtomicFileWriter &) = delete;
    bool open(const std::string &path, std::string *error = nullptr);
    bool write(const void *data, size_t size);
    bool write(const std::string &data) { return write(data.data(), data.size()); }
    bool patch(uint64_t offset, const std::string &data); // 書いた部分を上書きする
    uint64_t size() const { return size_; }
    bool commit(std::string *error = nullptr);

private:
    std::FILE *fp_ = nullptr;
    std::string path_, tmp_;
    uint64_t size_ = 0;
    bool ok_ = false;
};

} // namespace cpzdb
