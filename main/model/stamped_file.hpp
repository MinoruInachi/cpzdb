// SPDX-License-Identifier: MIT
// 「日時_元のファイル名」(20270101-123456_Books.cdx) の形で置いておくデータベースファイル。
// ごみ箱 (trash) と世代コピー (backup) で使う。この形でないファイルは見せず、触らない。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cpzdb {

struct StampedFile
{
    std::string id;   // 置き場の中のファイル名
    std::string name; // 元のファイル名
    std::string time; // "2027-01-01 12:34"
    uint64_t size = 0;
};

// データベースのファイル名を拡張子の前後に分ける。データベースでなければ false。
bool split_db_name(const std::string &name, std::string &stem, std::string &ext);
bool parse_stamped_id(const std::string &id, StampedFile &out); // size は入らない
// 新しいものから順に返す
std::vector<StampedFile> list_stamped_files(const std::string &dir);
// dir を用意し、今の日時を付けた、まだないファイル名を返す。失敗したら空。
std::string new_stamped_id(const std::string &dir, const std::string &name, std::string *error);
// data_dir に戻すときのファイル名。同じ名前のデータベース (.cdx / .cdb のどちらか) があれば
// 末尾に _2, _3... を付ける。
std::string free_db_name(const std::string &data_dir, const std::string &name);
bool delete_stamped_file(const std::string &dir, const std::string &id, std::string *error);

} // namespace cpzdb
