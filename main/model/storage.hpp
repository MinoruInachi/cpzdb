// SPDX-License-Identifier: MIT
// データベースファイルの保存形式。
//
// - JSON 形式 (従来): ファイル全体が 1 つの JSON。変更のたびに全体を書き直す。
// - インデックス付き形式: レコードを 1 件ずつのチャンクとして追記していくログと、
//   レコード id -> ファイル位置 のインデックスからなる。1 件の変更はそのレコードだけを
//   追記すれば済み、1 件だけを読むこともできる。
//
// インデックス付き形式のレイアウト (数値はすべてリトルエンディアン):
//
//   ヘッダー (32 バイト)
//     0  "CPZDBIDX"        マジック
//     8  u32 version (=1)
//     12 u32 crc32          16..31 バイトの CRC
//     16 u64 index_offset   最新のインデックスチャンクの位置 (0 ならなし)
//     24 u64 generation     インデックスを書くたびに増える
//   チャンク (32 バイト目から並ぶ)
//     0  u32 tag            'S' スキーマ / 'R' レコード / 'D' 削除 / 'I' インデックス
//     4  u32 id             レコード id (スキーマとインデックスは 0)
//     8  u32 length         ペイロードのバイト数
//     12 u32 crc32          tag/id/length とペイロードの CRC
//     16 ペイロード
//
//   スキーマ  : Database::to_json(false) の JSON (フィールド・ビュー・クリップ・フォーム)
//   レコード  : u32 値の数, { u32 field_id, u32 バイト数, UTF-8 }...
//   削除      : ペイロードなし
//   インデックス: u32 next_record_id, u64 スキーマチャンクの位置, u32 件数,
//                { u32 id, u32 ペイロード長, u64 チャンク位置 }... (レコードの並び順),
//                u64 ビューの結果チャンクの位置 (0 ならなし), u64 データの版
//   ビューの結果 ('V'): u64 データの版, u32 鍵の長さ, 鍵, u32 件数, { u32 id }...
//
// データの版は、ファイル先頭からのレコード/削除チャンクの数。ビューの結果は、保存したときの版と
// 今の版が同じ (その後レコードが書かれていない) で、鍵 (フィールド定義・抽出条件・並べ替え) が
// 一致するときだけ使う。開き直したときに全件を読んで並べ替え直さずに済む。
//
// 開くときはヘッダーの指すインデックスを読み、その後ろに追記されたチャンクを順に反映する。
// 書き込み途中で電源が切れて末尾が壊れていたら、壊れたチャンクから後ろを捨てる。
// ヘッダーやインデックスが壊れていたら、先頭から全チャンクを読み直して復元する。
// 古いチャンクが溜まったら、生きているものだけで書き直す (コンパクション)。
#pragma once

#include "database.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cpzdb {

enum class FileFormat { Json, Indexed };

const char *file_format_name(FileFormat format); // "JSON" / "Indexed"
// 拡張子: JSON 形式は ".cdb"、インデックス付き形式は ".cdx"。
// 中身はファイル先頭で判定するので、拡張子と形式が食い違っていても読める。
const char *file_format_extension(FileFormat format);
// ファイルの先頭を見て形式を判定する
bool detect_file_format(const std::string &path, FileFormat &out, std::string *error = nullptr);

// レコードのペイロード (値の部分) の符号化
std::string encode_record(const Record &record);
void encode_record(const Record &record, std::string &out);
bool decode_record(const std::string &payload, Record &out);

// インデックス付き形式のファイルを、レコード単位で読み書きする。
// 書き込み (put_* / remove_record) は末尾への追記で、sync() までは永続化を保証しない。
// メモリに持つのはインデックス (1 件 16 バイト) と並び順 (1 件 4 バイト) だけ。
class IndexedFile : public RecordSource
{
public:
    IndexedFile() = default;
    ~IndexedFile() override;
    IndexedFile(const IndexedFile &) = delete;
    IndexedFile &operator=(const IndexedFile &) = delete;

    // db のスキーマとレコードから新しいファイルを作る (一時ファイルに 1 件ずつ書いて置き換える)
    static bool create(const std::string &path, const Database &db, std::string *error = nullptr);

    bool open(const std::string &path, std::string *error = nullptr);
    void close();
    bool is_open() const { return fd_ >= 0; }
    const std::string &path() const { return path_; }

    // ---- 読み込み ----
    const std::string &schema() const { return schema_; }
    const std::vector<int> &record_ids() const { return order_; } // ファイル上の並び順
    size_t record_count() const { return order_.size(); }
    int next_record_id() const { return next_record_id_; }
    bool has_record(int id) const override { return find(id) != nullptr; }
    // インデックスで位置を引いて 1 件だけ読む
    bool read_record(int id, Record &out, std::string *error = nullptr) const override;
    // まとめて読む (ファイル上の位置順に読むので、ばらばらに読むより速い)
    bool read_records(const std::vector<int> &ids, std::vector<Record> &out,
                      std::string *error = nullptr) const override;
    bool cached_view(const std::string &key, std::vector<int> &ids) const override;
    uint64_t record_version() const { return record_version_; }

    // ---- 書き込み (追記) ----
    bool put_schema(const std::string &schema, std::string *error = nullptr);
    bool put_record(const Record &record, std::string *error = nullptr);
    bool remove_record(int id, std::string *error = nullptr);
    // ビューの結果を保存する (前に保存したものは置き換わる)
    bool put_view(const std::string &key, const std::vector<int> &ids, std::string *error = nullptr);
    // レコードの並び順を変える (次の checkpoint() でファイルに残る)。同じ id の集合でなければ false。
    bool set_order(const std::vector<int> &ids);
    bool sync(std::string *error = nullptr);
    // 現在のインデックスを追記し、ヘッダーをそこへ向ける
    bool checkpoint(std::string *error = nullptr);

    // ---- 状態 ----
    uint64_t file_size() const { return end_; }
    uint64_t live_bytes() const; // 生きているチャンクの合計 (ヘッダー込み)
    int pending_chunks() const { return pending_; } // 最後のインデックスより後のチャンク数
    uint64_t pending_bytes() const { return pending_bytes_; } // 同じくそのバイト数
    uint64_t index_bytes() const;     // インデックスチャンクの大きさ
    bool wants_checkpoint() const;    // インデックスを書き直した方がよいか
    bool order_dirty() const { return order_dirty_; }
    bool recovered() const { return recovered_; } // 開いたときに壊れた部分を捨てた / 全走査した

private:
    struct Entry // id の昇順に並べる
    {
        int id = 0;
        uint32_t length = 0; // ペイロード長
        uint64_t offset = 0; // チャンクの位置
    };
    const Entry *find(int id) const;
    bool append_chunk(uint32_t tag, uint32_t id, const std::string &payload, uint64_t &offset,
                      std::string *error);
    bool read_chunk(uint64_t offset, uint32_t &tag, uint32_t &id, std::string &payload) const;
    bool load_index(uint64_t offset);
    // offset から末尾までのチャンクを反映する。壊れたチャンクの位置で止まり、その位置を返す。
    uint64_t replay(uint64_t offset);
    void apply(uint32_t tag, uint32_t id, uint64_t offset, uint32_t length, const std::string *schema);
    void reset_state();

    int fd_ = -1;
    bool writable_ = false;
    std::string path_;
    std::string schema_;
    uint64_t schema_offset_ = 0;
    std::vector<Entry> index_;
    std::vector<int> order_;
    uint64_t record_bytes_ = 0; // 生きているレコードチャンクの合計
    int next_record_id_ = 1;
    uint64_t end_ = 0;
    uint64_t generation_ = 0;
    int pending_ = 0;
    uint64_t pending_bytes_ = 0;
    uint64_t index_end_ = 0; // 最後のインデックスチャンクの終わり
    uint64_t record_version_ = 0;
    uint64_t view_offset_ = 0;
    uint32_t view_length_ = 0;
    bool order_dirty_ = false;
    bool recovered_ = false;
};

// アプリから使う保存先。形式を問わず open / save で Database と同期する。
// インデックス付き形式では Database はレコードを必要な分だけ読み (RecordSource)、
// 保存では変更のあったレコードとスキーマだけを書く。
class DbStorage
{
public:
    struct SaveStats
    {
        int records_written = 0;
        int records_removed = 0;
        bool schema_written = false;
        bool compacted = false;
    };

    DbStorage() = default;
    ~DbStorage();
    DbStorage(const DbStorage &) = delete;
    DbStorage &operator=(const DbStorage &) = delete;

    // 形式を判定して読み込む。インデックス付き形式ならレコードは読まずに db をファイルにつなぐ。
    bool open(const std::string &path, Database &db, std::string *error = nullptr);
    // db を指定の形式で path に書き (既存のファイルは置き換え)、そのファイルを開いた状態にする。
    // JSON 形式にするときは、db の全レコードをメモリに読み込む。
    bool create(const std::string &path, Database &db, FileFormat format, std::string *error = nullptr);
    // 開いているファイルを別の形式で new_path に書き直し、元のファイルを消す
    bool convert(Database &db, FileFormat format, const std::string &new_path, std::string *error = nullptr);
    // save() がファイルに書き始める前に呼ぶ (一括変更の途中の書き出しも含む)。この時点の
    // ファイルは前に保存した状態のまま。控えを取るのに使う。db を変えてはいけない。
    std::function<void(const Database &db)> before_save;
    // 保存すると中身が変わるか。表示中のビューを切り替えただけなら false。
    bool has_changes(const Database &db) const;
    // 変更を書く。JSON 形式なら全体、インデックス付き形式なら変わった分だけ。
    bool save(Database &db, std::string *error = nullptr);
    // ビューの結果 ids を保存しておく (インデックス付き形式で、件数が多く、未保存の変更がないときだけ)。
    // 次に開いたとき、レコードが変わっていなければ view_record_ids() が全件を読まずにこれを返す。
    // key は ids を計算する直前の db.view_cache_key(view)。今の鍵と違えば (計算した後に日付が
    // 変わった、ビューの設定を変えたなど) ids は古いので保存しない。
    bool save_view(Database &db, const View &view, const std::string &key, const std::vector<int> &ids,
                   std::string *error = nullptr);
    void close();

    bool is_open() const { return !path_.empty(); }
    const std::string &path() const { return path_; }
    FileFormat format() const { return format_; }
    const SaveStats &last_save() const { return stats_; }
    IndexedFile *indexed() { return file_.get(); }

private:
    bool save_indexed(Database &db, std::string *error);
    void attach(Database &db, const std::string &path, FileFormat format, std::shared_ptr<IndexedFile> file);

    std::string path_;
    FileFormat format_ = FileFormat::Indexed;
    std::shared_ptr<IndexedFile> file_;
    std::string schema_; // 最後に書いたスキーマ
    std::shared_ptr<int> alive_; // flush_hook が閉じた後の保存先を呼ばないための印
    SaveStats stats_;
};

} // namespace cpzdb
