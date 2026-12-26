// Items, the tree state and its operations: the context stack, scopes, the visible rows and the
// search.
#include "internal.h"

#include <platform/core.h>

// --- Contexts

void fzt_query_text(const struct fzt_context *ctx, struct buf *out) {
    fzt_runes_text(&ctx->query, out);
}

bool fzt_expanded(const struct fzt_context *ctx, size_t idx) {
    return fzt_flag(&ctx->tree_expanded, idx);
}

int64_t fzt_scope_parent(const struct fzt_context *ctx) {
    return ctx->scope.len == 0 ? -1 : ctx->scope.items[ctx->scope.len - 1].parent_idx;
}

int64_t fzt_find_in_all(const struct fzt_context *ctx, const struct fzt_match *m) {
    return m->idx < ctx->all_items.len ? (int64_t)m->idx : -1;
}

void fzt_scopes_clear(struct fzt_scopes *scope) {
    for (size_t i = 0; i < scope->len; i++) {
        FZT_LIST_DROP(&scope->items[i].query);
        FZT_LIST_DROP(&scope->items[i].opened);
    }
    scope->len = 0;
}

void fzt_context_drop(struct fzt_context *ctx) {
    fzt_items_drop(&ctx->all_items);
    FZT_LIST_DROP(&ctx->items);
    fzt_matches_drop(&ctx->filtered);
    FZT_LIST_DROP(&ctx->query);
    fzt_tag_terms_clear(&ctx->tag_terms);
    FZT_LIST_DROP(&ctx->tag_terms);
    fzt_flags_drop(&ctx->tree_expanded);
    fzt_flags_drop(&ctx->query_expanded);
    fzt_scopes_clear(&ctx->scope);
    FZT_LIST_DROP(&ctx->scope);
    fzt_matches_drop(&ctx->tab_ranking);
    fzt_key_actions_drop(&ctx->key_actions);
    fzt_text_drop(&ctx->key_for);
    fzt_items_drop(&ctx->headers);
    *ctx = (struct fzt_context){0};
}

// --- The state

struct fzt_context *fzt_top(struct fzt_state *s) {
    if (s->contexts.len == 0) fault("fzt: a state with no context");
    return &s->contexts.items[s->contexts.len - 1];
}

const struct fzt_context *fzt_top_c(const struct fzt_state *s) {
    if (s->contexts.len == 0) fault("fzt: a state with no context");
    return &s->contexts.items[s->contexts.len - 1];
}

void fzt_state_drop(struct fzt_state *s) {
    for (size_t i = 0; i < s->contexts.len; i++) fzt_context_drop(&s->contexts.items[i]);
    FZT_LIST_DROP(&s->contexts);
    fzt_strings_drop(&s->version_registry);
    fzt_text_drop(&s->title_override);
    fzt_command_items_drop(&s->frontend_commands);
    fzt_text_drop(&s->frontend_name);
    fzt_text_drop(&s->frontend_version);
    fzt_text_drop(&s->identity_label);
    fzt_text_drop(&s->edit_mode);
    fzt_strings_drop(&s->env_tags);
    fzt_text_drop(&s->last_action_preview);
    fzt_text_drop(&s->prompt_mode);
    fzt_text_drop(&s->prompt_action);
    fzt_text_drop(&s->prompt_placeholder);
    FZT_LIST_DROP(&s->prompt_query);
    fzt_text_drop(&s->sync_icon);
    fzt_strings_drop(&s->panel.lines);
    fzt_strings_drop(&s->overruns);
    FZT_LIST_DROP(&s->edit_buffer);
    fzt_text_drop(&s->edit_orig_name);
    FZT_LIST_DROP(&s->inspect_item_idxs);
    fzt_text_drop(&s->config_dir);
    *s = (struct fzt_state){0};
}

int64_t fzt_now_ms(void) {
    return platform_unix_ms();
}

void fzt_set_title(struct fzt_state *s, str msg, int32_t style) {
    if (str_eq(fzt_str(&s->title_override), msg) && s->title_style == style) {
        s->pulse_until = fzt_now_ms() + FZT_PULSE_DURATION_MS;
    }
    fzt_set(&s->title_override, msg);
    s->title_style = style;
    s->sync_timer_shown = false;
    s->title_until_key = false;
}

void fzt_clear_title(struct fzt_state *s) {
    s->title_override.len = 0;
    s->title_style = 0;
    s->sync_timer_shown = false;
    s->title_until_key = false;
}

bool fzt_is_pulsing(const struct fzt_state *s) {
    return fzt_now_ms() < s->pulse_until;
}

void fzt_set_notice(struct fzt_state *s, str msg, int32_t style) {
    fzt_set_title(s, msg, style);
    s->title_until_key = true;
}

void fzt_set_prompt_text(struct fzt_state *s, str text, int64_t selected) {
    fzt_runes_set(&s->prompt_query, text);
    int64_t n = (int64_t)s->prompt_query.len;
    s->prompt_selected = selected < 0 ? 0 : selected > n ? n : selected;
    s->prompt_cursor = s->prompt_selected;
}

void fzt_set_panel(struct fzt_state *s, str text, int32_t style) {
    fzt_strings_drop(&s->panel.lines);
    size_t kept = 0;
    bool clipped = false;
    size_t start = 0;
    while (start < text.len) {
        str rest = str_slice(text, start, text.len - start);
        size_t nl = str_find(rest, STR("\n"));
        str line = str_slice(rest, 0, nl);
        start += nl == rest.len ? nl : nl + 1;
        // Rust's str::lines takes a \r before the \n off too; the trim below covers it.
        size_t end = line.len;
        while (end > 0 && (line.ptr[end - 1] == ' ' || line.ptr[end - 1] == '\t' || line.ptr[end - 1] == '\r')) end--;
        if (end == 0) continue;
        if (kept < FZT_PANEL_LINES) {
            fzt_strings_push(&s->panel.lines, str_slice(line, 0, end));
        } else {
            clipped = true;
        }
        kept++;
    }
    s->panel.style = style;
    s->panel.clipped = clipped;
}

int64_t fzt_panel_rows(const struct fzt_state *s, const struct fzt_config *cfg) {
    return cfg->show_panel || s->panel.lines.len > 0 ? FZT_PANEL_ROWS : 0;
}

void fzt_describe(const struct fzt_state *s, struct buf *out) {
    const struct fzt_context *ctx = fzt_top_c(s);
    fzt_add(out, ctx->kind == fzt_context_command ? STR("ctx=palette") : STR("ctx=normal"));
    if (ctx->scope.len > 0) fzt_addf(out, " scope=%zu", ctx->scope.len);
    fzt_add(out, ctx->search_active ? STR(" mode=search") : ctx->nav_mode ? STR(" mode=nav") : STR(" mode=tree"));
    if (ctx->query.len > 0) {
        fzt_add(out, STR(" query=\""));
        fzt_query_text(ctx, out);
        fzt_add_byte(out, '"');
    }
    if (s->edit_mode.len > 0) {
        fzt_add(out, STR(" edit="));
        fzt_add(out, fzt_str(&s->edit_mode));
    }
    if (s->has_inspect_target) fzt_addf(out, " inspect=%zu", s->inspect_target);
    if (s->dirty) fzt_add(out, STR(" dirty"));
    if (s->last_action_preview.len > 0) {
        fzt_add(out, STR(" last="));
        fzt_add(out, fzt_str(&s->last_action_preview));
    }
}

void fzt_input_arrived(struct fzt_state *s) {
    if (s->title_until_key) fzt_clear_title(s);
}

void fzt_enter_prompt_mode(struct fzt_state *s, str mode, str action, bool has_icon, uint32_t icon, str placeholder) {
    fzt_set(&s->prompt_mode, mode);
    fzt_set(&s->prompt_action, action);
    s->has_prompt_icon = has_icon;
    s->prompt_icon = icon;
    fzt_set(&s->prompt_placeholder, placeholder);
    s->prompt_query.len = 0;
    s->prompt_cursor = 0;
    s->prompt_selected = 0;
}

void fzt_exit_prompt_mode(struct fzt_state *s) {
    fzt_enter_prompt_mode(s, STR(""), STR(""), false, 0, STR(""));
}

void fzt_delete_prompt_selection(struct fzt_state *s) {
    fzt_runes_remove(&s->prompt_query, 0, (size_t)s->prompt_selected);
    s->prompt_selected = 0;
    s->prompt_cursor = 0;
}

void fzt_push_context(struct fzt_state *s, struct fzt_context *ctx) {
    *FZT_PUSH(&s->contexts) = *ctx;
    *ctx = (struct fzt_context){0};
}

void fzt_pop_context(struct fzt_state *s) {
    if (s->contexts.len > 1) {
        fzt_context_drop(&s->contexts.items[s->contexts.len - 1]);
        s->contexts.len--;
    }
}

// --- Rows

const struct fzt_item *fzt_row_item(const struct fzt_context *ctx, struct fzt_row row) {
    return &ctx->all_items.items[row.idx];
}

int64_t fzt_row_depth(const struct fzt_context *ctx, struct fzt_row row) {
    return row.flat ? 0 : ctx->all_items.items[row.idx].depth;
}

void fzt_state_new(struct fzt_state *s, struct fzt_items *items, const struct fzt_config *cfg,
                   struct fzt_ints *search_cols) {
    *s = (struct fzt_state){0};
    struct fzt_context ctx = {0};
    if (cfg->header_lines > 0 && cfg->header_lines <= items->len) {
        for (size_t i = 0; i < cfg->header_lines; i++) *fzt_items_push(&ctx.headers) = items->items[i];
        size_t rest = items->len - cfg->header_lines;
        for (size_t i = 0; i < rest; i++) items->items[i] = items->items[i + cfg->header_lines];
        items->len = rest;
    }
    ctx.all_items = *items;
    *items = (struct fzt_items){0};
    if (cfg->tiered) {
        fzt_root_items_of(&ctx.all_items, &ctx.items);
    } else {
        fzt_descendants_of(&ctx.all_items, -1, &ctx.items);
    }
    ctx.index = -1;
    FZT_PUSH(&ctx.scope)->parent_idx = -1;
    ctx.kind = fzt_context_normal;
    fzt_push_context(s, &ctx);
    s->scoped_view = cfg->scoped_view;
    s->tag_mode = cfg->tag_mode;
    s->edit_target_idx = 0;
    search_cols->len = 0;
    const struct fzt_ints *cols = cfg->search_cols.len == 0 ? &cfg->nth : &cfg->search_cols;
    for (size_t i = 0; i < cols->len; i++) *FZT_PUSH(search_cols) = cols->items[i];
    fzt_filter_items(s, cfg, search_cols);
    struct fzt_context *top = fzt_top(s);
    top->index = top->filtered.len == 0 ? -1 : 0;
}

void fzt_rest_cursor(struct fzt_state *s, const struct fzt_config *cfg) {
    struct fzt_context *ctx = fzt_top(s);
    ctx->tree_cursor = -1;
    const int64_t folder = s->scoped_view ? -1 : fzt_scope_parent(ctx);
    if (folder >= 0) fzt_reveal_folder(s, (size_t)folder);
    struct fzt_rows rows = {0};
    fzt_tree_visible_items(s, &rows);
    if (folder >= 0) {
        for (size_t vi = 0; vi < rows.len; vi++) {
            if (fzt_row_item(ctx, rows.items[vi])->parent_idx != folder) continue;
            ctx->tree_cursor = (int64_t)vi;
            break;
        }
    } else if (rows.len > 0 && !fzt_picks_folders(s, cfg)) {
        ctx->tree_cursor = 0;
    }
    FZT_LIST_DROP(&rows);
}

bool fzt_picks_folders(const struct fzt_state *s, const struct fzt_config *cfg) {
    return s->scoped_view && cfg->folders_only;
}

void fzt_root_items_of(const struct fzt_items *items, struct fzt_indexes *out) {
    out->len = 0;
    for (size_t i = 0; i < items->len; i++) {
        if (items->items[i].depth == 0) *FZT_PUSH(out) = i;
    }
}

void fzt_descendants_of(const struct fzt_items *all, int64_t parent, struct fzt_indexes *out) {
    fzt_descendants_of_depth(all, parent, -1, out);
}

static void collect(const struct fzt_items *all, size_t idx, int64_t depth, int64_t max, struct fzt_indexes *out) {
    const struct fzt_indexes *children = &all->items[idx].children;
    for (size_t k = 0; k < children->len; k++) {
        size_t c = children->items[k];
        if (c >= all->len) continue;
        *FZT_PUSH(out) = c;
        if (max < 0 || depth < max) collect(all, c, depth + 1, max, out);
    }
}

void fzt_descendants_of_depth(const struct fzt_items *all, int64_t parent, int64_t max_depth,
                              struct fzt_indexes *out) {
    out->len = 0;
    if (parent >= 0) {
        collect(all, (size_t)parent, 1, max_depth, out);
        return;
    }
    for (size_t i = 0; i < all->len; i++) {
        // A top-level row is the first level, what is under it the second.
        if (all->items[i].depth != 0 || max_depth == 0) continue;
        *FZT_PUSH(out) = i;
        if (!(max_depth >= 0 && max_depth <= 1)) collect(all, i, 2, max_depth, out);
    }
}

void fzt_children_of(const struct fzt_items *all, size_t parent, struct fzt_indexes *out) {
    out->len = 0;
    const struct fzt_indexes *children = &all->items[parent].children;
    for (size_t k = 0; k < children->len; k++) {
        if (children->items[k] < all->len) *FZT_PUSH(out) = children->items[k];
    }
}

void fzt_tree_visible_items(const struct fzt_state *s, struct fzt_rows *out) {
    fzt_visible_rows(fzt_top_c(s), s->scoped_view, out);
}

static bool in_scope(const struct fzt_context *ctx, int64_t idx) {
    for (size_t i = 0; i < ctx->scope.len; i++) {
        if (ctx->scope.items[i].parent_idx == idx) return true;
    }
    return false;
}

// The rows a folder (-1: the top) lists: its children, or the top-level rows.
static void listed(const struct fzt_context *ctx, int64_t parent, struct fzt_indexes *out) {
    out->len = 0;
    if (parent < 0) {
        fzt_root_items_of(&ctx->all_items, out);
        return;
    }
    const struct fzt_indexes *children = &ctx->all_items.items[parent].children;
    for (size_t k = 0; k < children->len; k++) *FZT_PUSH(out) = children->items[k];
}

static void build_visible_tree(const struct fzt_context *ctx, int64_t parent, struct fzt_rows *rows) {
    struct fzt_indexes children = {0};
    listed(ctx, parent, &children);
    for (size_t k = 0; k < children.len; k++) {
        size_t idx = children.items[k];
        if (idx >= ctx->all_items.len) continue;
        const struct fzt_item *item = &ctx->all_items.items[idx];
        bool open = fzt_expanded(ctx, idx) || fzt_flag(&ctx->query_expanded, idx);
        if (item->hidden) {
            if (item->has_children && (open || in_scope(ctx, (int64_t)idx))) build_visible_tree(ctx, (int64_t)idx, rows);
            continue;
        }
        *FZT_PUSH(rows) = (struct fzt_row){.idx = idx};
        if (item->has_children && open) build_visible_tree(ctx, (int64_t)idx, rows);
    }
    FZT_LIST_DROP(&children);
}

void fzt_visible_rows(const struct fzt_context *ctx, bool scoped_view, struct fzt_rows *out) {
    out->len = 0;
    if (fzt_tag_search_active(ctx)) {
        fzt_tag_result_rows(ctx, out);
        return;
    }
    if (scoped_view) {
        struct fzt_indexes children = {0};
        listed(ctx, fzt_scope_parent(ctx), &children);
        for (size_t k = 0; k < children.len; k++) {
            size_t i = children.items[k];
            if (i < ctx->all_items.len && !ctx->all_items.items[i].hidden) *FZT_PUSH(out) = (struct fzt_row){.idx = i};
        }
        FZT_LIST_DROP(&children);
        return;
    }
    int64_t start = -1;
    for (size_t i = 1; i < ctx->scope.len; i++) {
        int64_t p = ctx->scope.items[i].parent_idx;
        if (p >= 0 && (size_t)p < ctx->all_items.len && ctx->all_items.items[p].hidden) {
            start = p;
            break;
        }
    }
    build_visible_tree(ctx, start, out);
}

void fzt_update_query_expansion(struct fzt_state *s) {
    bool tag = fzt_tag_search_active(fzt_top_c(s));
    struct fzt_context *ctx = fzt_top(s);
    fzt_flags_clear(&ctx->query_expanded);
    if (ctx->filtered.len == 0 || tag) return;
    int64_t idx = fzt_find_in_all(ctx, &ctx->filtered.items[0]);
    if (idx < 0) return;
    for (;;) {
        int64_t parent = ctx->all_items.items[idx].parent_idx;
        if (parent < 0) break;
        fzt_flag_set(&ctx->query_expanded, (size_t)parent, true);
        idx = parent;
    }
}

void fzt_sync_tree_cursor_to_top_match(struct fzt_state *s) {
    bool scoped = s->scoped_view;
    struct fzt_context *ctx = fzt_top(s);
    if (ctx->filtered.len == 0) {
        ctx->tree_cursor = -1;
        return;
    }
    int64_t top = fzt_find_in_all(ctx, &ctx->filtered.items[0]);
    if (top < 0) return;
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    ctx->tree_cursor = -1;
    for (size_t vi = 0; vi < visible.len; vi++) {
        if ((int64_t)visible.items[vi].idx == top) {
            ctx->tree_cursor = (int64_t)vi;
            ctx->tree_reveal = !scoped;
            ctx->tree_reveal_row = (int64_t)vi;
            break;
        }
    }
    FZT_LIST_DROP(&visible);
}

static void reset_scoped_cursor(struct fzt_context *ctx) {
    ctx->tree_cursor = -1;
    ctx->tree_offset = 0;
    ctx->nav_mode = false;
}

void fzt_push_scope(struct fzt_state *s, size_t idx, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    bool scoped = s->scoped_view;
    struct fzt_context *ctx = fzt_top(s);
    struct fzt_scope_level *cur = &ctx->scope.items[ctx->scope.len - 1];
    fzt_runes_copy(&cur->query, &ctx->query);
    cur->cursor = ctx->cursor;
    cur->index = ctx->tree_cursor;
    cur->offset = ctx->tree_offset;
    fzt_load_on_entry(s, idx);
    ctx = fzt_top(s);
    struct fzt_scope_level *level = FZT_PUSH(&ctx->scope);
    level->parent_idx = (int64_t)idx;
    for (int64_t p = (int64_t)idx; p >= 0; p = ctx->all_items.items[p].parent_idx) {
        if (fzt_expanded(ctx, (size_t)p)) continue;
        fzt_flag_set(&ctx->tree_expanded, (size_t)p, true);
        *FZT_PUSH(&level->opened) = (size_t)p;
    }
    fzt_children_of(&ctx->all_items, idx, &ctx->items);
    ctx->search_active = true;
    ctx->query.len = 0;
    ctx->cursor = 0;
    fzt_flags_clear(&ctx->query_expanded);
    if (scoped) reset_scoped_cursor(ctx);
    fzt_filter_items(s, cfg, sc);
    fzt_rest_cursor(s, cfg);
}

void fzt_reveal_folder(struct fzt_state *s, size_t idx) {
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    struct fzt_context *ctx = fzt_top(s);
    for (size_t vi = 0; vi < visible.len; vi++) {
        if (visible.items[vi].idx == idx) {
            ctx->tree_cursor = (int64_t)vi;
            ctx->tree_reveal = true;
            ctx->tree_reveal_row = (int64_t)vi;
            break;
        }
    }
    FZT_LIST_DROP(&visible);
}

void fzt_pop_scope(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    bool scoped = s->scoped_view;
    struct fzt_context *ctx = fzt_top(s);
    if (ctx->scope.len <= 1) return;
    struct fzt_scope_level popped = ctx->scope.items[--ctx->scope.len];
    struct fzt_scope_level *prev = &ctx->scope.items[ctx->scope.len - 1];
    for (size_t i = 0; i < popped.opened.len; i++) fzt_flag_remove(&ctx->tree_expanded, popped.opened.items[i]);
    FZT_LIST_DROP(&popped.opened);
    FZT_LIST_DROP(&popped.query);
    if (prev->parent_idx < 0) {
        fzt_root_items_of(&ctx->all_items, &ctx->items);
    } else {
        fzt_children_of(&ctx->all_items, (size_t)prev->parent_idx, &ctx->items);
    }
    fzt_runes_copy(&ctx->query, &prev->query);
    ctx->cursor = prev->cursor;
    ctx->tree_cursor = prev->index;
    ctx->tree_offset = prev->offset;
    if (scoped) {
        ctx->query.len = 0;
        ctx->cursor = 0;
        reset_scoped_cursor(ctx);
    }
    bool clear = ctx->scope.len <= 1 && ctx->query.len == 0;
    if (clear) {
        ctx->search_active = false;
        fzt_matches_clear(&ctx->filtered);
        fzt_flags_clear(&ctx->query_expanded);
        fzt_rest_cursor(s, cfg);
        return;
    }
    fzt_filter_items(s, cfg, sc);
    fzt_update_query_expansion(s);
    if (scoped) fzt_rest_cursor(s, cfg);
}

void fzt_ancestor_names(const struct fzt_items *all, const struct fzt_item *item, struct fzt_strings *out) {
    // A parent chain that loops is walked once round (the Rust's seen set).
    size_t steps = 0;
    for (int64_t idx = item->parent_idx; idx >= 0 && (size_t)idx < all->len && steps <= all->len; steps++) {
        const struct fzt_item *parent = &all->items[idx];
        if (parent->fields.len > 0) fzt_strings_push(out, fzt_str(&parent->fields.items[0]));
        idx = parent->parent_idx;
    }
}

static bool has_hidden_ancestor(const struct fzt_context *ctx, const struct fzt_item *item) {
    size_t steps = 0;
    for (int64_t idx = item->parent_idx; idx >= 0 && (size_t)idx < ctx->all_items.len && steps <= ctx->all_items.len;
         steps++) {
        if (ctx->all_items.items[idx].hidden) return !in_scope(ctx, idx);
        idx = ctx->all_items.items[idx].parent_idx;
    }
    return false;
}

bool fzt_is_searchable(const struct fzt_context *ctx, size_t idx) {
    const struct fzt_item *item = &ctx->all_items.items[idx];
    return !item->dropped && !has_hidden_ancestor(ctx, item);
}

// Equal scores go to the shallower item, then keep list order.
static bool ranks_before(const void *a, const void *b, void *data) {
    const struct fzt_match *x = a;
    const struct fzt_match *y = b;
    const struct fzt_items *all = data;
    int c = fzt_score_compare(x->score, y->score);
    if (c != 0) return c > 0;
    return all->items[x->idx].depth < all->items[y->idx].depth;
}

// The rows a tiered search in folder parent (-1: the top) looks through, added to out.
static void search_pool(const struct fzt_state *s, const struct fzt_config *cfg, int64_t parent, struct fzt_indexes *out) {
    const struct fzt_items *all = &fzt_top_c(s)->all_items;
    if (s->scoped_view) fzt_descendants_of_depth(all, parent, 1, out);
    else if (cfg->search_depth > 0) fzt_descendants_of_depth(all, parent, cfg->search_depth, out);
    else fzt_descendants_of(all, parent, out);
}

bool fzt_name_starts(const struct fzt_state *s, const struct fzt_config *cfg, int64_t parent, str typed) {
    const struct fzt_context *ctx = fzt_top_c(s);
    struct fzt_indexes pool = {0};
    search_pool(s, cfg, parent, &pool);
    bool starts = false;
    for (size_t i = 0; i < pool.len && !starts; i++) {
        const struct fzt_item *item = &ctx->all_items.items[pool.items[i]];
        starts = item->fields.len > 0 && fzt_is_searchable(ctx, pool.items[i]) &&
                 fzt_typed_of(fzt_str(&item->fields.items[0]), typed) != fzt_typed_neither;
    }
    FZT_LIST_DROP(&pool);
    return starts;
}

void fzt_filter_items(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    bool tag_on = fzt_tag_search_on(s);
    struct fzt_context *ctx = fzt_top(s);
    fzt_tag_terms_clear(&ctx->tag_terms);
    fzt_matches_clear(&ctx->filtered);
    if (ctx->query.len == 0) {
        for (size_t i = 0; i < ctx->items.len; i++) FZT_PUSH(&ctx->filtered)->idx = ctx->items.items[i];
        return;
    }
    struct buf query = {0};
    fzt_query_text(ctx, &query);
    struct fzt_indexes pool = {0};
    if (cfg->tiered) {
        search_pool(s, cfg, fzt_scope_parent(ctx), &pool);
    } else {
        for (size_t i = 0; i < ctx->items.len; i++) *FZT_PUSH(&pool) = ctx->items.items[i];
    }
    if (tag_on) {
        struct fzt_indexes searchable = {0};
        for (size_t i = 0; i < pool.len; i++) {
            if (fzt_is_searchable(ctx, pool.items[i])) *FZT_PUSH(&searchable) = pool.items[i];
        }
        bool done = fzt_filter_by_tags(ctx, &searchable, fzt_str(&query));
        FZT_LIST_DROP(&searchable);
        if (done) {
            FZT_LIST_DROP(&pool);
            fzt_text_drop(&query);
            return;
        }
    }
    struct fzt_strings ancestors = {0};
    for (size_t p = 0; p < pool.len; p++) {
        size_t idx = pool.items[p];
        if (!fzt_is_searchable(ctx, idx)) continue;
        const struct fzt_item *item = &ctx->all_items.items[idx];
        fzt_strings_drop(&ancestors);
        fzt_ancestor_names(&ctx->all_items, item, &ancestors);
        struct fzt_score score;
        struct fzt_index_lists indices = {0};
        if (!fzt_score_item(&item->fields, fzt_str(&query), sc, &ancestors, &score, &indices)) continue;
        if (cfg->tiered) {
            int64_t relative = item->depth;
            if (ctx->scope.len > 1) relative = item->depth - (ctx->all_items.items[fzt_scope_parent(ctx)].depth + 1);
            score.name -= relative * cfg->depth_penalty;
        }
        struct fzt_match *m = FZT_PUSH(&ctx->filtered);
        m->idx = idx;
        m->score = score;
        m->match_indices = indices;
    }
    fzt_strings_drop(&ancestors);
    fzt_stable_sort(ctx->filtered.items, ctx->filtered.len, sizeof *ctx->filtered.items, ranks_before, &ctx->all_items);
    FZT_LIST_DROP(&pool);
    fzt_text_drop(&query);
}
