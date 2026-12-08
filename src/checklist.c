// Checklist folders: Enter on one of their rows ticks it, and a pick elsewhere carries every
// ticked row.
#include "internal.h"

bool fzt_is_check_row(const struct fzt_context *ctx, const struct fzt_item *it) {
    int64_t p = it->parent_idx;
    return !it->has_children && p >= 0 && (size_t)p < ctx->all_items.len && ctx->all_items.items[p].checklist;
}

bool fzt_has_checklist(const struct fzt_state *s) {
    const struct fzt_context *ctx = &s->contexts.items[0];
    for (size_t i = 0; i < ctx->all_items.len; i++) {
        if (ctx->all_items.items[i].checklist && !ctx->all_items.items[i].dropped) return true;
    }
    return false;
}

void fzt_toggle_tick(struct fzt_state *s, int64_t idx) {
    struct fzt_context *ctx = fzt_top(s);
    if (idx < 0 || (size_t)idx >= ctx->all_items.len || !fzt_is_check_row(ctx, &ctx->all_items.items[idx])) return;
    ctx->all_items.items[idx].ticked = !ctx->all_items.items[idx].ticked;
}

void fzt_ticked(const struct fzt_state *s, struct fzt_items *out) {
    const struct fzt_context *ctx = &s->contexts.items[0];
    for (size_t i = 0; i < ctx->all_items.len; i++) {
        const struct fzt_item *it = &ctx->all_items.items[i];
        if (it->ticked && !it->dropped && fzt_is_check_row(ctx, it)) fzt_item_copy(fzt_items_push(out), it);
    }
}

// Moves the cursor from match from to the next leaf in the ranking, opening its folders; false
// when no search ranks from.
static bool step_to_next_match(struct fzt_state *s, size_t from) {
    struct fzt_context *ctx = fzt_top(s);
    if (!ctx->search_active || ctx->filtered.len == 0) return false;
    size_t at = 0;
    bool found = false;
    for (size_t i = 0; i < ctx->filtered.len && !found; i++) {
        if (fzt_find_in_all(ctx, &ctx->filtered.items[i]) == (int64_t)from) {
            at = i;
            found = true;
        }
    }
    if (!found) return false;
    // The ranking's indexes after it; the ranking itself doesn't change below.
    struct fzt_indexes rest = {0};
    for (size_t i = at + 1; i < ctx->filtered.len; i++) *FZT_PUSH(&rest) = ctx->filtered.items[i].idx;
    struct fzt_rows visible = {0};
    for (size_t r = 0; r < rest.len; r++) {
        ctx = fzt_top(s);
        size_t m = rest.items[r];
        if (ctx->all_items.items[m].has_children) continue;
        int64_t idx = m < ctx->all_items.len ? (int64_t)m : -1;
        if (idx < 0) continue;
        for (int64_t p = ctx->all_items.items[idx].parent_idx; p >= 0; p = ctx->all_items.items[p].parent_idx) {
            fzt_flag_set(&ctx->query_expanded, (size_t)p, true);
        }
        fzt_tree_visible_items(s, &visible);
        for (size_t vi = 0; vi < visible.len; vi++) {
            if ((int64_t)visible.items[vi].idx == idx) {
                fzt_top(s)->tree_cursor = (int64_t)vi;
                fzt_list_drop(&visible);
                fzt_list_drop(&rest);
                return true;
            }
        }
    }
    fzt_list_drop(&visible);
    fzt_list_drop(&rest);
    return true;
}

bool fzt_tick_key(struct fzt_state *s, enum fzt_key key) {
    if (key != fzt_key_enter) return false;
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    struct fzt_context *ctx = fzt_top(s);
    int64_t cur = ctx->tree_cursor;
    if (cur < 0 || (size_t)cur >= visible.len || !fzt_is_check_row(ctx, fzt_row_item(ctx, visible.items[cur]))) {
        fzt_list_drop(&visible);
        return false;
    }
    size_t idx = visible.items[cur].idx;
    fzt_toggle_tick(s, (int64_t)idx);
    if (!step_to_next_match(s, idx)) {
        ctx = fzt_top(s);
        if ((size_t)(ctx->tree_cursor + 1) < visible.len) ctx->tree_cursor++;
    }
    fzt_list_drop(&visible);
    return true;
}

bool fzt_tick_effect(const struct fzt_state *s, const struct fzt_key_press *p, const struct fzt_row *cur,
                     struct buf *verb, struct buf *desc) {
    if (cur == nullptr) return false;
    const struct fzt_context *ctx = fzt_top_c(s);
    const struct fzt_item *item = fzt_row_item(ctx, *cur);
    if (p->key != fzt_key_enter || !fzt_is_check_row(ctx, item)) return false;
    fzt_set(verb, item->ticked ? STR("untick") : STR("tick"));
    fzt_set(desc, item->ticked ? STR("Untick ") : STR("Tick "));
    fzt_add(desc, fzt_item_name(item));
    return true;
}

void fzt_with_ticks(const struct fzt_state *s, const struct fzt_config *cfg, struct fzt_result *res) {
    if (!str_starts_with(fzt_str(&res->action), STR("select:")) || !fzt_has_checklist(s)) return;
    fzt_items_drop(&res->items);
    fzt_ticked(s, &res->items);
    for (size_t i = 0; i < res->items.len; i++) {
        fzt_add_byte(&res->action, '\n');
        fzt_format_output(&res->items.items[i], cfg, &res->action);
    }
}
