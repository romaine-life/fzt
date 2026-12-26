// Key handling in the tree view (the Rust's input.rs, the Go's core/input.go).
#include "internal.h"

struct fzt_result fzt_none(void) {
    return (struct fzt_result){0};
}

struct fzt_result fzt_action(str action) {
    struct fzt_result r = {0};
    fzt_set(&r.action, action);
    return r;
}

void fzt_format_output(const struct fzt_item *item, const struct fzt_config *cfg, struct buf *out) {
    if (cfg->accept_nth.len > 0) {
        bool first = true;
        for (size_t i = 0; i < cfg->accept_nth.len; i++) {
            int64_t c = cfg->accept_nth.items[i];
            if (c < 1 || (uint64_t)(c - 1) >= item->fields.len) continue;
            if (!first) fzt_add_byte(out, '\t');
            fzt_add(out, fzt_str(&item->fields.items[c - 1]));
            first = false;
        }
        return;
    }
    // With no columns chosen, the line the item came from, or what it stands for (a file
    // picker's full path).
    if (item->original.len > 0) {
        fzt_add(out, fzt_str(&item->original));
        return;
    }
    fzt_strings_join(out, &item->fields, STR("\t"));
}

// Takes item.
static struct fzt_result select_taken(struct fzt_item *item, const struct fzt_config *cfg) {
    struct fzt_result r = {0};
    fzt_add(&r.action, STR("select:"));
    fzt_format_output(item, cfg, &r.action);
    r.has_item = true;
    r.item = *item;
    *item = (struct fzt_item){0};
    return r;
}

struct fzt_result fzt_select(const struct fzt_item *item, const struct fzt_config *cfg) {
    struct fzt_item copy = {0};
    fzt_item_copy(&copy, item);
    return select_taken(&copy, cfg);
}

struct fzt_result fzt_select_row(const struct fzt_context *ctx, struct fzt_row row, const struct fzt_config *cfg) {
    struct fzt_item copy = {0};
    fzt_item_copy(&copy, fzt_row_item(ctx, row));
    if (row.flat) copy.depth = 0;
    return select_taken(&copy, cfg);
}

struct fzt_result fzt_select_idx(const struct fzt_context *ctx, size_t idx, const struct fzt_config *cfg) {
    return fzt_select(&ctx->all_items.items[idx], cfg);
}

bool fzt_normal_mode_nav_binding(uint32_t ch, enum fzt_key *key, str *glyph) {
    switch (ch) {
    case 'h':
        *key = fzt_key_left;
        *glyph = STR("←");
        return true;
    case 'j':
        *key = fzt_key_down;
        *glyph = STR("↓");
        return true;
    case 'k':
        *key = fzt_key_up;
        *glyph = STR("↑");
        return true;
    case 'l':
        *key = fzt_key_right;
        *glyph = STR("→");
        return true;
    default:
        return false;
    }
}

static bool cursor_on(const struct fzt_context *ctx, const struct fzt_rows *visible) {
    return ctx->tree_cursor >= 0 && (size_t)ctx->tree_cursor < visible->len;
}

// Makes the query the name of the row under the cursor.
static void sync_query_to_cursor(struct fzt_context *ctx, const struct fzt_rows *visible) {
    if (fzt_tag_search_active(ctx)) return;
    if (!cursor_on(ctx, visible)) return;
    const struct fzt_item *item = fzt_row_item(ctx, visible->items[ctx->tree_cursor]);
    if (item->fields.len == 0) return;
    fzt_runes_set(&ctx->query, fzt_str(&item->fields.items[0]));
    ctx->cursor = (int64_t)ctx->query.len;
    fzt_matches_clear(&ctx->filtered);
}

static struct fzt_result quit(struct fzt_state *s) {
    // A rename in progress is put back first, as Escape would, so the half-typed name is never
    // what the app saves.
    if (str_eq(fzt_str(&s->edit_mode), STR("rename"))) fzt_handle_rename_key(s, fzt_key_escape, 0);
    s->cancelled = true;
    return fzt_action(STR("cancel"));
}

// Ctrl+U: empties the search box, in the folder you are in.
static void clear_query(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct fzt_context *ctx = fzt_top(s);
    if (ctx->query.len == 0) return;
    ctx->query.len = 0;
    ctx->cursor = 0;
    ctx->nav_mode = false;
    fzt_flags_clear(&ctx->query_expanded);
    ctx->tree_cursor = -1;
    bool in_folder = ctx->scope.len > 1;
    if (!in_folder) {
        ctx->search_active = false;
        fzt_matches_clear(&ctx->filtered);
    }
    if (in_folder) fzt_filter_items(s, cfg, sc);
    fzt_rest_cursor(s, cfg);
}

static void refilter(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    fzt_filter_items(s, cfg, sc);
    fzt_update_query_expansion(s);
    fzt_sync_tree_cursor_to_top_match(s);
}

struct fzt_result fzt_handle_unified_key(struct fzt_state *s, enum fzt_key key, uint32_t ch, bool shift,
                                         const struct fzt_config *cfg, const struct fzt_ints *sc) {
    if (s->frozen) return fzt_none();
    fzt_input_arrived(s);
    const bool gone = s->row_gone;
    s->row_gone = false;
    if (gone && key == fzt_key_enter && s->prompt_mode.len == 0 && s->edit_mode.len == 0) {
        fzt_set_notice(s, STR("what you were on isn't there any more: Enter again takes this one"), 2);
        return fzt_none();
    }
    if (key == fzt_key_ctrl_c) return quit(s);
    if (fzt_key_popup_open(s)) {
        struct fzt_result res = fzt_handle_key_popup(s, key, ch, shift, cfg, sc);
        fzt_with_ticks(s, cfg, &res);
        return res;
    }
    if (fzt_opens_key_popup(s, key, ch)) {
        fzt_open_key_popup(s, cfg);
        return fzt_none();
    }
    struct fzt_result res = fzt_unified_key(s, key, ch, shift, cfg, sc);
    fzt_with_ticks(s, cfg, &res);
    return res;
}

// Backspace in normal mode: back to typing, from the cursor's name less its last character.
static void nav_backspace(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    struct fzt_context *ctx = fzt_top(s);
    if (cursor_on(ctx, &visible)) {
        const struct fzt_item *item = fzt_row_item(ctx, visible.items[ctx->tree_cursor]);
        if (item->fields.len > 0) {
            fzt_runes_set(&ctx->query, fzt_str(&item->fields.items[0]));
            if (ctx->query.len > 1) {
                ctx->query.len--;
            } else {
                ctx->query.len = 0;
            }
            ctx->cursor = (int64_t)ctx->query.len;
        }
    }
    FZT_LIST_DROP(&visible);
    ctx->nav_mode = false;
    bool has_query = ctx->query.len > 0;
    if (has_query) {
        ctx->search_active = true;
    } else {
        ctx->search_active = false;
        fzt_matches_clear(&ctx->filtered);
        ctx->tree_cursor = -1;
        fzt_flags_clear(&ctx->query_expanded);
    }
    if (has_query) {
        refilter(s, cfg, sc);
    } else {
        fzt_rest_cursor(s, cfg);
    }
    fzt_set_title(s, STR("⌫"), 5);
}

struct fzt_result fzt_unified_key(struct fzt_state *s, enum fzt_key key, uint32_t ch, bool shift,
                                  const struct fzt_config *cfg, const struct fzt_ints *sc) {
    if (key != fzt_key_tab && key != fzt_key_backtab) {
        struct fzt_context *ctx = fzt_top(s);
        ctx->has_tab_ranking = false;
        fzt_matches_clear(&ctx->tab_ranking);
    }
    if (s->prompt_mode.len > 0) return fzt_handle_prompt_mode_key(s, key, ch);
    // A rename or a property edit: every key goes to its text.
    if (str_eq(fzt_str(&s->edit_mode), STR("rename"))) {
        fzt_handle_rename_key(s, key, ch);
        return fzt_none();
    }
    if (key == fzt_key_ctrl_u) {
        clear_query(s, cfg, sc);
        return fzt_none();
    }
    if (fzt_tick_key(s, key)) return fzt_none();

    if (shift && key == fzt_key_enter) {
        struct fzt_rows visible = {0};
        fzt_tree_visible_items(s, &visible);
        const struct fzt_context *ctx = fzt_top(s);
        struct fzt_result res = fzt_none();
        if (cursor_on(ctx, &visible)) {
            res = fzt_select_row(ctx, visible.items[ctx->tree_cursor], cfg);
        } else if (ctx->filtered.len > 0) {
            res = fzt_select_idx(ctx, ctx->filtered.items[0].idx, cfg);
        }
        FZT_LIST_DROP(&visible);
        return res;
    }

    if (fzt_top(s)->nav_mode && key == fzt_key_backspace) {
        nav_backspace(s, cfg, sc);
        return fzt_none();
    }

    if (fzt_top(s)->search_active) return fzt_handle_search_key(s, key, ch, cfg, sc);
    if (key != fzt_key_rune) return fzt_handle_tree_key(s, key, ch, cfg, sc);

    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    struct fzt_context *ctx = fzt_top(s);
    if (ch == '`') {
        ctx->nav_mode = true;
        if (ctx->tree_cursor < 0 && visible.len > 0) ctx->tree_cursor = 0;
        FZT_LIST_DROP(&visible);
        fzt_set_title(s, STR(""), 4);
        return fzt_none();
    }
    if (ch == ' ' && cursor_on(ctx, &visible)) {
        struct fzt_row row = visible.items[ctx->tree_cursor];
        if (fzt_row_item(ctx, row)->has_children) {
            FZT_LIST_DROP(&visible);
            fzt_push_scope(s, row.idx, cfg, sc);
            return fzt_none();
        }
    }
    FZT_LIST_DROP(&visible);
    if (ctx->nav_mode) {
        enum fzt_key nav;
        str arrow;
        if (fzt_normal_mode_nav_binding(ch, &nav, &arrow)) {
            fzt_set_title(s, arrow, 4);
            return fzt_handle_tree_key(s, nav, 0, cfg, sc);
        }
        return fzt_none();
    }
    ctx->search_active = true;
    ctx->nav_mode = false;
    ctx->query.len = 0;
    *FZT_PUSH(&ctx->query) = ch;
    ctx->cursor = 1;
    refilter(s, cfg, sc);
    return fzt_none();
}

struct fzt_result fzt_handle_prompt_mode_key(struct fzt_state *s, enum fzt_key key, uint32_t ch) {
    switch (key) {
    case fzt_key_escape:
        fzt_exit_prompt_mode(s);
        return fzt_none();
    case fzt_key_enter: {
        struct buf text = {0};
        fzt_runes_text(&s->prompt_query, &text);
        struct buf query = fzt_text(utf8_trim_space(fzt_str(&text)));
        struct buf action = fzt_text(fzt_str(&s->prompt_action));
        fzt_exit_prompt_mode(s);
        struct fzt_result res = fzt_none();
        if (query.len > 0 && action.len > 0) {
            fzt_addf(&res.action, "prompt:%.*s:%.*s", (int)action.len, fzt_str(&action).ptr, (int)query.len,
                     fzt_str(&query).ptr);
        }
        fzt_text_drop(&text);
        fzt_text_drop(&query);
        fzt_text_drop(&action);
        return res;
    }
    case fzt_key_backspace:
        if (s->prompt_selected > 0) {
            fzt_delete_prompt_selection(s);
        } else if (s->prompt_cursor > 0 && s->prompt_query.len > 0) {
            fzt_runes_remove(&s->prompt_query, (size_t)(s->prompt_cursor - 1), 1);
            s->prompt_cursor--;
        }
        break;
    case fzt_key_ctrl_u: {
        int64_t end = s->prompt_cursor > s->prompt_selected ? s->prompt_cursor : s->prompt_selected;
        if (end < 0) end = 0;
        if ((size_t)end > s->prompt_query.len) end = (int64_t)s->prompt_query.len;
        fzt_runes_remove(&s->prompt_query, 0, (size_t)end);
        s->prompt_selected = 0;
        s->prompt_cursor = 0;
        break;
    }
    case fzt_key_delete:
        if (s->prompt_selected > 0) {
            fzt_delete_prompt_selection(s);
        } else if (s->prompt_cursor >= 0 && (size_t)s->prompt_cursor < s->prompt_query.len) {
            fzt_runes_remove(&s->prompt_query, (size_t)s->prompt_cursor, 1);
        }
        break;
    case fzt_key_left:
        if (s->prompt_selected > 0) {
            s->prompt_selected = 0;
            s->prompt_cursor = 0;
        } else if (s->prompt_cursor > 0) {
            s->prompt_cursor--;
        }
        break;
    case fzt_key_right:
        if (s->prompt_selected > 0) {
            s->prompt_selected = 0;
        } else if (s->prompt_cursor >= 0 && (size_t)s->prompt_cursor < s->prompt_query.len) {
            s->prompt_cursor++;
        }
        break;
    case fzt_key_home:
        s->prompt_selected = 0;
        s->prompt_cursor = 0;
        break;
    case fzt_key_end:
        s->prompt_selected = 0;
        s->prompt_cursor = (int64_t)s->prompt_query.len;
        break;
    case fzt_key_rune:
        if (ch == 0) return fzt_none();
        if (s->prompt_selected > 0) fzt_delete_prompt_selection(s);
        if (s->prompt_cursor < 0 || (size_t)s->prompt_cursor > s->prompt_query.len) {
            s->prompt_cursor = (int64_t)s->prompt_query.len;
        }
        fzt_runes_insert(&s->prompt_query, (size_t)s->prompt_cursor, ch);
        s->prompt_cursor++;
        break;
    case fzt_key_up:
    case fzt_key_down:
    case fzt_key_tab:
    case fzt_key_backtab:
    case fzt_key_pgup:
    case fzt_key_pgdn:
    case fzt_key_ctrl_c:
    case fzt_key_other:
        break;
    }
    return fzt_none();
}

static bool is_url(const struct fzt_item *item) {
    return fzt_item_action_is(item, STR("url"));
}

// Enter on a folder row: go in, or pick it where Enter picks folders.
static struct fzt_result enter_row(struct fzt_state *s, struct fzt_row row, const struct fzt_config *cfg,
                                   const struct fzt_ints *sc) {
    const struct fzt_context *ctx = fzt_top(s);
    const struct fzt_item *item = fzt_row_item(ctx, row);
    if (item->has_children && fzt_picks_folders(s, cfg)) return fzt_select_row(ctx, row, cfg);
    if (item->has_children) {
        if (fzt_scope_parent(ctx) == (int64_t)row.idx) {
            if (cfg->folders_only || is_url(item)) return fzt_select_row(ctx, row, cfg);
            return fzt_none();
        }
        fzt_push_scope(s, row.idx, cfg, sc);
        return fzt_none();
    }
    return fzt_select_row(ctx, row, cfg);
}

// Left on the cursor's row: close its open folder, else move to its parent. 0: no row; 1: it
// did either; 2: it did neither.
static int left_on_row(struct fzt_context *ctx, const struct fzt_rows *visible) {
    if (!cursor_on(ctx, visible)) return 0;
    struct fzt_row row = visible->items[ctx->tree_cursor];
    const struct fzt_item *item = fzt_row_item(ctx, row);
    if (item->has_children && fzt_expanded(ctx, row.idx)) {
        fzt_flag_set(&ctx->tree_expanded, row.idx, false);
        return 1;
    }
    int64_t parent = item->parent_idx;
    if (parent >= 0) {
        for (size_t vi = 0; vi < visible->len; vi++) {
            if ((int64_t)visible->items[vi].idx == parent) {
                ctx->tree_cursor = (int64_t)vi;
                break;
            }
        }
        return 1;
    }
    return 2;
}

// One step of the cursor through n rows: up wraps to the bottom, down to the top.
static void walk(struct fzt_context *ctx, int64_t n, bool up) {
    if (n <= 0) return;
    if (up) {
        if (ctx->tree_cursor <= 0) {
            ctx->tree_cursor = n - 1;
        } else {
            ctx->tree_cursor--;
        }
    } else if (ctx->tree_cursor < 0) {
        ctx->tree_cursor = 0;
    } else {
        ctx->tree_cursor++;
        if (ctx->tree_cursor >= n) ctx->tree_cursor = 0;
    }
}

struct fzt_result fzt_handle_tree_key(struct fzt_state *s, enum fzt_key key, uint32_t ch,
                                      const struct fzt_config *cfg, const struct fzt_ints *sc) {
    (void)ch;
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    int64_t vis_len = (int64_t)visible.len;
    struct fzt_result res = fzt_none();
    struct fzt_context *ctx = fzt_top(s);
    switch (key) {
    case fzt_key_up:
        ctx->nav_mode = true;
        walk(ctx, vis_len, true);
        break;
    case fzt_key_down:
    case fzt_key_tab:
        ctx->nav_mode = true;
        walk(ctx, vis_len, false);
        break;
    case fzt_key_backtab:
        ctx->nav_mode = true;
        if (vis_len > 0) {
            ctx->tree_cursor--;
            if (ctx->tree_cursor < 0) ctx->tree_cursor = vis_len - 1;
        }
        break;
    case fzt_key_enter:
        if (cursor_on(ctx, &visible)) res = enter_row(s, visible.items[ctx->tree_cursor], cfg, sc);
        break;
    case fzt_key_right:
        ctx->nav_mode = true;
        if (cursor_on(ctx, &visible)) {
            struct fzt_row row = visible.items[ctx->tree_cursor];
            if (fzt_row_item(ctx, row)->has_children) fzt_push_scope(s, row.idx, cfg, sc);
        }
        break;
    case fzt_key_left:
        if (s->scoped_view) {
            fzt_pop_scope(s, cfg, sc);
            break;
        }
        ctx->nav_mode = true;
        (void)left_on_row(ctx, &visible);
        break;
    case fzt_key_backspace:
        if (ctx->scope.len > 1) {
            fzt_pop_scope(s, cfg, sc);
        } else if (s->contexts.len > 1) {
            fzt_pop_context(s);
        }
        break;
    case fzt_key_escape:
        if (ctx->scope.len > 1) {
            fzt_pop_scope(s, cfg, sc);
        } else if (s->contexts.len > 1) {
            fzt_pop_context(s);
        } else {
            s->cancelled = true;
            res = fzt_action(STR("cancel"));
        }
        break;
    case fzt_key_rune:
    case fzt_key_delete:
    case fzt_key_home:
    case fzt_key_end:
    case fzt_key_pgup:
    case fzt_key_pgdn:
    case fzt_key_ctrl_c:
    case fzt_key_ctrl_u:
    case fzt_key_other:
        break;
    }
    FZT_LIST_DROP(&visible);
    return res;
}

// Escape in a search: to normal mode, then clear the search, then leave the folder, the context
// or the menu.
static struct fzt_result search_escape(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct fzt_context *ctx = fzt_top(s);
    if (ctx->query.len > 0 && !ctx->nav_mode) {
        struct fzt_rows visible = {0};
        fzt_tree_visible_items(s, &visible);
        ctx->nav_mode = true;
        if (ctx->tree_cursor < 0 && visible.len > 0) {
            ctx->tree_cursor = 0;
            sync_query_to_cursor(ctx, &visible);
        }
        FZT_LIST_DROP(&visible);
        fzt_set_title(s, STR(""), 4);
        return fzt_none();
    }
    if (ctx->query.len > 0) {
        ctx->query.len = 0;
        ctx->cursor = 0;
        fzt_flags_clear(&ctx->query_expanded);
        bool in_folder = ctx->scope.len > 1;
        if (!in_folder) {
            ctx->search_active = false;
            fzt_matches_clear(&ctx->filtered);
        }
        if (in_folder) fzt_filter_items(s, cfg, sc);
        fzt_rest_cursor(s, cfg);
        return fzt_none();
    }
    if (ctx->scope.len > 1) {
        fzt_pop_scope(s, cfg, sc);
        return fzt_none();
    }
    if (s->contexts.len > 1) {
        fzt_pop_context(s);
        return fzt_none();
    }
    s->cancelled = true;
    return fzt_action(STR("cancel"));
}

// Enter in a search with no row under the cursor: the top match.
static struct fzt_result search_enter(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    const struct fzt_context *ctx = fzt_top(s);
    if (cursor_on(ctx, &visible)) {
        struct fzt_row row = visible.items[ctx->tree_cursor];
        FZT_LIST_DROP(&visible);
        return enter_row(s, row, cfg, sc);
    }
    FZT_LIST_DROP(&visible);
    if (s->scoped_view && ctx->query.len == 0) {
        int64_t scope = fzt_scope_parent(ctx);
        if (cfg->folders_only && scope >= 0) return fzt_select_idx(ctx, (size_t)scope, cfg);
        return fzt_none();
    }
    if (ctx->filtered.len == 0) return fzt_none();
    const struct fzt_match *top = &ctx->filtered.items[0];
    const struct fzt_item *selected = &ctx->all_items.items[top->idx];
    if (selected->has_children && fzt_picks_folders(s, cfg)) return fzt_select_idx(ctx, top->idx, cfg);
    if (!selected->has_children) return fzt_select_idx(ctx, top->idx, cfg);
    int64_t idx = fzt_find_in_all(ctx, top);
    if (idx < 0) return fzt_none();
    if (fzt_scope_parent(ctx) == idx) {
        if (cfg->folders_only || is_url(selected)) return fzt_select_idx(ctx, top->idx, cfg);
        return fzt_none();
    }
    fzt_push_scope(s, (size_t)idx, cfg, sc);
    return fzt_none();
}

static void search_backspace(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct fzt_context *ctx = fzt_top(s);
    ctx->nav_mode = false;
    if (ctx->query.len == 0 && ctx->scope.len > 1) {
        fzt_pop_scope(s, cfg, sc);
        return;
    }
    if (ctx->query.len == 0 && s->contexts.len > 1) {
        fzt_pop_context(s);
        return;
    }
    if (ctx->query.len == 0) return;
    ctx->query.len--;
    ctx->cursor = (int64_t)ctx->query.len;
    bool emptied = ctx->query.len == 0;
    bool in_folder = ctx->scope.len > 1;
    if (emptied) {
        fzt_flags_clear(&ctx->query_expanded);
        ctx->tree_cursor = -1;
        if (!in_folder) {
            ctx->search_active = false;
            fzt_matches_clear(&ctx->filtered);
        }
        if (in_folder) fzt_filter_items(s, cfg, sc);
        fzt_rest_cursor(s, cfg);
        return;
    }
    refilter(s, cfg, sc);
}

static void search_right(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct fzt_context *ctx = fzt_top(s);
    ctx->nav_mode = true;
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    int64_t cur = ctx->tree_cursor;
    if (cursor_on(ctx, &visible)) {
        struct fzt_row row = visible.items[cur];
        if (fzt_row_item(ctx, row)->has_children) {
            if (s->scoped_view) {
                fzt_push_scope(s, row.idx, cfg, sc);
            } else if (!fzt_expanded(ctx, row.idx)) {
                fzt_open_folder(s, row.idx);
            } else if ((size_t)(cur + 1) < visible.len) {
                ctx->tree_cursor++;
            }
        }
    }
    FZT_LIST_DROP(&visible);
}

// "home inventory", typed where there is a folder Home too: the space went into the folder, and nothing there is called
// so. With a row outside it whose name begins with all that was typed, the folder is left, and that row is the one.
static void name_past_folder(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct fzt_context *ctx = fzt_top(s);
    if (ctx->scope.len < 2) return;
    const struct fzt_scope_level *outer = &ctx->scope.items[ctx->scope.len - 2];
    if (outer->query.len == 0) return;
    struct fzt_runes typed = {0};
    fzt_runes_copy(&typed, &outer->query);
    *FZT_PUSH(&typed) = ' ';
    for (size_t i = 0; i < ctx->query.len; i++) *FZT_PUSH(&typed) = ctx->query.items[i];
    struct buf text = {0};
    fzt_runes_text(&typed, &text);
    if (fzt_name_starts(s, cfg, outer->parent_idx, fzt_str(&text))) {
        fzt_pop_scope(s, cfg, sc);
        ctx->search_active = true;
        fzt_runes_copy(&ctx->query, &typed);
        ctx->cursor = (int64_t)typed.len;
        refilter(s, cfg, sc);
    }
    fzt_text_drop(&text);
    FZT_LIST_DROP(&typed);
}

static struct fzt_result search_rune(struct fzt_state *s, uint32_t ch, const struct fzt_config *cfg,
                                     const struct fzt_ints *sc) {
    struct fzt_context *ctx = fzt_top(s);
    if (ctx->nav_mode) {
        enum fzt_key nav;
        str arrow;
        if (fzt_normal_mode_nav_binding(ch, &nav, &arrow)) {
            fzt_set_title(s, arrow, 4);
            return fzt_handle_search_key(s, nav, 0, cfg, sc);
        }
        return fzt_none();
    }
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    if (ch == '`') {
        ctx->nav_mode = true;
        if (ctx->tree_cursor < 0 && visible.len > 0) {
            ctx->tree_cursor = 0;
            sync_query_to_cursor(ctx, &visible);
        }
        FZT_LIST_DROP(&visible);
        fzt_set_title(s, STR(""), 4);
        return fzt_none();
    }
    ctx->nav_mode = false;
    if (ch == ' ' && !fzt_tag_search_active(ctx)) {
        if (cursor_on(ctx, &visible)) {
            struct fzt_row row = visible.items[ctx->tree_cursor];
            if (fzt_row_item(ctx, row)->has_children) {
                FZT_LIST_DROP(&visible);
                fzt_push_scope(s, row.idx, cfg, sc);
                return fzt_none();
            }
        }
        if (ctx->tree_cursor < 0 && ctx->filtered.len > 0 &&
            ctx->all_items.items[ctx->filtered.items[0].idx].has_children) {
            int64_t idx = fzt_find_in_all(ctx, &ctx->filtered.items[0]);
            if (idx >= 0) {
                FZT_LIST_DROP(&visible);
                fzt_push_scope(s, (size_t)idx, cfg, sc);
                return fzt_none();
            }
        }
    }
    FZT_LIST_DROP(&visible);
    *FZT_PUSH(&ctx->query) = ch;
    ctx->cursor = (int64_t)ctx->query.len;
    refilter(s, cfg, sc);
    if (ctx->filtered.len == 0 && cfg->tiered) name_past_folder(s, cfg, sc);
    return fzt_none();
}

struct fzt_result fzt_handle_search_key(struct fzt_state *s, enum fzt_key key, uint32_t ch,
                                        const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct fzt_context *ctx = fzt_top(s);
    switch (key) {
    case fzt_key_escape:
        return search_escape(s, cfg, sc);
    case fzt_key_up:
    case fzt_key_down: {
        struct fzt_rows visible = {0};
        fzt_tree_visible_items(s, &visible);
        ctx->nav_mode = true;
        if (visible.len > 0) {
            walk(ctx, (int64_t)visible.len, key == fzt_key_up);
            sync_query_to_cursor(ctx, &visible);
        }
        FZT_LIST_DROP(&visible);
        return fzt_none();
    }
    case fzt_key_tab:
        if (fzt_tag_search_active(ctx)) {
            if (fzt_complete_tag_term(ctx)) {
                fzt_filter_items(s, cfg, sc);
                fzt_sync_tree_cursor_to_top_match(s);
            }
            return fzt_none();
        }
        fzt_tab_step(s, cfg, sc, 1);
        return fzt_none();
    case fzt_key_backtab:
        if (!fzt_tag_search_active(ctx)) fzt_tab_step(s, cfg, sc, -1);
        return fzt_none();
    case fzt_key_enter:
        return search_enter(s, cfg, sc);
    case fzt_key_backspace:
        search_backspace(s, cfg, sc);
        return fzt_none();
    case fzt_key_left: {
        if (s->scoped_view) {
            fzt_pop_scope(s, cfg, sc);
            return fzt_none();
        }
        struct fzt_rows visible = {0};
        fzt_tree_visible_items(s, &visible);
        bool nav = ctx->nav_mode;
        int did = left_on_row(ctx, &visible);
        if (did == 1) {
            ctx->nav_mode = true;
        } else if (did == 2 && nav) {
            ctx->nav_mode = false;
        }
        FZT_LIST_DROP(&visible);
        return fzt_none();
    }
    case fzt_key_right:
        search_right(s, cfg, sc);
        return fzt_none();
    case fzt_key_rune:
        return search_rune(s, ch, cfg, sc);
    case fzt_key_delete:
    case fzt_key_home:
    case fzt_key_end:
    case fzt_key_pgup:
    case fzt_key_pgdn:
    case fzt_key_ctrl_c:
    case fzt_key_ctrl_u:
    case fzt_key_other:
        return fzt_none();
    }
    return fzt_none();
}
