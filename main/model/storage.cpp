// SPDX-License-Identifier: MIT
#include "storage.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <unordered_set>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace cpzdb {

namespace {

constexpr char kMagic[8] = {'C', 'P', 'Z', 'D', 'B', 'I', 'D', 'X'};
constexpr uint32_t kVersion = 1;
constexpr uint64_t kHeaderSize = 32;
constexpr uint64_t kChunkHeader = 16;
constexpr uint32_t kMaxPayload = 64u << 20;

constexpr uint32_t kTagSchema = 'S';
constexpr uint32_t kTagRecord = 'R';
constexpr uint32_t kTagDelete = 'D';
constexpr uint32_t kTagIndex = 'I';

// 自動でインデックスを書き直す / コンパクションする目安
constexpr int kCheckpointChunks = 64;
constexpr uint64_t kCompactMinGarbage = 64 * 1024;

uint32_t crc32_update(uint32_t crc, const void *data, size_t size)
{
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    const auto *p = static_cast<const unsigned char *>(data);
    crc = ~crc;
    for (size_t i = 0; i < size; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

uint64_t fnv1a64(const std::string &s)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

void put_u32(std::string &out, uint32_t v)
{
    for (int i = 0; i < 4; ++i) out += static_cast<char>((v >> (8 * i)) & 0xFF);
}

void put_u64(std::string &out, uint64_t v)
{
    for (int i = 0; i < 8; ++i) out += static_cast<char>((v >> (8 * i)) & 0xFF);
}

uint32_t get_u32(const char *p)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(static_cast<unsigned char>(p[i])) << (8 * i);
    return v;
}

uint64_t get_u64(const char *p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(static_cast<unsigned char>(p[i])) << (8 * i);
    return v;
}

std::string make_chunk(uint32_t tag, uint32_t id, const std::string &payload)
{
    std::string head;
    put_u32(head, tag);
    put_u32(head, id);
    put_u32(head, static_cast<uint32_t>(payload.size()));
    uint32_t crc = crc32_update(0, head.data(), head.size());
    crc = crc32_update(crc, payload.data(), payload.size());
    put_u32(head, crc);
    return head + payload;
}

std::string make_header(uint64_t index_offset, uint64_t generation)
{
    std::string h(kMagic, sizeof(kMagic));
    put_u32(h, kVersion);
    std::string tail;
    put_u64(tail, index_offset);
    put_u64(tail, generation);
    put_u32(h, crc32_update(0, tail.data(), tail.size()));
    return h + tail;
}

std::string make_index(int next_record_id, uint64_t schema_offset, const std::vector<int> &order,
                       const std::unordered_map<int, std::pair<uint64_t, uint32_t>> &pos)
{
    std::string p;
    put_u32(p, static_cast<uint32_t>(next_record_id));
    put_u64(p, schema_offset);
    put_u32(p, static_cast<uint32_t>(order.size()));
    for (int id : order) {
        const auto &e = pos.at(id);
        put_u32(p, static_cast<uint32_t>(id));
        put_u32(p, e.second);
        put_u64(p, e.first);
    }
    return p;
}

bool pread_all(int fd, void *buf, size_t size, uint64_t offset)
{
    auto *p = static_cast<char *>(buf);
    while (size) {
        const ssize_t n = ::pread(fd, p, size, static_cast<off_t>(offset));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= static_cast<size_t>(n);
        offset += static_cast<uint64_t>(n);
    }
    return true;
}

bool pwrite_all(int fd, const void *buf, size_t size, uint64_t offset)
{
    const auto *p = static_cast<const char *>(buf);
    while (size) {
        const ssize_t n = ::pwrite(fd, p, size, static_cast<off_t>(offset));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        size -= static_cast<size_t>(n);
        offset += static_cast<uint64_t>(n);
    }
    return true;
}

void set_error(std::string *error, const std::string &message)
{
    if (error) *error = message;
}

std::string errno_text(const char *what)
{
    return std::string(what) + ": " + std::strerror(errno);
}

} // namespace

const char *file_format_name(FileFormat format)
{
    return format == FileFormat::Json ? "JSON" : "Indexed";
}

const char *file_format_extension(FileFormat format)
{
    return format == FileFormat::Json ? ".cdb" : ".cdx";
}

bool detect_file_format(const std::string &path, FileFormat &out, std::string *error)
{
    std::string head;
    {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            set_error(error, "Cannot open: " + path);
            return false;
        }
        char buf[64];
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        ::close(fd);
        if (n > 0) head.assign(buf, static_cast<size_t>(n));
    }
    if (head.size() >= sizeof(kMagic) && std::memcmp(head.data(), kMagic, sizeof(kMagic)) == 0) {
        out = FileFormat::Indexed;
        return true;
    }
    size_t i = 0;
    if (head.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;
    while (i < head.size() && std::strchr(" \t\r\n", head[i])) ++i;
    if (i < head.size() && head[i] == '{') {
        out = FileFormat::Json;
        return true;
    }
    set_error(error, "Not a cpzdb file");
    return false;
}

std::string encode_record(const Record &record)
{
    std::string p;
    uint32_t count = 0;
    for (const auto &kv : record.values)
        if (!kv.second.empty()) ++count;
    put_u32(p, count);
    for (const auto &kv : record.values) {
        if (kv.second.empty()) continue;
        put_u32(p, static_cast<uint32_t>(kv.first));
        put_u32(p, static_cast<uint32_t>(kv.second.size()));
        p += kv.second;
    }
    return p;
}

bool decode_record(const std::string &payload, Record &out)
{
    out.values.clear();
    if (payload.size() < 4) return false;
    const uint32_t count = get_u32(payload.data());
    size_t pos = 4;
    for (uint32_t i = 0; i < count; ++i) {
        if (payload.size() - pos < 8) return false;
        const int field = static_cast<int>(get_u32(payload.data() + pos));
        const uint32_t len = get_u32(payload.data() + pos + 4);
        pos += 8;
        if (payload.size() - pos < len) return false;
        out.values[field] = payload.substr(pos, len);
        pos += len;
    }
    return pos == payload.size();
}

// ---- IndexedFile ----------------------------------------------------------

IndexedFile::~IndexedFile()
{
    close();
}

bool IndexedFile::create(const std::string &path, const std::string &schema, const std::vector<Record> &records,
                         int next_record_id, std::string *error)
{
    std::string data(kHeaderSize, '\0');
    const uint64_t schema_offset = data.size();
    data += make_chunk(kTagSchema, 0, schema);
    std::vector<int> order;
    std::unordered_map<int, std::pair<uint64_t, uint32_t>> pos;
    for (const auto &r : records) {
        if (r.id <= 0 || pos.count(r.id)) continue;
        const std::string payload = encode_record(r);
        pos[r.id] = {data.size(), static_cast<uint32_t>(payload.size())};
        order.push_back(r.id);
        data += make_chunk(kTagRecord, static_cast<uint32_t>(r.id), payload);
        next_record_id = std::max(next_record_id, r.id + 1);
    }
    const uint64_t index_offset = data.size();
    data += make_chunk(kTagIndex, 0, make_index(next_record_id, schema_offset, order, pos));
    data.replace(0, kHeaderSize, make_header(index_offset, 1));
    return write_file_atomic(path, data, error);
}

void IndexedFile::reset_state()
{
    schema_.clear();
    schema_offset_ = 0;
    index_.clear();
    order_.clear();
    next_record_id_ = 1;
    pending_ = 0;
    order_dirty_ = false;
}

void IndexedFile::close()
{
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    writable_ = false;
    path_.clear();
    reset_state();
    end_ = 0;
    generation_ = 0;
    recovered_ = false;
}

bool IndexedFile::open(const std::string &path, std::string *error)
{
    close();
    int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    bool writable = fd >= 0;
    if (fd < 0 && (errno == EACCES || errno == EROFS)) fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        set_error(error, "Cannot open: " + path);
        return false;
    }
    struct stat st{};
    char header[kHeaderSize];
    if (fstat(fd, &st) != 0 || static_cast<uint64_t>(st.st_size) < kHeaderSize ||
        !pread_all(fd, header, kHeaderSize, 0) || std::memcmp(header, kMagic, sizeof(kMagic)) != 0) {
        ::close(fd);
        set_error(error, "Not an indexed cpzdb file");
        return false;
    }
    if (get_u32(header + 8) != kVersion) {
        ::close(fd);
        set_error(error, "Unsupported file version");
        return false;
    }
    fd_ = fd;
    writable_ = writable;
    path_ = path;
    end_ = static_cast<uint64_t>(st.st_size);

    uint64_t start = kHeaderSize;
    const bool header_ok = get_u32(header + 12) == crc32_update(0, header + 16, 16);
    const uint64_t index_offset = header_ok ? get_u64(header + 16) : 0;
    generation_ = header_ok ? get_u64(header + 24) : 0;
    uint32_t tag = 0, id = 0;
    std::string payload;
    if (index_offset >= kHeaderSize && load_index(index_offset) && read_chunk(index_offset, tag, id, payload)) {
        start = index_offset + kChunkHeader + payload.size();
    } else {
        // ヘッダーかインデックスが壊れている: 先頭から全部読み直す
        reset_state();
        recovered_ = true;
    }
    const uint64_t stop = replay(start);
    if (stop < end_) {
        // 書きかけで終わったチャンクを捨てる
        recovered_ = true;
        if (writable_ && ftruncate(fd_, static_cast<off_t>(stop)) != 0) writable_ = false;
        end_ = stop;
    }
    if (schema_offset_ == 0) {
        close();
        set_error(error, "Broken file (no schema)");
        return false;
    }
    if (recovered_) pending_ = std::max(pending_, 1);
    return true;
}

bool IndexedFile::read_chunk(uint64_t offset, uint32_t &tag, uint32_t &id, std::string &payload) const
{
    char head[kChunkHeader];
    if (offset < kHeaderSize || offset + kChunkHeader > end_ || !pread_all(fd_, head, kChunkHeader, offset))
        return false;
    tag = get_u32(head);
    id = get_u32(head + 4);
    const uint32_t len = get_u32(head + 8);
    if (len > kMaxPayload || len > end_ - offset - kChunkHeader) return false;
    payload.resize(len);
    if (len && !pread_all(fd_, &payload[0], len, offset + kChunkHeader)) return false;
    uint32_t crc = crc32_update(0, head, 12);
    crc = crc32_update(crc, payload.data(), payload.size());
    return crc == get_u32(head + 12);
}

bool IndexedFile::load_index(uint64_t offset)
{
    uint32_t tag = 0, id = 0;
    std::string p;
    if (!read_chunk(offset, tag, id, p) || tag != kTagIndex || p.size() < 16) return false;
    const int next = static_cast<int>(get_u32(p.data()));
    const uint64_t schema_offset = get_u64(p.data() + 4);
    const uint32_t count = get_u32(p.data() + 12);
    if ((p.size() - 16) / 16 < count || p.size() != 16 + static_cast<size_t>(count) * 16) return false;
    std::string schema;
    if (!read_chunk(schema_offset, tag, id, schema) || tag != kTagSchema) return false;
    std::unordered_map<int, Entry> index;
    std::vector<int> order;
    order.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const char *e = p.data() + 16 + i * 16;
        const int rid = static_cast<int>(get_u32(e));
        const Entry entry{get_u64(e + 8), get_u32(e + 4)};
        if (rid <= 0 || index.count(rid) || entry.offset < kHeaderSize ||
            entry.offset + kChunkHeader + entry.length > end_)
            return false;
        index[rid] = entry;
        order.push_back(rid);
    }
    schema_ = std::move(schema);
    schema_offset_ = schema_offset;
    index_ = std::move(index);
    order_ = std::move(order);
    next_record_id_ = std::max(next, 1);
    return true;
}

uint64_t IndexedFile::replay(uint64_t offset)
{
    uint32_t tag = 0, id = 0;
    std::string payload;
    while (offset < end_) {
        if (!read_chunk(offset, tag, id, payload)) break;
        if (tag != kTagSchema && tag != kTagRecord && tag != kTagDelete && tag != kTagIndex) break;
        apply(tag, id, offset, payload);
        if (tag != kTagIndex) ++pending_;
        offset += kChunkHeader + payload.size();
    }
    return offset;
}

void IndexedFile::apply(uint32_t tag, uint32_t id, uint64_t offset, const std::string &payload)
{
    const int rid = static_cast<int>(id);
    switch (tag) {
    case kTagSchema:
        schema_ = payload;
        schema_offset_ = offset;
        break;
    case kTagRecord:
        if (rid <= 0) break;
        if (!index_.count(rid)) order_.push_back(rid);
        index_[rid] = Entry{offset, static_cast<uint32_t>(payload.size())};
        next_record_id_ = std::max(next_record_id_, rid + 1);
        break;
    case kTagDelete:
        if (rid <= 0) break;
        if (index_.erase(rid)) order_.erase(std::find(order_.begin(), order_.end(), rid));
        next_record_id_ = std::max(next_record_id_, rid + 1);
        break;
    default:
        break; // インデックスは反映済みの内容の写しなので読み飛ばす
    }
}

bool IndexedFile::read_record(int id, Record &out, std::string *error) const
{
    auto it = index_.find(id);
    if (it == index_.end()) {
        set_error(error, "No such record");
        return false;
    }
    uint32_t tag = 0, rid = 0;
    std::string payload;
    if (!read_chunk(it->second.offset, tag, rid, payload) || tag != kTagRecord || static_cast<int>(rid) != id ||
        !decode_record(payload, out)) {
        set_error(error, "Broken record " + std::to_string(id));
        return false;
    }
    out.id = id;
    return true;
}

bool IndexedFile::append_chunk(uint32_t tag, uint32_t id, const std::string &payload, uint64_t &offset,
                               std::string *error)
{
    if (fd_ < 0 || !writable_) {
        set_error(error, "File is read-only");
        return false;
    }
    if (payload.size() > kMaxPayload) {
        set_error(error, "Record too large");
        return false;
    }
    const std::string chunk = make_chunk(tag, id, payload);
    if (!pwrite_all(fd_, chunk.data(), chunk.size(), end_)) {
        set_error(error, errno_text("Save failed"));
        if (ftruncate(fd_, static_cast<off_t>(end_)) != 0) writable_ = false;
        return false;
    }
    offset = end_;
    end_ += chunk.size();
    return true;
}

bool IndexedFile::put_schema(const std::string &schema, std::string *error)
{
    uint64_t offset = 0;
    if (!append_chunk(kTagSchema, 0, schema, offset, error)) return false;
    apply(kTagSchema, 0, offset, schema);
    ++pending_;
    return true;
}

bool IndexedFile::put_record(const Record &record, std::string *error)
{
    return put_record_payload(record.id, encode_record(record), error);
}

bool IndexedFile::put_record_payload(int id, const std::string &payload, std::string *error)
{
    if (id <= 0) {
        set_error(error, "Bad record id");
        return false;
    }
    uint64_t offset = 0;
    if (!append_chunk(kTagRecord, static_cast<uint32_t>(id), payload, offset, error)) return false;
    apply(kTagRecord, static_cast<uint32_t>(id), offset, payload);
    ++pending_;
    return true;
}

bool IndexedFile::remove_record(int id, std::string *error)
{
    if (!has_record(id)) return true;
    uint64_t offset = 0;
    if (!append_chunk(kTagDelete, static_cast<uint32_t>(id), std::string(), offset, error)) return false;
    apply(kTagDelete, static_cast<uint32_t>(id), offset, std::string());
    ++pending_;
    return true;
}

bool IndexedFile::set_order(const std::vector<int> &ids)
{
    if (ids == order_) return true;
    if (ids.size() != order_.size()) return false;
    std::unordered_set<int> seen;
    for (int id : ids)
        if (!index_.count(id) || !seen.insert(id).second) return false;
    order_ = ids;
    order_dirty_ = true;
    return true;
}

bool IndexedFile::sync(std::string *error)
{
    if (fd_ < 0) return false;
    if (writable_ && fdatasync(fd_) != 0) {
        set_error(error, errno_text("Save failed"));
        return false;
    }
    return true;
}

bool IndexedFile::checkpoint(std::string *error)
{
    std::unordered_map<int, std::pair<uint64_t, uint32_t>> pos;
    for (const auto &kv : index_) pos[kv.first] = {kv.second.offset, kv.second.length};
    uint64_t offset = 0;
    if (!append_chunk(kTagIndex, 0, make_index(next_record_id_, schema_offset_, order_, pos), offset, error) ||
        !sync(error))
        return false;
    // ヘッダーの書き換えがインデックスの確定点。途中で切れても CRC で検出して全走査に戻る。
    const std::string header = make_header(offset, generation_ + 1);
    if (!pwrite_all(fd_, header.data() + 12, kHeaderSize - 12, 12)) {
        set_error(error, errno_text("Save failed"));
        return false;
    }
    if (!sync(error)) return false;
    ++generation_;
    pending_ = 0;
    order_dirty_ = false;
    recovered_ = false;
    return true;
}

uint64_t IndexedFile::live_bytes() const
{
    uint64_t total = kHeaderSize + kChunkHeader + schema_.size();
    for (const auto &kv : index_) total += kChunkHeader + kv.second.length;
    return total;
}

// ---- DbStorage ------------------------------------------------------------

DbStorage::~DbStorage()
{
    close();
}

void DbStorage::close()
{
    if (file_ && file_->pending_chunks() > 0) file_->checkpoint();
    file_.reset();
    path_.clear();
    schema_.clear();
    record_hash_.clear();
}

void DbStorage::detach(const std::string &next_path)
{
    // 別のファイルに移るときは、未反映のチャンクを索引に入れておく (開くのが速くなる)。
    // 同じパスを書き直したときは古いファイルはもう置き換わっているので何もしない。
    if (file_ && file_->path() == next_path) file_.reset();
    close();
}

void DbStorage::remember(const Database &db)
{
    schema_ = db.to_json(false);
    record_hash_.clear();
    for (const auto &r : db.records) record_hash_[r.id] = fnv1a64(encode_record(r));
}

bool DbStorage::open(const std::string &path, Database &db, std::string *error)
{
    FileFormat format;
    if (!detect_file_format(path, format, error)) return false;
    Database loaded;
    std::unique_ptr<IndexedFile> file;
    if (format == FileFormat::Json) {
        if (!loaded.load(path, error)) return false;
    } else {
        file = std::make_unique<IndexedFile>();
        if (!file->open(path, error)) return false;
        if (!loaded.from_json(file->schema(), error)) return false;
        int max_id = 0;
        for (int id : file->record_ids()) {
            Record r;
            if (!file->read_record(id, r, error)) return false;
            // 削除済みのフィールドの値は読み捨てる (次の保存で書き直される)
            for (auto it = r.values.begin(); it != r.values.end();)
                it = (loaded.field_by_id(it->first) && !it->second.empty()) ? std::next(it) : r.values.erase(it);
            max_id = std::max(max_id, id);
            loaded.records.push_back(std::move(r));
        }
        loaded.next_record_id = std::max({loaded.next_record_id, file->next_record_id(), max_id + 1});
    }
    detach(path);
    path_ = path;
    format_ = format;
    file_ = std::move(file);
    db = std::move(loaded);
    remember(db);
    if (file_ && file_->recovered()) file_->checkpoint(); // 復元した内容でインデックスを作り直す
    return true;
}

bool DbStorage::create(const std::string &path, const Database &db, FileFormat format, std::string *error)
{
    if (format == FileFormat::Json) {
        if (!db.save(path, error)) return false;
    } else if (!IndexedFile::create(path, db.to_json(false), db.records, db.next_record_id, error)) {
        return false;
    }
    std::unique_ptr<IndexedFile> file;
    if (format == FileFormat::Indexed) {
        file = std::make_unique<IndexedFile>();
        if (!file->open(path, error)) {
            // ファイルは置き換わったので、古いファイルへは書かせない
            if (path == path_) {
                file_.reset();
                close();
            }
            return false;
        }
    }
    detach(path);
    path_ = path;
    format_ = format;
    file_ = std::move(file);
    remember(db);
    return true;
}

bool DbStorage::convert(const Database &db, FileFormat format, const std::string &new_path, std::string *error)
{
    if (!is_open()) {
        set_error(error, "No file");
        return false;
    }
    const std::string old_path = path_;
    if (!create(new_path, db, format, error)) return false;
    if (new_path != old_path) std::remove(old_path.c_str());
    return true;
}

bool DbStorage::write_changed_record(const Record &record)
{
    const std::string payload = encode_record(record);
    const uint64_t hash = fnv1a64(payload);
    auto it = record_hash_.find(record.id);
    if (it != record_hash_.end() && it->second == hash) return true;
    if (!file_->put_record_payload(record.id, payload, &write_error_)) return false;
    record_hash_[record.id] = hash;
    ++stats_.records_written;
    return true;
}

bool DbStorage::finish_indexed_save(const Database &db, std::string *error)
{
    if (!file_->sync(error)) return false;
    const uint64_t live = file_->live_bytes(), size = file_->file_size();
    const uint64_t garbage = size > live ? size - live : 0;
    if (garbage >= kCompactMinGarbage && garbage > live) {
        if (!create(path_, db, FileFormat::Indexed, error)) return false;
        stats_.compacted = true;
        return true;
    }
    if (file_->order_dirty() || file_->pending_chunks() >= kCheckpointChunks) return file_->checkpoint(error);
    return true;
}

bool DbStorage::save(const Database &db, std::string *error)
{
    stats_ = SaveStats();
    if (!is_open()) {
        set_error(error, "No file");
        return false;
    }
    if (format_ == FileFormat::Json) {
        if (!db.save(path_, error)) return false;
        stats_.schema_written = true;
        stats_.records_written = static_cast<int>(db.records.size());
        return true;
    }
    const std::string schema = db.to_json(false);
    if (schema != schema_) {
        if (!file_->put_schema(schema, error)) return false;
        schema_ = schema;
        stats_.schema_written = true;
    }
    std::unordered_set<int> ids;
    std::vector<int> order;
    for (const auto &r : db.records) {
        if (r.id <= 0 || !ids.insert(r.id).second) continue;
        order.push_back(r.id);
        if (!write_changed_record(r)) {
            set_error(error, write_error_);
            return false;
        }
    }
    std::vector<int> removed;
    for (const auto &kv : record_hash_)
        if (!ids.count(kv.first)) removed.push_back(kv.first);
    for (int id : removed) {
        if (!file_->remove_record(id, error)) return false;
        record_hash_.erase(id);
        ++stats_.records_removed;
    }
    file_->set_order(order);
    return finish_indexed_save(db, error);
}

bool DbStorage::save_record(const Database &db, int record_id, std::string *error)
{
    if (format_ == FileFormat::Json || !file_) return save(db, error);
    stats_ = SaveStats();
    if (const Record *r = db.record_by_id(record_id)) {
        if (!write_changed_record(*r)) {
            set_error(error, write_error_);
            return false;
        }
    } else if (record_hash_.count(record_id)) {
        if (!file_->remove_record(record_id, error)) return false;
        record_hash_.erase(record_id);
        ++stats_.records_removed;
    }
    return finish_indexed_save(db, error);
}

} // namespace cpzdb
