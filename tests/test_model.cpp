// SPDX-License-Identifier: MIT
// データモデルの単体テスト (LVGL 不要)。tests/run_tests.sh で実行する。
#include "backup.hpp"
#include "database.hpp"
#include "filter.hpp"
#include "json.hpp"
#include "storage.hpp"
#include "totals.hpp"
#include "trash.hpp"
#include "undo.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

using namespace cpzdb;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                              \
    } while (0)

#define CHECK_EQ(a, b)                                                                  \
    do {                                                                                \
        ++g_checks;                                                                     \
        const auto va = (a);                                                            \
        const auto vb = (b);                                                            \
        if (!(va == vb)) {                                                              \
            ++g_failures;                                                               \
            std::fprintf(stderr, "%s:%d: CHECK_EQ failed: %s == %s\n", __FILE__, __LINE__, #a, #b); \
        }                                                                               \
    } while (0)

static std::string norm(FieldType type, const std::string &in, bool *ok = nullptr)
{
    Field f;
    f.type = type;
    f.options = {"High", "Medium", "Low"};
    std::string out;
    const bool r = normalize_value(f, in, out);
    if (ok) *ok = r;
    return r ? out : "<error>";
}

static void test_normalize()
{
    CHECK_EQ(norm(FieldType::Text, "  a\nb "), std::string("a b"));
    CHECK_EQ(norm(FieldType::Number, "1,234.50"), std::string("1234.5"));
    CHECK_EQ(norm(FieldType::Number, "１２３"), std::string("123"));
    CHECK_EQ(norm(FieldType::Number, "abc"), std::string("<error>"));
    CHECK_EQ(norm(FieldType::Number, ""), std::string(""));
    {
        Field f;
        f.type = FieldType::Number;
        f.decimals = 2;
        std::string out;
        CHECK(normalize_value(f, "3.14159", out));
        CHECK_EQ(out, std::string("3.14"));
    }
    CHECK_EQ(norm(FieldType::Date, "2026-1-5"), std::string("2026-01-05"));
    CHECK_EQ(norm(FieldType::Date, "2026/12/31"), std::string("2026-12-31"));
    CHECK_EQ(norm(FieldType::Date, "20240229"), std::string("2024-02-29"));
    CHECK_EQ(norm(FieldType::Date, "2023-02-29"), std::string("<error>"));
    CHECK_EQ(norm(FieldType::Date, "2026年3月4日"), std::string("2026-03-04"));
    CHECK_EQ(norm(FieldType::Date, "today"), today_string());
    CHECK_EQ(norm(FieldType::Date, "99/1/2"), std::string("1999-01-02"));
    CHECK(norm(FieldType::Date, "+1") != "<error>");
    CHECK_EQ(norm(FieldType::Time, "9:05"), std::string("09:05"));
    CHECK_EQ(norm(FieldType::Time, "1330"), std::string("13:30"));
    CHECK_EQ(norm(FieldType::Time, "1:30pm"), std::string("13:30"));
    CHECK_EQ(norm(FieldType::Time, "12am"), std::string("00:00"));
    CHECK_EQ(norm(FieldType::Time, "15時20分"), std::string("15:20"));
    CHECK_EQ(norm(FieldType::Time, "25:00"), std::string("<error>"));
    CHECK_EQ(norm(FieldType::Check, "Y"), std::string("1"));
    CHECK_EQ(norm(FieldType::Check, "no"), std::string(""));
    CHECK_EQ(norm(FieldType::Check, "maybe"), std::string("<error>"));
    CHECK_EQ(norm(FieldType::Radio, "med"), std::string("Medium"));
    CHECK_EQ(norm(FieldType::Radio, "LOW"), std::string("Low"));
    CHECK_EQ(norm(FieldType::Radio, "x"), std::string("<error>"));
    CHECK_EQ(norm(FieldType::Category, "high; 仕事、 high ,私用"), std::string("High;仕事;私用"));
}

static void test_strings()
{
    CHECK(wildcard_match_ci("夏目*", "夏目漱石"));
    CHECK(wildcard_match_ci("*石", "夏目漱石"));
    CHECK(wildcard_match_ci("A?C", "abc"));
    CHECK(!wildcard_match_ci("a?c", "abbc"));
    CHECK(wildcard_match_ci("*", ""));
    CHECK(contains_ci("Hello World", "WORLD"));
    CHECK(contains_ci("ＡＢＣ", "abc"));
    CHECK_EQ(display_width("abcあ"), 5);
    CHECK_EQ(fit_width("あいう", 5), std::string("あい"));
}

static void test_json_roundtrip()
{
    Json j = Json::object();
    j.set("s", "改行\n\"quote\"");
    j.set("n", 42);
    Json a = Json::array();
    a.push(1);
    a.push("x");
    j.set("a", a);
    Json back;
    std::string err;
    CHECK(Json::parse(j.dump(), back, &err));
    CHECK_EQ(back.get("s").as_string(), std::string("改行\n\"quote\""));
    CHECK_EQ(back.get("n").as_int(), 42);
    CHECK_EQ(back.get("a").at(1).as_string(), std::string("x"));
    Json u;
    CHECK(Json::parse("\"\\u3042\\ud83d\\ude00\"", u));
    CHECK_EQ(u.as_string(), std::string("あ\xF0\x9F\x98\x80"));
    CHECK(!Json::parse("{\"a\":}", u, &err));
}

static std::vector<std::string> titles(const Database &db, const std::vector<int> &ids)
{
    std::vector<std::string> out;
    const Field *f = db.field_by_name("Title");
    for (int id : ids) out.push_back(db.value(*db.record_by_id(id), f->id));
    return out;
}

static size_t count_filter(const Database &db, const std::string &expr, std::string *error = nullptr)
{
    View v = db.views[0];
    v.filter = expr;
    std::string err;
    auto ids = db.view_record_ids(v, &err);
    if (error) *error = err;
    else if (!err.empty()) std::fprintf(stderr, "filter error for '%s': %s\n", expr.c_str(), err.c_str());
    return ids.size();
}

static void test_filters()
{
    Database db = make_sample_database();
    CHECK_EQ(count_filter(db, ""), size_t(8));
    CHECK_EQ(count_filter(db, "[Author] = \"Jack London\""), size_t(2));
    CHECK_EQ(count_filter(db, "[Author] = \"*Stevenson\""), size_t(2));
    CHECK_EQ(count_filter(db, "[Author] <> \"Jack London\""), size_t(6));
    CHECK_EQ(count_filter(db, "[Read]"), size_t(5));
    CHECK_EQ(count_filter(db, "NOT [Read]"), size_t(3));
    CHECK_EQ(count_filter(db, "[Read] = y"), size_t(5));
    CHECK_EQ(count_filter(db, "[Price] >= 600"), size_t(4));
    CHECK_EQ(count_filter(db, "[Price] >= 1,000"), size_t(1));
    CHECK_EQ(count_filter(db, "[Published] < 1880-01-01"), size_t(2));
    CHECK_EQ(count_filter(db, "[Genre] = Children"), size_t(1));
    CHECK_EQ(count_filter(db, "[Genre] = Novel AND [Rating] = ★★★★★"), size_t(2));
    CHECK_EQ(count_filter(db, "[Genre] = Essay | [Genre] = Poetry"), size_t(3));
    CHECK_EQ(count_filter(db, "[Title] : island"), size_t(1));
    CHECK_EQ(count_filter(db, "dog"), size_t(1));
    CHECK_EQ(count_filter(db, "Stevenson poetry"), size_t(1));
    CHECK_EQ(count_filter(db, "!([Author]=\"Jack London\" or [Author]=\"F. Scott Fitzgerald\")"), size_t(5));
    CHECK_EQ(count_filter(db, "[Rating] >= ★★★★"), size_t(4));
    std::string err;
    CHECK_EQ(count_filter(db, "[Missing] = 1", &err), size_t(8));
    CHECK(!err.empty());
    CHECK_EQ(count_filter(db, "[Price] > abc", &err), size_t(8));
    CHECK(!err.empty());
    CHECK_EQ(count_filter(db, "([Author] = x", &err), size_t(8));
    CHECK(!err.empty());

    // 日本語の抽出条件 (IME で入力したもの)
    Database jp = make_empty_database("jp");
    Field &city = jp.add_field("都市", FieldType::Text);
    Field &memo = jp.add_field("備考", FieldType::Text);
    const int city_id = city.id, memo_id = memo.id;
    const char *rows[][2] = {{"東京都", "本社"}, {"大阪府", "支店"}, {"東京都", "倉庫"}, {"ＡＢＣ市", "支店"}};
    for (auto &r : rows) {
        const Record &rec = jp.add_record();
        jp.set_raw(rec, city_id, r[0]);
        jp.set_raw(rec, memo_id, r[1]);
    }
    CHECK_EQ(count_filter(jp, "[都市] = 東京都"), size_t(2));
    CHECK_EQ(count_filter(jp, "[都市] = 東京*"), size_t(2));
    CHECK_EQ(count_filter(jp, "[都市] : 京"), size_t(2));
    CHECK_EQ(count_filter(jp, "支店"), size_t(2));
    CHECK_EQ(count_filter(jp, "東京 倉庫"), size_t(1));
    CHECK_EQ(count_filter(jp, "[都市] = abc市"), size_t(1));
    CHECK_EQ(count_filter(jp, "NOT [備考] = 支店"), size_t(2));
    // 全角の記号・空白 (IME をオンにしたまま打った場合)
    CHECK_EQ(count_filter(jp, "［都市］＝東京都"), size_t(2));
    CHECK_EQ(count_filter(jp, "東京　倉庫"), size_t(1));
    CHECK_EQ(count_filter(jp, "［備考］：支　ＯＲ　［備考］＝倉庫"), size_t(3));
    CHECK_EQ(count_filter(jp, "[都市] = \"東京都\""), size_t(2));
    CHECK_EQ(count_filter(jp, "[都市] = ”東京都”"), size_t(2));
    CHECK_EQ(count_filter(jp, "［都市］＝東京＊"), size_t(2));
    CHECK_EQ(count_filter(jp, "［都市］＝？？府"), size_t(1));
    CHECK_EQ(count_filter(jp, "［都市］＜＞東京都"), size_t(2));
    CHECK_EQ(count_filter(jp, "！［備考］＝支店"), size_t(2));
    CHECK_EQ(count_filter(jp, "（東京　｜　大阪）　＆　支店"), size_t(1));
    CHECK_EQ(count_filter(jp, "[都市] = \"東京＊\""), size_t(0));
}

static void test_sort_and_views()
{
    Database db = make_sample_database();
    View v = db.views[2]; // By date
    auto t = titles(db, db.view_record_ids(v));
    CHECK_EQ(t.front(), std::string("Essays"));
    CHECK_EQ(t.back(), std::string("The Great Gatsby"));
    v.sort[0].descending = true;
    t = titles(db, db.view_record_ids(v));
    CHECK_EQ(t.front(), std::string("The Great Gatsby"));
    View price;
    price.sort = {{db.field_by_name("Price")->id, false}};
    t = titles(db, db.view_record_ids(price));
    CHECK_EQ(t.front(), std::string("The Metamorphosis")); // 380 (数値として比較)
    CHECK_EQ(t.back(), std::string("Essays"));  // 1200
    View unread = db.views[1];
    CHECK_EQ(db.view_record_ids(unread).size(), size_t(3));
}

static void test_records_and_fields()
{
    Database db = make_sample_database();
    const int id = db.record_ids()[0];
    const int copy = db.duplicate_record(id);
    CHECK(copy > 0 && copy != id);
    CHECK_EQ(db.record_count(), size_t(9));
    CHECK(db.remove_record(copy));
    CHECK_EQ(db.record_count(), size_t(8));
    const int author = db.field_by_name("Author")->id;
    db.remove_field(author);
    CHECK(db.field_by_name("Author") == nullptr);
    for (const auto &v : db.views)
        for (const auto &c : v.columns) CHECK(c.field_id != author);
    CHECK((*db.record_by_id(db.record_ids()[0])).values.count(author) == 0);
    const int first = db.fields[0].id;
    CHECK(db.move_field(first, 1));
    CHECK_EQ(db.fields[1].id, first);
    CHECK(!db.move_field(db.fields.back().id, 1));
}

static void test_rename_field()
{
    // 抽出条件の書き換え: 照合は大文字小文字・全角半角を区別せず、引用符の中や他の語は変えない
    CHECK_EQ(rename_field_in_filter("[Due] <= today AND NOT [ due ]", "Due", "Deadline"),
             std::string("[Deadline] <= today AND NOT [Deadline]"));
    CHECK_EQ(rename_field_in_filter("［Ｄｕｅ］＝１　Due \"[Due]\" [Due2]", "Due", "期限"),
             std::string("［期限］＝１　Due \"[Due]\" [Due2]"));
    CHECK_EQ(rename_field_in_filter("[Due", "Due", "X"), std::string("[Due")); // 誤りのある式はそのまま
    CHECK_EQ(rename_field_in_filter("", "Due", "X"), std::string());

    // 名前を変えても、すべてのビューの結果とクリップの出力は変わらない
    Database db = make_sample_database();
    View extra = db.make_default_view("Extra");
    extra.filter = "NOT [author] = Jack* AND [Read]";
    db.views.push_back(extra);
    std::vector<std::vector<int>> before;
    for (const auto &v : db.views) before.push_back(db.view_record_ids(v));
    CHECK(!before.back().empty() && before.back().size() < db.record_count());
    const int first = db.record_ids()[0];
    const std::string clip = db.render_clip(db.clips[0], *db.record_by_id(first));
    for (const auto &f : db.fields) CHECK(db.rename_field(f.id, f.name + " 新"));
    for (size_t i = 0; i < db.views.size(); ++i) {
        std::string error;
        CHECK(db.view_record_ids(db.views[i], &error) == before[i]);
        CHECK_EQ(error, std::string());
    }
    CHECK_EQ(db.views.back().filter, std::string("NOT [Author 新] = Jack* AND [Read 新]"));
    const std::string renamed_clip = db.render_clip(db.clips[0], *db.record_by_id(first));
    CHECK(renamed_clip.find("Jack London. The Call of the Wild") == 0);
    CHECK(clip.find("Jack London. The Call of the Wild") == 0);
    CHECK(!db.rename_field(9999, "x"));
}

static void test_clip()
{
    Database db = make_sample_database();
    std::string text = db.render_clip(db.clips[0], (*db.record_by_id(db.record_ids()[0])));
    CHECK_EQ(text, std::string("Jack London. The Call of the Wild (1903-08-01)\nGenre: Novel  Price: 780"));
    Clip c{"x", "[[Title] [Unknown] [Title]"};
    CHECK_EQ(db.render_clip(c, (*db.record_by_id(db.record_ids()[1]))), std::string("[Title] [Unknown] White Fang"));
}

static void test_save_load()
{
    Database db = make_sample_database();
    db.current_view = 2;
    char tmpl[] = "/tmp/cpzdb_test_XXXXXX";
    const int fd = mkstemp(tmpl);
    CHECK(fd >= 0);
    close(fd);
    std::string err;
    CHECK(db.save(tmpl, &err));
    Database back;
    CHECK(back.load(tmpl, &err));
    CHECK_EQ(back.to_json(), db.to_json());
    CHECK_EQ(back.current_view, 2);
    CHECK_EQ(back.record_count(), size_t(8));
    CHECK_EQ(back.field_by_name("Rating")->options.size(), size_t(5));
    const Record &r = back.add_record();
    CHECK(r.id > db.record_ids().back());
    std::remove(tmpl);
    Database bad;
    CHECK(!bad.from_json("{\"format\":\"other\"}", &err));
}

static void test_csv()
{
    auto rows = parse_csv("a,\"b,c\",\"d\"\"e\"\r\n\"multi\nline\",x,\n\n");
    CHECK_EQ(rows.size(), size_t(2));
    CHECK_EQ(rows[0][1], std::string("b,c"));
    CHECK_EQ(rows[0][2], std::string("d\"e"));
    CHECK_EQ(rows[1][0], std::string("multi\nline"));
    CHECK_EQ(rows[1][2], std::string(""));
    {
        Field note;
        note.type = FieldType::Note;
        std::string out;
        CHECK(normalize_value(note, "a\r\nb\rc", out));
        CHECK_EQ(out, std::string("a\nb\nc"));
        CHECK_EQ(display_value(note, out), std::string("a …"));
    }

    Database db = make_sample_database();
    const std::string csv = db.to_csv(nullptr);
    Database copy = make_empty_database("copy");
    copy.remove_field(copy.field_by_name("Name")->id);
    copy.remove_field(copy.field_by_name("Notes")->id);
    copy.views.clear();
    std::string err;
    CHECK_EQ(copy.import_csv_text(csv, &err), 8);
    CHECK_EQ(copy.field_by_name("Published")->type, FieldType::Date);
    CHECK_EQ(copy.field_by_name("Price")->type, FieldType::Number);
    CHECK_EQ(copy.field_by_name("Notes")->type, FieldType::Note);
    CHECK_EQ(copy.field_by_name("Author")->type, FieldType::Text);
    CHECK_EQ(copy.value((*copy.record_by_id(copy.record_ids()[0])), copy.field_by_name("Notes")->id),
             db.value((*db.record_by_id(db.record_ids()[0])), db.field_by_name("Notes")->id));
    CHECK(!copy.views.empty());
    // 既存 DB への追加取り込みは名前でフィールドを対応づける
    const size_t fields_before = db.fields.size();
    CHECK_EQ(db.import_csv_text("Title,Author,New field\nThe Jungle Book,Rudyard Kipling,abc\n", &err), 1);
    CHECK_EQ(db.fields.size(), fields_before + 1);
    CHECK_EQ(db.value((*db.record_by_id(db.record_ids().back())), db.field_by_name("Author")->id), std::string("Rudyard Kipling"));
    // ビュー指定の CSV は抽出・並べ替え結果
    const std::string unread = db.to_csv(&db.views[1]);
    CHECK_EQ(parse_csv(unread).size(), size_t(1 + 4));
}

static void test_form()
{
    Database db = make_empty_database("f");
    CHECK(!db.custom_form);
    auto order = db.form_order();
    CHECK_EQ(order.size(), size_t(2));
    CHECK_EQ(order[0], 0);
    db.auto_layout_form();
    CHECK_EQ(db.fields[1].form.y, 1);
    CHECK_EQ(db.fields[0].form.label_w + db.fields[0].form.w, kFormCols);
    db.custom_form = true;
    db.fields[0].form.y = 3; // Name を Notes より下へ
    order = db.form_order();
    CHECK_EQ(order[0], 1);
    CHECK_EQ(order[1], 0);
    const Field &extra = db.add_field("Extra", FieldType::Text);
    CHECK_EQ(extra.form.y, 4); // 使っている行の下に置く
    db.form_texts.push_back({5, 6, "Heading"});
    db.form_shapes.push_back({ShapeKind::Box, 0, 2, 20, 3});
    db.form_shapes.push_back({ShapeKind::HLine, 0, 8, 53, 1});
    CHECK_EQ(db.form_rows(), 9);
    std::string err;
    Database back;
    CHECK(back.from_json(db.to_json(), &err));
    CHECK(back.custom_form);
    CHECK_EQ(back.form_texts.size(), size_t(1));
    CHECK_EQ(back.form_texts[0].text, std::string("Heading"));
    CHECK_EQ(back.fields[0].form.y, 3);
    CHECK_EQ(back.form_shapes.size(), size_t(2));
    CHECK(back.form_shapes[1].kind == ShapeKind::HLine);
    CHECK_EQ(back.form_shapes[0].h, 3);
    CHECK_EQ(back.to_json(), db.to_json());

    FormShape sh{ShapeKind::VLine, 60, 70, 5, 0};
    clamp_form_shape(sh);
    CHECK_EQ(sh.x, kFormCols - 1);
    CHECK_EQ(sh.w, 1);
    CHECK_EQ(sh.y, kFormMaxRows - 1);
    CHECK_EQ(sh.h, 1);
    FormShape box{ShapeKind::Box, 52, 0, 1, 1};
    clamp_form_shape(box);
    CHECK_EQ(box.w, 2);
    CHECK_EQ(box.x, kFormCols - 2);

    FormPos p{50, 100, 10, 60, 5};
    clamp_form_pos(p, false);
    CHECK_EQ(p.w, kFormCols - 10);
    CHECK_EQ(p.x, 0);
    CHECK_EQ(p.h, 1);
    CHECK_EQ(p.y, kFormMaxRows - 1);

    // 配置の無い古いファイルは縦一列のまま
    Database plain;
    CHECK(plain.from_json(make_empty_database("p").to_json(), &err));
    CHECK(!plain.custom_form);
    // 自由配置のファイルで配置の無いフィールドは空いた行に置く
    std::string j = db.to_json();
    const size_t at = j.find("\"form\"");
    CHECK(at != std::string::npos);
    j.replace(at, 6, "\"xform\"");
    Database partial;
    CHECK(partial.from_json(j, &err));
    CHECK(partial.custom_form);
    CHECK_EQ(partial.fields[0].form.y, 9); // 横線 (8 行目) の下

    Database sample = make_sample_database();
    CHECK(sample.custom_form);
    order = sample.form_order();
    CHECK_EQ(sample.fields[static_cast<size_t>(order[2])].name, std::string("Published"));
}

static std::string temp_path()
{
    char tmpl[] = "/tmp/cpzdb_test_XXXXXX";
    const int fd = mkstemp(tmpl);
    CHECK(fd >= 0);
    close(fd);
    return tmpl;
}

static long file_size_of(const std::string &path)
{
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    return static_cast<long>(in.tellg());
}

static void test_storage()
{
    std::string err;
    const std::string path = temp_path();
    Database db = make_sample_database();
    const std::string original = db.to_json();

    // 作成して別のインスタンスで読み戻す
    DbStorage st;
    CHECK(st.create(path, db, FileFormat::Indexed, &err));
    CHECK(db.has_source());
    CHECK_EQ(db.to_json(), original);
    FileFormat fmt = FileFormat::Json;
    CHECK(detect_file_format(path, fmt, &err));
    CHECK(fmt == FileFormat::Indexed);
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK(other.format() == FileFormat::Indexed);
        CHECK_EQ(back.cached_records(), size_t(0)); // 開いただけではレコードを読まない
        CHECK_EQ(back.record_count(), db.record_count());
        CHECK_EQ(back.to_json(), db.to_json());
        CHECK_EQ(back.cached_records(), size_t(0)); // 全件を順に読んでもキャッシュは増えない
    }

    // 1 件だけ変えると 1 件だけ書く
    const int id3 = db.record_ids()[2];
    db.set_raw(*db.record_by_id(id3), db.fields[0].id, "Changed title");
    CHECK_EQ(db.dirty_record_ids().size(), size_t(1));
    CHECK(st.save(db, &err));
    CHECK_EQ(st.last_save().records_written, 1);
    CHECK(!st.last_save().schema_written);
    CHECK(db.dirty_record_ids().empty());
    CHECK(st.save(db, &err)); // 変更なしなら何も書かない
    CHECK_EQ(st.last_save().records_written, 0);

    // インデックスで 1 件だけ読む (チェックポイント前の追記分も反映される)
    {
        IndexedFile f;
        CHECK(f.open(path, &err));
        CHECK(!f.recovered());
        CHECK_EQ(f.record_count(), db.record_count());
        CHECK(f.pending_chunks() > 0);
        Record r;
        CHECK(f.read_record(id3, r, &err));
        CHECK_EQ(r.values[db.fields[0].id], std::string("Changed title"));
        CHECK(!f.read_record(9999, r));
        std::vector<Record> many;
        CHECK(f.read_records({id3, db.record_ids()[0]}, many, &err));
        CHECK_EQ(many.size(), size_t(2));
        CHECK_EQ(many[0].id, id3);
        CHECK_EQ(many[1].id, db.record_ids()[0]);
        CHECK(!f.read_records({9999}, many));
    }

    // 追加・削除・スキーマ変更
    const int added_id = db.add_record().id;
    db.set_raw(*db.record_by_id(added_id), db.fields[0].id, "New book");
    const int removed_id = db.record_ids()[0];
    CHECK(db.remove_record(removed_id));
    CHECK(!db.record_by_id(removed_id)); // まだファイルにはあるが見えない
    CHECK(st.save(db, &err));
    CHECK_EQ(st.last_save().records_written, 1);
    CHECK_EQ(st.last_save().records_removed, 1);
    db.title = "Renamed";
    CHECK(st.save(db, &err));
    CHECK(st.last_save().schema_written);
    CHECK_EQ(st.last_save().records_written, 0);
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK_EQ(back.to_json(), db.to_json());
        CHECK(!back.record_by_id(removed_id));
        CHECK_EQ(back.record_ids().back(), added_id);
        CHECK(back.add_record().id > added_id);
    }

    // フィールドを消すと、読み込み時に値も消える
    const int author = db.field_by_name("Author")->id;
    db.remove_field(author);
    CHECK(st.save(db, &err));
    CHECK_EQ(st.last_save().records_written, 0);
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK_EQ(back.to_json(), db.to_json());
        CHECK(back.record_by_id(back.record_ids()[0])->values.count(author) == 0);
    }

    // 書きかけの末尾は捨てて開ける
    st.close();
    {
        std::ofstream out(path, std::ios::binary | std::ios::app);
        out.write("R\0\0\0\x05\0\0\0\xff\0\0\0gar", 15); // 長さ 255 と書いたのに途中で切れたチャンク
    }
    const std::string expected = db.to_json();
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK_EQ(back.to_json(), expected);
        CHECK(other.indexed() && other.indexed()->pending_chunks() == 0); // 開いたときに索引を作り直した
    }

    // ヘッダーが壊れていても先頭から読み直して復元する
    {
        std::fstream io(path, std::ios::binary | std::ios::in | std::ios::out);
        io.seekp(16);
        io.write("\xFF\xFF\xFF\xFF", 4);
    }
    {
        IndexedFile f;
        CHECK(f.open(path, &err));
        CHECK(f.recovered());
        CHECK_EQ(f.record_count(), db.record_count());
    }
    CHECK(st.open(path, db, &err));
    CHECK_EQ(db.title, std::string("Renamed"));
    CHECK_EQ(db.to_json(), expected);

    // 古いチャンクが溜まるとコンパクションする
    const int big = db.record_ids()[0];
    bool compacted = false;
    for (int i = 0; i < 200 && !compacted; ++i) {
        db.set_raw(*db.record_by_id(big), db.fields[0].id, std::string(1000, static_cast<char>('a' + i % 26)));
        CHECK(st.save(db, &err));
        compacted = st.last_save().compacted;
    }
    CHECK(compacted);
    CHECK(file_size_of(path) < 32 * 1024);
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK_EQ(back.to_json(), db.to_json());
    }
    st.close();
    std::remove(path.c_str());
}

// メモリに収まりきらない規模を想定: キャッシュの上限を小さくして、件数が多くても
// 読み込み済みのレコードが増えないこと、一括変更の途中で書き出されることを確かめる
static void test_storage_large()
{
    std::string err;
    const std::string path = temp_path();
    Database db = make_empty_database("Large");
    const int name = db.fields[0].id;
    const int n = 3000;
    for (int i = 0; i < n; ++i) db.set_raw(db.add_record(), name, "item " + std::to_string(n - i));
    DbStorage st;
    CHECK(st.create(path, db, FileFormat::Indexed, &err));

    Database big;
    CHECK(st.open(path, big, &err));
    big.cache_limit = 64;
    CHECK_EQ(big.record_count(), size_t(n));
    CHECK_EQ(big.cached_records(), size_t(0));

    // 並べ替えと抽出は全件を順に読むが、キャッシュは増えない
    View v = big.view();
    v.sort = {{name, false}};
    std::vector<int> ids = big.view_record_ids(v);
    CHECK_EQ(ids.size(), size_t(n));
    CHECK_EQ(big.value(*big.record_by_id(ids[0]), name), std::string("item 1"));
    CHECK_EQ(big.value(*big.record_by_id(ids[1]), name), std::string("item 10"));
    v.filter = "[Name] = \"item 2*\"";
    CHECK_EQ(big.view_record_ids(v).size(), size_t(1 + 10 + 100 + 1000));
    v.filter.clear();
    CHECK(big.cached_records() <= 64);

    // 1 件ずつ読むと古いものから追い出される
    for (int id : big.record_ids()) CHECK(big.record_by_id(id) != nullptr);
    CHECK(big.cached_records() <= 64);

    // 1 件の変更を並びに反映する (全件は読まない)
    const int id0 = ids[0];
    big.set_raw(*big.record_by_id(id0), name, "zzz");
    big.update_view_ids(v, ids, id0);
    CHECK_EQ(ids.back(), id0);
    CHECK_EQ(ids.size(), size_t(n));
    CHECK(ids == big.view_record_ids(v));
    const int added = big.add_record().id;
    big.set_raw(*big.record_by_id(added), name, "item 0");
    big.update_view_ids(v, ids, added);
    CHECK_EQ(ids.front(), added);
    CHECK(ids == big.view_record_ids(v));
    big.remove_record(added);
    big.update_view_ids(v, ids, added);
    CHECK(ids == big.view_record_ids(v));
    CHECK(st.save(big, &err));

    // 一括変更: 全件を書き換えても未保存のものは途中で書き出され、溜まり続けない
    size_t max_dirty = 0;
    big.for_each_record([&](const Record &r) {
        big.set_raw(r, name, big.value(r, name) + "!");
        max_dirty = std::max(max_dirty, big.dirty_record_ids().size());
        return true;
    });
    CHECK(max_dirty <= 1000);
    CHECK(st.save(big, &err));
    CHECK(big.cached_records() <= 64);
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK_EQ(back.to_json(), big.to_json());
        CHECK_EQ(back.value(*back.record_by_id(back.record_ids()[5]), name), std::string("item 2995!"));
    }

    // 検索
    std::vector<int> all = big.record_ids();
    const int at = big.find_record(all, 0, "item 2990!");
    CHECK(at == 10);
    CHECK_EQ(big.find_record(all, at, "item 2990!"), at); // 一周して自分に戻る
    CHECK_EQ(big.find_record(all, 0, "no such"), -1);

    // CSV の書き出しも 1 件ずつ
    const std::string csv = path + ".csv";
    CHECK(big.export_csv(csv, nullptr, &err));
    CHECK(file_size_of(csv) > n * 8);
    std::remove(csv.c_str());

    // JSON にすると全件をメモリに読む
    const std::string jpath = path + ".cdb";
    CHECK(st.convert(big, FileFormat::Json, jpath, &err));
    CHECK(!big.has_source());
    CHECK_EQ(big.cached_records(), size_t(n));
    st.close();
    std::remove(jpath.c_str());
}

static void test_sort_key()
{
    // append_sort_key の順は compare_values の順と一致する
    Field text, number, radio;
    text.type = FieldType::Text;
    number.type = FieldType::Number;
    radio.type = FieldType::Radio;
    radio.options = {"Low", "Mid", "High"};
    const std::vector<std::pair<const Field *, std::vector<std::string>>> cases = {
        {&text, {"", "a", "B", "b", "ab", "Ａ", "abc", "日本", "日本語", "x\001", "x"}},
        {&number, {"", "-10", "-1.5", "0", "2", "10", "100.25", "1e3"}},
        {&radio, {"", "Low", "Mid", "High"}},
    };
    for (const auto &c : cases)
        for (const auto &a : c.second)
            for (const auto &b : c.second) {
                std::string ka, kb;
                append_sort_key(ka, *c.first, a);
                append_sort_key(kb, *c.first, b);
                const int expect = compare_values(*c.first, a, b);
                const int got = ka < kb ? -1 : (kb < ka ? 1 : 0);
                CHECK_EQ(got, expect < 0 ? -1 : (expect > 0 ? 1 : 0));
                std::string da, db2;
                append_sort_key(da, *c.first, a, true);
                append_sort_key(db2, *c.first, b, true);
                CHECK_EQ(da < db2, kb < ka);
            }
    // 複数キー: 前のキーが優先される
    std::string k1, k2;
    append_sort_key(k1, text, "a");
    append_sort_key(k1, text, "z");
    append_sort_key(k2, text, "ab");
    append_sort_key(k2, text, "a");
    CHECK(k1 < k2);
}

static void test_storage_json_compat()
{
    std::string err;
    const std::string path = temp_path();
    Database db = make_sample_database();
    CHECK(db.save(path, &err)); // 従来の JSON 形式

    DbStorage st;
    Database loaded;
    CHECK(st.open(path, loaded, &err));
    CHECK(st.format() == FileFormat::Json);
    CHECK_EQ(loaded.to_json(), db.to_json());
    CHECK(!st.indexed());

    // JSON のファイルは JSON のまま保存する
    loaded.title = "Still JSON";
    CHECK(st.save(loaded, &err));
    FileFormat fmt = FileFormat::Indexed;
    CHECK(detect_file_format(path, fmt, &err));
    CHECK(fmt == FileFormat::Json);
    Database plain;
    CHECK(plain.load(path, &err));
    CHECK_EQ(plain.title, std::string("Still JSON"));

    // 形式を変換して往復する (拡張子も変わり、元のファイルは消える)
    CHECK_EQ(std::string(file_format_extension(FileFormat::Json)), std::string(".cdb"));
    CHECK_EQ(std::string(file_format_extension(FileFormat::Indexed)), std::string(".cdx"));
    const std::string ipath = path + file_format_extension(FileFormat::Indexed);
    CHECK(st.convert(loaded, FileFormat::Indexed, ipath, &err));
    CHECK_EQ(st.path(), ipath);
    CHECK(!std::ifstream(path).good());
    CHECK(detect_file_format(ipath, fmt, &err) && fmt == FileFormat::Indexed);
    CHECK(!plain.load(ipath, &err)); // 古い版 (JSON のみ) では読めない
    Database back;
    {
        DbStorage other;
        CHECK(other.open(ipath, back, &err));
        CHECK_EQ(back.to_json(), loaded.to_json());
    }
    CHECK(st.convert(loaded, FileFormat::Json, path, &err));
    CHECK(!std::ifstream(ipath).good());
    CHECK(detect_file_format(path, fmt, &err) && fmt == FileFormat::Json);
    CHECK(plain.load(path, &err));
    CHECK_EQ(plain.to_json(), loaded.to_json());

    // どちらでもないファイル
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << "hello";
    }
    CHECK(!detect_file_format(path, fmt, &err));
    CHECK(!st.open(path, loaded, &err));
    std::remove(path.c_str());

    // レコードの符号化
    Record r;
    r.id = 5;
    r.values[1] = "abc";
    r.values[3] = std::string("x\0y", 3);
    r.values[4] = "";
    Record d;
    CHECK(decode_record(encode_record(r), d));
    CHECK_EQ(d.values.size(), size_t(2));
    CHECK_EQ(d.values[3], std::string("x\0y", 3));
    CHECK(!decode_record(std::string("\x02\0\0\0", 4), d));
}

static void test_view_cache()
{
    std::string err;
    const std::string path = temp_path();
    Database db = make_empty_database("Cache");
    const int name = db.fields[0].id;
    const int n = 2500;
    for (int i = 0; i < n; ++i) db.set_raw(db.add_record(), name, "v" + std::to_string((i * 37) % n));
    DbStorage st;
    CHECK(st.create(path, db, FileFormat::Indexed, &err));

    View v = db.view();
    v.sort = {{name, true}};
    std::vector<int> ids = db.view_record_ids(v);
    CHECK(st.save_view(db, v, db.view_cache_key(v), ids, &err));
    st.close();

    // 開き直すと全件を読まずに保存した結果を使う
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK(back.view_record_ids(v) == ids);
        CHECK_EQ(back.records_read(), uint64_t(0));
        View other_view = v;
        other_view.sort[0].descending = false; // 鍵が違えば使わない
        CHECK(back.view_record_ids(other_view).size() == size_t(n));
        CHECK_EQ(back.records_read(), uint64_t(n));
    }

    // レコードを書いたら使わない (結果は正しく計算し直す)
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        back.set_raw(*back.record_by_id(ids.back()), name, "zzzz");
        CHECK(back.view_record_ids(v) != ids); // 未保存の変更があれば使わない
        CHECK(other.save(back, &err));
        const uint64_t before = back.records_read();
        std::vector<int> fresh = back.view_record_ids(v);
        CHECK(back.records_read() > before);
        CHECK_EQ(fresh.front(), ids.back());
        CHECK(other.save_view(back, v, back.view_cache_key(v), fresh, &err));
        other.close();
        DbStorage again;
        Database third;
        CHECK(again.open(path, third, &err));
        CHECK(third.view_record_ids(v) == fresh);
        CHECK_EQ(third.records_read(), uint64_t(0));
        // フィールド定義を変えても使わない
        third.fields[0].name = "Renamed";
        CHECK(third.view_record_ids(v) == fresh);
        CHECK(third.records_read() > 0);
    }

    // インデックスが壊れて全走査で開いても、版が一致すれば使える
    {
        std::fstream io(path, std::ios::binary | std::ios::in | std::ios::out);
        io.seekp(16);
        io.write("\xFF\xFF\xFF\xFF", 4);
    }
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        std::vector<int> r = back.view_record_ids(v);
        CHECK_EQ(r.size(), size_t(n));
        CHECK_EQ(back.value(*back.record_by_id(r.front()), name), std::string("zzzz"));
    }
    std::remove(path.c_str());

    // 別のファイルにつながった Database は書かない
    {
        Database other_db = make_sample_database();
        const std::string opath = temp_path();
        DbStorage a, b;
        Database x = make_sample_database();
        CHECK(a.create(opath, other_db, FileFormat::Indexed, &err));
        const std::string bpath = temp_path();
        CHECK(b.create(bpath, x, FileFormat::Indexed, &err));
        x.title = "changed";
        CHECK(!a.save(x, &err));
        CHECK(!a.save_view(x, x.view(), x.view_cache_key(x.view()), x.record_ids()));
        CHECK(b.save(x, &err));
        std::remove(opath.c_str());
        std::remove(bpath.c_str());
    }

    // 件数が少なければ保存しない
    Database small = make_sample_database();
    const std::string spath = temp_path();
    DbStorage sst;
    CHECK(sst.create(spath, small, FileFormat::Indexed, &err));
    View sv = small.view();
    sv.sort = {{small.fields[0].id, false}};
    CHECK(!sst.save_view(small, sv, small.view_cache_key(sv), small.view_record_ids(sv)));
    sst.close();
    std::remove(spath.c_str());
}

// 現地時刻を UTC から hours 時間ずらす (日付が変わったことにするため)
static void set_utc_offset(int hours)
{
    const std::string tz = "XXX" + std::to_string(-hours); // POSIX の TZ は符号が逆
    setenv("TZ", tz.c_str(), 1);
    tzset();
}

static void test_view_cache_date()
{
    const char *old = std::getenv("TZ");
    const bool had_tz = old != nullptr;
    const std::string old_tz = had_tz ? old : "";
    // 現地時刻が正午台になるずれと、その 24 時間後 (実行中に日付をまたがないように正午を使う)
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_r(&now, &utc);
    const int noon = 12 - utc.tm_hour;
    const int day1 = noon > 0 ? noon - 24 : noon, day2 = day1 + 24;

    std::string err;
    const std::string path = temp_path();
    set_utc_offset(day1);
    const std::string first_day = today_string();
    Database db = make_empty_database("Dates");
    const int due = db.add_field("Due", FieldType::Date).id;
    Field date;
    date.type = FieldType::Date;
    std::string today, tomorrow;
    CHECK(normalize_value(date, "today", today));
    CHECK(normalize_value(date, "+1", tomorrow));
    const size_t n = 2500, half = n / 2;
    for (size_t i = 0; i < n; ++i) db.set_raw(db.add_record(), due, i % 2 ? today : tomorrow);
    DbStorage st;
    CHECK(st.create(path, db, FileFormat::Indexed, &err));
    View v = db.view();
    v.filter = "[Due] <= today";
    View fixed = v;
    fixed.filter = "[Due] <= " + today;
    const std::string key = db.view_cache_key(v), fixed_key = db.view_cache_key(fixed);
    const std::vector<int> ids = db.view_record_ids(v);
    CHECK_EQ(ids.size(), half);
    CHECK(st.save_view(db, v, key, ids, &err));
    st.close();

    { // 同じ日なら保存した結果を使う
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK(back.view_record_ids(v) == ids);
        CHECK_EQ(back.records_read(), uint64_t(0));
    }
    set_utc_offset(day2);
    CHECK(today_string() != first_day);
    { // 翌日は計算し直す
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        const std::vector<int> fresh = back.view_record_ids(v);
        CHECK_EQ(fresh.size(), n);
        CHECK(back.records_read() > 0);
        // 前の日に計算した結果は、日付が変わった後には保存しない
        CHECK(!other.save_view(back, v, key, ids, &err));
        CHECK(other.save_view(back, v, back.view_cache_key(v), fresh, &err));
        // 日付を直接書いた条件は日が変わっても同じ鍵
        CHECK_EQ(back.view_cache_key(fixed), fixed_key);
    }
    std::remove(path.c_str());
    if (had_tz) setenv("TZ", old_tz.c_str(), 1);
    else unsetenv("TZ");
    tzset();
}

static void test_csv_stream()
{
    // CsvReader は parse_csv と同じ規則
    const std::string text = "\xEF\xBB\xBFName,Note\r\n\"a,b\",\"line1\nline2\"\r\n\r\nplain,\"q\"\"x\"\nlast,end";
    auto rows = parse_csv(text);
    CHECK_EQ(rows.size(), size_t(4));
    CHECK_EQ(rows[1][0], std::string("a,b"));
    CHECK_EQ(rows[1][1], std::string("line1\nline2"));
    CHECK_EQ(rows[2][1], std::string("q\"x"));
    CHECK_EQ(rows[3][1], std::string("end"));
    // 1 バイトずつしか読めなくても同じ
    size_t pos = 0;
    CsvReader slow([&](char *buf, size_t) -> size_t {
        if (pos >= text.size()) return 0;
        buf[0] = text[pos++];
        return 1;
    });
    std::vector<std::string> row;
    size_t k = 0;
    while (slow.next(row)) {
        CHECK(k < rows.size() && row == rows[k]);
        ++k;
    }
    CHECK_EQ(k, rows.size());
    CHECK_EQ(slow.bytes_read(), uint64_t(text.size()));

    // ファイルから取り込む: インデックス付き形式に、少しずつ書き出しながら
    std::string err;
    const std::string csv = temp_path();
    {
        std::ofstream out(csv, std::ios::binary);
        out << "Title,Price,Day,Memo\r\n";
        for (int i = 0; i < 5000; ++i)
            out << "Book " << i << "," << (i % 100) << ",2026-01-" << (1 + i % 28) << ",\"m\n" << i << "\"\r\n";
    }
    const std::string path = temp_path();
    Database empty;
    empty.title = "FromCsv";
    DbStorage st;
    CHECK(st.create(path, empty, FileFormat::Indexed, &err));
    empty.cache_limit = 64;
    uint64_t last_done = 0, calls = 0;
    empty.progress_hook = [&](uint64_t done, uint64_t total, bool) {
        CHECK(done <= total);
        CHECK(done >= last_done);
        last_done = done;
        ++calls;
        return true;
    };
    CHECK_EQ(empty.import_csv(csv, &err), 5000);
    CHECK(calls > 0);
    CHECK(empty.dirty_record_ids().size() <= 1000); // 途中で書き出している
    CHECK(st.save(empty, &err));
    CHECK(empty.cached_records() <= 64);
    CHECK_EQ(empty.field_by_name("Price")->type, FieldType::Number);
    CHECK_EQ(empty.field_by_name("Day")->type, FieldType::Date);
    CHECK_EQ(empty.field_by_name("Memo")->type, FieldType::Note);
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK_EQ(back.record_count(), size_t(5000));
        const Record *r = back.record_by_id(back.record_ids()[4999]);
        CHECK_EQ(back.value(*r, back.field_by_name("Title")->id), std::string("Book 4999"));
        CHECK_EQ(back.value(*r, back.field_by_name("Day")->id), std::string("2026-01-16"));
        CHECK_EQ(back.value(*r, back.field_by_name("Memo")->id), std::string("m\n4999"));
        CHECK_EQ(back.view().columns.size(), size_t(3)); // ノート以外が列になる
    }
    st.close();
    std::remove(path.c_str());
    std::remove(csv.c_str());
    Database none;
    CHECK_EQ(none.import_csv("/nonexistent/x.csv", &err), -1);
}

static void test_csv_update()
{
    const std::string csv = temp_path();
    std::string err;
    int updated = -1, added = -1;
    CsvUpdatePlan plan;
    auto put = [&](const std::string &text) { CHECK(write_file_atomic(csv, text)); };
    auto get = [](const Database &d, size_t row, const char *field) {
        return d.value(*d.record_by_id(d.record_ids()[row]), d.field_by_name(field)->id);
    };
    auto key_of = [](const Database &d, const char *field) { return d.field_by_name(field)->id; };

    // 書き出したものをそのまま戻しても何も変わらない
    Database db = make_sample_database();
    const int title = key_of(db, "Title");
    const std::string before = db.to_json();
    put(db.to_csv(nullptr));
    CHECK(db.plan_csv_update(csv, title, plan, &err));
    CHECK_EQ(plan.unchanged, 8);
    CHECK(!plan.has_changes() && plan.skipped() == 0 && plan.cleared == 0 && plan.invalid == 0);
    CHECK(db.apply_csv_update(csv, plan, updated, added, &err));
    CHECK_EQ(updated + added, 0);
    CHECK_EQ(db.to_json(), before);

    // キーにできるのはテキスト・数値・日付・時刻だけ。見出しは列の順
    std::vector<int> keys;
    put("Read,Published,notes,title,Genre,Price,Other\n");
    CHECK(db.csv_key_fields(csv, keys, &err));
    CHECK(keys == (std::vector<int>{key_of(db, "Published"), title, key_of(db, "Price")}));
    CHECK(!db.plan_csv_update(csv, key_of(db, "Author"), plan, &err)); // CSV に列がない
    CHECK(!db.plan_csv_update(csv, key_of(db, "Notes"), plan, &err));  // キーにできない型
    CHECK(!db.plan_csv_update(csv, 999, plan, &err));
    put("");
    CHECK(!db.csv_key_fields(csv, keys, &err));
    CHECK(!db.plan_csv_update(csv, title, plan, &err));
    CHECK(!db.csv_key_fields("/nonexistent/x.csv", keys, &err));

    // 更新・追加・変更なし・消える値・合わない値・飛ばす行。CSV にない列とレコードは変えない
    put("Title,Price,Read,Rating,Published,Shelf\r\n"
        "WHITE fang,\"1,450\",0,★★★★★,1906/5/1,A-1\r\n" // 大小を区別せずに一致。キーの表記は変えない
        "Walden,,x,none,1854-08-09,\r\n"                  // 空欄で消える / Rating は合わない
        "Essays,1200.0,,★★★,1580-03-01\r\n"              // 短い行、同じ意味の値
        ",5,,,,\r\n"                                       // キーが空
        ",,,,,\r\n"                                        // 表計算ソフトの空行
        "New Book,300,y,odd,2026-01-02,B-2\r\n"
        "Treasure Island,1,,,,\r\n"
        "treasure island,2,,,,\r\n"
        "Twice,1,,,,\r\nTwice,1,,,,\r\nTwice,1,,,,\r\n");
    CHECK(db.plan_csv_update(csv, title, plan, &err));
    CHECK_EQ(db.to_json(), before); // 調べるだけでは変えない
    CHECK_EQ(plan.updated, 2);
    CHECK_EQ(plan.added, 1);
    CHECK_EQ(plan.unchanged, 1);
    CHECK_EQ(plan.cleared, 1); // チェックを外すのは数えない
    CHECK_EQ(plan.invalid, 1);
    CHECK_EQ(plan.blank_key, 1);
    CHECK_EQ(plan.repeated_in_csv, 5);
    CHECK_EQ(plan.repeated_in_db, 0);
    CHECK(plan.skipped_rows == (std::vector<int>{5, 8, 9, 10, 11, 12}));
    CHECK(plan.new_fields == (std::vector<std::string>{"Shelf"}));
    CHECK(db.apply_csv_update(csv, plan, updated, added, &err));
    CHECK_EQ(updated, plan.updated);
    CHECK_EQ(added, plan.added);
    CHECK_EQ(db.record_count(), size_t(9));
    CHECK_EQ(get(db, 1, "Title"), std::string("White Fang"));
    CHECK_EQ(get(db, 1, "Price"), std::string("1450"));
    CHECK_EQ(get(db, 1, "Read"), std::string(""));
    CHECK_EQ(get(db, 1, "Shelf"), std::string("A-1"));
    CHECK_EQ(get(db, 1, "Author"), std::string("Jack London"));
    CHECK_EQ(get(db, 6, "Price"), std::string(""));
    CHECK_EQ(get(db, 6, "Read"), std::string("1"));
    CHECK_EQ(get(db, 6, "Rating"), std::string(""));
    CHECK_EQ(get(db, 2, "Price"), std::string("520"));
    CHECK_EQ(get(db, 8, "Title"), std::string("New Book"));
    CHECK_EQ(get(db, 8, "Rating"), std::string("odd")); // 新しいレコードは追加の取り込みと同じく原文のまま
    CHECK_EQ(db.views.size(), size_t(3));
    // 同じ CSV をもう一度取り込んでも、増えも変わりもしない
    const std::string after = db.to_json();
    CHECK(db.plan_csv_update(csv, title, plan, &err));
    CHECK(!plan.has_changes());
    CHECK_EQ(plan.unchanged, 4);
    CHECK(db.apply_csv_update(csv, plan, updated, added, &err));
    CHECK_EQ(db.to_json(), after);

    // 調べた後で CSV が変わったら書き込まない
    put("Title,Price\nWalden,1\n");
    CHECK(db.plan_csv_update(csv, title, plan, &err));
    put("Title,Price\nWalden,22\n");
    CHECK(!db.apply_csv_update(csv, plan, updated, added, &err));
    CHECK_EQ(db.to_json(), after);

    // 数値のキーは値で比べる。同じキーのレコードが複数あれば触らない
    Database num = make_empty_database("num");
    Field &code = num.add_field("Code", FieldType::Number);
    const int code_id = code.id, name_id = key_of(num, "Name");
    for (const char *c : {"1", "2.50", "7", "7.0", "", "1.234"}) {
        const int id = num.add_record().id;
        num.set_raw(*num.record_by_id(id), code_id, c);
        num.set_raw(*num.record_by_id(id), name_id, std::string("n") + c);
    }
    num.field_by_id(code_id)->decimals = 2; // 値を入れた後で桁数を決めた
    put("Name,Code,Code,Name,\nx,1.00,5,ignored,\ny,２．５,5,ignored,\nz,7,5,ignored,\nw,1.234,5,ignored,\n");
    CHECK(num.plan_csv_update(csv, code_id, plan, &err));
    CHECK_EQ(plan.updated, 3);
    CHECK_EQ(plan.added, 0);
    CHECK_EQ(plan.repeated_in_db, 1);
    CHECK(plan.skipped_rows == (std::vector<int>{4}));
    CHECK(plan.new_fields.empty()); // 見出しも中身もない列は作らない
    const size_t field_count = num.fields.size();
    CHECK(num.apply_csv_update(csv, plan, updated, added, &err));
    CHECK_EQ(num.fields.size(), field_count);
    CHECK_EQ(get(num, 0, "Name"), std::string("x"));
    CHECK_EQ(get(num, 1, "Name"), std::string("y"));
    CHECK_EQ(get(num, 2, "Name"), std::string("n7"));
    CHECK_EQ(get(num, 3, "Name"), std::string("n7.0"));
    CHECK_EQ(get(num, 5, "Name"), std::string("w"));
    CHECK_EQ(get(num, 5, "Code"), std::string("1.234")); // キーは書き換えない

    // 型に合わないまま入っている値は、同じ値なら変えない。ビューが 1 つなら新しい列を出す
    num.set_raw(*num.record_by_id(num.record_ids()[4]), code_id, "N/A");
    put("Name,Code,Day,Memo\nx,abc,2026-01-02,\"a\nb\"\nn,N/A,2026-01-03,\n");
    CHECK(num.plan_csv_update(csv, name_id, plan, &err));
    CHECK_EQ(plan.updated, 2);
    CHECK_EQ(plan.invalid, 1);
    CHECK(num.apply_csv_update(csv, plan, updated, added, &err));
    CHECK_EQ(get(num, 0, "Code"), std::string("1"));
    CHECK_EQ(get(num, 4, "Day"), std::string("2026-01-03"));
    CHECK_EQ(get(num, 0, "Memo"), std::string("a\nb"));
    CHECK_EQ(num.field_by_name("Day")->type, FieldType::Date);
    CHECK_EQ(num.field_by_name("Memo")->type, FieldType::Note);
    CHECK_EQ(num.view().columns.back().field_id, key_of(num, "Day"));

    // 行番号は小さいものから決まった数だけ
    std::string many = "Name,Code\n";
    for (int i = 0; i < 50; ++i) many += ",1\n";
    put(many);
    CHECK(num.plan_csv_update(csv, name_id, plan, &err));
    CHECK_EQ(plan.blank_key, 50);
    CHECK_EQ(plan.skipped_rows.size(), CsvUpdatePlan::kMaxSkippedRows);
    CHECK_EQ(plan.skipped_rows.back(), 11);

    // 大きなインデックス付きのファイル: 少しずつ書き出し、中断しても続きから取り込める
    const std::string path = temp_path();
    Database big = make_empty_database("big");
    big.add_field("Qty", FieldType::Number);
    const int big_name = key_of(big, "Name");
    for (int i = 0; i < 9000; ++i) {
        const int id = big.add_record().id;
        big.set_raw(*big.record_by_id(id), big_name, "item " + std::to_string(i));
        big.set_raw(*big.record_by_id(id), key_of(big, "Qty"), "1");
    }
    DbStorage st;
    CHECK(st.create(path, big, FileFormat::Indexed, &err));
    big.cache_limit = 64;
    std::string text = "Name,Qty\n";
    for (int i = 11999; i >= 0; --i) text += "item " + std::to_string(i) + "," + (i % 3 ? "2" : "1") + "\n";
    put(text);
    int calls = 0;
    big.progress_hook = [&](uint64_t done, uint64_t total, bool cancellable) {
        CHECK(done <= total && cancellable);
        return ++calls < 2;
    };
    CHECK(!big.plan_csv_update(csv, big_name, plan, &err));
    CHECK_EQ(err, std::string("Cancelled"));
    CHECK(big.cancelled());
    big.reset_cancel();
    calls = -1000;
    CHECK(big.plan_csv_update(csv, big_name, plan, &err));
    CHECK_EQ(plan.updated, 6000);
    CHECK_EQ(plan.added, 3000);
    CHECK_EQ(plan.unchanged, 3000);
    CHECK(!big.has_unsaved_records());
    calls = -12; // 12 回目の知らせの少し後で中断する (追加が済み、更新の途中)
    CHECK(big.apply_csv_update(csv, plan, updated, added, &err));
    CHECK(big.cancelled());
    CHECK_EQ(added, 3000);
    CHECK(updated > 0 && updated < 6000);
    CHECK(big.dirty_record_ids().size() <= 1000);
    const int first = updated;
    big.reset_cancel();
    big.progress_hook = nullptr;
    CHECK(big.plan_csv_update(csv, big_name, plan, &err));
    CHECK_EQ(plan.added, 0);
    CHECK_EQ(plan.updated, 6000 - first);
    CHECK(big.apply_csv_update(csv, plan, updated, added, &err));
    CHECK_EQ(updated, 6000 - first);
    CHECK(st.save(big, &err));
    st.close();
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK_EQ(back.record_count(), size_t(12000));
        int wrong = 0;
        back.for_each_record([&](const Record &r) {
            const int i = std::stoi(back.value(r, big_name).substr(5));
            if (back.value(r, key_of(back, "Qty")) != (i % 3 ? "2" : "1")) ++wrong;
            return true;
        });
        CHECK_EQ(wrong, 0);
    }
    std::remove(path.c_str());
    std::remove(csv.c_str());
}

static void test_cancel()
{
    std::string err;
    const std::string path = temp_path();
    Database db = make_empty_database("Cancel");
    const int name = db.fields[0].id;
    const int n = 20000;
    for (int i = 0; i < n; ++i) db.set_raw(db.add_record(), name, "r" + std::to_string(n - i));
    DbStorage st;
    CHECK(st.create(path, db, FileFormat::Indexed, &err));

    // 3 回目の知らせで中断する
    int calls = 0;
    bool saw_uncancellable = false;
    db.progress_hook = [&](uint64_t, uint64_t, bool cancellable) {
        if (!cancellable) saw_uncancellable = true;
        return ++calls < 3;
    };
    View v = db.view();
    v.sort = {{name, false}};
    std::string verr;
    std::vector<int> ids = db.view_record_ids(v, &verr);
    CHECK(db.cancelled());
    CHECK_EQ(verr, std::string("Cancelled"));
    CHECK(ids == db.record_ids()); // 並べ替えていない並び
    CHECK_EQ(calls, 3);
    // 中断済みのあいだは続きの処理もすぐやめる
    CHECK_EQ(db.find_record(db.record_ids(), 0, "r1"), -1);
    CHECK_EQ(calls, 3);

    // 保存は中断しない (中断済みでも書ける)
    db.set_raw(*db.record_by_id(db.record_ids()[0]), name, "changed");
    CHECK(st.save(db, &err));
    CHECK_EQ(st.last_save().records_written, 1);
    CHECK(db.cancelled()); // 保存のあとも中断の状態は戻る
    // JSON は途中までのものを作らない
    CHECK(db.to_json().find("\"r1\"") != std::string::npos);

    db.reset_cancel();
    db.progress_hook = [&](uint64_t, uint64_t, bool) { return true; };
    CHECK_EQ(db.view_record_ids(v).size(), size_t(n));
    CHECK(!db.cancelled());

    // CSV の書き出しを中断するとファイルを作らない
    calls = -1000;
    db.progress_hook = [&](uint64_t, uint64_t, bool) { return ++calls < -995; };
    const std::string csv = path + ".csv";
    CHECK(!db.export_csv(csv, nullptr, &err));
    CHECK_EQ(err, std::string("Cancelled"));
    CHECK(!std::ifstream(csv).good());
    CHECK(!std::ifstream(csv + ".tmp").good());

    // 形式の変換を中断すると元のまま
    db.reset_cancel();
    calls = -1000;
    const std::string jpath = path + ".cdb";
    CHECK(!st.convert(db, FileFormat::Json, jpath, &err));
    CHECK_EQ(err, std::string("Cancelled"));
    CHECK(db.has_source());
    CHECK(!std::ifstream(jpath).good());
    CHECK(std::ifstream(path).good());

    // 中断できない範囲では戻り値を無視する
    db.reset_cancel();
    db.progress_hook = [&](uint64_t, uint64_t, bool cancellable) {
        if (!cancellable) saw_uncancellable = true;
        return false;
    };
    {
        const Database::NoCancelScope scope(db);
        size_t count = 0;
        CHECK(db.for_each_record([&](const Record &) {
            ++count;
            return true;
        }));
        CHECK_EQ(count, size_t(n));
    }
    CHECK(saw_uncancellable);
    CHECK(!db.cancelled());

    // CSV の取り込み: 型の推定中に中断したら何も残さない、取り込み中ならそこまで残す
    const std::string in = path + ".in.csv";
    {
        std::ofstream out(in, std::ios::binary);
        out << "Title,Extra\r\n";
        for (int i = 0; i < 30000; ++i) out << "Item " << i << ",x" << i << "\r\n";
    }
    db.reset_cancel();
    const size_t fields_before = db.fields.size();
    const size_t records_before = db.record_count();
    db.progress_hook = [&](uint64_t done, uint64_t total, bool) { return done * 2 < total / 2; }; // 推定の途中
    CHECK_EQ(db.import_csv(in, &err), -1);
    CHECK_EQ(err, std::string("Cancelled"));
    CHECK_EQ(db.fields.size(), fields_before);
    CHECK_EQ(db.record_count(), records_before);
    db.reset_cancel();
    db.progress_hook = [&](uint64_t done, uint64_t total, bool) { return done * 4 < total * 3; }; // 取り込みの途中
    const int got = db.import_csv(in, &err);
    CHECK(db.cancelled());
    CHECK(got > 0 && got < 30000);
    CHECK_EQ(db.record_count(), records_before + static_cast<size_t>(got));
    db.progress_hook = nullptr;
    db.reset_cancel();
    CHECK(st.save(db, &err));
    {
        DbStorage other;
        Database back;
        CHECK(other.open(path, back, &err));
        CHECK_EQ(back.record_count(), db.record_count());
    }
    st.close();
    std::remove(in.c_str());
    std::remove(path.c_str());
}

// レコードの並び (id) と全部の値
static std::string record_dump(const Database &db)
{
    std::string out;
    db.for_each_record([&](const Record &r) {
        out += std::to_string(r.id) + "{";
        for (const auto &kv : r.values) out += std::to_string(kv.first) + "=" + kv.second + ";";
        out += "}\n";
        return true;
    });
    return out;
}

static void test_undo()
{
    using Action = UndoHistory::Action;
    Database db = make_sample_database();
    const std::string original = record_dump(db);
    const int title = db.field_by_name("Title")->id, price = db.field_by_name("Price")->id;
    const std::vector<int> ids = db.record_ids();
    UndoHistory h;
    UndoHistory::Step u;
    CHECK(!h.undo(db, u));
    auto change = [&](int id, int field, const std::string &v) {
        h.note_change(db, id, field, v);
        db.set_raw(*db.record_by_id(id), field, v);
    };
    auto remove = [&](int id) {
        h.note_delete(db, id);
        CHECK(db.remove_record(id));
    };
    auto drop_blank = [&](int id) {
        h.note_drop_blank(db, id);
        CHECK(db.remove_record(id));
    };

    // 1 回ずつ、新しいものから戻る。削除したレコードは元の id・元の位置に戻る
    change(ids[1], title, "Changed");
    change(ids[1], title, "Changed"); // 変わらない変更は数えない
    CHECK_EQ(h.size(), size_t(1));
    const std::string after_change = record_dump(db);
    remove(ids[1]);
    const std::string after_delete = record_dump(db);
    const int copy = db.duplicate_record(ids[2]);
    h.note_added(copy, true);
    CHECK(h.undo(db, u));
    CHECK(u.action == Action::Duplicate && u.record_id == copy);
    CHECK_EQ(record_dump(db), after_delete);
    CHECK(h.undo(db, u));
    CHECK(u.action == Action::Delete && u.record_id == ids[1]);
    CHECK_EQ(record_dump(db), after_change);
    CHECK(db.record_ids() == ids);
    CHECK(h.undo(db, u));
    CHECK(u.action == Action::Change && u.record_id == ids[1] && u.field_id == title);
    CHECK_EQ(record_dump(db), original);
    CHECK(!h.undo(db, u));

    // 新規入力: 項目を 1 つずつ戻し、最後に追加を取り消す
    const int added = db.add_record().id;
    h.note_added(added);
    change(added, title, "New");
    change(added, price, "100");
    CHECK(h.undo(db, u));
    CHECK_EQ(db.value(*db.record_by_id(added), price), std::string());
    CHECK_EQ(db.value(*db.record_by_id(added), title), std::string("New"));
    CHECK(h.undo(db, u));
    CHECK(h.undo(db, u));
    CHECK(u.action == Action::Add && u.record_id == added);
    CHECK_EQ(record_dump(db), original);

    // 追加しただけで自動で消えたレコードは履歴に残らず、その前の操作が取り消せる
    change(ids[0], title, "X");
    const int blank = db.add_record().id;
    h.note_added(blank);
    drop_blank(blank);
    CHECK_EQ(h.size(), size_t(1));
    CHECK(h.undo(db, u));
    CHECK(u.action == Action::Change && u.record_id == ids[0]);
    CHECK_EQ(record_dump(db), original);

    // 値を消して空になり自動で消えたレコードは、1 回で最後の値ごと戻る
    const int one = db.add_record().id;
    h.note_added(one);
    change(one, title, "Only");
    const std::string with_one = record_dump(db);
    change(one, title, "");
    drop_blank(one);
    CHECK(h.undo(db, u));
    CHECK(u.action == Action::Change && u.record_id == one && u.field_id == title);
    CHECK_EQ(record_dump(db), with_one);
    h.clear();
    CHECK(!h.undo(db, u));
    CHECK(db.remove_record(one));

    // 件数と大きさの上限。古いものから捨てるが、最後の 1 件は残す
    h.max_entries = 3;
    for (int i = 0; i < 5; ++i) change(ids[0], price, std::to_string(i));
    CHECK_EQ(h.size(), size_t(3));
    while (h.undo(db, u)) {}
    CHECK_EQ(db.value(*db.record_by_id(ids[0]), price), std::string("1"));
    h.max_bytes = 1000;
    change(ids[0], title, std::string(5000, 'a'));
    change(ids[0], title, std::string(5000, 'b'));
    CHECK_EQ(h.size(), size_t(1));
    CHECK(h.undo(db, u));
    CHECK_EQ(db.value(*db.record_by_id(ids[0]), title), std::string(5000, 'a'));

    // やり直し
    {
        Database d = make_sample_database();
        UndoHistory hist;
        auto edit = [&](int id, const std::string &v) {
            hist.note_change(d, id, title, v);
            d.set_raw(*d.record_by_id(id), title, v);
        };
        CHECK(!hist.redo(d, u));
        edit(ids[0], "A");
        const int dup = d.duplicate_record(ids[0]);
        hist.note_added(dup, true);
        hist.note_delete(d, ids[3]);
        CHECK(d.remove_record(ids[3]));
        const std::string last = record_dump(d);
        for (int i = 0; i < 3; ++i) CHECK(hist.undo(d, u));
        CHECK_EQ(record_dump(d), original);
        hist.note_change(d, ids[0], title, d.value(*d.record_by_id(ids[0]), title)); // 変わらない変更では捨てない
        CHECK_EQ(hist.redo_size(), size_t(3));
        CHECK(hist.redo(d, u));
        CHECK(u.action == Action::Change && u.record_id == ids[0] && u.field_id == title);
        CHECK(hist.redo(d, u));
        CHECK(u.action == Action::Duplicate && u.record_id == dup);
        CHECK(hist.redo(d, u));
        CHECK(u.action == Action::Delete && u.record_id == ids[3]);
        CHECK_EQ(record_dump(d), last);
        CHECK(!hist.redo(d, u));
        // 新しい操作をしたら、取り消した分は捨てる
        CHECK(hist.undo(d, u));
        edit(ids[1], "B");
        CHECK(!hist.redo(d, u));
        for (int i = 0; i < 3; ++i) CHECK(hist.undo(d, u));
        CHECK_EQ(record_dump(d), original);

        // 新規レコードの入力を取り消して空になり、自動で消えても、追加からやり直せる
        const int fresh = d.add_record().id;
        hist.note_added(fresh);
        edit(fresh, "Typed");
        const std::string typed = record_dump(d);
        CHECK(hist.undo(d, u));
        hist.note_drop_blank(d, fresh);
        CHECK(d.remove_record(fresh));
        CHECK_EQ(record_dump(d), original);
        CHECK(hist.redo(d, u));
        CHECK(u.action == Action::Add && u.record_id == fresh);
        CHECK(hist.redo(d, u));
        CHECK(u.action == Action::Change);
        CHECK_EQ(record_dump(d), typed);

        // 値を消して空になり自動で消えたものは、1 回で戻り、1 回のやり直しでまた消える
        edit(fresh, "");
        hist.note_drop_blank(d, fresh);
        CHECK(d.remove_record(fresh));
        for (int i = 0; i < 2; ++i) {
            CHECK(hist.undo(d, u));
            CHECK_EQ(record_dump(d), typed);
            CHECK(hist.redo(d, u));
            CHECK(u.action == Action::Change && u.record_id == fresh);
            CHECK_EQ(record_dump(d), original);
            CHECK(!hist.redo(d, u));
        }
        CHECK(hist.undo(d, u));
        hist.clear();
        CHECK(!hist.undo(d, u));
        CHECK(!hist.redo(d, u));
    }

    // 戻すときに同じ id があれば何もしない
    CHECK(!db.restore_record(*db.record_by_id(ids[0]), 0));

    // 保存する前に削除を取り消したら、保存ではそのレコードを書くだけで、消したり全体を書き直したりしない
    {
        std::string err;
        const std::string path = temp_path();
        Database d = make_sample_database();
        DbStorage st;
        CHECK(st.create(path, d, FileFormat::Indexed, &err));
        UndoHistory hist;
        const int id = d.record_ids()[3];
        hist.note_delete(d, id);
        CHECK(d.remove_record(id));
        CHECK(hist.undo(d, u));
        CHECK(st.save(d, &err));
        CHECK_EQ(st.last_save().records_written, 1);
        CHECK_EQ(st.last_save().records_removed, 0);
        CHECK(!st.last_save().compacted);
        st.close();
        DbStorage again;
        Database back;
        CHECK(again.open(path, back, &err));
        CHECK_EQ(record_dump(back), original);
        again.close();
        std::remove(path.c_str());
    }
}

static void test_undo_random()
{
    // でたらめな操作・取り消し・やり直しを、保存と開き直しを挟みながら行い、毎回正しい状態になること
    for (const FileFormat format : {FileFormat::Indexed, FileFormat::Json}) {
        for (unsigned seed = 1; seed <= 20; ++seed) {
            std::string err;
            const std::string path = temp_path();
            Database db = make_sample_database();
            db.cache_limit = 8; // キャッシュから追い出されたレコードも扱う
            const std::vector<int> fields = {db.fields[0].id, db.fields[1].id};
            for (int i = 0; i < 30; ++i) db.set_raw(db.add_record(), fields[0], "r" + std::to_string(i));
            auto st = std::make_unique<DbStorage>();
            CHECK(st->create(path, db, format, &err));
            unsigned x = seed * 2654435761u;
            auto rnd = [&](size_t n) {
                x = x * 1664525u + 1013904223u;
                return static_cast<size_t>(x >> 8) % n;
            };
            UndoHistory h;
            UndoHistory::Step u;
            std::vector<std::string> states = {record_dump(db)}; // 履歴の各時点の状態
            size_t now = 0;                                      // 今の時点
            auto move = [&](bool redo) {
                const bool can = redo ? now + 1 < states.size() : now > 0;
                CHECK_EQ(redo ? h.redo(db, u) : h.undo(db, u), can);
                if (can) now += redo ? 1 : static_cast<size_t>(-1);
                CHECK_EQ(record_dump(db), states[now]);
            };
            auto maybe_save = [&] {
                if (rnd(2) == 0) CHECK(st->save(db, &err));
                if (rnd(8) == 0) { // 開き直す (履歴は id で覚えているので続けて使える)
                    CHECK(st->save(db, &err));
                    st = std::make_unique<DbStorage>();
                    Database fresh;
                    fresh.cache_limit = 8;
                    CHECK(st->open(path, fresh, &err));
                    CHECK_EQ(record_dump(fresh), record_dump(db));
                    db = std::move(fresh);
                }
            };
            for (int step = 0; step < 60; ++step) {
                const int id = db.record_ids()[rnd(db.record_count())];
                switch (rnd(4)) {
                case 0: h.note_added(db.add_record().id); break;
                case 1: h.note_added(db.duplicate_record(id), true); break;
                case 2:
                    h.note_delete(db, id);
                    CHECK(db.remove_record(id));
                    break;
                default: {
                    const int f = fields[rnd(2)];
                    const std::string v = rnd(4) ? "v" + std::to_string(rnd(1000)) : "";
                    h.note_change(db, id, f, v);
                    db.set_raw(*db.record_by_id(id), f, v);
                }
                }
                const std::string after = record_dump(db);
                if (after != states[now]) { // 変わらない変更は履歴に残らない
                    states.resize(now + 1);
                    states.push_back(after);
                    ++now;
                }
                maybe_save();
                while (rnd(3) == 0) { // 途中でも取り消し・やり直しをする
                    move(rnd(2) == 0);
                    maybe_save();
                }
            }
            for (const bool redo : {false, true, false}) { // 全部取り消し、全部やり直し、また全部取り消す
                while (redo ? now + 1 < states.size() : now > 0) {
                    move(redo);
                    maybe_save();
                }
                move(redo); // これ以上はない
            }
            CHECK(st->save(db, &err));
            DbStorage again;
            Database back;
            CHECK(again.open(path, back, &err));
            CHECK_EQ(record_dump(back), record_dump(db));
            again.close();
            st->close();
            std::remove(path.c_str());
        }
    }
}

static void test_trash()
{
    char tmpl[] = "/tmp/cpzdb_trash_XXXXXX";
    CHECK(mkdtemp(tmpl) != nullptr);
    const std::string dir = tmpl, trash = dir + "/.trash";
    auto put = [&](const std::string &name, const std::string &text) { CHECK(write_file_atomic(dir + "/" + name, text)); };
    auto get = [&](const std::string &name) {
        std::string text;
        return read_file(dir + "/" + name, text) ? text : std::string("<none>");
    };
    std::string err, restored;
    CHECK(list_trash(dir).empty());

    // 同じ名前を続けて削除しても、どちらも残る。新しいものが先
    put("本.cdx", "one");
    CHECK(move_to_trash(dir, "本.cdx", &err));
    CHECK_EQ(get("本.cdx"), std::string("<none>"));
    put("本.cdx", "second");
    CHECK(move_to_trash(dir, "本.cdx", &err));
    std::vector<StampedFile> files = list_trash(dir);
    CHECK_EQ(files.size(), size_t(2));
    CHECK(files[0].name == "本.cdx" && files[0].size == 6 && files[1].size == 3);
    CHECK_EQ(files[0].time.size(), std::string("2027-01-01 12:34").size());

    // 復元は上書きしない。拡張子が違っても同じ名前とみなす
    put("本.cdb", "json");
    CHECK(restore_from_trash(dir, files[0].id, restored, &err));
    CHECK_EQ(restored, std::string("本_2.cdx"));
    CHECK(restore_from_trash(dir, files[1].id, restored, &err));
    CHECK_EQ(restored, std::string("本_3.cdx"));
    CHECK_EQ(get("本.cdb"), std::string("json"));
    CHECK_EQ(get("本_2.cdx"), std::string("second"));
    CHECK_EQ(get("本_3.cdx"), std::string("one"));
    CHECK(list_trash(dir).empty());
    CHECK(!restore_from_trash(dir, files[0].id, restored, &err)); // もうない
    CHECK(!err.empty());

    // 完全な削除は選んだものだけ。ごみ箱にある知らないファイルは見せず、触らない
    CHECK(move_to_trash(dir, "本.cdb", &err));
    CHECK(move_to_trash(dir, "本_2.cdx", &err));
    put(".trash/memo.txt", "keep");
    put(".trash/Books.cdx", "keep");
    put(".trash/20270101-123456_memo.txt", "keep");
    files = list_trash(dir);
    CHECK_EQ(files.size(), size_t(2));
    for (const auto &f : files)
        if (f.name == "本.cdb") CHECK(delete_from_trash(dir, f.id, &err));
    files = list_trash(dir);
    CHECK(files.size() == 1 && files[0].name == "本_2.cdx");
    CHECK(!delete_from_trash(dir, "memo.txt", &err));
    CHECK(!delete_from_trash(dir, "20270101-123456_memo.txt", &err));
    CHECK(!delete_from_trash(dir, "20270101-123456_../../本_3.cdx", &err));
    CHECK(!restore_from_trash(dir, "Books.cdx", restored, &err));
    CHECK(delete_from_trash(dir, files[0].id, &err));

    // データベース以外や、置き場の外のファイルは移さない
    put("list.csv", "a");
    CHECK(!move_to_trash(dir, "list.csv", &err));
    CHECK(!move_to_trash(dir, "../x.cdx", &err));
    CHECK(!move_to_trash(dir, "none.cdx", &err));
    CHECK_EQ(get("list.csv"), std::string("a"));

    // 開いているファイルを移してから閉じても、中身は全部残る
    {
        Database db = make_sample_database();
        DbStorage st;
        CHECK(st.create(dir + "/Open.cdx", db, FileFormat::Indexed, &err));
        db.set_raw(*db.record_by_id(db.record_ids()[0]), db.fields[0].id, "Edited");
        CHECK(st.save(db, &err));
        const std::string dump = record_dump(db);
        CHECK(move_to_trash(dir, "Open.cdx", &err));
        st.close();
        CHECK_EQ(get("Open.cdx"), std::string("<none>"));
        files = list_trash(dir);
        CHECK_EQ(files.size(), size_t(1));
        CHECK(restore_from_trash(dir, files[0].id, restored, &err));
        CHECK_EQ(restored, std::string("Open.cdx"));
        DbStorage again;
        Database back;
        CHECK(again.open(dir + "/Open.cdx", back, &err));
        CHECK_EQ(record_dump(back), dump);
    }

    // ごみ箱に移せなければ、元のファイルは残る
    for (const char *name : {"memo.txt", "Books.cdx", "20270101-123456_memo.txt"}) std::remove((trash + "/" + name).c_str());
    CHECK_EQ(rmdir(trash.c_str()), 0);
    put(".trash", "a file, not a folder");
    CHECK(!move_to_trash(dir, "Open.cdx", &err));
    CHECK(get("Open.cdx") != "<none>");
    for (const char *name : {".trash", "Open.cdx", "本_3.cdx", "list.csv"}) std::remove((dir + "/" + name).c_str());
    CHECK_EQ(rmdir(dir.c_str()), 0);
}

static void test_backup()
{
    char tmpl[] = "/tmp/cpzdb_backup_XXXXXX";
    CHECK(mkdtemp(tmpl) != nullptr);
    const std::string dir = tmpl, store = dir + "/.backup/";
    std::string err, restored, text;
    auto put = [&](const std::string &path, const std::string &s) { CHECK(write_file_atomic(path, s)); };
    std::string today = today_string();
    today = today.substr(0, 4) + today.substr(5, 2) + today.substr(8, 2);

    put(dir + "/Books.cdx", "v1");
    CHECK(make_daily_backup(dir, "Books.cdx", &err) == BackupResult::Made);
    put(dir + "/Books.cdx", "v2");
    CHECK(make_daily_backup(dir, "Books.cdx", &err) == BackupResult::AlreadyMade); // 1 日 1 回
    std::vector<StampedFile> files = list_backups(dir, "Books.cdx");
    CHECK_EQ(files.size(), size_t(1));
    CHECK(read_file(store + files[0].id, text) && text == "v1");

    // 復元は新しいファイルにし、今のファイルも控えも変えない
    CHECK(restore_backup(dir, files[0].id, restored, &err));
    CHECK_EQ(restored, std::string("Books_2.cdx"));
    CHECK(read_file(dir + "/Books_2.cdx", text) && text == "v1");
    CHECK(read_file(dir + "/Books.cdx", text) && text == "v2");
    CHECK_EQ(list_backups(dir).size(), size_t(1));
    CHECK(delete_backup(dir, files[0].id, &err));

    // 5 世代を残して古いものから消す。別のデータベースや、知らないファイルは消さない
    for (int d = 1; d <= 6; ++d) put(store + "2020010" + std::to_string(d) + "-120000_Books." + (d % 2 ? "cdx" : "cdb"), "x");
    put(store + "20200101-120000_Books_2.cdx", "other");
    put(store + "memo.txt", "keep");
    put(store + "20200101-120000_Books.cdx.tmp", "partial");
    CHECK(make_daily_backup(dir, "Books.cdx", &err) == BackupResult::Made);
    files = list_backups(dir, "Books.cdb"); // 拡張子は問わない
    CHECK_EQ(files.size(), size_t(5));
    CHECK_EQ(files[0].id.substr(0, 8), today);
    CHECK_EQ(files[4].id.substr(0, 8), std::string("20200103"));
    CHECK_EQ(list_backups(dir).size(), size_t(6));
    CHECK(read_file(store + "memo.txt", text));
    CHECK(!read_file(store + "20200101-120000_Books.cdx.tmp", text)); // 書きかけは片付ける
    CHECK(!delete_backup(dir, "memo.txt", &err));

    // 一括の変更の前には、今日の控えがあってももう 1 つ取る。今日の分は最初と最新だけを残す
    BackupOptions again;
    again.again = true;
    const std::string first = files[0].id;
    for (const char *v : {"v3", "v4", "v5"}) {
        put(dir + "/Books.cdx", v);
        CHECK(make_daily_backup(dir, "Books.cdx", &err, again) == BackupResult::Made);
    }
    files = list_backups(dir, "Books.cdx");
    CHECK_EQ(files.size(), size_t(5));
    CHECK(read_file(store + files[0].id, text) && text == "v5");
    CHECK_EQ(files[1].id, first);
    CHECK_EQ(files[2].id.substr(0, 8), std::string("20200106"));
    CHECK_EQ(files[4].id.substr(0, 8), std::string("20200104"));
    CHECK(make_daily_backup(dir, "Books.cdx", &err) == BackupResult::AlreadyMade);
    put(dir + "/Books.cdx", "v2");

    // 時計が戻っていても (控えの日付が未来でも)、今取った控えは消さない
    for (const auto &f : files) CHECK(delete_backup(dir, f.id, &err));
    for (int d = 1; d <= 5; ++d) put(store + "2999010" + std::to_string(d) + "-120000_Books.cdx", "x");
    CHECK(make_daily_backup(dir, "Books.cdx", &err) == BackupResult::Made);
    files = list_backups(dir, "Books.cdx");
    CHECK_EQ(files.size(), size_t(5));
    CHECK_EQ(files[4].id.substr(0, 8), today);
    for (const auto &f : list_backups(dir)) CHECK(delete_backup(dir, f.id, &err));

    // 大きすぎるファイルと、取れなかったとき
    BackupOptions small;
    small.max_bytes = 1;
    CHECK(make_daily_backup(dir, "Books.cdx", &err, small) == BackupResult::TooLarge);
    err.clear();
    CHECK(make_daily_backup(dir, "none.cdx", &err) == BackupResult::Failed);
    CHECK(!err.empty());
    CHECK(list_backups(dir).empty());
    std::remove((store + "memo.txt").c_str());
    CHECK_EQ(rmdir(store.c_str()), 0);
    put(dir + "/.backup", "a file, not a folder");
    CHECK(make_daily_backup(dir, "Books.cdx", &err) == BackupResult::Failed);
    CHECK(read_file(dir + "/Books.cdx", text) && text == "v2");
    for (const char *name : {".backup", "Books.cdx", "Books_2.cdx"}) std::remove((dir + "/" + name).c_str());
    CHECK_EQ(rmdir(dir.c_str()), 0);
}

static void test_backup_hook()
{
    for (const FileFormat format : {FileFormat::Indexed, FileFormat::Json}) {
        char tmpl[] = "/tmp/cpzdb_backup_XXXXXX";
        CHECK(mkdtemp(tmpl) != nullptr);
        const std::string dir = tmpl, name = std::string("Db") + file_format_extension(format);
        std::string err, restored;
        Database db = make_sample_database();
        DbStorage st;
        CHECK(st.create(dir + "/" + name, db, format, &err));
        const std::string original = record_dump(db);
        int calls = 0;
        st.before_save = [&](const Database &d) {
            ++calls;
            if (st.has_changes(d)) make_daily_backup(dir, name, &err);
        };
        // 変わっていない、またはビューを切り替えただけなら控えは要らない
        CHECK(!st.has_changes(db));
        db.current_view = 1;
        CHECK(!st.has_changes(db));
        CHECK(st.save(db, &err));
        CHECK_EQ(calls, 1);
        CHECK(list_backups(dir).empty());
        View v = db.views[0];
        db.views[0].filter = "NOT [Read]"; // ビューの設定は中身の変更
        CHECK(st.has_changes(db));
        db.views[0] = v;
        CHECK(!st.has_changes(db));

        // 大量の変更は途中で書き出される。その前に控えを取る
        const int field = db.fields[0].id;
        for (int i = 0; i < 6000; ++i) db.set_raw(db.add_record(), field, "n" + std::to_string(i));
        if (format == FileFormat::Indexed) CHECK(calls > 1);
        CHECK(st.save(db, &err));
        const std::vector<StampedFile> files = list_backups(dir, name);
        CHECK_EQ(files.size(), size_t(1));
        CHECK(restore_backup(dir, files[0].id, restored, &err));
        {
            DbStorage other;
            Database back;
            CHECK(other.open(dir + "/" + restored, back, &err));
            CHECK_EQ(record_dump(back), original);
        }
        CHECK_EQ(db.record_count(), size_t(6008));
        st.close();
        CHECK(delete_backup(dir, files[0].id, &err));
        std::remove((dir + "/" + restored).c_str());
        std::remove((dir + "/" + name).c_str());
        CHECK_EQ(rmdir((dir + "/.backup").c_str()), 0);
        CHECK_EQ(rmdir(dir.c_str()), 0);
    }
}

static void test_defaults()
{
    auto norm_default = [](FieldType type, const std::string &in) {
        Field f;
        f.type = type;
        f.options = {"High", "Medium", "Low"};
        std::string out;
        return normalize_default(f, in, out) ? out : std::string("<error>");
    };
    // 日によって変わる書き方はそのまま、それ以外は正規化した値を覚える
    for (const char *s : {"today", " T ", "今日", "ｔｏｄａｙ"}) CHECK_EQ(norm_default(FieldType::Date, s), std::string("today"));
    for (const char *s : {"now", "N", "今"}) CHECK_EQ(norm_default(FieldType::Time, s), std::string("now"));
    CHECK_EQ(norm_default(FieldType::Date, "+7"), std::string("+7"));
    CHECK_EQ(norm_default(FieldType::Date, "＋７"), std::string("+7"));
    CHECK_EQ(norm_default(FieldType::Date, "-1"), std::string("-1"));
    CHECK_EQ(norm_default(FieldType::Date, "2026/1/2"), std::string("2026-01-02"));
    CHECK_EQ(norm_default(FieldType::Date, "soon"), std::string("<error>"));
    CHECK_EQ(norm_default(FieldType::Date, "  "), std::string(""));
    CHECK_EQ(norm_default(FieldType::Time, "1:30pm"), std::string("13:30"));
    CHECK_EQ(norm_default(FieldType::Number, "1,000"), std::string("1000"));
    CHECK_EQ(norm_default(FieldType::Number, "x"), std::string("<error>"));
    CHECK_EQ(norm_default(FieldType::Text, "today"), std::string("today"));
    CHECK_EQ(norm_default(FieldType::Radio, "med"), std::string("Medium"));
    CHECK_EQ(norm_default(FieldType::Category, "high; other"), std::string("High;other"));
    CHECK_EQ(norm_default(FieldType::Check, "yes"), std::string("1"));
    CHECK_EQ(norm_default(FieldType::Note, "a\r\nb"), std::string("a\nb"));

    Database db = make_sample_database();
    const std::string without = db.to_json();
    CHECK(without.find("\"default\"") == std::string::npos); // 使わなければファイルの中身は以前と同じ
    auto field = [&](const char *name) -> Field & { return *db.field_by_id(db.field_by_name(name)->id); };
    field("Published").default_value = "+1";
    field("Genre").default_value = "Essay;Poetry";
    field("Price").default_value = "500";
    field("Price").decimals = 2;
    field("Read").default_value = "1";
    field("Rating").default_value = "★★★";
    const int time = db.add_field("At", FieldType::Time).id;
    db.field_by_id(time)->default_value = "now";

    std::string today, tomorrow, before = now_time_string();
    const int id = db.add_record_with_defaults();
    CHECK(normalize_value(field("Published"), "+1", tomorrow));
    auto get = [&](int record, const char *name) { return db.value(*db.record_by_id(record), field(name).id); };
    CHECK_EQ(get(id, "Published"), tomorrow);
    CHECK_EQ(get(id, "Genre"), std::string("Essay;Poetry"));
    CHECK_EQ(get(id, "Price"), std::string("500.00"));
    CHECK_EQ(get(id, "Read"), std::string("1"));
    CHECK_EQ(get(id, "Rating"), std::string("★★★"));
    CHECK(get(id, "At") == before || get(id, "At") == now_time_string());
    CHECK_EQ(db.record_by_id(id)->values.size(), size_t(6)); // 初期値のない項目は空
    // 取り込みや、初期値を使わない追加には入らない
    CHECK(db.record_by_id(db.add_record().id)->values.empty());

    // 追加を取り消して、やり直すと初期値も戻る
    UndoHistory h;
    UndoHistory::Step step;
    const int second = db.add_record_with_defaults();
    h.note_added(second);
    CHECK(h.last_is_add(second));
    CHECK(!h.last_is_add(id));
    h.note_change(db, second, field("Title").id, "x");
    db.set_raw(*db.record_by_id(second), field("Title").id, "x");
    CHECK(!h.last_is_add(second));
    CHECK(h.undo(db, step));
    CHECK(h.last_is_add(second));
    h.note_drop_blank(db, second); // 何も入力していないので取り消す
    CHECK(db.remove_record(second));
    CHECK(h.redo(db, step));
    CHECK_EQ(get(second, "Genre"), std::string("Essay;Poetry"));
    CHECK_EQ(get(second, "Title"), std::string(""));
    CHECK(h.redo(db, step));
    CHECK_EQ(get(second, "Title"), std::string("x"));

    // 選択肢から消えた初期値は使わない。戻せばまた使う
    field("Rating").options = {"A", "B"};
    CHECK_EQ(initial_value(field("Rating")), std::string(""));
    field("Rating").options = {"★★★"};
    CHECK_EQ(initial_value(field("Rating")), std::string("★★★"));

    // 保存して読み直しても残る (どちらの形式でも)
    for (FileFormat format : {FileFormat::Json, FileFormat::Indexed}) {
        const std::string path = temp_path();
        std::string err;
        Database copy;
        CHECK(copy.from_json(db.to_json(), &err));
        {
            DbStorage st;
            CHECK(st.create(path, copy, format, &err));
            CHECK(!st.has_changes(copy));
            copy.fields[0].default_value = "New \"book\"";
            CHECK(st.has_changes(copy));
            CHECK(st.save(copy, &err));
        }
        DbStorage st;
        Database back;
        CHECK(st.open(path, back, &err));
        for (size_t i = 0; i < db.fields.size(); ++i)
            CHECK_EQ(back.fields[i].default_value, i ? db.fields[i].default_value : std::string("New \"book\""));
        const int added = back.add_record_with_defaults();
        CHECK(st.save(back, &err));
        CHECK_EQ(back.value(*back.record_by_id(added), back.fields[0].id), std::string("New \"book\""));
        st.close();
        std::remove(path.c_str());
    }

    // 型の変更: 新しい型で読めれば変換し、読めなければ消す
    auto convert = [](FieldType from, const std::string &value, FieldType to, bool expect_ok) {
        Field f;
        f.type = to;
        f.default_value = value;
        f.options = {"High", "Low"};
        CHECK_EQ(convert_default(f, from), expect_ok);
        return f.default_value;
    };
    CHECK_EQ(convert(FieldType::Date, "today", FieldType::Text, false), std::string(""));
    CHECK_EQ(convert(FieldType::Date, "+7", FieldType::Number, false), std::string(""));
    CHECK_EQ(convert(FieldType::Date, "2026-01-02", FieldType::Text, true), std::string("2026-01-02"));
    CHECK_EQ(convert(FieldType::Text, "today", FieldType::Date, true), std::string("today"));
    CHECK_EQ(convert(FieldType::Text, "abc", FieldType::Number, false), std::string(""));
    CHECK_EQ(convert(FieldType::Text, "high", FieldType::Radio, true), std::string("High"));
    CHECK_EQ(convert(FieldType::Text, "", FieldType::Number, true), std::string(""));
}

static std::string group_dump(const Database &db, const Totals &t, int group_field)
{
    std::string out;
    const Field &by = *db.field_by_id(group_field);
    for (const TotalRow &g : t.groups) {
        out += group_key_text(by, g.key) + ":" + std::to_string(g.records);
        for (size_t i = 0; i < g.fields.size(); ++i)
            out += "/" + total_sum_text(*db.field_by_id(t.field_ids[i]), g.fields[i]);
        out += " ";
    }
    return out;
}

static void test_totals()
{
    Database db = make_sample_database();
    const int genre = db.field_by_name("Genre")->id, price = db.field_by_name("Price")->id;
    const int date = db.field_by_name("Published")->id, read = db.field_by_name("Read")->id;
    const int rating = db.field_by_name("Rating")->id, author = db.field_by_name("Author")->id;
    const Field &pf = *db.field_by_id(price);
    const Field &df = *db.field_by_id(date);
    Totals t;
    CHECK(compute_totals(db, db.record_ids(), {price, date, read}, {}, t));
    CHECK_EQ(t.all.records, size_t(8));
    CHECK(t.groups.empty());
    CHECK_EQ(t.all.fields[0].count, size_t(8));
    CHECK_EQ(total_sum_text(pf, t.all.fields[0]), std::string("5230"));
    CHECK_EQ(total_average_text(pf, t.all.fields[0]), std::string("653.75"));
    CHECK_EQ(total_min_text(pf, t.all.fields[0]), std::string("380"));
    CHECK_EQ(total_max_text(pf, t.all.fields[0]), std::string("1200"));
    CHECK_EQ(total_sum_text(df, t.all.fields[1]), std::string(""));
    CHECK_EQ(total_min_text(df, t.all.fields[1]), std::string("1580-03-01"));
    CHECK_EQ(total_max_text(df, t.all.fields[1]), std::string("1925-04-10"));
    CHECK_EQ(t.all.fields[2].count, size_t(5)); // チェック済みの件数
    CHECK_EQ(total_min_text(*db.field_by_id(read), t.all.fields[2]), std::string(""));
    CHECK_EQ(total_max_text(*db.field_by_id(read), t.all.fields[2]), std::string(""));

    // 候補の順に並び、2 つのカテゴリを持つレコードは両方に入る
    CHECK(compute_totals(db, db.record_ids(), {price}, {genre, GroupUnit::Value}, t));
    CHECK_EQ(group_dump(db, t, genre), std::string("Novel:5/2530 Essay:2/1800 Poetry:1/900 Children:1/520 "));
    CHECK_EQ(t.all.records, size_t(8));
    CHECK_EQ(total_sum_text(pf, t.all.fields[0]), std::string("5230"));
    // 選択肢の順。値なしは最後
    CHECK(compute_totals(db, db.record_ids(), {price}, {rating, GroupUnit::Value}, t));
    CHECK_EQ(group_dump(db, t, rating), std::string("★★★:2/1580 ★★★★:2/1180 ★★★★★:2/970 (blank):2/1500 "));
    CHECK(compute_totals(db, db.record_ids(), {}, {read, GroupUnit::Value}, t));
    CHECK_EQ(group_dump(db, t, read), std::string("Yes:5 No:3 "));

    // ビューの抽出結果だけを対象にする
    CHECK(compute_totals(db, db.view_record_ids(db.views[1]), {price}, {author, GroupUnit::Value}, t));
    CHECK_EQ(total_sum_text(pf, t.all.fields[0]), std::string("2700"));
    CHECK_EQ(t.groups.size(), size_t(3));
    CHECK_EQ(t.groups[0].key, std::string("Henry David Thoreau"));

    // 日付の月ごと・年ごと。日付なしは最後
    db.set_raw(*db.record_by_id(db.record_ids()[1]), date, "1903-08-20");
    db.set_raw(*db.record_by_id(db.record_ids()[2]), date, "1903-07-31");
    db.set_raw(*db.record_by_id(db.record_ids()[3]), date, "");
    const std::vector<int> four(db.record_ids().begin(), db.record_ids().begin() + 4);
    CHECK(compute_totals(db, four, {price}, {date, GroupUnit::Month}, t));
    CHECK_EQ(group_dump(db, t, date), std::string("1903-07:1/520 1903-08:2/1230 (blank):1/900 "));
    CHECK(compute_totals(db, four, {price}, {date, GroupUnit::Year}, t));
    CHECK_EQ(group_dump(db, t, date), std::string("1903:3/1750 (blank):1/900 "));
    CHECK(compute_totals(db, four, {price}, {date, GroupUnit::Value}, t));
    CHECK_EQ(t.groups.size(), size_t(4));

    // 表記の違い (大文字小文字・全角半角) は 1 つにまとめる。同じレコードは 1 回だけ数える
    db.set_raw(*db.record_by_id(four[0]), author, "ABC");
    db.set_raw(*db.record_by_id(four[1]), author, "abc");
    db.set_raw(*db.record_by_id(four[2]), author, "ＡＢＣ");
    db.set_raw(*db.record_by_id(four[3]), author, "");
    CHECK(compute_totals(db, four, {price}, {author, GroupUnit::Value}, t));
    CHECK_EQ(group_dump(db, t, author), std::string("ABC:3/1750 (blank):1/900 "));
    db.set_raw(*db.record_by_id(four[0]), genre, "novel;ｎｏｖｅｌ;Zine");
    db.set_raw(*db.record_by_id(four[3]), genre, "");
    CHECK(compute_totals(db, four, {price}, {genre, GroupUnit::Value}, t));
    CHECK_EQ(group_dump(db, t, genre), std::string("Novel:3/1750 Children:1/520 Zine:1/780 (blank):1/900 "));

    // 小数: 二進の誤差を見せない。空の値は件数にも平均にも入れない
    auto set_prices = [&](std::vector<std::string> v) {
        for (size_t i = 0; i < v.size(); ++i) db.set_raw(*db.record_by_id(four[i]), price, v[i]);
        CHECK(compute_totals(db, four, {price}, {}, t));
    };
    set_prices({"0.1", "0.2", "", "0.15"});
    CHECK_EQ(t.all.records, size_t(4));
    CHECK_EQ(t.all.fields[0].count, size_t(3));
    CHECK_EQ(total_sum_text(pf, t.all.fields[0]), std::string("0.45"));
    CHECK_EQ(total_average_text(pf, t.all.fields[0]), std::string("0.15"));
    set_prices({"-5", "-7.25", "", "?"}); // 数値として読めない値は数えない
    CHECK_EQ(t.all.fields[0].count, size_t(2));
    CHECK_EQ(total_sum_text(pf, t.all.fields[0]), std::string("-12.25"));
    CHECK_EQ(total_min_text(pf, t.all.fields[0]), std::string("-7.25"));
    CHECK_EQ(total_max_text(pf, t.all.fields[0]), std::string("-5"));
    set_prices({"1.5e-12", "1e-12", "", ""});
    CHECK_EQ(total_sum_text(pf, t.all.fields[0]), std::string("2.5e-12"));
    set_prices({"1e+300", "1e+300", "", ""});
    CHECK_EQ(total_sum_text(pf, t.all.fields[0]), std::string("2e+300"));
    db.field_by_id(price)->decimals = 1;
    set_prices({"10", "20", "", ""});
    CHECK_EQ(total_sum_text(pf, t.all.fields[0]), std::string("30.0"));
    CHECK_EQ(total_average_text(pf, t.all.fields[0]), std::string("15.00"));
    CHECK_EQ(total_max_text(pf, t.all.fields[0]), std::string("20.0"));
    set_prices({"", "", "", ""});
    CHECK_EQ(t.all.fields[0].count, size_t(0));
    for (auto text : {total_sum_text, total_average_text, total_min_text, total_max_text})
        CHECK_EQ(text(pf, t.all.fields[0]), std::string(""));

    // レコードなし・ないフィールド
    CHECK(compute_totals(db, {}, {price, 9999}, {genre, GroupUnit::Value}, t));
    CHECK_EQ(t.all.records, size_t(0));
    CHECK_EQ(t.field_ids.size(), size_t(1));
    CHECK(t.groups.empty());
}

static void test_totals_large()
{
    // ファイルから読む (メモリに載せない) ときも同じ結果になり、途中で中断できる
    std::string err;
    const std::string path = temp_path();
    Database db = make_empty_database("Totals");
    const int name = db.fields[0].id;
    const int amount = db.add_field("Amount", FieldType::Number).id;
    const int n = 20000;
    for (int i = 0; i < n; ++i) {
        const Record &r = db.add_record();
        db.set_raw(r, name, "g" + std::to_string(i % 7));
        db.set_raw(r, amount, std::to_string(i) + ".01");
    }
    DbStorage st;
    CHECK(st.create(path, db, FileFormat::Indexed, &err));
    Totals t;
    CHECK(compute_totals(db, db.record_ids(), {amount}, {name, GroupUnit::Value}, t));
    CHECK_EQ(t.all.records, size_t(n));
    CHECK_EQ(total_sum_text(*db.field_by_id(amount), t.all.fields[0]), std::string("199990200.00"));
    CHECK_EQ(t.groups.size(), size_t(7));
    size_t records = 0;
    for (const TotalRow &g : t.groups) records += g.records;
    CHECK_EQ(records, size_t(n));
    CHECK(db.cached_records() <= db.cache_limit);

    int calls = 0;
    db.progress_hook = [&](uint64_t, uint64_t, bool) { return ++calls < 3; };
    CHECK(!compute_totals(db, db.record_ids(), {amount}, {}, t));
    CHECK(db.cancelled());
    CHECK_EQ(t.groups.size(), size_t(7)); // 前の結果のまま
    st.close();
    std::remove(path.c_str());
}

int main()
{
    test_normalize();
    test_strings();
    test_json_roundtrip();
    test_filters();
    test_sort_and_views();
    test_records_and_fields();
    test_rename_field();
    test_form();
    test_clip();
    test_save_load();
    test_csv();
    test_sort_key();
    test_storage();
    test_storage_large();
    test_view_cache();
    test_view_cache_date();
    test_csv_stream();
    test_csv_update();
    test_cancel();
    test_undo();
    test_undo_random();
    test_trash();
    test_backup();
    test_backup_hook();
    test_defaults();
    test_totals();
    test_totals_large();
    test_storage_json_compat();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
