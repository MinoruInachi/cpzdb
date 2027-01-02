// SPDX-License-Identifier: MIT
// データベースファイルの世代コピー。データ置き場の中の .backup/ に、その日最初の変更を保存する前の
// 状態を写しておく。拡張子を除いた名前が同じものを 1 つのデータベースの控えとみなす
// (形式を変換しても続きとして扱う)。
#pragma once

#include "stamped_file.hpp"

#include <cstddef>

namespace cpzdb {

struct BackupOptions
{
    size_t generations = 5;                // 1 つのデータベースにつき残す数
    uint64_t max_bytes = 20 * 1024 * 1024; // これより大きいファイルは控えを取らない
    // 今日の控えがあっても、もう 1 つ取る (元に戻せない一括の変更の前)。今日の分は最初のものと最新の
    // ものだけを残すので、1 日に何度取っても、前の日までの控えを押し出さない。
    bool again = false;
};

enum class BackupResult { Made, AlreadyMade, TooLarge, Failed };

// 今日の控えがまだなければ data_dir/name を写し、古い控えを消す。保存の途中で呼ばないこと。
BackupResult make_daily_backup(const std::string &data_dir, const std::string &name, std::string *error = nullptr,
                               const BackupOptions &options = BackupOptions());
// 新しいものから順に返す (time は控えを取った日時)。name が空なら全部、あればそのデータベースのものだけ。
std::vector<StampedFile> list_backups(const std::string &data_dir, const std::string &name = "");
// 控えを写して新しいファイルにする (控えは残る)。同じ名前があれば別の名前にする (free_db_name)。
bool restore_backup(const std::string &data_dir, const std::string &id, std::string &restored,
                    std::string *error = nullptr);
bool delete_backup(const std::string &data_dir, const std::string &id, std::string *error = nullptr);

} // namespace cpzdb
