// SPDX-License-Identifier: MIT
// データモデルの単体テスト (LVGL 不要)。tests/run_tests.sh で実行する。
#include "database.hpp"
#include "filter.hpp"
#include "json.hpp"

#include <cstdio>
#include <cstdlib>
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
        Record &rec = jp.add_record();
        rec.values[city_id] = r[0];
        rec.values[memo_id] = r[1];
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
    const int id = db.records[0].id;
    const int copy = db.duplicate_record(id);
    CHECK(copy > 0 && copy != id);
    CHECK_EQ(db.records.size(), size_t(9));
    CHECK(db.remove_record(copy));
    CHECK_EQ(db.records.size(), size_t(8));
    const int author = db.field_by_name("Author")->id;
    db.remove_field(author);
    CHECK(db.field_by_name("Author") == nullptr);
    for (const auto &v : db.views)
        for (const auto &c : v.columns) CHECK(c.field_id != author);
    CHECK(db.records[0].values.count(author) == 0);
    const int first = db.fields[0].id;
    CHECK(db.move_field(first, 1));
    CHECK_EQ(db.fields[1].id, first);
    CHECK(!db.move_field(db.fields.back().id, 1));
}

static void test_clip()
{
    Database db = make_sample_database();
    std::string text = db.render_clip(db.clips[0], db.records[0]);
    CHECK_EQ(text, std::string("Jack London. The Call of the Wild (1903-08-01)\nGenre: Novel  Price: 780"));
    Clip c{"x", "[[Title] [Unknown] [Title]"};
    CHECK_EQ(db.render_clip(c, db.records[1]), std::string("[Title] [Unknown] White Fang"));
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
    CHECK_EQ(back.records.size(), size_t(8));
    CHECK_EQ(back.field_by_name("Rating")->options.size(), size_t(5));
    Record &r = back.add_record();
    CHECK(r.id > db.records.back().id);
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
    CHECK_EQ(copy.value(copy.records[0], copy.field_by_name("Notes")->id),
             db.value(db.records[0], db.field_by_name("Notes")->id));
    CHECK(!copy.views.empty());
    // 既存 DB への追加取り込みは名前でフィールドを対応づける
    const size_t fields_before = db.fields.size();
    CHECK_EQ(db.import_csv_text("Title,Author,New field\nThe Jungle Book,Rudyard Kipling,abc\n", &err), 1);
    CHECK_EQ(db.fields.size(), fields_before + 1);
    CHECK_EQ(db.value(db.records.back(), db.field_by_name("Author")->id), std::string("Rudyard Kipling"));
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

int main()
{
    test_normalize();
    test_strings();
    test_json_roundtrip();
    test_filters();
    test_sort_and_views();
    test_records_and_fields();
    test_form();
    test_clip();
    test_save_load();
    test_csv();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
