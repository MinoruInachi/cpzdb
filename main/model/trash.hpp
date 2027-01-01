// SPDX-License-Identifier: MIT
// 削除したデータベースファイルのごみ箱。データ置き場の中の .trash/ に移す。
#pragma once

#include "stamped_file.hpp"

namespace cpzdb {

// data_dir のデータベースファイル name をごみ箱に移す。開いたままでもよい。
bool move_to_trash(const std::string &data_dir, const std::string &name, std::string *error = nullptr);
// 新しく削除したものから順に返す (time は削除した日時)
std::vector<StampedFile> list_trash(const std::string &data_dir);
// 元の名前で戻す。同じ名前のデータベースがあれば、上書きせず別の名前にする (free_db_name)。
// restored に戻したファイル名が入る。
bool restore_from_trash(const std::string &data_dir, const std::string &id, std::string &restored,
                        std::string *error = nullptr);
// 完全に消す
bool delete_from_trash(const std::string &data_dir, const std::string &id, std::string *error = nullptr);

} // namespace cpzdb
