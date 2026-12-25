// What keys, clicks and rows that come late do to the tree: a folder gone into stays in view and the
// cursor rests in it, a name is found however deep it lies, and one typed in full comes first. And why a pick failed is
// read whole.
#include "../src/internal.h"
#include "check.h"

struct tree {
    struct fzt_state s;
    struct fzt_config cfg;
    struct fzt_ints sc;
};

static void tree_open(struct tree *t, str yaml, const struct fzt_provider *provider) {
    struct fzt_items items = {0};
    struct error err;
    CHECK(fzt_load_yaml(yaml, &items, &err) == status_ok);
    *t = (struct tree){.cfg = {.tiered = true, .depth_penalty = 5}};
    fzt_state_new(&t->s, &items, &t->cfg, &t->sc);
    t->s.provider = provider;
    fzt_rest_cursor(&t->s, &t->cfg);
}

static void tree_close(struct tree *t) {
    fzt_state_drop(&t->s);
    fzt_config_drop(&t->cfg);
    FZT_LIST_DROP(&t->sc);
}

static void press(struct tree *t, enum fzt_key key, uint32_t ch) {
    struct fzt_result r = fzt_handle_unified_key(&t->s, key, ch, false, &t->cfg, &t->sc);
    fzt_result_drop(&r);
}

static void type(struct tree *t, str text) {
    for (size_t i = 0; i < text.len; i++) press(t, fzt_key_rune, (uint8_t)text.ptr[i]);
}

static void click(struct tree *t, int64_t row) {
    const int64_t y = fzt_first_item_row(fzt_top(&t->s), &t->cfg) + row;
    struct fzt_result r = fzt_click_unified_row_result(&t->s, y, &t->cfg, 40);
    fzt_result_drop(&r);
}

// Whether the rows in view are want: their names, the cursor's after a >.
static bool shows(const struct tree *t, const char *want) {
    struct fzt_rows rows = {0};
    fzt_tree_visible_items(&t->s, &rows);
    const struct fzt_context *ctx = fzt_top_c(&t->s);
    struct buf seen = {0};
    fzt_add(&seen, STR(""));
    for (size_t i = 0; i < rows.len; i++) {
        if (i > 0) fzt_add(&seen, STR(" "));
        if ((int64_t)i == ctx->tree_cursor) fzt_add(&seen, STR(">"));
        fzt_add(&seen, fzt_item_name(fzt_row_item(ctx, rows.items[i])));
    }
    const bool same = str_eq(fzt_str(&seen), str_from(want));
    if (!same) fprintf(stderr, "shows: %.*s\n", (int)seen.len, seen.ptr);
    FZT_LIST_DROP(&rows);
    fzt_text_drop(&seen);
    return same;
}

#define MENU                                                                                                           \
    STR("- {name: open, children: [{name: steam, tags: [game]}, {name: more, children: [{name: ark}, {name: kate}]}]}\n" \
        "- {name: git, children: [{name: prune}, {name: sub}]}\n")

static void a_folder_a_search_found_is_gone_into_in_view(void) {
    struct tree t;
    tree_open(&t, MENU, nullptr);
    type(&t, STR("more"));
    CHECK(shows(&t, "open steam >more git"));
    press(&t, fzt_key_enter, 0);
    CHECK(shows(&t, "open steam more >ark kate git"));
    // Escape undoes one step at a time: back to the search, out of typing, the search cleared.
    press(&t, fzt_key_escape, 0);
    CHECK(shows(&t, "open steam >more git"));
    press(&t, fzt_key_escape, 0);
    press(&t, fzt_key_escape, 0);
    CHECK(shows(&t, ">open git"));
    tree_close(&t);
}

static void a_cleared_search_rests_in_its_folder(void) {
    struct tree t;
    tree_open(&t, MENU, nullptr);
    type(&t, STR("git"));
    press(&t, fzt_key_enter, 0);
    type(&t, STR("sub"));
    CHECK(shows(&t, "open git prune >sub"));
    press(&t, fzt_key_ctrl_u, 0);
    CHECK(shows(&t, "open git >prune sub"));
    tree_close(&t);
}

// The arrows write their row's name into the search box; another folder's rows arrive then.
static void late_rows_narrow_no_folder_searched_by_tag(void) {
    struct tree t;
    tree_open(&t, MENU, nullptr);
    fzt_top(&t.s)->all_items.items[0].tag_default = true;
    press(&t, fzt_key_enter, 0);
    press(&t, fzt_key_down, 0);
    CHECK(shows(&t, "open steam >more git"));
    struct fzt_items rows = {0};
    struct error err;
    CHECK(fzt_load_yaml(STR("- {name: log}\n"), &rows, &err) == status_ok);
    CHECK(fzt_fill_folder(&t.s, STR("git"), &rows, &t.cfg, &t.sc));
    CHECK(shows(&t, "open steam >more git"));
    tree_close(&t);
}

static void load_window(void *self, str path, struct fzt_items *out) {
    (void)self;
    CHECK(str_eq(path, STR("windows")));
    struct fzt_item *it = fzt_items_push(out);
    *it = (struct fzt_item){0};
    fzt_strings_push(&it->fields, STR("kate"));
}

static void a_folder_opened_where_it_stands_is_filled(void) {
    const struct fzt_provider provider = {.load_children = load_window};
    struct tree t;
    for (int by_key = 0; by_key < 2; by_key++) {
        tree_open(&t, STR("- {name: windows}\n- {name: git}\n"), &provider);
        fzt_top(&t.s)->all_items.items[0].has_children = true;
        if (by_key) {
            type(&t, STR("win"));
            press(&t, fzt_key_right, 0);
        } else {
            click(&t, 0);
        }
        CHECK(shows(&t, ">windows kate git"));
        tree_close(&t);
    }
}

static void a_name_is_found_however_deep_it_lies(void) {
    struct tree t;
    tree_open(&t,
              STR("- {name: links, description: mail and maps}\n"
                  "- {name: a, children: [{name: b, children: [{name: c, children: [{name: maps}]}]}]}\n"),
              nullptr);
    type(&t, STR("map"));
    CHECK(shows(&t, "links a b c >maps"));
    tree_close(&t);
}

// The row Enter picks once text is typed.
static bool typed_picks(const char *text, const char *want) {
    struct tree t;
    tree_open(&t,
              STR("- {name: toggle-agent-sounds}\n"
                  "- {name: agent toggle, description: toggle}\n"
                  "- {name: strip toggle}\n"
                  "- {name: links, children: [{name: a, children: [{name: Toggle}, {name: string lab}]}]}\n"),
              nullptr);
    type(&t, str_from(text));
    const struct fzt_context *ctx = fzt_top(&t.s);
    const str got = ctx->filtered.len > 0 ? fzt_item_name(&ctx->all_items.items[ctx->filtered.items[0].idx]) : STR("none");
    const bool same = str_eq(got, str_from(want));
    if (!same) fprintf(stderr, "%s picks %.*s\n", text, (int)got.len, got.ptr);
    tree_close(&t);
    return same;
}

static void a_name_typed_in_full_comes_first_then_one_that_begins_so(void) {
    CHECK(typed_picks("toggle", "Toggle"));
    CHECK(typed_picks("toggl", "toggle-agent-sounds"));
    CHECK(typed_picks("st", "strip toggle"));
    CHECK(typed_picks("str", "strip toggle"));
    CHECK(typed_picks("string-lab", "string lab"));
    CHECK(typed_picks("strin", "string lab"));
    CHECK(typed_picks("agent sounds", "toggle-agent-sounds"));
}

static bool panel_shows(struct tree *t, str text, const char *want) {
    fzt_set_panel(&t->s, text, FZT_PANEL_FAILED);
    struct fzt_mem_screen screen;
    fzt_mem_screen_init(&screen, 40, 20);
    struct fzt_canvas c = fzt_mem_screen_canvas(&screen);
    fzt_draw_unified(&c, &t->s, &t->cfg, screen.w, 0, screen.h);
    struct buf seen = {0};
    fzt_add(&seen, STR(""));
    fzt_mem_screen_snapshot(&screen, &seen);
    const bool there = str_find(fzt_str(&seen), str_from(want)) < seen.len;
    if (!there) fprintf(stderr, "drawn:\n%.*s\n", (int)seen.len, seen.ptr);
    fzt_text_drop(&seen);
    fzt_mem_screen_drop(&screen);
    return there;
}

static void a_long_line_of_a_result_goes_on_in_the_next_row(void) {
    struct tree t;
    tree_open(&t, MENU, nullptr);
    t.cfg.show_panel = true;
    CHECK(panel_shows(&t, STR("nothing was changed: this PC couldn't sign in to home-hub"),
                      "│ nothing was changed: this PC         │\n│ couldn't sign in to home-hub         │\n"));
    CHECK(panel_shows(&t, STR("one\ntwo\na third line that has more to say than its row holds"),
                      "│ one                                  │\n│ two                                  │\n"
                      "│ a third line that has more to say …  │\n"));
    tree_close(&t);
}

int main(void) {
    size_t live = alloc_live();
    a_folder_a_search_found_is_gone_into_in_view();
    a_cleared_search_rests_in_its_folder();
    late_rows_narrow_no_folder_searched_by_tag();
    a_folder_opened_where_it_stands_is_filled();
    a_name_is_found_however_deep_it_lies();
    a_name_typed_in_full_comes_first_then_one_that_begins_so();
    a_long_line_of_a_result_goes_on_in_the_next_row();
    CHECK(alloc_live() == live);
    return check_end("tree_test");
}
