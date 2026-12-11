// The engine's own tests, carried over from the Rust's: scoring, cell widths, the colours, the
// YAML reader and the paths.
#include "../src/internal.h"
#include "check.h"

#include <string.h>

static bool text_is(const struct buf *b, const char *want) {
    return str_eq(fzt_str(b), str_from(want));
}

static int64_t score_of(const char *text, const char *query) {
    struct fzt_fuzzy f = fzt_fuzzy_match(str_from(text), str_from(query));
    int64_t score = f.found ? f.score : -1;
    fzt_fuzzy_drop(&f);
    return score;
}

static void scores_as_documented(void) {
    // r at 0 (+2, as the cursor starts just before it, +3), e and p consecutive (+2 each).
    CHECK(score_of("reply", "rep") == 9);
    CHECK(score_of("reply", "x") == -1);
    // A typed hyphen matches a space.
    CHECK(score_of("string lab", "string-lab") == score_of("string lab", "string lab"));
}

// The characters of text a query matched, as the highlights take them.
static bool indices_are(const char *text, const char *query, const size_t *want, size_t n, int64_t score) {
    struct fzt_fuzzy f = fzt_fuzzy_match(str_from(text), str_from(query));
    bool ok = f.found && f.score == score && f.indices.len == n;
    for (size_t i = 0; ok && i < n; i++) ok = f.indices.items[i] == want[i];
    fzt_fuzzy_drop(&f);
    return ok;
}

// Case from ix/uniseg: every script with case, not only Latin, Greek and Cyrillic.
static void matches_other_scripts(void) {
    CHECK(score_of("ΑΘΗΝΑ", "αθη") == score_of("αθηνα", "αθη"));
    CHECK(score_of("αθηνα", "ΑΘΗ") == score_of("αθηνα", "αθη"));
    CHECK(score_of("Привет мир", "ПРИВ") == 9 + 2);
    CHECK(score_of("Привет мир", "мир") > 0);
    // Armenian, Georgian Mtavruli and Cherokee, which fzt's own table left alone.
    CHECK(score_of("ԵՐԵՎԱՆ", "երեվ") == score_of("երեվան", "երեվ"));
    CHECK(score_of("ᲗᲑᲘᲚᲘᲡᲘ", "თბი") == score_of("თბილისი", "თბი"));
    CHECK(score_of("ᏣᎳᎩ", "ꮳꮃꭹ") == score_of("ꮳꮃꭹ", "ꮳꮃꭹ"));
    // A capital sigma lowers to σ one character at a time, at a word's end too.
    CHECK(score_of("ΟΔΟΣ", "οδοσ") == score_of("οδοσ", "οδοσ"));
    CHECK(score_of("ΟΔΟΣ", "οδος") == -1);
    // ß lowers to itself; ẞ lowers to ß.
    CHECK(score_of("STRAẞE", "straße") == score_of("straße", "straße"));
    CHECK(score_of("Straße", "strasse") == -1);
}

// İ lowers to two characters (i and U+0307): the highlights stay on the text's own characters,
// and the score is the one a plain i gets.
static void one_to_many_keeps_positions(void) {
    static const size_t first_three[] = {0, 1, 2};
    CHECK(indices_are("İstanbul", "ist", first_three, 3, 9));
    CHECK(indices_are("istanbul", "ist", first_three, 3, 9));
    CHECK(indices_are("İstanbul", "İST", first_three, 3, 9));
    static const size_t after[] = {3, 4};
    CHECK(indices_are("xİİab", "ab", after, 2, 3));
    static const size_t across[] = {1, 2, 3};
    CHECK(indices_are("xİİab", "iia", across, 3, 5));
    // Multi-byte characters before a match leave its positions as characters, not bytes.
    static const size_t nic[] = {1, 2, 3};
    CHECK(indices_are("ÜNÏCODE", "nïc", nic, 3, 5));
    static const size_t mir[] = {7, 8, 9};
    CHECK(indices_are("Привет МИР", "мир", mir, 3, 8));
}

static void folds_as_go_equal_fold(void) {
    CHECK(fzt_equal_fold(STR("Привет"), STR("пРИВЕТ")));
    CHECK(fzt_equal_fold(STR("ԵՐԵՎԱՆ"), STR("երեվան")));
    CHECK(fzt_equal_fold(STR("ß"), STR("ẞ")));
    CHECK(fzt_equal_fold(STR("\u212a"), STR("k")));
    CHECK(fzt_equal_fold(STR("ſ"), STR("S")));
    CHECK(fzt_equal_fold(STR("σ"), STR("ς")));
    CHECK(fzt_equal_fold(STR("Σ"), STR("ς")));
    // Character by character: ß is not ss, though its upper case is SS.
    CHECK(!fzt_equal_fold(STR("ß"), STR("ss")));
    CHECK(!fzt_equal_fold(STR("STRASSE"), STR("straße")));
    CHECK(!fzt_equal_fold(STR("ab"), STR("abc")));
    CHECK(!fzt_equal_fold(STR("a"), STR("b")));
    // A cut character is U+FFFD on both sides, as Go reads it.
    CHECK(fzt_equal_fold(STR("\xc3"), STR("\xc3")));
    CHECK(!fzt_equal_fold(STR("\xc3"), STR("a")));
    bool quick = false;
    CHECK(fzt_parse_quick(STR(" TRUE "), &quick) && quick);
    CHECK(fzt_parse_quick(STR("No"), &quick) && !quick);
    CHECK(!fzt_parse_quick(STR("maybe"), &quick));
}

static void name_outranks_description(void) {
    struct fzt_score a = {.name = 1};
    struct fzt_score b = {.desc = 50, .ancestor = 50};
    CHECK(fzt_score_compare(b, a) < 0);
}

// Widths the Go fzt gets from uniseg for these strings (from a Go run of uniseg.StringWidth).
static void widths_as_uniseg_measures_them(void) {
    static const struct {
        const char *s;
        size_t w;
    } cases[] = {
        {"", 0},
        {"abc", 3},
        {"Ünïcode", 7},
        {"🎵", 2},
        {"emoji 🎵 song", 13},
        {"👍🏽", 2},
        {"👨‍👩‍👧", 2},
        {"🇺🇸", 2},
        {"©", 1},
        {"©\uFE0F", 2},
        {"⌚\uFE0E", 1},
        {"日本", 4},
        {"e\u0301", 1},
        {"\uF054", 1},
        {"\U000F024B", 1},
        {"한국", 4},
        {"\t", 0},
        {"⸺", 3},
        {"…", 1},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        if (fzt_width(str_from(cases[i].s)) != cases[i].w) {
            fprintf(stderr, "width of %s\n", cases[i].s);
            CHECK(false);
        }
    }
}

static void clusters_keep_joined_emoji_whole(void) {
    static const struct {
        const char *cluster;
        size_t width;
    } want[] = {{"a", 1}, {"👨‍👩‍👧", 2}, {"e\u0301", 1}, {"🇺🇸", 2}, {"🇫🇷", 2}};
    str s = STR("a👨‍👩‍👧e\u0301🇺🇸🇫🇷");
    int32_t state = -1;
    size_t n = 0;
    while (s.len > 0) {
        struct uniseg_cluster c = uniseg_first_grapheme_cluster(s, state);
        CHECK(n < 5);
        if (n < 5) {
            CHECK(str_eq(c.cluster, str_from(want[n].cluster)));
            CHECK(c.width == want[n].width);
        }
        n++;
        s = c.rest;
        state = c.state;
    }
    CHECK(n == 5);
}

static bool rgb_is(struct fzt_rgb c, uint8_t r, uint8_t g, uint8_t b) {
    return c.r == r && c.g == g && c.b == b;
}

static void xterm_palette_matches_tcell(void) {
    // tcell's table: 16 is black, 21 blue, 236 #303030, 255 #eeeeee.
    CHECK(rgb_is(fzt_xterm_rgb(16), 0, 0, 0));
    CHECK(rgb_is(fzt_xterm_rgb(21), 0, 0, 0xff));
    CHECK(rgb_is(fzt_xterm_rgb(196), 0xff, 0, 0));
    CHECK(rgb_is(fzt_xterm_rgb(100), 0x87, 0x87, 0));
    CHECK(rgb_is(fzt_xterm_rgb(244), 0x80, 0x80, 0x80));
    CHECK(rgb_is(fzt_xterm_rgb(7), 0xc0, 0xc0, 0xc0));
    CHECK(rgb_is(fzt_xterm_rgb(236), 0x30, 0x30, 0x30));
    CHECK(rgb_is(fzt_xterm_rgb(255), 0xee, 0xee, 0xee));
    CHECK(rgb_is(fzt_color_to_rgb(FZT_PROMPT_SURFACE_BG), 0x30, 0x30, 0x30));
    CHECK(rgb_is(fzt_color_to_rgb(FZT_SELECTION_BG), 0x89, 0xb4, 0xfa));
    CHECK(rgb_is(fzt_color_to_rgb(FZT_UNDER_POPUP_FG), 0x58, 0x5b, 0x70));
    struct fzt_rgb text = FZT_TEXT_FG_RGB;
    CHECK(rgb_is(fzt_color_to_rgb(FZT_COLOR_DEFAULT), text.r, text.g, text.b));
}

// A menu read, or false with its error.
static bool load(const char *yaml, struct fzt_items *items) {
    struct error err;
    return fzt_load_yaml(str_from(yaml), items, &err) == status_ok;
}

static void reads_a_tree(void) {
    struct fzt_items items = {0};
    CHECK(load("- name: radio\n  description: Radios\n  children:\n    - {name: ambient, action: radio-random}\n"
               "- name: search\n  url: https://x\n",
               &items));
    CHECK(items.len == 3);
    if (items.len == 3) {
        CHECK(items.items[0].children.len == 1 && items.items[0].children.items[0] == 1);
        CHECK(items.items[1].parent_idx == 0);
        CHECK(text_is(&items.items[1].path, "radio \u203a ambient"));
        CHECK(fzt_item_action_is(&items.items[2], STR("url")));
    }
    fzt_items_drop(&items);
}

static void spells_values_as_yaml_v3_does(void) {
    struct fzt_items items = {0};
    CHECK(load("- name: 0x1F\n  children:\n    - name: 0x1F\n    - name: 1e6\n    - name: True\n", &items));
    CHECK(items.len == 4);
    if (items.len == 4) {
        CHECK(text_is(&items.items[0].fields.items[0], "0x1F"));
        CHECK(text_is(&items.items[1].fields.items[0], "31"));
        CHECK(text_is(&items.items[2].fields.items[0], "1e+06"));
        CHECK(text_is(&items.items[3].fields.items[0], "true"));
    }
    fzt_items_drop(&items);
}

static void formats_floats_as_go(void) {
    static const struct {
        double f;
        const char *want;
    } cases[] = {{1000.0, "1000"}, {1.5, "1.5"}, {0.00001, "1e-05"}, {123456.0, "123456"}, {1234567.0, "1.234567e+06"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        struct buf out = {0};
        fzt_format_float(&out, cases[i].f);
        if (!text_is(&out, cases[i].want)) {
            fprintf(stderr, "format_float: got %.*s, want %s\n", (int)out.len, fzt_str(&out).ptr, cases[i].want);
            CHECK(false);
        }
        fzt_text_drop(&out);
    }
}

// What the Go fzt answers for each `children` value, recorded from it: accepted (a folder, or a
// leaf for null) or refused (a string, which would name a file).
static void children_values_as_go_answers(void) {
    static const struct {
        const char *value;
        bool accepted;
    } cases[] = {
        {"3", true},
        {"-3", true},
        {"0x1F", true},
        {"0o17", true},
        {"1_000", true},
        {"1.5", true},
        {".5", true},
        {"1e3", true},
        {"true", true},
        {"False", true},
        {"yes", false},
        {"no", false},
        {"on", false},
        {"~", true},
        {"null", true},
        {"", true},
        {"''", false},
        {"\"3\"", false},
        {"!!str 3", false},
        {"abc", false},
        {"2001-12-14", true},
        {"2001-2-3", true},
        {"2001-13-01", false},
        {"2001-02-29", false},
        {"2000-02-29", true},
        {"2001-12-14T21:59:43.10Z", true},
        {"2001-12-14t21:59:43.10-05:00", true},
        {"2001-12-14 21:59:43.10", true},
        {"2001-12-14 21:59:43.10 -5", false},
        {"2001-12-14T21:59:43Z", true},
        {"2001-12-14T24:00:00Z", false},
        {"2001-12-14T21:59:43+25:00", false},
        {"2001-12-14T1:2:3Z", true},
        {"2001-12-14x", false},
        {"20011-12-14", false},
        {"200-12-14", false},
        {"2001-12-14T21:59:43", false},
        {"2001-12-14 21:59", false},
        {"2001-1-1 1:1:1,5", true},
        {".inf", true},
        {"-.inf", true},
        {".nan", true},
        {"+12", true},
        {"0b101", true},
        {"9223372036854775808", true},
        {"18446744073709551616", true},
        {"{}", true},
        {"[]", true},
        {"{a: 1}", true},
        {"!!int 3", true},
        {"2001-12-14T21:59:43.1234567890123Z", true},
        {"1:20", false},
        {"0777", true},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        struct buf menu = fzt_text(STR("- name: x\n  children: "));
        fzt_add(&menu, str_from(cases[i].value));
        struct fzt_items items = {0};
        struct error err;
        bool ok = fzt_load_yaml(fzt_str(&menu), &items, &err) == status_ok;
        if (ok != cases[i].accepted) {
            fprintf(stderr, "children: %s: %s\n", cases[i].value, ok ? "accepted" : error_text(&err).ptr);
            CHECK(false);
        }
        fzt_items_drop(&items);
        fzt_text_drop(&menu);
    }
}

static void a_bad_menu_is_an_error(void) {
    struct fzt_items items = {0};
    CHECK(!load("name: x", &items));
    fzt_items_drop(&items);
    // A tag comes back from libyaml longer than it was typed (`!!str` is tag:yaml.org,2002:str):
    // in a menu shorter than that it is still read whole, so these children are a string.
    CHECK(!load("- children: !!str 3", &items));
    fzt_items_drop(&items);
    CHECK(!load("- [a]", &items));
    fzt_items_drop(&items);
    CHECK(load("", &items));
    CHECK(items.len == 0);
    fzt_items_drop(&items);
}

static bool parts_are(const struct fzt_strings *got, const char *const *want, size_t n) {
    if (got->len != n) return false;
    for (size_t i = 0; i < n; i++) {
        if (!str_eq(fzt_str(&got->items[i]), str_from(want[i]))) return false;
    }
    return true;
}

static void split_path_both(void) {
    static const struct {
        const char *path;
        bool windows;
        const char *want[3];
        size_t n;
    } cases[] = {
        {"D:\\repos\\my-homepage", true, {"D:", "repos", "my-homepage"}, 3},
        {"D:\\", true, {"D:"}, 1},
        {"D:", true, {"D:"}, 1},
        {"repos\\x", true, {"repos", "x"}, 2},
        {"\\\\host\\share\\a", true, {"\\\\host\\share", "a"}, 2},
        {"/home/user", false, {"/", "home", "user"}, 3},
        {"/", false, {"/"}, 1},
        {"a/b", false, {"/", "a", "b"}, 3},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        struct fzt_strings got = {0};
        fzt_split_path_os(str_from(cases[i].path), cases[i].windows, &got);
        if (!parts_are(&got, cases[i].want, cases[i].n)) {
            fprintf(stderr, "split_path_os(%s)\n", cases[i].path);
            CHECK(false);
        }
        fzt_strings_drop(&got);
    }
}

int main(void) {
    size_t live = alloc_live();
    scores_as_documented();
    matches_other_scripts();
    one_to_many_keeps_positions();
    folds_as_go_equal_fold();
    name_outranks_description();
    widths_as_uniseg_measures_them();
    clusters_keep_joined_emoji_whole();
    xterm_palette_matches_tcell();
    reads_a_tree();
    spells_values_as_yaml_v3_does();
    formats_floats_as_go();
    children_values_as_go_answers();
    a_bad_menu_is_an_error();
    split_path_both();
    CHECK(alloc_live() == live);
    return check_end("engine_test");
}
