// SPDX-License-Identifier: MIT
#include "storage.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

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
constexpr uint64_t kReadMergeGap = 4096; // read_records でこれ以下の隙間なら 1 回の pread にまとめる

constexpr uint32_t kTagSchema = 'S';
constexpr uint32_t kTagRecord = 'R';
constexpr uint32_t kTagDelete = 'D';
constexpr uint32_t kTagIndex = 'I';
constexpr uint32_t kTagView = 'V';

// 自動でインデックスを書き直す / コンパクションする目安。
// インデックスは書くたびに全体 (1 件 16 バイト) を書くので、インデックスより後に追記された量が
// インデックスの大きさを超えたら書き直す (開くときに読み直す量と書き直す量が釣り合う)。
constexpr uint64_t kCheckpointMinBytes = 64 * 1024;
constexpr uint64_t kCompactMinGarbage = 64 * 1024;
constexpr size_t kViewCacheMinRecords = 2000; // これより少なければビューの結果を保存しない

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

void encode_record(const Record &record, std::string &p)
{
    p.clear();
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
}

std::string encode_record(const Record &record)
{
    std::string p;
    encode_record(record, p);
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

namespace {

struct IndexItem
{
    int id;
    uint32_t length;
    uint64_t offset;
};

std::string make_index(int next_record_id, uint64_t schema_offset, const std::vector<IndexItem> &items,
                       uint64_t view_offset, uint64_t record_version)
{
    std::string p;
    p.reserve(32 + items.size() * 16);
    put_u32(p, static_cast<uint32_t>(next_record_id));
    put_u64(p, schema_offset);
    put_u32(p, static_cast<uint32_t>(items.size()));
    for (const auto &e : items) {
        put_u32(p, static_cast<uint32_t>(e.id));
        put_u32(p, e.length);
        put_u64(p, e.offset);
    }
    put_u64(p, view_offset);
    put_u64(p, record_version);
    return p;
}

} // namespace

IndexedFile::~IndexedFile()
{
    close();
}

bool IndexedFile::create(const std::string &path, const Database &db, std::string *error)
{
    AtomicFileWriter w;
    if (!w.open(path, error)) return false;
    w.write(std::string(kHeaderSize, '\0'));
    const uint64_t schema_offset = w.size();
    w.write(make_chunk(kTagSchema, 0, db.to_json(false)));
    std::vector<IndexItem> items;
    items.reserve(db.record_count());
    int next_record_id = db.next_record_id;
    std::string payload;
    const bool read_ok = db.for_each_record([&](const Record &r) {
        if (r.id <= 0) return true;
        encode_record(r, payload);
        items.push_back({r.id, static_cast<uint32_t>(payload.size()), w.size()});
        next_record_id = std::max(next_record_id, r.id + 1);
        return w.write(make_chunk(kTagRecord, static_cast<uint32_t>(r.id), payload));
    });
    if (!read_ok) {
        if (error) *error = db.cancelled() ? "Cancelled" : "Save failed (read error)";
        return false;
    }
    const uint64_t index_offset = w.size();
    // データの版 = 先頭からのレコード/削除チャンクの数 (全走査で数え直しても同じになる)
    w.write(make_chunk(kTagIndex, 0, make_index(next_record_id, schema_offset, items, 0, items.size())));
    w.patch(0, make_header(index_offset, 1));
    return w.commit(error);
}

void IndexedFile::reset_state()
{
    schema_.clear();
    schema_offset_ = 0;
    index_.clear();
    order_.clear();
    record_bytes_ = 0;
    next_record_id_ = 1;
    pending_ = 0;
    pending_bytes_ = 0;
    index_end_ = 0;
    record_version_ = 0;
    view_offset_ = 0;
    view_length_ = 0;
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
        index_end_ = start;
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

const IndexedFile::Entry *IndexedFile::find(int id) const
{
    auto it = std::lower_bound(index_.begin(), index_.end(), id, [](const Entry &e, int v) { return e.id < v; });
    return it != index_.end() && it->id == id ? &*it : nullptr;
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
    if (p.size() != 32 + static_cast<size_t>(count) * 16) return false;
    const char *trailer = p.data() + 16 + static_cast<size_t>(count) * 16;
    const uint64_t view_offset = get_u64(trailer);
    const uint64_t record_version = get_u64(trailer + 8);
    uint32_t view_length = 0;
    if (view_offset) {
        std::string view;
        if (!read_chunk(view_offset, tag, id, view) || tag != kTagView) return false;
        view_length = static_cast<uint32_t>(view.size());
    }
    std::string schema;
    if (!read_chunk(schema_offset, tag, id, schema) || tag != kTagSchema) return false;
    std::vector<Entry> index;
    std::vector<int> order;
    index.reserve(count);
    order.reserve(count);
    uint64_t bytes = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const char *e = p.data() + 16 + static_cast<size_t>(i) * 16;
        const Entry entry{static_cast<int>(get_u32(e)), get_u32(e + 4), get_u64(e + 8)};
        if (entry.id <= 0 || entry.offset < kHeaderSize || entry.offset + kChunkHeader + entry.length > end_)
            return false;
        index.push_back(entry);
        order.push_back(entry.id);
        bytes += kChunkHeader + entry.length;
    }
    std::sort(index.begin(), index.end(), [](const Entry &a, const Entry &b) { return a.id < b.id; });
    for (size_t i = 1; i < index.size(); ++i)
        if (index[i].id == index[i - 1].id) return false;
    schema_ = std::move(schema);
    schema_offset_ = schema_offset;
    index_ = std::move(index);
    order_ = std::move(order);
    record_bytes_ = bytes;
    next_record_id_ = std::max(next, 1);
    view_offset_ = view_offset;
    view_length_ = view_length;
    record_version_ = record_version;
    return true;
}

uint64_t IndexedFile::replay(uint64_t offset)
{
    uint32_t tag = 0, id = 0;
    std::string payload;
    while (offset < end_) {
        if (!read_chunk(offset, tag, id, payload)) break;
        if (tag != kTagSchema && tag != kTagRecord && tag != kTagDelete && tag != kTagIndex && tag != kTagView)
            break;
        apply(tag, id, offset, static_cast<uint32_t>(payload.size()), tag == kTagSchema ? &payload : nullptr);
        if (tag != kTagIndex) {
            ++pending_;
            pending_bytes_ += kChunkHeader + payload.size();
        }
        offset += kChunkHeader + payload.size();
    }
    return offset;
}

void IndexedFile::apply(uint32_t tag, uint32_t id, uint64_t offset, uint32_t length, const std::string *schema)
{
    const int rid = static_cast<int>(id);
    switch (tag) {
    case kTagSchema:
        if (schema) schema_ = *schema;
        schema_offset_ = offset;
        break;
    case kTagRecord: {
        if (rid <= 0) break;
        auto it = std::lower_bound(index_.begin(), index_.end(), rid,
                                   [](const Entry &e, int v) { return e.id < v; });
        if (it != index_.end() && it->id == rid) {
            record_bytes_ -= kChunkHeader + it->length;
            it->offset = offset;
            it->length = length;
        } else {
            index_.insert(it, Entry{rid, length, offset}); // 新しい id は最大なので通常は末尾
            order_.push_back(rid);
        }
        record_bytes_ += kChunkHeader + length;
        next_record_id_ = std::max(next_record_id_, rid + 1);
        ++record_version_;
        break;
    }
    case kTagDelete: {
        if (rid <= 0) break;
        auto it = std::lower_bound(index_.begin(), index_.end(), rid,
                                   [](const Entry &e, int v) { return e.id < v; });
        if (it != index_.end() && it->id == rid) {
            record_bytes_ -= kChunkHeader + it->length;
            index_.erase(it);
            order_.erase(std::find(order_.begin(), order_.end(), rid));
        }
        next_record_id_ = std::max(next_record_id_, rid + 1);
        ++record_version_;
        break;
    }
    case kTagView:
        view_offset_ = offset;
        view_length_ = length;
        break;
    default:
        break; // インデックスは反映済みの内容の写しなので読み飛ばす
    }
}

bool IndexedFile::read_record(int id, Record &out, std::string *error) const
{
    const Entry *e = find(id);
    if (!e) {
        set_error(error, "No such record");
        return false;
    }
    uint32_t tag = 0, rid = 0;
    std::string payload;
    if (!read_chunk(e->offset, tag, rid, payload) || tag != kTagRecord || static_cast<int>(rid) != id ||
        !decode_record(payload, out)) {
        set_error(error, "Broken record " + std::to_string(id));
        return false;
    }
    out.id = id;
    return true;
}

bool IndexedFile::read_records(const std::vector<int> &ids, std::vector<Record> &out, std::string *error) const
{
    out.clear();
    out.resize(ids.size());
    struct Want
    {
        uint64_t offset;
        uint32_t length;
        size_t index;
    };
    std::vector<Want> wants;
    wants.reserve(ids.size());
    for (size_t i = 0; i < ids.size(); ++i) {
        const Entry *e = find(ids[i]);
        if (!e) {
            set_error(error, "No such record " + std::to_string(ids[i]));
            return false;
        }
        wants.push_back({e->offset, e->length, i});
    }
    std::sort(wants.begin(), wants.end(), [](const Want &a, const Want &b) { return a.offset < b.offset; });
    // 近いチャンクはまとめて 1 回で読む
    std::string buf;
    for (size_t a = 0; a < wants.size();) {
        size_t b = a + 1;
        uint64_t end = wants[a].offset + kChunkHeader + wants[a].length;
        while (b < wants.size() && wants[b].offset <= end + kReadMergeGap && end - wants[a].offset < (1u << 20)) {
            end = std::max(end, wants[b].offset + kChunkHeader + wants[b].length);
            ++b;
        }
        const uint64_t base = wants[a].offset;
        buf.resize(static_cast<size_t>(end - base));
        if (end > end_ || !pread_all(fd_, &buf[0], buf.size(), base)) {
            set_error(error, "Read error");
            return false;
        }
        for (size_t k = a; k < b; ++k) {
            const char *head = buf.data() + (wants[k].offset - base);
            const uint32_t len = get_u32(head + 8);
            uint32_t crc = crc32_update(0, head, 12);
            crc = crc32_update(crc, head + kChunkHeader, len);
            const size_t i = wants[k].index;
            if (get_u32(head) != kTagRecord || static_cast<int>(get_u32(head + 4)) != ids[i] ||
                len != wants[k].length || crc != get_u32(head + 12) ||
                !decode_record(std::string(head + kChunkHeader, len), out[i])) {
                set_error(error, "Broken record " + std::to_string(ids[i]));
                return false;
            }
            out[i].id = ids[i];
        }
        a = b;
    }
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
    apply(kTagSchema, 0, offset, static_cast<uint32_t>(schema.size()), &schema);
    ++pending_;
    pending_bytes_ = end_ - index_end_;
    return true;
}

bool IndexedFile::put_record(const Record &record, std::string *error)
{
    if (record.id <= 0) {
        set_error(error, "Bad record id");
        return false;
    }
    const std::string payload = encode_record(record);
    uint64_t offset = 0;
    if (!append_chunk(kTagRecord, static_cast<uint32_t>(record.id), payload, offset, error)) return false;
    apply(kTagRecord, static_cast<uint32_t>(record.id), offset, static_cast<uint32_t>(payload.size()), nullptr);
    ++pending_;
    pending_bytes_ = end_ - index_end_;
    return true;
}

bool IndexedFile::remove_record(int id, std::string *error)
{
    if (!has_record(id)) return true;
    uint64_t offset = 0;
    if (!append_chunk(kTagDelete, static_cast<uint32_t>(id), std::string(), offset, error)) return false;
    apply(kTagDelete, static_cast<uint32_t>(id), offset, 0, nullptr);
    ++pending_;
    pending_bytes_ = end_ - index_end_;
    return true;
}

bool IndexedFile::set_order(const std::vector<int> &ids)
{
    if (ids == order_) return true;
    if (ids.size() != order_.size()) return false;
    std::vector<int> sorted = ids;
    std::sort(sorted.begin(), sorted.end());
    for (size_t i = 0; i < sorted.size(); ++i)
        if (sorted[i] != index_[i].id) return false;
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
    std::vector<IndexItem> items;
    items.reserve(order_.size());
    for (int id : order_) {
        const Entry *e = find(id);
        items.push_back({id, e->length, e->offset});
    }
    uint64_t offset = 0;
    if (!append_chunk(kTagIndex, 0, make_index(next_record_id_, schema_offset_, items, view_offset_, record_version_),
                      offset, error) ||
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
    index_end_ = end_;
    pending_ = 0;
    pending_bytes_ = 0;
    order_dirty_ = false;
    recovered_ = false;
    return true;
}

bool IndexedFile::wants_checkpoint() const
{
    return order_dirty_ || (pending_ > 0 && pending_bytes_ >= std::max(index_bytes(), kCheckpointMinBytes));
}

uint64_t IndexedFile::index_bytes() const
{
    return kChunkHeader + 16 + order_.size() * 16;
}

uint64_t IndexedFile::live_bytes() const
{
    return kHeaderSize + kChunkHeader + schema_.size() + record_bytes_ + (view_offset_ ? kChunkHeader + view_length_ : 0);
}

bool IndexedFile::put_view(const std::string &key, const std::vector<int> &ids, std::string *error)
{
    std::string p;
    p.reserve(16 + key.size() + ids.size() * 4);
    put_u64(p, record_version_);
    put_u32(p, static_cast<uint32_t>(key.size()));
    p += key;
    put_u32(p, static_cast<uint32_t>(ids.size()));
    for (int id : ids) put_u32(p, static_cast<uint32_t>(id));
    uint64_t offset = 0;
    if (!append_chunk(kTagView, 0, p, offset, error)) return false;
    apply(kTagView, 0, offset, static_cast<uint32_t>(p.size()), nullptr);
    ++pending_;
    pending_bytes_ = end_ - index_end_;
    return true;
}

bool IndexedFile::cached_view(const std::string &key, std::vector<int> &ids) const
{
    if (!view_offset_) return false;
    uint32_t tag = 0, id = 0;
    std::string p;
    if (!read_chunk(view_offset_, tag, id, p) || tag != kTagView || p.size() < 16) return false;
    // 保存したときからレコードが 1 件でも書かれていたら使わない
    if (get_u64(p.data()) != record_version_) return false;
    const uint32_t key_len = get_u32(p.data() + 8);
    if (p.size() < 16 + static_cast<size_t>(key_len) || p.compare(12, key_len, key) != 0) return false;
    const size_t at = 12 + key_len;
    const uint32_t count = get_u32(p.data() + at);
    if (p.size() != at + 4 + static_cast<size_t>(count) * 4 || count > order_.size()) return false;
    ids.resize(count);
    for (uint32_t i = 0; i < count; ++i) ids[i] = static_cast<int>(get_u32(p.data() + at + 4 + i * 4));
    return true;
}

// ---- DbStorage ------------------------------------------------------------

DbStorage::~DbStorage()
{
    close();
}

void DbStorage::close()
{
    // 閉じるときは、小さいファイルなら必ず、大きいファイルでも追記分がある程度あればインデックスを書く
    if (file_ && file_->pending_chunks() > 0 &&
        (file_->index_bytes() <= 1024 * 1024 || file_->pending_bytes() * 4 >= file_->index_bytes()))
        file_->checkpoint();
    // ファイルは Database も読み出し元として持っているので、閉じるのは最後の参照が消えたとき
    file_.reset();
    alive_.reset();
    path_.clear();
    schema_.clear();
}

void DbStorage::attach(Database &db, const std::string &path, FileFormat format, std::shared_ptr<IndexedFile> file)
{
    // 別のファイルに移るときは、未反映のチャンクをインデックスに入れておく (次に開くのが速くなる)
    if (file_ && file_ != file && file_->path() != path) {
        if (file_->wants_checkpoint()) file_->checkpoint();
    }
    path_ = path;
    format_ = format;
    file_ = std::move(file);
    schema_ = db.to_json(false);
    alive_ = std::make_shared<int>(0);
    if (file_) {
        std::weak_ptr<int> alive = alive_;
        db.flush_hook = [this, alive](Database &d) {
            if (alive.lock()) save(d);
        };
    } else {
        db.flush_hook = nullptr;
    }
}

bool DbStorage::open(const std::string &path, Database &db, std::string *error)
{
    FileFormat format;
    if (!detect_file_format(path, format, error)) return false;
    Database loaded;
    std::shared_ptr<IndexedFile> file;
    if (format == FileFormat::Json) {
        if (!loaded.load(path, error)) return false;
    } else {
        file = std::make_shared<IndexedFile>();
        if (!file->open(path, error)) return false;
        if (!loaded.from_json(file->schema(), error)) return false;
        int max_id = 0;
        for (int id : file->record_ids()) max_id = std::max(max_id, id);
        loaded.next_record_id = std::max({loaded.next_record_id, file->next_record_id(), max_id + 1});
        // レコードは読まない。必要になったときに読む。
        loaded.attach_source(file, &file->record_ids());
        if (file->recovered()) file->checkpoint(); // 復元した内容でインデックスを作り直す
    }
    db = std::move(loaded);
    attach(db, path, format, std::move(file));
    return true;
}

bool DbStorage::create(const std::string &path, Database &db, FileFormat format, std::string *error)
{
    std::shared_ptr<IndexedFile> file;
    if (format == FileFormat::Json) {
        // JSON は全体を一度に書くので、レコードをすべてメモリに読み込む (読み込みは中断できる)
        if (!db.detach_source(error) || !db.save(path, error)) return false;
    } else {
        if (!IndexedFile::create(path, db, error)) return false;
        file = std::make_shared<IndexedFile>();
        if (!file->open(path, error)) {
            // ファイルは置き換わったので、古いファイルへは書かせない
            if (path == path_) close();
            return false;
        }
        db.attach_source(file); // 書いたレコードは保存済み。キャッシュは上限まで減らす。
    }
    attach(db, path, format, std::move(file));
    return true;
}

bool DbStorage::convert(Database &db, FileFormat format, const std::string &new_path, std::string *error)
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

// to_json() の結果が、表示中のビューの番号を除いて同じか
static bool same_except_current_view(const std::string &a, const std::string &b)
{
    // 文字列の中の引用符は \" になるので、この並びはキーとしてしか現れない
    const std::string key = "\"current_view\":";
    const size_t pa = a.find(key), pb = b.find(key);
    if (pa == std::string::npos || pa != pb) return a == b;
    const size_t ea = a.find_first_of(",}\n", pa), eb = b.find_first_of(",}\n", pb);
    if (ea == std::string::npos || eb == std::string::npos) return a == b;
    return a.compare(0, pa, b, 0, pb) == 0 && a.compare(ea, std::string::npos, b, eb, std::string::npos) == 0;
}

bool DbStorage::has_changes(const Database &db) const
{
    if (!is_open()) return false;
    if (format_ == FileFormat::Json) { // 変わったレコードを覚えていないので、ファイルと比べる
        std::string saved;
        return !read_file(path_, saved) || !same_except_current_view(saved, db.to_json());
    }
    return db.has_unsaved_records() || !same_except_current_view(schema_, db.to_json(false));
}

bool DbStorage::save(Database &db, std::string *error)
{
    stats_ = SaveStats();
    if (!is_open()) {
        set_error(error, "No file");
        return false;
    }
    const Database::NoCancelScope no_cancel(db); // 保存 (コンパクションを含む) は途中でやめない
    if (before_save) before_save(db);
    if (format_ == FileFormat::Json) {
        if (!db.save(path_, error)) return false;
        stats_.schema_written = true;
        stats_.records_written = static_cast<int>(db.record_count());
        return true;
    }
    return save_indexed(db, error);
}

bool DbStorage::save_view(Database &db, const View &view, const std::string &key, const std::vector<int> &ids,
                          std::string *error)
{
    if (db.source() != file_.get()) return false;
    // 小さいデータベースはすぐ計算できるので保存しない。抽出も並べ替えもないビューは並び順そのもの。
    if (!file_ || db.has_unsaved_records() || db.record_count() < kViewCacheMinRecords) return false;
    if (trim(view.filter).empty() && view.sort.empty()) return false;
    if (key != db.view_cache_key(view)) return false;
    std::vector<int> stored;
    if (file_->cached_view(key, stored) && stored == ids) return true;
    if (!file_->put_view(key, ids, error) || !file_->sync(error)) return false;
    return true;
}

bool DbStorage::save_indexed(Database &db, std::string *error)
{
    // 別のファイルにつながった Database を書き込むと、そのファイルを壊してしまう
    if (db.source() != file_.get()) {
        set_error(error, "Database is not attached to this file");
        return false;
    }
    const std::string schema = db.to_json(false);
    if (schema != schema_) {
        if (!file_->put_schema(schema, error)) return false;
        schema_ = schema;
        stats_.schema_written = true;
    }
    // id の昇順に書く (新しいレコードは id 順に末尾へ並ぶので、並び順も Database と一致する)
    for (int id : db.dirty_record_ids()) {
        const Record *r = db.record_by_id(id);
        if (!r) continue;
        if (!file_->put_record(*r, error)) return false;
        ++stats_.records_written;
    }
    for (int id : db.removed_record_ids()) {
        if (!file_->remove_record(id, error)) return false;
        ++stats_.records_removed;
    }
    db.mark_saved();
    if (!file_->sync(error)) return false;

    const uint64_t live = file_->live_bytes(), size = file_->file_size();
    const uint64_t garbage = size > live ? size - live : 0;
    // 並びが食い違ったとき (通常は起きない) も書き直して合わせる
    const bool order_ok = file_->set_order(db.record_ids());
    if (!order_ok || (garbage >= kCompactMinGarbage && garbage > live)) {
        if (!create(path_, db, FileFormat::Indexed, error)) return false;
        stats_.compacted = true;
        return true;
    }
    if (file_->wants_checkpoint()) return file_->checkpoint(error);
    return true;
}

} // namespace cpzdb
