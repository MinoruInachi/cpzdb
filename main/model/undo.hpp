// SPDX-License-Identifier: MIT
// レコードの変更 (追加・複製・削除・値の変更) を新しいものから順に取り消し、やり直すための履歴。
// メモリにだけ持つ。フィールドの削除や型の変更、CSV の取り込みのように、履歴を通さずに
// レコードを変えたときは、古い値を戻すとデータが食い違うので clear() すること。
#pragma once

#include "database.hpp"

#include <cstddef>
#include <deque>

namespace cpzdb {

class UndoHistory
{
public:
    enum class Action { Add, Duplicate, Delete, Change };

    // 取り消した、またはやり直した操作。その後レコードがあるかどうかは record_by_id() で調べる。
    struct Step
    {
        Action action = Action::Change;
        int record_id = 0;
        int field_id = 0; // Change のときだけ
    };

    // 追加・複製は行った後に、削除・変更は行う前に呼ぶ。新しい操作をしたら、やり直しの分は捨てる。
    void note_added(int record_id, bool duplicate = false);
    void note_delete(const Database &db, int record_id);
    void note_change(const Database &db, int record_id, int field_id, const std::string &new_value);
    // 空のままのレコードを自動で消す前に呼ぶ。利用者の操作ではないので 1 回分には数えない:
    // 追加しただけのレコードなら追加の履歴ごと消し、値を消して空になったものならその変更と一緒に戻す。
    // 入力を取り消して空になった新規レコードなら、追加も取り消したことにして、やり直せるようにする。
    void note_drop_blank(const Database &db, int record_id);

    // 最後の操作を取り消す / 最後に取り消した操作をやり直す。対象がなければ false。
    // 保存は呼び出し側で行う。
    bool undo(Database &db, Step &out);
    bool redo(Database &db, Step &out);

    // 最後の操作がこのレコードの追加か (追加してから何も変えていない、または変更をすべて取り消した)
    bool last_is_add(int record_id) const
    {
        return !undo_.empty() && undo_.back().action == Action::Add && undo_.back().record_id == record_id;
    }

    void clear();
    size_t size() const { return undo_.size(); }
    size_t redo_size() const { return redo_.size(); }

    size_t max_entries = 100;
    size_t max_bytes = 2 * 1024 * 1024; // 覚えておく値の合計 (最後の 1 件は超えても残す)

private:
    struct Entry
    {
        Action action = Action::Change;
        bool with_previous = false; // 1 つ前の操作と一緒に取り消し、一緒にやり直す
        int record_id = 0;
        int field_id = 0;
        std::string old_value, new_value; // Change
        Record record;       // Delete: 消したレコード / Add, Duplicate: 取り消したときのレコード
        size_t position = 0; // record の元の並び順
    };
    static size_t entry_bytes(const Entry &e);
    void push_new(Entry entry);
    void push_delete(const Database &db, int record_id, bool with_previous);
    void clear_redo();
    Entry take(std::deque<Entry> &from);
    void put(std::deque<Entry> &to, Entry entry);

    std::deque<Entry> undo_, redo_; // どちらも末尾が次の対象
    size_t bytes_ = 0;              // 両方の合計
};

} // namespace cpzdb
