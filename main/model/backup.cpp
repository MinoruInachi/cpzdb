// SPDX-License-Identifier: MIT
#include "backup.hpp"

#include "database.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

namespace cpzdb {

namespace {

constexpr uint64_t kSpareBytes = 16 * 1024 * 1024; // 控えを取った後に残しておく空き

std::string backup_dir(const std::string &data_dir) { return data_dir + "/.backup"; }

// 一時ファイルに写してから名前を付けるので、途中で電源が切れても書きかけの控えはできない
bool copy_file(const std::string &from, const std::string &to, std::string *error)
{
    std::FILE *in = std::fopen(from.c_str(), "rb");
    if (!in) {
        if (error) *error = std::string("Cannot read: ") + std::strerror(errno);
        return false;
    }
    AtomicFileWriter out;
    bool ok = out.open(to, error);
    if (ok) {
        std::vector<char> buf(256 * 1024);
        size_t n;
        while (ok && (n = std::fread(buf.data(), 1, buf.size(), in)) > 0) ok = out.write(buf.data(), n);
        if (std::ferror(in)) {
            if (error) *error = "Read error";
            ok = false;
        } else {
            ok = out.commit(error); // 書き込みの失敗もここで error に入る
        }
    }
    std::fclose(in);
    return ok;
}

// 前に途中で電源が切れて残った一時ファイルを消す
void remove_partial_copies(const std::string &path)
{
    const std::string suffix = ".tmp";
    std::vector<std::string> found;
    if (DIR *dir = opendir(path.c_str())) {
        while (const dirent *e = readdir(dir)) {
            const std::string name = e->d_name;
            StampedFile f;
            if (name.size() > suffix.size() &&
                name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0 &&
                parse_stamped_id(name.substr(0, name.size() - suffix.size()), f))
                found.push_back(name);
        }
        closedir(dir);
    }
    for (const auto &name : found) std::remove((path + "/" + name).c_str());
}

} // namespace

BackupResult make_daily_backup(const std::string &data_dir, const std::string &name, std::string *error,
                               const BackupOptions &options)
{
    const std::string today = today_string();
    std::vector<StampedFile> old = list_backups(data_dir, name); // 新しい順
    const auto made_today = [&](const StampedFile &f) { return f.time.compare(0, today.size(), today) == 0; };
    const auto todays = std::count_if(old.begin(), old.end(), made_today);
    if (todays > 0 && !options.again) return BackupResult::AlreadyMade;

    const std::string source = data_dir + "/" + name, dir = backup_dir(data_dir);
    struct stat st{};
    std::string stem, ext;
    if (!split_db_name(name, stem, ext) || stat(source.c_str(), &st) != 0) {
        if (error) *error = "Backup failed: no such database";
        return BackupResult::Failed;
    }
    const uint64_t size = static_cast<uint64_t>(st.st_size);
    if (size > options.max_bytes) return BackupResult::TooLarge;
    struct statvfs vfs{};
    if (statvfs(data_dir.c_str(), &vfs) == 0 &&
        static_cast<uint64_t>(vfs.f_bavail) * vfs.f_frsize < size + kSpareBytes) {
        if (error) *error = "Backup failed: storage is almost full";
        return BackupResult::Failed;
    }
    std::string why;
    const std::string id = new_stamped_id(dir, name, &why);
    if (!id.empty()) remove_partial_copies(dir);
    if (id.empty() || !copy_file(source, dir + "/" + id, &why)) {
        if (error) *error = "Backup failed: " + why;
        return BackupResult::Failed;
    }
    // 新しい控えができてから古いものを消す。時計が戻っていても、今取った控えは消さない。
    for (auto left = todays; left > 1; --left) { // 今日の分は最初のものだけ残す
        const auto it = std::find_if(old.begin(), old.end(), made_today);
        delete_stamped_file(dir, it->id, nullptr);
        old.erase(it);
    }
    for (size_t i = options.generations > 0 ? options.generations - 1 : 0; i < old.size(); ++i)
        delete_stamped_file(dir, old[i].id, nullptr);
    return BackupResult::Made;
}

std::vector<StampedFile> list_backups(const std::string &data_dir, const std::string &name)
{
    std::vector<StampedFile> files = list_stamped_files(backup_dir(data_dir));
    if (name.empty()) return files;
    std::vector<StampedFile> out;
    std::string want, stem, ext;
    if (!split_db_name(name, want, ext)) return out;
    for (auto &f : files)
        if (split_db_name(f.name, stem, ext) && stem == want) out.push_back(std::move(f));
    return out;
}

bool restore_backup(const std::string &data_dir, const std::string &id, std::string &restored, std::string *error)
{
    StampedFile f;
    if (!parse_stamped_id(id, f)) {
        if (error) *error = "Not a backup";
        return false;
    }
    const std::string name = free_db_name(data_dir, f.name);
    if (!copy_file(backup_dir(data_dir) + "/" + id, data_dir + "/" + name, error)) return false;
    restored = name;
    return true;
}

bool delete_backup(const std::string &data_dir, const std::string &id, std::string *error)
{
    return delete_stamped_file(backup_dir(data_dir), id, error);
}

} // namespace cpzdb
