// SPDX-License-Identifier: MIT
#include "stamped_file.hpp"

#include "storage.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <sys/stat.h>

namespace cpzdb {

namespace {

constexpr size_t kStampLength = 15; // YYYYMMDD-HHMMSS

bool exists(const std::string &path)
{
    struct stat st{};
    return lstat(path.c_str(), &st) == 0;
}

} // namespace

bool split_db_name(const std::string &name, std::string &stem, std::string &ext)
{
    if (name.empty() || name[0] == '.' || name.find('/') != std::string::npos) return false;
    for (const FileFormat format : {FileFormat::Indexed, FileFormat::Json}) {
        const std::string e = file_format_extension(format);
        if (name.size() > e.size() && name.compare(name.size() - e.size(), e.size(), e) == 0) {
            stem = name.substr(0, name.size() - e.size());
            ext = e;
            return true;
        }
    }
    return false;
}

bool parse_stamped_id(const std::string &id, StampedFile &out)
{
    if (id.size() <= kStampLength + 1 || id[kStampLength] != '_') return false;
    for (size_t i = 0; i < kStampLength; ++i)
        if (i == 8 ? id[i] != '-' : (id[i] < '0' || id[i] > '9')) return false;
    std::string stem, ext;
    out.id = id;
    out.name = id.substr(kStampLength + 1);
    out.time = id.substr(0, 4) + "-" + id.substr(4, 2) + "-" + id.substr(6, 2) + " " + id.substr(9, 2) + ":" +
               id.substr(11, 2);
    return split_db_name(out.name, stem, ext);
}

std::vector<StampedFile> list_stamped_files(const std::string &path)
{
    std::vector<StampedFile> out;
    if (DIR *dir = opendir(path.c_str())) {
        while (const dirent *e = readdir(dir)) {
            StampedFile f;
            struct stat st{};
            if (!parse_stamped_id(e->d_name, f) || lstat((path + "/" + f.id).c_str(), &st) != 0 ||
                !S_ISREG(st.st_mode))
                continue;
            f.size = static_cast<uint64_t>(st.st_size);
            out.push_back(std::move(f));
        }
        closedir(dir);
    }
    std::sort(out.begin(), out.end(), [](const StampedFile &a, const StampedFile &b) { return a.id > b.id; });
    return out;
}

std::string new_stamped_id(const std::string &dir, const std::string &name, std::string *error)
{
    if (mkdir(dir.c_str(), 0755) != 0 && errno != EEXIST) {
        if (error) *error = "Cannot create " + dir.substr(dir.find_last_of('/') + 1) + ": " + std::strerror(errno);
        return "";
    }
    // 同じ秒に同じ名前のものがあれば、空いている秒にずらす
    for (std::time_t t = std::time(nullptr);; ++t) {
        std::tm tm{};
        localtime_r(&t, &tm);
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
        const std::string id = std::string(stamp) + "_" + name;
        if (!exists(dir + "/" + id)) return id;
    }
}

std::string free_db_name(const std::string &data_dir, const std::string &name)
{
    std::string stem, ext;
    if (!split_db_name(name, stem, ext)) return "";
    std::string base = stem;
    for (int n = 2; exists(data_dir + "/" + base + file_format_extension(FileFormat::Indexed)) ||
                    exists(data_dir + "/" + base + file_format_extension(FileFormat::Json));
         ++n)
        base = stem + "_" + std::to_string(n);
    return base + ext;
}

bool delete_stamped_file(const std::string &dir, const std::string &id, std::string *error)
{
    StampedFile f;
    if (!parse_stamped_id(id, f)) {
        if (error) *error = "Not a database file";
        return false;
    }
    if (std::remove((dir + "/" + id).c_str()) == 0) return true;
    if (error) *error = std::string("Cannot delete: ") + std::strerror(errno);
    return false;
}

} // namespace cpzdb
