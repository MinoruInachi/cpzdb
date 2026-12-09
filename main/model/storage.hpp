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
//                { u32 id, u32 ペイロード長, u64 チャンク位置 }... (レコードの並び順)
//
// 開くときはヘッダーの指すインデックスを読み、その後ろに追記されたチャンクを順に反映する。
// 書き込み途中で電源が切れて末尾が壊れていたら、壊れたチャンクから後ろを捨てる。
// ヘッダーやインデックスが壊れていたら、先頭から全チャンクを読み直して復元する。
// 古いチャンクが溜まったら、生きているものだけで書き直す (コンパクション)。
#pragma once

#include "database.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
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
bool decode_record(const std::string &payload, Record &out);

// インデックス付き形式のファイルを、レコード単位で読み書きする。
// 書き込み (put_* / remove_record) は末尾への追記で、sync() までは永続化を保証しない。
class IndexedFile
{
public:
    IndexedFile() = default;
    ~IndexedFile();
    IndexedFile(const IndexedFile &) = delete;
    IndexedFile &operator=(const IndexedFile &) = delete;

    // スキーマとレコードから新しいファイルを作る (一時ファイルに書いて置き換える)
    static bool create(const std::string &path, const std::string &schema, const std::vector<Record> &records,
                       int next_record_id, std::string *error = nullptr);

    bool open(const std::string &path, std::string *error = nullptr);
    void close();
    bool is_open() const { return fd_ >= 0; }
    const std::string &path() const { return path_; }

    // ---- 読み込み ----
    const std::string &schema() const { return schema_; }
    const std::vector<int> &record_ids() const { return order_; } // ファイル上の並び順
    bool has_record(int id) const { return index_.count(id) != 0; }
    size_t record_count() const { return order_.size(); }
    // インデックスで位置を引いて 1 件だけ読む
    bool read_record(int id, Record &out, std::string *error = nullptr) const;
    int next_record_id() const { return next_record_id_; }

    // ---- 書き込み (追記) ----
    bool put_schema(const std::string &schema, std::string *error = nullptr);
    bool put_record(const Record &record, std::string *error = nullptr);
    bool put_record_payload(int id, const std::string &payload, std::string *error = nullptr);
    bool remove_record(int id, std::string *error = nullptr);
    // レコードの並び順を変える (次の checkpoint() でファイルに残る)
    bool set_order(const std::vector<int> &ids);
    bool sync(std::string *error = nullptr);
    // 現在のインデックスを追記し、ヘッダーをそこへ向ける
    bool checkpoint(std::string *error = nullptr);

    // ---- 状態 ----
    uint64_t file_size() const { return end_; }
    uint64_t live_bytes() const;          // 生きているチャンクの合計 (ヘッダー込み)
    int pending_chunks() const { return pending_; } // 最後のインデックスより後のチャンク数
    bool order_dirty() const { return order_dirty_; }
    bool recovered() const { return recovered_; } // 開いたときに壊れた部分を捨てた / 全走査した

private:
    struct Entry
    {
        uint64_t offset = 0; // チャンクの位置
        uint32_t length = 0; // ペイロード長
    };
    bool append_chunk(uint32_t tag, uint32_t id, const std::string &payload, uint64_t &offset,
                      std::string *error);
    bool read_chunk(uint64_t offset, uint32_t &tag, uint32_t &id, std::string &payload) const;
    bool load_index(uint64_t offset);
    // offset から末尾までのチャンクを反映する。壊れたチャンクの位置で止まり、その位置を返す。
    uint64_t replay(uint64_t offset);
    void apply(uint32_t tag, uint32_t id, uint64_t offset, const std::string &payload);
    void reset_state();

    int fd_ = -1;
    bool writable_ = false;
    std::string path_;
    std::string schema_;
    uint64_t schema_offset_ = 0;
    std::unordered_map<int, Entry> index_;
    std::vector<int> order_;
    int next_record_id_ = 1;
    uint64_t end_ = 0;
    uint64_t generation_ = 0;
    int pending_ = 0;
    bool order_dirty_ = false;
    bool recovered_ = false;
};

// アプリから使う保存先。形式を問わず open / save で Database と同期する。
// インデックス付き形式では、前回保存したときから変わったレコードとスキーマだけを書く。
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

    // 形式を判定して読み込む
    bool open(const std::string &path, Database &db, std::string *error = nullptr);
    // db を指定の形式で path に書き (既存のファイルは置き換え)、そのファイルを開いた状態にする
    bool create(const std::string &path, const Database &db, FileFormat format, std::string *error = nullptr);
    // 開いているファイルを別の形式で new_path に書き直し、元のファイルを消す
    bool convert(const Database &db, FileFormat format, const std::string &new_path, std::string *error = nullptr);
    // 変更を書く。JSON 形式なら全体、インデックス付き形式なら変わった分だけ。
    bool save(const Database &db, std::string *error = nullptr);
    // 1 件だけ書く (db にないレコードはファイルからも消す)。JSON 形式なら全体を書く。
    bool save_record(const Database &db, int record_id, std::string *error = nullptr);
    void close();

    bool is_open() const { return !path_.empty(); }
    const std::string &path() const { return path_; }
    FileFormat format() const { return format_; }
    const SaveStats &last_save() const { return stats_; }
    IndexedFile *indexed() { return file_.get(); }

private:
    bool write_changed_record(const Record &record);
    bool finish_indexed_save(const Database &db, std::string *error);
    void remember(const Database &db);
    void detach(const std::string &next_path);

    std::string path_;
    FileFormat format_ = FileFormat::Indexed;
    std::unique_ptr<IndexedFile> file_;
    std::string schema_;                            // 最後に書いたスキーマ
    std::unordered_map<int, uint64_t> record_hash_; // 最後に書いたレコードのハッシュ
    std::string write_error_;
    SaveStats stats_;
};

} // namespace cpzdb
