// SPDX-License-Identifier: MIT
// データモデルの単体テスト (LVGL 不要)。tests/run_tests.sh で実行する。
#include "database.hpp"
#include "filter.hpp"
#include "json.hpp"
#include "storage.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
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
    test_cancel();
    test_storage_json_compat();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
