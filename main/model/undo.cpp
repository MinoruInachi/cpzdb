// SPDX-License-Identifier: MIT
#include "undo.hpp"

#include <utility>

namespace cpzdb {

namespace {

// レコードの内容と位置を控えてから消す
bool take_record(Database &db, int id, Record &record, size_t &position)
{
    const Record *r = db.record_by_id(id);
    if (!r) return false;
    record = *r;
    position = db.record_position(id);
    return db.remove_record(id);
}

bool change_value(Database &db, int id, int field_id, const std::string &value)
{
    const Record *r = db.record_by_id(id);
    if (!r) return false;
    db.set_raw(*r, field_id, value);
    return true;
}

} // namespace

size_t UndoHistory::entry_bytes(const Entry &e)
{
    size_t n = sizeof(Entry) + e.old_value.size() + e.new_value.size();
    for (const auto &kv : e.record.values) n += kv.second.size();
    return n;
}

UndoHistory::Entry UndoHistory::take(std::deque<Entry> &from)
{
    Entry e = std::move(from.back());
    from.pop_back();
    bytes_ -= entry_bytes(e);
    return e;
}

void UndoHistory::put(std::deque<Entry> &to, Entry entry)
{
    bytes_ += entry_bytes(entry);
    to.push_back(std::move(entry));
}

void UndoHistory::clear_redo()
{
    while (!redo_.empty()) take(redo_);
}

void UndoHistory::push_new(Entry entry)
{
    clear_redo();
    put(undo_, std::move(entry));
    while (undo_.size() > 1 && (undo_.size() > max_entries || bytes_ > max_bytes)) {
        bytes_ -= entry_bytes(undo_.front());
        undo_.pop_front();
    }
}

void UndoHistory::clear()
{
    undo_.clear();
    redo_.clear();
    bytes_ = 0;
}

void UndoHistory::note_added(int record_id, bool duplicate)
{
    Entry e;
    e.action = duplicate ? Action::Duplicate : Action::Add;
    e.record_id = record_id;
    push_new(std::move(e));
}

void UndoHistory::note_delete(const Database &db, int record_id)
{
    push_delete(db, record_id, false);
}

void UndoHistory::push_delete(const Database &db, int record_id, bool with_previous)
{
    const Record *r = db.record_by_id(record_id);
    if (!r) return;
    Entry e;
    e.action = Action::Delete;
    e.with_previous = with_previous;
    e.record_id = record_id;
    e.record = *r;
    e.position = db.record_position(record_id);
    push_new(std::move(e));
}

void UndoHistory::note_change(const Database &db, int record_id, int field_id, const std::string &new_value)
{
    const Record *r = db.record_by_id(record_id);
    if (!r) return;
    Entry e;
    e.old_value = db.value(*r, field_id);
    if (e.old_value == new_value) return;
    e.action = Action::Change;
    e.record_id = record_id;
    e.field_id = field_id;
    e.new_value = new_value;
    push_new(std::move(e));
}

void UndoHistory::note_drop_blank(const Database &db, int record_id)
{
    const bool same = !undo_.empty() && undo_.back().record_id == record_id;
    if (same && (undo_.back().action == Action::Add || undo_.back().action == Action::Duplicate)) {
        Entry e = take(undo_);
        if (redo_.empty()) return; // 追加しただけ
        // 入力を取り消して空になった。追加も取り消した形にしておけば、追加からやり直せる
        const Record *r = db.record_by_id(record_id);
        if (!r) {
            clear_redo();
            return;
        }
        e.record = *r;
        e.position = db.record_position(record_id);
        put(redo_, std::move(e));
        return;
    }
    // このレコードの変更が最後の操作なら、それと一緒に戻す
    push_delete(db, record_id, same);
}

bool UndoHistory::undo(Database &db, Step &out)
{
    bool done = false;
    while (!undo_.empty()) {
        Entry e = take(undo_);
        bool ok = false;
        switch (e.action) {
        case Action::Add:
        case Action::Duplicate: ok = take_record(db, e.record_id, e.record, e.position); break;
        case Action::Delete: ok = db.restore_record(e.record, e.position); break;
        case Action::Change: ok = change_value(db, e.record_id, e.field_id, e.old_value); break;
        }
        if (!ok) continue; // 対象がもうない操作は捨てて、その前の操作を取り消す
        out = Step{e.action, e.record_id, e.field_id};
        done = true;
        const bool more = e.with_previous;
        put(redo_, std::move(e));
        if (!more) break;
    }
    return done;
}

bool UndoHistory::redo(Database &db, Step &out)
{
    bool done = false;
    while (!redo_.empty() && (!done || redo_.back().with_previous)) {
        Entry e = take(redo_);
        bool ok = false;
        switch (e.action) {
        case Action::Add:
        case Action::Duplicate: ok = db.restore_record(e.record, e.position); break;
        case Action::Delete: ok = db.remove_record(e.record_id); break;
        case Action::Change: ok = change_value(db, e.record_id, e.field_id, e.new_value); break;
        }
        if (!ok) { // 続きはこの操作が前提なので、やり直せない
            clear_redo();
            break;
        }
        if (!done) out = Step{e.action, e.record_id, e.field_id}; // 一緒に行う自動の削除は伝えない
        done = true;
        put(undo_, std::move(e));
    }
    return done;
}

} // namespace cpzdb
