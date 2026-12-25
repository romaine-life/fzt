// What to draw, as data (the Rust's frame.rs; Go: render/session.go's structured data API), and
// the scrolling the Go fzt's terminal renderer does as it draws (fzt-terminal's tui/tree.go and
// tui/popup.go).
#include "internal.h"

// A row a search or an opened folder picked sits this many rows down.
#define REVEAL_MARGIN 2

// How many rows fit for the tree in a view h tall, with the chrome border, show_panel and
// hide_prompt_bar ask for.
static int64_t tree_space(bool border, bool show_panel, bool hide_prompt_bar, int64_t h) {
    int64_t b = border ? 1 : 0;
    int64_t y = b;
    if (show_panel) y += FZT_PANEL_ROWS;
    if (!hide_prompt_bar) y += 3;
    return h - y - b;
}

void fzt_scroll(struct fzt_context *ctx, size_t visible_count, int64_t space) {
    int64_t visible = (int64_t)visible_count;
    if (ctx->tree_reveal && ctx->tree_cursor >= 0) {
        ctx->tree_offset = 0;
        if (visible > space) {
            int64_t off = ctx->tree_reveal_row - REVEAL_MARGIN;
            ctx->tree_offset = off > 0 ? off : 0;
        }
    }
    ctx->tree_reveal = false;
    if (ctx->tree_cursor >= 0) {
        if (ctx->tree_cursor < ctx->tree_offset) ctx->tree_offset = ctx->tree_cursor;
        if (ctx->tree_cursor >= ctx->tree_offset + space) ctx->tree_offset = ctx->tree_cursor - space + 1;
    }
    // A search that finds nothing closes the folders the one before had opened: the rows end above where it had scrolled to.
    if (ctx->tree_cursor < 0 && ctx->tree_offset > visible - space) ctx->tree_offset = visible - space;
    if (ctx->tree_offset < 0 || visible <= space) ctx->tree_offset = 0;
}

void fzt_layout(struct fzt_state *s, const struct fzt_config *cfg, int64_t h) {
    struct fzt_rows visible = {0};
    if (fzt_key_popup_open(s)) {
        // The menu under the pop-up first, as if it were closed.
        s->contexts.len--;
        fzt_layout(s, cfg, h);
        s->contexts.len++;
        int64_t bh = fzt_key_popup_height(s, h);
        int64_t space = tree_space(true, false, false, bh);
        struct fzt_context *ctx = fzt_top(s);
        fzt_visible_rows(ctx, false, &visible);
        fzt_scroll(ctx, visible.len, space);
    } else {
        fzt_tree_visible_items(s, &visible);
        fzt_scroll(fzt_top(s), visible.len, tree_space(cfg->border, cfg->show_panel, cfg->hide_prompt_bar, h));
    }
    FZT_LIST_DROP(&visible);
}

bool fzt_name_ghost(const struct fzt_context *ctx, str query, struct buf *out) {
    if (ctx->query.len == 0 || ctx->filtered.len == 0) return false;
    const struct fzt_item *top = &ctx->all_items.items[ctx->filtered.items[0].idx];
    if (top->fields.len == 0) return false;
    str name = fzt_str(&top->fields.items[0]);
    size_t at = 0;
    size_t runes = 0;
    while (runes < ctx->query.len && at < name.len) {
        (void)utf8_next(name, &at);
        runes++;
    }
    if (runes < ctx->query.len || at == name.len || !fzt_equal_fold(str_slice(name, 0, at), query)) return false;
    fzt_set(out, str_slice(name, at, name.len - at));
    return true;
}

static str field_at(const struct fzt_item *it, size_t i) {
    return i < it->fields.len ? fzt_str(&it->fields.items[i]) : STR("");
}

void fzt_visible_rows_data(const struct fzt_state *s, struct fzt_visible_rows *out) {
    const struct fzt_context *ctx = fzt_top_c(s);
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    int64_t top_match = ctx->filtered.len > 0 ? fzt_find_in_all(ctx, &ctx->filtered.items[0]) : -1;
    bool tag_search = fzt_tag_search_active(ctx);
    for (size_t i = 0; i < visible.len; i++) {
        const struct fzt_row *row = &visible.items[i];
        const struct fzt_item *item = &ctx->all_items.items[row->idx];
        bool check = fzt_is_check_row(ctx, item);
        struct fzt_visible_row *r = FZT_PUSH(out);
        fzt_set(&r->name, field_at(item, 0));
        fzt_set(&r->description, field_at(item, 1));
        r->depth = row->flat ? 0 : item->depth;
        r->is_folder = item->has_children;
        r->is_selected = (int64_t)i == ctx->tree_cursor;
        r->is_top_match = top_match >= 0 && (int64_t)row->idx == top_match;
        r->has_tags = item->has_tags;
        fzt_strings_copy(&r->tags, &item->tags);
        if (tag_search) {
            for (size_t t = 0; t < ctx->tag_terms.len; t++) {
                const struct fzt_strings *tags = &ctx->tag_terms.items[t].tags;
                for (size_t k = 0; k < tags->len; k++) {
                    if (fzt_item_has_tag(item, fzt_str(&tags->items[k]))) {
                        fzt_strings_push(&r->matched_tags, fzt_str(&tags->items[k]));
                    }
                }
            }
        }
        r->has_keys = item->has_keys;
        fzt_strings_copy(&r->keys, &item->keys);
        r->checkbox = check;
        r->ticked = item->ticked && check;
    }
    FZT_LIST_DROP(&visible);
}

void fzt_visible_rows_drop(struct fzt_visible_rows *rows) {
    for (size_t i = 0; i < rows->len; i++) {
        struct fzt_visible_row *r = &rows->items[i];
        fzt_text_drop(&r->name);
        fzt_text_drop(&r->description);
        fzt_strings_drop(&r->tags);
        fzt_strings_drop(&r->matched_tags);
        fzt_strings_drop(&r->keys);
    }
    FZT_LIST_DROP(rows);
}

static void copy_tag_terms(struct fzt_tag_terms *to, const struct fzt_tag_terms *from) {
    for (size_t i = 0; i < from->len; i++) {
        struct fzt_tag_term *t = FZT_PUSH(to);
        fzt_set(&t->term, fzt_str(&from->items[i].term));
        fzt_set(&t->tag, fzt_str(&from->items[i].tag));
        fzt_strings_copy(&t->tags, &from->items[i].tags);
    }
}

void fzt_prompt_state(const struct fzt_state *s, struct fzt_prompt_state *out) {
    *out = (struct fzt_prompt_state){0};
    if (s->prompt_mode.len > 0) {
        fzt_set(&out->mode, fzt_str(&s->prompt_mode));
        if (s->has_prompt_icon) fzt_add_rune(&out->icon, s->prompt_icon);
        fzt_runes_text(&s->prompt_query, &out->query);
        out->cursor = s->prompt_cursor;
        fzt_set(&out->hint, s->prompt_placeholder.len == 0 ? STR("search...") : fzt_str(&s->prompt_placeholder));
        return;
    }
    const struct fzt_context *ctx = fzt_top_c(s);
    fzt_set(&out->mode, ctx->nav_mode ? STR("nav") : STR("search"));
    for (size_t i = 1; i < ctx->scope.len; i++) {
        int64_t p = ctx->scope.items[i].parent_idx;
        if (p >= 0 && (size_t)p < ctx->all_items.len) {
            fzt_strings_push(&out->scope_path, field_at(&ctx->all_items.items[p], 0));
        }
    }
    fzt_query_text(ctx, &out->query);
    if (fzt_tag_search_active(ctx)) {
        out->has_tag_terms = true;
        copy_tag_terms(&out->tag_terms, &ctx->tag_terms);
        fzt_tag_ghost(ctx, &out->ghost);
    } else {
        (void)fzt_name_ghost(ctx, fzt_str(&out->query), &out->ghost);
    }
    if (ctx->query.len > 0) {
        fzt_set(&out->hint, STR(""));
    } else if (ctx->search_active || ctx->scope.len > 1) {
        fzt_set(&out->hint, STR("search…"));
    } else {
        fzt_set(&out->hint, STR("type to search…"));
    }
    out->cursor = ctx->cursor;
    out->key_popup = fzt_key_popup_open(s);
    fzt_set(&out->key_popup_for, fzt_key_popup_for(s));
}

void fzt_prompt_state_drop(struct fzt_prompt_state *p) {
    fzt_text_drop(&p->mode);
    fzt_text_drop(&p->icon);
    fzt_strings_drop(&p->scope_path);
    fzt_text_drop(&p->query);
    fzt_text_drop(&p->ghost);
    fzt_text_drop(&p->hint);
    fzt_tag_terms_clear(&p->tag_terms);
    FZT_LIST_DROP(&p->tag_terms);
    fzt_text_drop(&p->key_popup_for);
}

void fzt_ui_state(const struct fzt_state *s, const struct fzt_config *cfg, struct fzt_ui_state *out) {
    *out = (struct fzt_ui_state){0};
    fzt_set(&out->title, fzt_str(&cfg->title));
    fzt_set(&out->title_pos, fzt_str(&cfg->title_pos));
    fzt_set(&out->label, fzt_str(&cfg->label));
    out->border = cfg->border;
    out->tree_offset = fzt_top_c(s)->tree_offset;
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    out->total_visible = (int64_t)visible.len;
    FZT_LIST_DROP(&visible);
}

void fzt_ui_state_drop(struct fzt_ui_state *u) {
    fzt_text_drop(&u->title);
    fzt_text_drop(&u->title_pos);
    fzt_text_drop(&u->label);
}
