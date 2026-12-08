// The host session: a menu opened from YAML, keys in, frames and picks out, and the frame's JSON.
#include "../src/internal.h"
#include "check.h"

static const char menu[] = "- {name: radio, children: [{name: ambient, action: a}]}\n- {name: search, action: s}\n";

static void key(struct fzt_host *h, const char *name, const char *ch, struct fzt_host_frame *f) {
    struct fzt_key_event ev = {0};
    fzt_set(&ev.key, str_from(name));
    fzt_set(&ev.ch, str_from(ch));
    struct error err;
    CHECK(fzt_host_key(h, &ev, f, &err) == status_ok);
    fzt_text_drop(&ev.key);
    fzt_text_drop(&ev.ch);
}

static bool contains(const struct buf *b, const char *want) {
    return str_find(fzt_str(b), str_from(want)) < b->len;
}

static void opens_types_and_picks(void) {
    struct fzt_host_options opts = {.width = 40, .height = 10, .border = true};
    fzt_set(&opts.title, STR("t"));
    struct fzt_host h;
    struct fzt_host_frame f = {0};
    struct error err;
    CHECK(fzt_host_open(&h, STR(menu), &opts, STR("v1.2.3"), &f, &err) == status_ok);
    // radio, search and the palette's folder.
    CHECK(f.rows.len == 3);
    CHECK(!f.has_result);

    struct buf json = {0};
    fzt_host_frame_json(&f, &json);
    fprintf(stderr, "%.*s\n", (int)json.len, fzt_str(&json).ptr);
    CHECK(str_starts_with(fzt_str(&json), STR("{\"rows\":[{\"name\":\"radio\",\"description\":\"\",\"depth\":0,"
                                               "\"isFolder\":true,\"isSelected\":true,\"isTopMatch\":false,"
                                               "\"nameMatchIndices\":null,\"descMatchIndices\":null,\"tags\":null,"
                                               "\"matchedTags\":null,\"keys\":null,\"checkbox\":false,\"ticked\":false}")));
    CHECK(contains(&json, "\"prompt\":{\"mode\":\"search\",\"icon\":\"\",\"scopePath\":null,\"query\":\"\""));
    CHECK(contains(&json, "\"ui\":{\"title\":\"t\",\"titlePos\":\"\",\"label\":\"\",\"border\":true,"));
    CHECK(!contains(&json, "\"result\""));

    key(&h, "char", "s", &f);
    key(&h, "char", "e", &f);
    CHECK(str_eq(fzt_str(&f.prompt.query), STR("se")));
    key(&h, "enter", "", &f);
    CHECK(f.has_result);
    CHECK(str_eq(fzt_str(&f.result.kind), STR("select")));
    CHECK(str_eq(fzt_str(&f.result.action), STR("s")));
    CHECK(str_eq(fzt_str(&f.result.name), STR("search")));
    fzt_set(&json, STR(""));
    fzt_host_frame_json(&f, &json);
    CHECK(contains(&json, "\"result\":{\"kind\":\"select\",\"action\":\"s\",\"name\":\"search\"}}"));
    fzt_text_drop(&json);

    struct fzt_key_event bad = {0};
    fzt_set(&bad.key, STR("nope"));
    CHECK(fzt_host_key(&h, &bad, &f, &err) == status_failed);
    CHECK(str_eq(error_text(&err), STR("unknown key \"nope\"")));
    fzt_set(&bad.key, STR("char"));
    fzt_set(&bad.ch, STR("ab"));
    CHECK(fzt_host_key(&h, &bad, &f, &err) == status_failed);
    CHECK(str_eq(error_text(&err), STR("char key needs one character, got \"ab\"")));
    fzt_text_drop(&bad.key);
    fzt_text_drop(&bad.ch);

    key(&h, "esc", "", &f);
    key(&h, "esc", "", &f);
    fzt_host_frame_drop(&f);
    fzt_host_drop(&h);
    fzt_host_options_drop(&opts);
}

static void the_palette_names_the_version(void) {
    struct fzt_host_options opts = {.width = 40, .height = 12};
    struct fzt_host h;
    struct fzt_host_frame f = {0};
    struct error err;
    CHECK(fzt_host_open(&h, STR(menu), &opts, STR("v1.2.3"), &f, &err) == status_ok);
    key(&h, "char", "v", &f);
    key(&h, "char", "e", &f);
    key(&h, "char", "r", &f);
    bool named = false;
    for (size_t i = 0; i < f.rows.len; i++) {
        if (str_eq(fzt_str(&f.rows.items[i].description), STR("fzt v1.2.3"))) named = true;
    }
    CHECK(named);
    fzt_host_frame_drop(&f);
    fzt_host_drop(&h);
    fzt_host_options_drop(&opts);
}

static void a_bad_menu_is_an_error(void) {
    struct fzt_host_options opts = {.width = 40, .height = 10};
    struct fzt_host h;
    struct fzt_host_frame f = {0};
    struct error err;
    CHECK(fzt_host_open(&h, STR("name: x"), &opts, STR("v"), &f, &err) == status_failed);
    CHECK(str_starts_with(error_text(&err), STR("loading menu: ")));
}

int main(void) {
    size_t live = alloc_live();
    opens_types_and_picks();
    the_palette_names_the_version();
    a_bad_menu_is_an_error();
    CHECK(alloc_live() == live);
    return check_end("host_test");
}
