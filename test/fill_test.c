// Rows a provider loads into a folder no one has opened (the open windows), found by a search from
// the top in the menu's order (the Rust's tests/fill.rs; Go: core/fill_test.go; FT-19).
#include "../src/internal.h"
#include "check.h"

struct menu {
    struct fzt_state s;
    struct fzt_config cfg;
    struct fzt_ints cols;
};

static void menu_open(struct menu *m) {
    *m = (struct menu){.cfg = {.tiered = true}};
    struct fzt_items items = {0};
    struct error err;
    CHECK(fzt_load_yaml(STR("- name: alt-tab\n"
                            "  description: Switch to an open window\n"
                            "- name: open\n"
                            "  description: Open a program\n"
                            "  children:\n"
                            "    - name: discord\n"
                            "      description: Discord\n"),
                        &items, &err) == status_ok);
    items.items[0].has_children = true;
    fzt_state_new(&m->s, &items, &m->cfg, &m->cols);
}

static void menu_drop(struct menu *m) {
    fzt_state_drop(&m->s);
    fzt_config_drop(&m->cfg);
    FZT_LIST_DROP(&m->cols);
}

static void row(struct fzt_items *list, const char *name, const char *desc) {
    struct fzt_item *it = fzt_items_push(list);
    it->property_of = -1;
    it->parent_idx = -1;
    fzt_strings_push(&it->fields, str_from(name));
    fzt_strings_push(&it->fields, str_from(desc));
}

static struct fzt_items windows(void) {
    struct fzt_items w = {0};
    row(&w, "chrome", "Inbox");
    row(&w, "discord", "Discord");
    return w;
}

static bool fill(struct menu *m, const char *path, struct fzt_items rows) {
    bool ok = fzt_fill_folder(&m->s, str_from(path), &rows, &m->cfg, &m->cols);
    fzt_items_drop(&rows);
    return ok;
}

static void type_query(struct menu *m, const char *q) {
    struct fzt_context *ctx = fzt_top(&m->s);
    fzt_runes_set(&ctx->query, str_from(q));
    ctx->cursor = (int64_t)ctx->query.len;
    ctx->search_active = true;
    fzt_filter_items(&m->s, &m->cfg, &m->cols);
    fzt_update_query_expansion(&m->s);
    fzt_sync_tree_cursor_to_top_match(&m->s);
}

// The path of the top match, or of the cursor's row, in out; empty when there is none.
static void top_path(const struct menu *m, struct buf *out) {
    const struct fzt_context *ctx = fzt_top_c(&m->s);
    fzt_set(out, STR(""));
    CHECK(ctx->filtered.len > 0);
    if (ctx->filtered.len > 0) fzt_item_full_path(ctx, (int64_t)ctx->filtered.items[0].idx, out);
}

static void cursor_path(const struct menu *m, struct buf *out) {
    const struct fzt_context *ctx = fzt_top_c(&m->s);
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(&m->s, &visible);
    fzt_set(out, STR(""));
    if (ctx->tree_cursor >= 0 && (size_t)ctx->tree_cursor < visible.len) {
        fzt_item_full_path(ctx, (int64_t)visible.items[ctx->tree_cursor].idx, out);
    }
    FZT_LIST_DROP(&visible);
}

// The path is want, with either separator.
static bool is(const struct buf *path, const char *want) {
    str p = fzt_str(path);
    str w = str_from(want);
    if (p.len != w.len) return false;
    for (size_t i = 0; i < p.len; i++) {
        char c = p.ptr[i] == '\\' ? '/' : p.ptr[i];
        if (c != w.ptr[i]) return false;
    }
    return true;
}

static void filled_rows_win_ties_by_menu_order(void) {
    struct menu m;
    menu_open(&m);
    CHECK(fill(&m, "alt-tab", windows()));
    type_query(&m, "discord");
    const struct fzt_matches *f = &fzt_top_c(&m.s)->filtered;
    CHECK(f->len >= 2 && fzt_score_compare(f->items[0].score, f->items[1].score) == 0);
    struct buf got = {0};
    top_path(&m, &got);
    CHECK(is(&got, "alt-tab/discord"));
    fzt_text_drop(&got);
    menu_drop(&m);
}

static void fill_runs_the_search_again(void) {
    struct menu m;
    menu_open(&m);
    type_query(&m, "discord");
    struct buf before = {0};
    top_path(&m, &before);
    CHECK(is(&before, "open/discord"));
    (void)fill(&m, "alt-tab", windows());
    struct buf want = {0};
    top_path(&m, &want);
    CHECK(is(&want, "alt-tab/discord"));
    struct buf cur = {0};
    cursor_path(&m, &cur);
    CHECK(str_eq(fzt_str(&cur), fzt_str(&want)));
    fzt_text_drop(&before);
    fzt_text_drop(&want);
    fzt_text_drop(&cur);
    menu_drop(&m);
}

static void fill_replaces_rows(void) {
    struct menu m;
    menu_open(&m);
    (void)fill(&m, "alt-tab", windows());
    struct fzt_items slack = {0};
    row(&slack, "slack", "");
    (void)fill(&m, "alt-tab", slack);
    type_query(&m, "chrome");
    CHECK(fzt_top_c(&m.s)->filtered.len == 0);
    type_query(&m, "slack");
    struct buf got = {0};
    top_path(&m, &got);
    CHECK(is(&got, "alt-tab/slack"));
    fzt_text_drop(&got);
    menu_drop(&m);
}

static void fill_leaves_an_open_folder(void) {
    struct menu m;
    menu_open(&m);
    (void)fill(&m, "alt-tab", windows());
    fzt_push_scope(&m.s, 0, &m.cfg, &m.cols);
    CHECK(!fill(&m, "alt-tab", (struct fzt_items){0}));
    CHECK(fzt_top_c(&m.s)->all_items.items[0].children.len == 2);
    menu_drop(&m);
}

static void fill_keeps_the_normal_mode_cursor(void) {
    struct menu m;
    menu_open(&m);
    type_query(&m, "o");
    fzt_top(&m.s)->nav_mode = true;
    struct buf before = {0};
    cursor_path(&m, &before);
    CHECK(before.len > 0);
    (void)fill(&m, "alt-tab", windows());
    struct buf after = {0};
    cursor_path(&m, &after);
    CHECK(str_eq(fzt_str(&after), fzt_str(&before)));
    fzt_text_drop(&before);
    fzt_text_drop(&after);
    menu_drop(&m);
}

static void fill_unknown_folder(void) {
    struct menu m;
    menu_open(&m);
    size_t n = fzt_top_c(&m.s)->all_items.len;
    CHECK(!fill(&m, "nowhere", windows()));
    CHECK(fzt_top_c(&m.s)->all_items.len == n);
    menu_drop(&m);
}

int main(void) {
    size_t live = alloc_live();
    filled_rows_win_ties_by_menu_order();
    fill_runs_the_search_again();
    fill_replaces_rows();
    fill_leaves_an_open_folder();
    fill_keeps_the_normal_mode_cursor();
    fill_unknown_folder();
    CHECK(alloc_live() == live);
    return check_end("fill_test");
}
