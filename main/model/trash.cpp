// SPDX-License-Identifier: MIT
#include "trash.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace cpzdb {

namespace {

std::string trash_dir(const std::string &data_dir) { return data_dir + "/.trash"; }

bool move_file(const std::string &from, const std::string &to, const char *what, std::string *error)
{
    if (std::rename(from.c_str(), to.c_str()) == 0) return true;
    if (error) *error = std::string(what) + ": " + std::strerror(errno);
    return false;
}

} // namespace

bool move_to_trash(const std::string &data_dir, const std::string &name, std::string *error)
{
    std::string stem, ext;
    if (!split_db_name(name, stem, ext)) {
        if (error) *error = "Not a database file";
        return false;
    }
    const std::string dir = trash_dir(data_dir), id = new_stamped_id(dir, name, error);
    return !id.empty() && move_file(data_dir + "/" + name, dir + "/" + id, "Cannot move to trash", error);
}

std::vector<StampedFile> list_trash(const std::string &data_dir)
{
    return list_stamped_files(trash_dir(data_dir));
}

bool restore_from_trash(const std::string &data_dir, const std::string &id, std::string &restored,
                        std::string *error)
{
    StampedFile f;
    if (!parse_stamped_id(id, f)) {
        if (error) *error = "Not a file in the trash";
        return false;
    }
    const std::string name = free_db_name(data_dir, f.name);
    if (!move_file(trash_dir(data_dir) + "/" + id, data_dir + "/" + name, "Cannot restore", error)) return false;
    restored = name;
    return true;
}

bool delete_from_trash(const std::string &data_dir, const std::string &id, std::string *error)
{
    return delete_stamped_file(trash_dir(data_dir), id, error);
}

} // namespace cpzdb
