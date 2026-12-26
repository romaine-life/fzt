// The renderer (the Rust's draw.rs; Go: fzt-terminal's tui/tree.go, tui/popup.go, tui/cells.go
// and the border drawing in tui/tui.go): fzt's tree view drawn onto a canvas. One style for every
// list, the menu's: a border with its title, the search box, column headers, the rows with their
// icons and columns, a scrollbar, and the `/` pop-up drawn over it all.
//
// Drawing also scrolls: it keeps the cursor's row on screen and places a row a search or an
// opened folder picked two rows down, as the Go renderer does while it draws.
//
// The item editor draws here too: a rename's text in the search box, a gear on the inspected
// row's property rows and in the box while inspecting; and a field keeps its own colours where
// ANSI input gave some.
#include "internal.h"

// The gap after a row's name before its description (Go: ColGap, 2 in every context).
#define COL_GAP 2

static int64_t width_of(str s) {
    return (int64_t)fzt_width(s);
}

static struct fzt_style fg_style(fzt_color c) {
    return (struct fzt_style){.fg = c};
}

static struct fzt_style bg_style(fzt_color c) {
    return (struct fzt_style){.bg = c};
}

static struct fzt_style bold(struct fzt_style st) {
    st.attrs |= FZT_BOLD;
    return st;
}

static struct fzt_style on(struct fzt_style st, fzt_color c) {
    st.bg = c;
    return st;
}

static void put(struct fzt_canvas *c, int64_t x, int64_t y, uint32_t ch, struct fzt_style style) {
    struct buf b = {0};
    fzt_add_rune(&b, ch);
    c->set_content(c->self, x, y, fzt_str(&b), style);
    fzt_text_drop(&b);
}

int64_t fzt_draw_clusters(struct fzt_canvas *c, int64_t x, int64_t y, str text, int64_t max_w, fzt_style_at style,
                          const void *data) {
    int64_t col = 0;
    size_t i = 0;
    int32_t state = -1;
    while (text.len > 0) {
        struct uniseg_cluster cl = uniseg_first_grapheme_cluster(text, state);
        int64_t w = cl.width > 1 ? (int64_t)cl.width : 1;
        if (col + w > max_w) break;
        c->set_content(c->self, x + col, y, cl.cluster, style(data, i));
        col += w;
        i += utf8_count(cl.cluster);
        text = cl.rest;
        state = cl.state;
    }
    return col;
}

static struct fzt_style one_style(const void *data, size_t i) {
    (void)i;
    return *(const struct fzt_style *)data;
}

int64_t fzt_draw_text(struct fzt_canvas *c, int64_t x, int64_t y, str text, struct fzt_style style, int64_t max_w) {
    return fzt_draw_clusters(c, x, y, text, max_w, one_style, &style);
}

// The characters from..to of r as text, in out (emptied first).
static void runes_range(const struct fzt_runes *r, size_t from, size_t to, struct buf *out) {
    fzt_set(out, STR(""));
    for (size_t i = from; i < to && i < r->len; i++) fzt_add_rune(out, r->items[i]);
}

// The first character of query to draw so the cursor (a character index) stays inside a box w
// columns wide, on a cluster boundary.
static size_t query_start(const struct fzt_runes *query, size_t cursor, int64_t w) {
    struct buf text = {0};
    runes_range(query, 0, cursor, &text);
    int64_t ahead = width_of(fzt_str(&text)); // from start to the cursor
    runes_range(query, 0, query->len, &text);
    str rest = fzt_str(&text);
    int32_t state = -1;
    size_t start = 0;
    while (start < cursor && ahead >= w && rest.len > 0) {
        struct uniseg_cluster cl = uniseg_first_grapheme_cluster(rest, state);
        start += utf8_count(cl.cluster);
        ahead -= width_of(cl.cluster);
        rest = cl.rest;
        state = cl.state;
    }
    fzt_text_drop(&text);
    return start;
}

static void draw_key_popup(struct fzt_canvas *c, struct fzt_state *s, const struct fzt_config *cfg, int64_t w,
                           int64_t start_y, int64_t h);

void fzt_draw_unified(struct fzt_canvas *c, struct fzt_state *s, const struct fzt_config *cfg, int64_t w,
                      int64_t start_y, int64_t h) {
    if (fzt_key_popup_open(s)) {
        draw_key_popup(c, s, cfg, w, start_y, h);
        return;
    }
    fzt_draw_tree(c, s, cfg, w, start_y, h);
}

// The border's title in out: the states inspector, a title message, the sync countdown, or the
// configured title; returns its style.
static int32_t border_title(const struct fzt_state *s, const struct fzt_config *cfg, struct buf *out) {
    if (s->states_banner_on) {
        fzt_describe(s, out);
        return 0;
    }
    if (s->title_override.len > 0) {
        fzt_set(out, fzt_str(&s->title_override));
        return s->title_style;
    }
    if (s->sync_timer_shown && s->sync_next_check > 0) {
        int64_t remaining = s->sync_next_check - fzt_now_ms() / 1000;
        if (remaining < 0) remaining = 0;
        fzt_addf(out, "next sync check: %lldm %02llds", (long long)(remaining / 60), (long long)(remaining % 60));
        return 0;
    }
    fzt_set(out, fzt_str(&cfg->title));
    return 0;
}

// A row's indentation: none in the scoped view, which lists one folder.
static int64_t row_indent(int64_t depth, const struct fzt_config *cfg) {
    return cfg->scoped_view ? 0 : depth * 2;
}

static void fit(const struct fzt_item *item, const struct fzt_config *cfg, int64_t *col) {
    if (item->hidden) return;
    int64_t need = row_indent(item->depth, cfg) + width_of(fzt_item_name(item)) + COL_GAP;
    if (need > *col) *col = need;
}

// Where the description column starts, fitting the entries of the folder you are in (the top
// level until one is entered), so it moves only as folders are entered or left (FT-14).
static int64_t desc_column(const struct fzt_context *ctx, const struct fzt_config *cfg) {
    int64_t col = 12;
    const struct fzt_items *all = &ctx->all_items;
    int64_t folder = fzt_scope_parent(ctx);
    if (folder >= 0 && (size_t)folder < all->len) {
        const struct fzt_indexes *children = &all->items[folder].children;
        for (size_t k = 0; k < children->len; k++) {
            if (children->items[k] < all->len) fit(&all->items[children->items[k]], cfg, &col);
        }
        return col;
    }
    for (size_t i = 0; i < all->len; i++) {
        if (all->items[i].parent_idx < 0) fit(&all->items[i], cfg, &col);
    }
    return col;
}

// Whether a row sits outside the folder you entered: a row of a level above it, or the folder's
// own row. Before a folder is entered nothing is.
static bool outside_entered_folder(const struct fzt_context *ctx, const struct fzt_item *item) {
    int64_t folder = fzt_scope_parent(ctx);
    if (folder < 0) return false;
    int64_t p = item->parent_idx;
    while (p >= 0 && (size_t)p < ctx->all_items.len) {
        if (p == folder) return false;
        p = ctx->all_items.items[p].parent_idx;
    }
    return true;
}

// name cut on a cluster boundary to fit w cells, its last an ellipsis, in out.
static void cut_name(str name, int64_t w, struct buf *out) {
    if (w > 1) {
        int64_t used = 0;
        int32_t state = -1;
        while (name.len > 0) {
            struct uniseg_cluster cl = uniseg_first_grapheme_cluster(name, state);
            int64_t cw = cl.width > 1 ? (int64_t)cl.width : 1;
            if (used + cw > w - 1) break;
            fzt_add(out, cl.cluster);
            used += cw;
            name = cl.rest;
            state = cl.state;
        }
    }
    fzt_add(out, STR("…"));
}

// Draws keys right-aligned to end before column right, each a cap of its own, and returns the
// column the first cap starts at.
static int64_t draw_keycaps(struct fzt_canvas *c, const struct fzt_strings *keys, int64_t right, int64_t y) {
    int64_t total = 0;
    for (size_t i = 0; i < keys->len; i++) total += width_of(fzt_str(&keys->items[i])) + 3;
    int64_t x = right - total;
    int64_t start = x;
    struct buf cap = {0};
    for (size_t i = 0; i < keys->len; i++) {
        fzt_set(&cap, STR(" "));
        fzt_add(&cap, fzt_str(&keys->items[i]));
        fzt_add(&cap, STR(" "));
        int64_t cw = width_of(fzt_str(&cap));
        fzt_draw_text(c, x, y, fzt_str(&cap), FZT_KEYCAP_STYLE, cw);
        x += cw + 1;
    }
    fzt_text_drop(&cap);
    return start;
}

// The folder you are in as a full path with a trailing separator, cut from the left to fit
// max_w, in out.
static void scoped_path(const struct fzt_context *ctx, int64_t max_w, struct buf *out) {
    struct buf path = {0};
    fzt_item_full_path(ctx, fzt_scope_parent(ctx), &path);
    char sep = fzt_is_windows() ? '\\' : '/';
    if (path.len == 0 || path.ptr[path.len - 1] != sep) fzt_add_byte(&path, sep);
    str p = fzt_str(&path);
    int64_t chars = (int64_t)utf8_count(p);
    if (max_w > 1 && chars > max_w) {
        // The last max_w - 1 characters after an ellipsis.
        size_t at = 0;
        for (int64_t skip = chars - (max_w - 1); skip > 0; skip--) (void)utf8_next(p, &at);
        fzt_add(out, STR("…"));
        fzt_add(out, str_slice(p, at, p.len - at));
    } else {
        fzt_add(out, p);
    }
    fzt_text_drop(&path);
}

// How much of line a row of width columns takes: whole words, or as much of one as fits where it alone is wider.
static size_t row_taken(str line, int64_t width) {
    int64_t col = 0;
    int32_t state = -1;
    size_t space = 0;
    str rest = line;
    while (rest.len > 0) {
        const struct uniseg_cluster cl = uniseg_first_grapheme_cluster(rest, state);
        const size_t at = line.len - rest.len;
        col += cl.width > 1 ? (int64_t)cl.width : 1;
        if (str_eq(cl.cluster, STR(" "))) space = at;
        if (col > width) return space > 0 ? space : at;
        rest = cl.rest;
        state = cl.state;
    }
    return line.len;
}

// Draws the latest command result as a box of FZT_PANEL_ROWS rows at y.
static void draw_panel(struct fzt_canvas *c, const struct fzt_panel *p, int64_t border_offset, int64_t y,
                       int64_t w) {
    fzt_color color = p->style == FZT_PANEL_OK       ? FZT_TITLE_SUCCESS_FG
                      : p->style == FZT_PANEL_FAILED ? FZT_TITLE_ERROR_FG
                                                     : FZT_TITLE_NEUTRAL_FG;
    struct fzt_style style = fg_style(color);
    struct fzt_style edge = p->lines.len == 0 ? fg_style(FZT_BORDER_FG) : style;
    int64_t left = border_offset;
    int64_t right = w - border_offset - 1;
    int64_t bottom = y + FZT_PANEL_ROWS - 1;
    put(c, left, y, 0x250C, edge);
    put(c, right, y, 0x2510, edge);
    put(c, left, bottom, 0x2514, edge);
    put(c, right, bottom, 0x2518, edge);
    for (int64_t x = left + 1; x < right; x++) {
        put(c, x, y, 0x2500, edge);
        put(c, x, bottom, 0x2500, edge);
    }
    for (int64_t row = y + 1; row < bottom; row++) {
        put(c, left, row, 0x2502, edge);
        put(c, right, row, 0x2502, edge);
    }
    fzt_draw_text(c, left + 2, y, STR(" command output "), fg_style(FZT_BORDER_FG), right - left - 3);
    int64_t x = left + 2;
    int64_t width = right - x - 1;
    if (p->lines.len == 0) {
        fzt_draw_text(c, x, y + 1, STR("nothing run yet"),
                      (struct fzt_style){.fg = FZT_PANEL_HINT_FG, .attrs = FZT_ITALIC}, width);
        return;
    }
    // A line longer than the box goes on in its next row; what has no row left ends in an ellipsis.
    int64_t row = 0;
    for (size_t i = 0; i < p->lines.len; i++) {
        str line = fzt_str(&p->lines.items[i]);
        while (line.len > 0 && row < (int64_t)FZT_PANEL_LINES) {
            const size_t taken = row_taken(line, width);
            if (taken == 0) return;
            const str piece = str_slice(line, 0, taken);
            line = str_slice(line, taken, line.len - taken);
            while (line.len > 0 && line.ptr[0] == ' ') line = str_slice(line, 1, line.len - 1);
            const bool cut = row == (int64_t)FZT_PANEL_LINES - 1 && (line.len > 0 || i + 1 < p->lines.len || p->clipped);
            const int64_t drawn = fzt_draw_text(c, x, y + 1 + row, piece, style, cut ? width - 2 : width);
            if (cut) fzt_draw_text(c, x + drawn, y + 1 + row, STR(" …"), style, 2);
            row++;
        }
    }
}

// Follows a tag search's query with the rest of the tag its last term resolved to and, past
// that, the terms that matched no tag.
static void draw_tag_prompt(struct fzt_canvas *c, const struct fzt_context *ctx, int64_t x, int64_t y, int64_t w,
                            fzt_color bgc) {
    struct buf text = {0};
    fzt_query_text(ctx, &text);
    int64_t used = width_of(fzt_str(&text));
    if (ctx->cursor == (int64_t)ctx->query.len) {
        fzt_set(&text, STR(""));
        fzt_tag_ghost(ctx, &text);
        if (text.len > 0) {
            fzt_draw_text(c, x + used, y, fzt_str(&text), on(fg_style(FZT_GHOST_FG), bgc), w - used);
            used += width_of(fzt_str(&text));
        }
    }
    fzt_set(&text, STR("  no tag: "));
    bool any = false;
    for (size_t i = 0; i < ctx->tag_terms.len; i++) {
        if (ctx->tag_terms.items[i].tag.len > 0) continue;
        if (any) fzt_add(&text, STR(", "));
        fzt_add(&text, fzt_str(&ctx->tag_terms.items[i].term));
        any = true;
    }
    if (!any && ctx->filtered.len == 0) {
        fzt_set(&text, STR("  nothing found"));
        any = true;
    }
    if (any && w - used > 2) fzt_draw_text(c, x + used, y, fzt_str(&text), on(fg_style(FZT_TITLE_ERROR_FG), bgc), w - used);
    fzt_text_drop(&text);
}

static bool tag_matched(const struct fzt_tag_terms *terms, str tag) {
    for (size_t i = 0; i < terms->len; i++) {
        if (fzt_strings_has(&terms->items[i].tags, tag)) return true;
    }
    return false;
}

// Draws an item's tags in the description column, every tag a search word matched highlighted.
static void draw_tags(struct fzt_canvas *c, int64_t x, int64_t y, const struct fzt_item *item,
                      const struct fzt_tag_terms *terms, bool has_bg, int64_t max_w) {
    int64_t end = x + max_w;
    for (size_t i = 0; i < item->tags.len; i++) {
        str tag = fzt_str(&item->tags.items[i]);
        struct fzt_style style = tag_matched(terms, tag) ? bold(fg_style(FZT_HIGHLIGHT_FG)) : fg_style(FZT_GHOST_FG);
        if (has_bg) style.bg = FZT_SELECTION_BG;
        if (i > 0) x++;
        if (x >= end) return;
        fzt_draw_text(c, x, y, tag, style, end - x);
        x += width_of(tag);
    }
}

// Puts a checklist's ticked count at the search box's right end.
static void draw_tick_count(struct fzt_canvas *c, const struct fzt_state *s, int64_t right, int64_t y,
                            fzt_color bgc) {
    struct fzt_items ticked = {0};
    fzt_ticked(s, &ticked);
    struct buf label = {0};
    fzt_addf(&label, "%zu ticked", ticked.len);
    fzt_items_drop(&ticked);
    int64_t lw = width_of(fzt_str(&label));
    int64_t x = right - lw - 2;
    put(c, x, y, FZT_TICKED_ICON, on(fg_style(FZT_TICKED_FG), bgc));
    put(c, x + 1, y, ' ', bg_style(bgc));
    fzt_draw_text(c, x + 2, y, fzt_str(&label), on(fg_style(FZT_HINT_FG), bgc), lw);
    fzt_text_drop(&label);
}

// The prompt's text drawn reversed over its selected first characters.
struct selected_text {
    struct fzt_style style;
    size_t offset;
    int64_t selected;
};

static struct fzt_style selected_style_at(const void *data, size_t i) {
    const struct selected_text *t = data;
    if ((int64_t)(t->offset + i) >= t->selected) return t->style;
    struct fzt_style st = t->style;
    st.attrs |= FZT_REVERSE;
    return st;
}

// Draws the search box at row y and returns the row after it.
static int64_t draw_prompt_bar(struct fzt_canvas *c, const struct fzt_state *s, const struct fzt_config *cfg,
                               int64_t w, int64_t y, int64_t border_offset) {
    const struct fzt_context *ctx = fzt_top_c(s);
    fzt_color prompt_bg = FZT_PROMPT_SURFACE_BG;
    struct fzt_style border_style = fg_style(FZT_BORDER_FG);
    uint32_t prompt_icon;
    struct fzt_style prompt_icon_style;
    if (s->prompt_mode.len > 0) {
        prompt_icon = s->has_prompt_icon ? s->prompt_icon : 0xF002;
        prompt_icon_style = on(bold(fg_style(FZT_SEARCH_MODE_FG)), prompt_bg);
    } else if (s->has_inspect_target) {
        // A gear while the item editor inspects a row.
        prompt_icon = 0x2699;
        prompt_icon_style = on(fg_style(FZT_HINT_FG), prompt_bg);
    } else if (ctx->nav_mode) {
        prompt_icon = 0xF0A9;
        prompt_icon_style = on(fg_style(FZT_NAV_MODE_FG), prompt_bg);
    } else {
        prompt_icon = fzt_tag_search_on(s) ? 0xF02B : 0xF002;
        prompt_icon_style = on(bold(fg_style(FZT_SEARCH_MODE_FG)), prompt_bg);
    }
    int64_t prompt_len = 2;

    put(c, border_offset, y, 0x250C, border_style);
    for (int64_t x = border_offset + 1; x < w - border_offset - 1; x++) put(c, x, y, 0x2500, border_style);
    put(c, w - border_offset - 1, y, 0x2510, border_style);
    y++;

    put(c, border_offset, y, 0x2502, border_style);
    for (int64_t x = border_offset + 1; x < w - border_offset - 1; x++) put(c, x, y, ' ', bg_style(prompt_bg));
    put(c, w - border_offset - 1, y, 0x2502, border_style);

    int64_t px = border_offset + 1;
    int64_t pw = w - border_offset * 2 - 2;
    put(c, px, y, prompt_icon, prompt_icon_style);
    put(c, px + 1, y, ' ', bg_style(prompt_bg));
    int64_t tx = px + prompt_len;

    int64_t scope_len = 0;
    if (s->contexts.len > 1 && ctx->has_prompt_icon) {
        put(c, tx + scope_len, y, ctx->prompt_icon, on(fg_style(FZT_PATH_FG), prompt_bg));
        scope_len++;
        put(c, tx + scope_len, y, ' ', bg_style(prompt_bg));
        scope_len++;
    }

    struct fzt_style locked = on(fg_style(FZT_PATH_FG), prompt_bg);
    if (cfg->scoped_view && ctx->scope.len > 1) {
        struct buf path = {0};
        scoped_path(ctx, (pw - prompt_len - scope_len) / 2, &path);
        fzt_draw_text(c, tx + scope_len, y, fzt_str(&path), locked, pw - prompt_len - scope_len);
        scope_len += width_of(fzt_str(&path)) + 1;
        fzt_text_drop(&path);
    } else if (ctx->scope.len > 1) {
        for (size_t l = 1; l < ctx->scope.len; l++) {
            int64_t p = ctx->scope.items[l].parent_idx;
            if (p < 0 || (size_t)p >= ctx->all_items.len) continue;
            str name = fzt_item_name(&ctx->all_items.items[p]);
            fzt_draw_text(c, tx + scope_len, y, name, locked, pw - prompt_len - scope_len);
            scope_len += width_of(name);
            put(c, tx + scope_len, y, ' ', locked);
            scope_len++;
        }
    }

    int64_t qx = tx + scope_len;
    int64_t content_x = qx;
    int64_t content_w = pw - prompt_len - scope_len;
    struct fzt_style hint_style = {.fg = FZT_HINT_FG, .bg = prompt_bg, .attrs = FZT_ITALIC};
    struct fzt_style query_style = on(fg_style(FZT_QUERY_FG), prompt_bg);
    struct buf text = {0};

    if (s->prompt_mode.len > 0) {
        size_t cursor = s->prompt_cursor < 0 ? 0 : (size_t)s->prompt_cursor;
        if (cursor > s->prompt_query.len) cursor = s->prompt_query.len;
        size_t offset = query_start(&s->prompt_query, cursor, content_w);
        if (s->prompt_query.len > 0) {
            runes_range(&s->prompt_query, offset, s->prompt_query.len, &text);
            struct selected_text sel = {query_style, offset, s->prompt_selected};
            fzt_draw_clusters(c, content_x, y, fzt_str(&text), content_w, selected_style_at, &sel);
        } else {
            str hint = s->prompt_placeholder.len == 0 ? STR("search…") : fzt_str(&s->prompt_placeholder);
            fzt_draw_text(c, content_x, y, hint, hint_style, content_w);
        }
        runes_range(&s->prompt_query, offset, cursor, &text);
        c->show_cursor(c->self, content_x + width_of(fzt_str(&text)), y);
    } else if (str_eq(fzt_str(&s->edit_mode), STR("rename"))) {
        // A rename or a property edit types its text here.
        size_t end = s->edit_buffer.len;
        runes_range(&s->edit_buffer, query_start(&s->edit_buffer, end, content_w), end, &text);
        fzt_draw_text(c, content_x, y, fzt_str(&text), query_style, content_w);
        c->show_cursor(c->self, content_x + width_of(fzt_str(&text)), y);
    } else if (ctx->query.len > 0) {
        size_t cursor = ctx->cursor < 0 ? 0 : (size_t)ctx->cursor;
        if (cursor > ctx->query.len) cursor = ctx->query.len;
        size_t offset = query_start(&ctx->query, cursor, content_w);
        runes_range(&ctx->query, offset, ctx->query.len, &text);
        fzt_draw_text(c, content_x, y, fzt_str(&text), query_style, content_w);
        struct buf before = {0};
        runes_range(&ctx->query, offset, cursor, &before);
        c->show_cursor(c->self, content_x + width_of(fzt_str(&before)), y);
        fzt_text_drop(&before);
        if (fzt_tag_search_active(ctx)) {
            draw_tag_prompt(c, ctx, content_x, y, content_w, prompt_bg);
        } else if (ctx->filtered.len == 0 && ctx->tree_cursor < 0 && ctx->all_items.len > 0) {
            // On a row the arrows went to, what stands here is its name, and nothing was looked for.
            int64_t qw = width_of(fzt_str(&text));
            fzt_draw_text(c, content_x + qw, y, s->loading ? STR("  searching…") : STR("  nothing found"),
                          s->loading ? hint_style : on(fg_style(FZT_TITLE_ERROR_FG), prompt_bg), content_w - qw);
        } else if (cursor == ctx->query.len) {
            struct buf ghost = {0};
            struct buf whole = {0};
            fzt_query_text(ctx, &whole);
            if (fzt_name_ghost(ctx, fzt_str(&whole), &ghost)) {
                int64_t qw = width_of(fzt_str(&text));
                fzt_draw_text(c, content_x + qw, y, fzt_str(&ghost), on(fg_style(FZT_GHOST_FG), prompt_bg),
                              content_w - qw);
            }
            fzt_text_drop(&whole);
            fzt_text_drop(&ghost);
        }
    } else if (ctx->search_active || ctx->scope.len > 1) {
        str hint = cfg->scoped_view && cfg->folders_only && ctx->scope.len > 1 && ctx->tree_cursor < 0
                       ? STR("Enter picks this folder, Right opens one, or type to search…")
                       : STR("search…");
        fzt_draw_text(c, qx, y, hint, hint_style, pw - prompt_len - scope_len);
        c->show_cursor(c->self, qx, y);
    } else {
        fzt_draw_text(c, qx, y, STR("type to search…"), hint_style, pw - prompt_len - scope_len);
        c->show_cursor(c->self, qx, y);
    }
    fzt_text_drop(&text);
    if (fzt_has_checklist(s)) draw_tick_count(c, s, w - border_offset - 2, y, prompt_bg);
    y++;

    put(c, border_offset, y, 0x2514, border_style);
    for (int64_t x = border_offset + 1; x < w - border_offset - 1; x++) put(c, x, y, 0x2500, border_style);
    put(c, w - border_offset - 1, y, 0x2518, border_style);
    return y + 1;
}

// Shows where a list longer than its rows is scrolled to: a thumb on the right border (or the
// last column), its height the share on screen and its place the share scrolled past.
static void draw_scroll_thumb(struct fzt_canvas *c, int64_t x, int64_t top, int64_t space, int64_t total,
                              int64_t offset) {
    if (space <= 0 || total <= space) return;
    int64_t thumb = (space * space + total / 2) / total;
    if (thumb < 1) thumb = 1;
    int64_t most = space - 1 > 1 ? space - 1 : 1;
    if (thumb > most) thumb = most;
    int64_t max_offset = total - space;
    if (offset < 0) offset = 0;
    if (offset > max_offset) offset = max_offset;
    int64_t start = (offset * (space - thumb) + max_offset / 2) / max_offset;
    for (int64_t i = start; i < start + thumb; i++) put(c, x, top + i, 0x2588, fg_style(FZT_BORDER_FG));
}

// A row's field over the row's style, in the field's own colours where its input gave some (Go:
// drawRowText with styledField): a styled character's foreground replaces the row's, its
// attributes add to the row's, and the row's background stays.
struct row_text {
    struct fzt_style base;
    const struct fzt_styled *styled;
};

static struct fzt_style row_text_style(const void *data, size_t i) {
    const struct row_text *t = data;
    struct fzt_style style = t->base;
    if (t->styled != nullptr && i < t->styled->len) {
        const struct fzt_styled_rune *r = &t->styled->items[i];
        if (r->style.fg != FZT_COLOR_DEFAULT) style.fg = r->style.fg;
        style.attrs |= r->style.attrs;
    }
    return style;
}

static void draw_row_text(struct fzt_canvas *c, int64_t x, int64_t y, str text, const struct fzt_item *item,
                          size_t field, struct fzt_style base, int64_t max_w) {
    struct row_text t = {base, field < item->styled_fields.len ? &item->styled_fields.items[field] : nullptr};
    fzt_draw_clusters(c, x, y, text, max_w, row_text_style, &t);
}

// Draws one row: its selection mark, indent, icon, name, and description or tags or keycaps (Go:
// drawTreeRow).
static void draw_tree_row(struct fzt_canvas *c, struct fzt_row row, bool is_selected, bool is_top_match,
                          const struct fzt_context *ctx, const struct fzt_config *cfg, int64_t border_offset,
                          int64_t y, int64_t w, int64_t name_col) {
    const struct fzt_item *item = fzt_row_item(ctx, row);
    int64_t depth = row.flat ? 0 : item->depth;
    bool has_bg = is_selected || is_top_match;
    struct fzt_style plain = has_bg ? bg_style(FZT_SELECTION_BG) : (struct fzt_style){0};
    if (has_bg) {
        for (int64_t x = border_offset; x < w - border_offset; x++) put(c, x, y, ' ', bg_style(FZT_SELECTION_BG));
    }

    int64_t x = border_offset;
    if (is_selected) {
        fzt_draw_text(c, x, y, STR(" "), on(bold(fg_style(FZT_FOLDER_ICON_FG)), FZT_SELECTION_BG), 2);
    } else {
        fzt_draw_text(c, x, y, STR("  "), plain, 2);
    }
    x += 2;

    int64_t indent = row_indent(depth, cfg);
    for (int64_t i = 0; i < indent; i++) put(c, x + i, y, ' ', plain);
    x += indent;

    bool check = fzt_is_check_row(ctx, item);
    uint32_t icon;
    struct fzt_style icon_style;
    if (item->is_property) {
        icon = 0x2699;
        icon_style = fg_style(FZT_HINT_FG);
    } else if (check && item->ticked) {
        icon = FZT_TICKED_ICON;
        icon_style = bold(fg_style(FZT_TICKED_FG));
    } else if (check) {
        icon = FZT_UNTICKED_ICON;
        icon_style = fg_style(FZT_UNTICKED_FG);
    } else if (item->has_children || item->is_dir) {
        icon = 0xF024B;
        icon_style = bold(fg_style(FZT_FOLDER_ICON_FG));
    } else {
        icon = 0xF15B;
        icon_style = fg_style(FZT_FILE_ICON_FG);
    }
    if (has_bg) icon_style.bg = FZT_SELECTION_BG;
    put(c, x, y, icon, icon_style);
    x += 2;
    put(c, x, y, ' ', plain);
    x += 1;

    str name = fzt_item_name(item);
    struct fzt_style name_style = item->has_children ? bold(fg_style(FZT_FOLDER_NAME_FG))
                                  : is_selected      ? fg_style(FZT_QUERY_FG)
                                                     : (struct fzt_style){0};
    if (has_bg) name_style.bg = FZT_SELECTION_BG;
    int64_t name_width = name_col - indent;
    struct buf cut = {0};
    if (width_of(name) + COL_GAP > name_width && outside_entered_folder(ctx, item)) {
        cut_name(name, name_width - COL_GAP, &cut);
        name = fzt_str(&cut);
    } else if (name_width < width_of(name) + 1) {
        name_width = width_of(name) + 1;
    }
    draw_row_text(c, x, y, name, item, 0, name_style, name_width);
    fzt_text_drop(&cut);
    x += name_width;

    if (fzt_tag_search_active(ctx)) {
        int64_t remaining = w - x - border_offset;
        if (remaining > 0) draw_tags(c, x, y, item, &ctx->tag_terms, has_bg, remaining);
    } else if (item->fields.len > 1) {
        int64_t remaining = w - x - border_offset;
        if (item->has_keys && item->keys.len > 0) remaining = draw_keycaps(c, &item->keys, w - border_offset, y) - x - 2;
        if (remaining > 0) draw_row_text(c, x, y, fzt_str(&item->fields.items[1]), item, 1, plain, remaining);
    }
}

static void draw_border_bottom(struct fzt_canvas *c, int64_t w, int64_t y) {
    struct fzt_style style = fg_style(FZT_BORDER_FG);
    put(c, 0, y, 0x2514, style);
    for (int64_t x = 1; x < w - 1; x++) put(c, x, y, 0x2500, style);
    put(c, w - 1, y, 0x2518, style);
}

static void draw_border_sides(struct fzt_canvas *c, int64_t w, int64_t top_y, int64_t bottom_y) {
    struct fzt_style style = fg_style(FZT_BORDER_FG);
    for (int64_t y = top_y + 1; y < bottom_y; y++) {
        put(c, 0, y, 0x2502, style);
        put(c, w - 1, y, 0x2502, style);
    }
}

void fzt_draw_tree(struct fzt_canvas *c, struct fzt_state *s, const struct fzt_config *cfg, int64_t w,
                   int64_t start_y, int64_t h) {
    int64_t border_offset = 0;
    int64_t y = start_y;

    if (cfg->border) {
        struct buf title = {0};
        int32_t title_style = border_title(s, cfg, &title);
        str icon = s->dirty ? STR("●") : fzt_str(&s->sync_icon);
        fzt_draw_border_top_with_title(c, w, y, fzt_str(&title), fzt_str(&cfg->title_pos), title_style,
                                       fzt_is_pulsing(s), icon, fzt_str(&cfg->label));
        fzt_text_drop(&title);
        y++;
        border_offset = 1;
    }

    if (fzt_panel_rows(s, cfg) > 0) {
        draw_panel(c, &s->panel, border_offset, y, w);
        y += FZT_PANEL_ROWS;
    }

    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    int64_t name_col = desc_column(fzt_top_c(s), cfg);

    if (!cfg->hide_prompt_bar) y = draw_prompt_bar(c, s, cfg, w, y, border_offset);

    struct fzt_context *ctx = fzt_top(s);
    bool has_query = ctx->query.len > 0;

    if (ctx->headers.len > 0) {
        const struct fzt_item *hdr = &ctx->headers.items[0];
        struct fzt_style hdr_style = bold(fg_style(FZT_HEADER_FG));
        int64_t x = border_offset + 5;
        for (size_t fi = 0; fi < hdr->fields.len; fi++) {
            int64_t col_w = fi > 0 ? 0 : name_col;
            str text = fi == 1 && fzt_tag_search_active(ctx) ? STR("tags") : fzt_str(&hdr->fields.items[fi]);
            fzt_draw_text(c, x, y, text, hdr_style, w - x - border_offset);
            x += col_w;
        }
        y++;
        for (int64_t sx = border_offset + 1; sx < w - border_offset; sx++) {
            put(c, sx, y, 0x2500, fg_style(FZT_SEPARATOR_FG));
        }
        y++;
    }

    int64_t tree_space = h - (y - start_y) - border_offset;
    int64_t top_match = has_query && ctx->filtered.len > 0 ? fzt_find_in_all(ctx, &ctx->filtered.items[0]) : -1;
    int64_t total = (int64_t)visible.len;
    fzt_scroll(ctx, visible.len, tree_space);

    bool scrolls = total > tree_space;
    int64_t row_w = scrolls && !cfg->border ? w - 1 : w;

    for (int64_t i = 0; i < tree_space; i++) {
        int64_t vi = ctx->tree_offset + i;
        if (vi >= total) break;
        struct fzt_row row = visible.items[vi];
        bool is_selected = vi == ctx->tree_cursor;
        bool is_top_match = has_query && (int64_t)row.idx == top_match && !is_selected;
        draw_tree_row(c, row, is_selected, is_top_match, ctx, cfg, border_offset, y + i, row_w, name_col);
        if (fzt_strings_has(&s->overruns, fzt_str(&fzt_row_item(ctx, row)->path))) {
            put(c, row_w - border_offset - 2, y + i, '!', bold(fg_style(FZT_TITLE_ERROR_FG)));
        }
    }

    if (cfg->border) {
        draw_border_bottom(c, w, start_y + h - 1);
        draw_border_sides(c, w, start_y, start_y + h - 1);
    }
    if (scrolls) draw_scroll_thumb(c, w - 1, y, tree_space, total, ctx->tree_offset);
    FZT_LIST_DROP(&visible);
}

static bool is_private_use(uint32_t r) {
    return (r >= 0xE000U && r <= 0xF8FFU) || r >= 0xF0000U;
}

// The cells a border title's cluster takes: a Nerd Font icon (a private-use character) takes two,
// its glyph and a space, as in the rows.
static int64_t title_cell(struct uniseg_cluster cl) {
    int64_t cells = cl.width > 1 ? (int64_t)cl.width : 1;
    size_t at = 0;
    uint32_t r = utf8_next(cl.cluster, &at);
    if (at == cl.cluster.len && is_private_use(r)) cells = 2;
    return cells;
}

void fzt_draw_border_top_with_title(struct fzt_canvas *c, int64_t w, int64_t y, str title, str pos,
                                    int32_t title_style, bool pulse, str sync_icon, str label) {
    struct fzt_style border_style = fg_style(FZT_BORDER_FG);
    put(c, 0, y, 0x250C, border_style);
    for (int64_t x = 1; x < w - 1; x++) put(c, x, y, 0x2500, border_style);
    put(c, w - 1, y, 0x2510, border_style);

    if (title.len > 0) {
        int64_t max_title = w - 6;
        if (max_title < 1) return;
        // The clusters that fit in max_title cells.
        int64_t title_w = 0;
        size_t fits = 0;
        str rest = title;
        int32_t state = -1;
        while (rest.len > 0) {
            struct uniseg_cluster cl = uniseg_first_grapheme_cluster(rest, state);
            int64_t cells = title_cell(cl);
            if (title_w + cells > max_title) break;
            title_w += cells;
            fits = title.len - cl.rest.len;
            rest = cl.rest;
            state = cl.state;
        }
        int64_t start_x = str_eq(pos, STR("center")) ? (w - title_w - 2) / 2
                          : str_eq(pos, STR("right")) ? w - title_w - 3
                                                      : 2;
        if (start_x < 2) start_x = 2;
        fzt_color color = title_style == 1   ? FZT_TITLE_SUCCESS_FG
                          : title_style == 2 ? FZT_TITLE_ERROR_FG
                          : title_style == 3 ? FZT_TITLE_NEUTRAL_FG
                          : title_style == 4 ? FZT_NAV_MODE_FG
                          : title_style == 5 ? FZT_SEARCH_MODE_FG
                                             : FZT_TITLE_FG;
        struct fzt_style t_style = bold(fg_style(color));
        if (pulse) t_style.attrs |= FZT_REVERSE;
        put(c, start_x, y, ' ', border_style);
        int64_t x = start_x + 1;
        rest = str_slice(title, 0, fits);
        state = -1;
        while (rest.len > 0) {
            struct uniseg_cluster cl = uniseg_first_grapheme_cluster(rest, state);
            int64_t n = title_cell(cl);
            c->set_content(c->self, x, y, cl.cluster, t_style);
            if (n == 2 && width_of(cl.cluster) < 2) put(c, x + 1, y, ' ', t_style);
            x += n;
            rest = cl.rest;
            state = cl.state;
        }
        put(c, x, y, ' ', border_style);
    }

    if (sync_icon.len > 0) {
        int64_t n = (int64_t)utf8_count(sync_icon);
        int64_t i_start = w - n - 3;
        if (i_start > 2) {
            struct fzt_style i_style = str_eq(sync_icon, STR(FZT_SYNC_FAILED_ICON)) ? fg_style(FZT_SYNC_FAILED_FG)
                                                                                     : fg_style(FZT_SYNC_ICON_FG);
            put(c, i_start, y, ' ', border_style);
            size_t at = 0;
            for (int64_t i = 0; at < sync_icon.len; i++) put(c, i_start + 1 + i, y, utf8_next(sync_icon, &at), i_style);
            put(c, i_start + 1 + n, y, ' ', border_style);
        }
    }

    if (label.len > 0) {
        int64_t l_start = 2;
        put(c, l_start, y, ' ', border_style);
        int64_t lw = fzt_draw_text(c, l_start + 1, y, label, fg_style(FZT_LABEL_FG), w - 6 > 0 ? w - 6 : 0);
        put(c, l_start + 1 + lw, y, ' ', border_style);
    }
}

// A canvas over a rectangle of another, so a whole fzt frame can be drawn inside it.
struct inset {
    struct fzt_canvas *c;
    int64_t x;
    int64_t y;
    int64_t w;
    int64_t h;
};

static void inset_set_content(void *self, int64_t x, int64_t y, str cluster, struct fzt_style style) {
    struct inset *in = self;
    if (x >= 0 && y >= 0 && x < in->w && y < in->h) in->c->set_content(in->c->self, in->x + x, in->y + y, cluster, style);
}

static void inset_size(void *self, int64_t *w, int64_t *h) {
    const struct inset *in = self;
    *w = in->w;
    *h = in->h;
}

static void inset_show_cursor(void *self, int64_t x, int64_t y) {
    struct inset *in = self;
    in->c->show_cursor(in->c->self, in->x + x, in->y + y);
}

static void inset_hide_cursor(void *self) {
    struct inset *in = self;
    in->c->hide_cursor(in->c->self);
}

// Draws the `/` pop-up: the fzt underneath faded, then the pop-up as an fzt of its own in the box
// fzt_key_popup_box places it in (Go: drawKeyPopup).
static void draw_key_popup(struct fzt_canvas *c, struct fzt_state *s, const struct fzt_config *cfg, int64_t w,
                           int64_t start_y, int64_t h) {
    // The fzt underneath, as if the pop-up were closed.
    struct fzt_mem_screen mem;
    fzt_mem_screen_init(&mem, w, start_y + h);
    struct fzt_canvas mc = fzt_mem_screen_canvas(&mem);
    s->contexts.len--;
    fzt_draw_unified(&mc, s, cfg, w, start_y, h);
    s->contexts.len++;

    for (int64_t y = start_y; y < start_y + h; y++) {
        for (int64_t x = 0; x < w; x++) {
            str text;
            struct fzt_style style;
            if (fzt_mem_screen_cell(&mem, x, y, &text, &style) == 0) continue;
            c->set_content(c->self, x, y, text, on(fg_style(FZT_UNDER_POPUP_FG), style.bg));
        }
    }
    fzt_mem_screen_drop(&mem);

    struct fzt_box box = fzt_key_popup_box(s, cfg, w, h);
    struct inset in = {c, box.x, start_y + box.y, box.w, box.h};
    struct fzt_canvas boxed = {
        .self = &in,
        .set_content = inset_set_content,
        .size = inset_size,
        .show_cursor = inset_show_cursor,
        .hide_cursor = inset_hide_cursor,
    };
    for (int64_t yy = 0; yy < box.h; yy++) {
        for (int64_t xx = 0; xx < box.w; xx++) boxed.set_content(boxed.self, xx, yy, STR(" "), (struct fzt_style){0});
    }
    str name = fzt_key_popup_for(s);
    struct fzt_config view_cfg = {.border = true, .tiered = cfg->tiered};
    fzt_set(&view_cfg.title, STR("/  what you can do "));
    if (name.len == 0) {
        fzt_add(&view_cfg.title, STR("here"));
    } else {
        fzt_add(&view_cfg.title, STR("with "));
        fzt_add(&view_cfg.title, name);
    }
    boxed.hide_cursor(boxed.self);
    // The pop-up alone, drawn as an fzt of its own state (its context borrowed, not copied).
    struct fzt_state view = {
        .contexts = {.items = &s->contexts.items[s->contexts.len - 1], .len = 1, .cap = 1},
    };
    fzt_draw_tree(&boxed, &view, &view_cfg, box.w, 0, box.h);
    fzt_text_drop(&view_cfg.title);
}
