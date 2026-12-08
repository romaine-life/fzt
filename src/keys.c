// The `/` pop-up (the Rust's keys.rs, the Go's core/keys.go): what each key does at that moment,
// listed by verb, and Tab's stepping through the ranking.
#include "internal.h"

#include <stdckdint.h>
#include <string.h>

#define PRESS(k, c, sh, l) {.key = (k), .ch = (c), .shift = (sh), .label = (l)}

// The keys the pop-up asks about, in the order their caps appear in a row.
static const struct fzt_key_press key_presses[] = {
    PRESS(fzt_key_enter, 0, false, "Enter"),
    PRESS(fzt_key_enter, 0, true, "Shift+Enter"),
    PRESS(fzt_key_tab, 0, false, "Tab"),
    PRESS(fzt_key_backtab, 0, false, "Shift+Tab"),
    PRESS(fzt_key_up, 0, false, "↑"),
    PRESS(fzt_key_down, 0, false, "↓"),
    PRESS(fzt_key_left, 0, false, "←"),
    PRESS(fzt_key_right, 0, false, "→"),
    PRESS(fzt_key_rune, 'k', false, "k"),
    PRESS(fzt_key_rune, 'j', false, "j"),
    PRESS(fzt_key_rune, 'h', false, "h"),
    PRESS(fzt_key_rune, 'l', false, "l"),
    PRESS(fzt_key_rune, ' ', false, "Space"),
    PRESS(fzt_key_rune, 'a', false, "a-z"),
    PRESS(fzt_key_backspace, 0, false, "Backspace"),
    PRESS(fzt_key_delete, 0, false, "Delete"),
    PRESS(fzt_key_home, 0, false, "Home"),
    PRESS(fzt_key_end, 0, false, "End"),
    PRESS(fzt_key_rune, '`', false, "`"),
    PRESS(fzt_key_escape, 0, false, "Esc"),
    PRESS(fzt_key_ctrl_u, 0, false, "Ctrl+U"),
    PRESS(fzt_key_ctrl_c, 0, false, "Ctrl+C"),
    PRESS(fzt_key_backspace, 0, true, "Shift+Backspace"),
};

static const char *const verb_order[] = {
    "tick",
    "untick",
    "run",
    "pick",
    "open folder",
    "open link",
    "complete",
    "complete tag",
    "next match",
    "previous match",
    "walk rows",
    "expand folder",
    "close folder",
    "go into folder",
    "go to parent",
    "type",
    "search",
    "type again",
    "delete character",
    "delete forward",
    "delete to start",
    "move text cursor",
    "switch to normal mode",
    "clear search",
    "leave folder",
    "go to top",
    "close menu",
};

#define NORMAL_MODE_DESC "Stop typing; arrows and h j k l move the cursor"

// What a key does now: a verb and a description, written into the two texts.
struct effect {
    struct buf *verb;
    struct buf *desc;
};

static bool effect(struct effect e, const char *verb, str desc) {
    fzt_set(e.verb, str_from(verb));
    fzt_set(e.desc, desc);
    return true;
}

// An effect whose description is a lead and a row's name ("Open " and "repos").
static bool effect_named(struct effect e, const char *verb, const char *lead, str name, const char *tail) {
    fzt_set(e.verb, str_from(verb));
    e.desc->len = 0;
    fzt_add(e.desc, str_from(lead));
    fzt_add(e.desc, name);
    fzt_add(e.desc, str_from(tail));
    return true;
}

static struct fzt_result resume_typing(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    (void)cfg;
    (void)sc;
    struct fzt_context *ctx = fzt_top(s);
    ctx->nav_mode = false;
    ctx->search_active = true;
    fzt_set_title(s, STR(""), 5);
    return fzt_none();
}

static bool select_effect(struct effect e, const struct fzt_item *it) {
    if (it->has_children) return effect_named(e, "pick", "Pick the ", fzt_item_name(it), " folder itself");
    return effect_named(e, "run", "Run ", fzt_item_name(it), "");
}

static bool enter_effect(struct effect e, const struct fzt_state *s, const struct fzt_config *cfg,
                         const struct fzt_item *it, int64_t idx) {
    const struct fzt_context *ctx = fzt_top_c(s);
    if (it->has_children && fzt_picks_folders(s, cfg)) return effect_named(e, "pick", "Pick ", fzt_item_name(it), "");
    if (it->has_children) {
        if (fzt_scope_parent(ctx) == idx) {
            if (cfg->folders_only) return effect_named(e, "pick", "Pick ", fzt_item_name(it), "");
            if (fzt_item_action_is(it, STR("url"))) return effect_named(e, "open link", "Open ", fzt_item_name(it), "'s link");
            return false;
        }
        return effect_named(e, "open folder", "Open ", fzt_item_name(it), "");
    }
    return effect_named(e, "run", "Run ", fzt_item_name(it), "");
}

static str folder_name(const struct fzt_context *ctx) {
    int64_t p = fzt_scope_parent(ctx);
    if (p < 0 || (size_t)p >= ctx->all_items.len) return STR("");
    return fzt_item_name(&ctx->all_items.items[p]);
}

static bool leave_effect(struct effect e, const struct fzt_context *ctx) {
    return effect_named(e, "leave folder", "Leave ", folder_name(ctx), "");
}

static bool at_home(const struct fzt_state *s) {
    const struct fzt_context *ctx = fzt_top_c(s);
    return s->contexts.len == 1 && ctx->scope.len <= 1 && ctx->query.len == 0 && ctx->tree_cursor <= 0 &&
           !ctx->search_active && !ctx->nav_mode && fzt_flags_empty(&ctx->tree_expanded);
}

// Whether the query is the text name.
static bool query_is(const struct fzt_context *ctx, str name) {
    struct buf q = {0};
    fzt_query_text(ctx, &q);
    bool same = str_eq(fzt_str(&q), name);
    fzt_text_drop(&q);
    return same;
}

static bool walk_changes(const struct fzt_context *ctx, const struct fzt_rows *visible, int64_t delta, bool sync) {
    if (visible->len == 0) return false;
    int64_t n = (int64_t)visible->len;
    int64_t next = ctx->tree_cursor;
    if (delta > 0 && next < 0) {
        next = 0;
    } else if (delta > 0) {
        next = (next + 1) % n;
    } else if (next <= 0) {
        next = n - 1;
    } else {
        next--;
    }
    if (!ctx->nav_mode || next != ctx->tree_cursor) return true;
    return sync && !fzt_tag_search_active(ctx) && !query_is(ctx, fzt_item_name(fzt_row_item(ctx, visible->items[next])));
}

// s without its last character.
static str drop_last_rune(str s) {
    size_t at = 0;
    size_t last = 0;
    while (at < s.len) {
        last = at;
        (void)fzt_utf8_next(s, &at);
    }
    return str_slice(s, 0, last);
}

static bool parent_effect(struct effect e, const struct fzt_context *ctx, const struct fzt_rows *visible,
                          const struct fzt_row *cur) {
    if (cur == nullptr) return false;
    const struct fzt_item *item = fzt_row_item(ctx, *cur);
    if (item->has_children && fzt_expanded(ctx, cur->idx)) return effect_named(e, "close folder", "Close ", fzt_item_name(item), "");
    int64_t p = item->parent_idx;
    if (p < 0) return false;
    for (size_t i = 0; i < visible->len; i++) {
        if ((int64_t)visible->items[i].idx == p) {
            return effect_named(e, "go to parent", "Move the cursor up to ", fzt_item_name(&ctx->all_items.items[p]), "");
        }
    }
    return false;
}

static bool tree_effect(struct effect e, const struct fzt_state *s, const struct fzt_config *cfg, enum fzt_key key,
                        const struct fzt_rows *visible, const struct fzt_row *cur) {
    const struct fzt_context *ctx = fzt_top_c(s);
    switch (key) {
    case fzt_key_up:
    case fzt_key_backtab:
        if (walk_changes(ctx, visible, -1, false)) return effect(e, "walk rows", STR("Move the cursor through the list"));
        return false;
    case fzt_key_down:
    case fzt_key_tab:
        if (walk_changes(ctx, visible, 1, false)) return effect(e, "walk rows", STR("Move the cursor through the list"));
        return false;
    case fzt_key_enter:
        if (cur != nullptr) return enter_effect(e, s, cfg, fzt_row_item(ctx, *cur), (int64_t)cur->idx);
        return false;
    case fzt_key_right:
        if (cur != nullptr && fzt_row_item(ctx, *cur)->has_children) {
            return effect_named(e, "open folder", "Open ", fzt_item_name(fzt_row_item(ctx, *cur)), "");
        }
        if (!ctx->nav_mode) return effect(e, "switch to normal mode", STR(NORMAL_MODE_DESC));
        return false;
    case fzt_key_left:
        if (s->scoped_view) {
            if (ctx->scope.len > 1) return leave_effect(e, ctx);
            return false;
        }
        if (parent_effect(e, ctx, visible, cur)) return true;
        if (!ctx->nav_mode) return effect(e, "switch to normal mode", STR(NORMAL_MODE_DESC));
        return false;
    case fzt_key_backspace:
        if (ctx->scope.len > 1) return leave_effect(e, ctx);
        return false;
    case fzt_key_escape:
        if (ctx->scope.len > 1) return leave_effect(e, ctx);
        return effect(e, "close menu", STR("Close the menu"));
    case fzt_key_rune:
    case fzt_key_delete:
    case fzt_key_home:
    case fzt_key_end:
    case fzt_key_pgup:
    case fzt_key_pgdn:
    case fzt_key_ctrl_c:
    case fzt_key_ctrl_u:
    case fzt_key_other:
        return false;
    }
    return false;
}

// Whether the query is the match's name, any case.
static bool locked_in(const struct fzt_context *ctx, const struct fzt_match *m) {
    struct buf q = {0};
    fzt_query_text(ctx, &q);
    bool locked = fzt_equal_fold(fzt_str(&q), fzt_item_name(&ctx->all_items.items[m->idx]));
    fzt_text_drop(&q);
    return locked;
}

// The match Tab (1) or Shift+Tab (-1) goes to (its all_items index), and whether it steps from a
// locked-in match rather than completing the query.
static bool tab_target(const struct fzt_state *s, int64_t dir, size_t *target, bool *step) {
    const struct fzt_context *ctx = fzt_top_c(s);
    const struct fzt_matches *ranking = &ctx->filtered;
    int64_t at = -1;
    if (ctx->has_tab_ranking) {
        ranking = &ctx->tab_ranking;
        at = ctx->tab_at;
    } else if (ranking->len > 0 && locked_in(ctx, &ranking->items[0])) {
        at = 0;
    }
    if (ranking->len == 0) return false;
    if (at < 0) {
        if (dir <= 0) return false;
        *target = ranking->items[0].idx;
        *step = false;
        return true;
    }
    if (ranking->len < 2) return false;
    int64_t n = (int64_t)ranking->len;
    *target = ranking->items[(at + dir + n) % n].idx;
    *step = true;
    return true;
}

static bool search_effect(struct effect e, const struct fzt_state *s, const struct fzt_config *cfg,
                          const struct fzt_key_press *p, const struct fzt_rows *visible, const struct fzt_row *cur,
                          bool in_folder) {
    const struct fzt_context *ctx = fzt_top_c(s);
    switch (p->key) {
    case fzt_key_escape:
        if (ctx->query.len > 0 && !ctx->nav_mode) return effect(e, "switch to normal mode", STR(NORMAL_MODE_DESC));
        if (ctx->query.len > 0) return effect(e, "clear search", STR("Clear the search"));
        if (in_folder) return leave_effect(e, ctx);
        return effect(e, "close menu", STR("Close the menu"));
    case fzt_key_up:
    case fzt_key_down:
        if (walk_changes(ctx, visible, p->key == fzt_key_up ? -1 : 1, true)) {
            return effect(e, "walk rows", STR("Move the cursor through the list; the search follows it"));
        }
        return false;
    case fzt_key_tab: {
        if (fzt_tag_search_active(ctx)) {
            struct buf done = {0};
            bool can = fzt_completed_tag_query(ctx, &done);
            fzt_text_drop(&done);
            if (can) return effect(e, "complete tag", STR("Complete the tag"));
            return false;
        }
        size_t target = 0;
        bool step = false;
        if (!tab_target(s, 1, &target, &step)) return false;
        const struct fzt_item *item = &ctx->all_items.items[target];
        if (item->has_children && fzt_picks_folders(s, cfg)) return effect_named(e, "open folder", "Open ", fzt_item_name(item), "");
        if (step) return effect_named(e, "next match", "Step to ", fzt_item_name(item), "");
        return effect_named(e, "complete", "Complete to ", fzt_item_name(item), "");
    }
    case fzt_key_backtab: {
        if (fzt_tag_search_active(ctx)) return false;
        size_t target = 0;
        bool step = false;
        if (!tab_target(s, -1, &target, &step)) return false;
        return effect_named(e, "previous match", "Step back to ", fzt_item_name(&ctx->all_items.items[target]), "");
    }
    case fzt_key_enter:
        if (cur != nullptr) return enter_effect(e, s, cfg, fzt_row_item(ctx, *cur), (int64_t)cur->idx);
        if (s->scoped_view && ctx->query.len == 0) {
            int64_t scope = fzt_scope_parent(ctx);
            if (cfg->folders_only && scope >= 0) return effect_named(e, "pick", "Pick ", fzt_item_name(&ctx->all_items.items[scope]), "");
            return false;
        }
        if (ctx->filtered.len > 0) {
            const struct fzt_match *top = &ctx->filtered.items[0];
            return enter_effect(e, s, cfg, &ctx->all_items.items[top->idx], fzt_find_in_all(ctx, top));
        }
        return false;
    case fzt_key_backspace:
        if (ctx->query.len == 0 && in_folder) return leave_effect(e, ctx);
        if (ctx->query.len > 0) return effect(e, "delete character", STR("Delete the last character"));
        return false;
    case fzt_key_left:
        if (s->scoped_view) {
            if (in_folder) return leave_effect(e, ctx);
            return false;
        }
        if (parent_effect(e, ctx, visible, cur)) return true;
        if (cur != nullptr && ctx->nav_mode) return effect(e, "search", STR("Go back to typing"));
        return false;
    case fzt_key_right:
        if (cur != nullptr) {
            const struct fzt_item *item = fzt_row_item(ctx, *cur);
            if (item->has_children) {
                if (s->scoped_view) return effect_named(e, "open folder", "Open ", fzt_item_name(item), "");
                if (!fzt_expanded(ctx, cur->idx)) return effect_named(e, "expand folder", "Show what's in ", fzt_item_name(item), "");
                if ((size_t)(ctx->tree_cursor + 1) < visible->len) {
                    return effect_named(e, "go into folder", "Move the cursor into ", fzt_item_name(item), "");
                }
            }
        }
        if (!ctx->nav_mode) return effect(e, "switch to normal mode", STR(NORMAL_MODE_DESC));
        return false;
    case fzt_key_rune: {
        if (ctx->nav_mode) {
            enum fzt_key nav;
            str glyph;
            if (fzt_normal_mode_nav_binding(p->ch, &nav, &glyph)) {
                struct fzt_key_press np = {.key = nav, .label = ""};
                return search_effect(e, s, cfg, &np, visible, cur, in_folder);
            }
            return false;
        }
        if (p->ch == '`') return effect(e, "switch to normal mode", STR(NORMAL_MODE_DESC));
        if (p->ch == ' ' && !fzt_tag_search_active(ctx)) {
            if (cur != nullptr && fzt_row_item(ctx, *cur)->has_children) {
                return effect_named(e, "open folder", "Open ", fzt_item_name(fzt_row_item(ctx, *cur)), "");
            }
            if (cur == nullptr && ctx->filtered.len > 0 && ctx->all_items.items[ctx->filtered.items[0].idx].has_children) {
                return effect_named(e, "open folder", "Open ", fzt_item_name(&ctx->all_items.items[ctx->filtered.items[0].idx]), "");
            }
        }
        return effect(e, "type", STR("Keep typing to narrow the search"));
    }
    case fzt_key_delete:
    case fzt_key_home:
    case fzt_key_end:
    case fzt_key_pgup:
    case fzt_key_pgdn:
    case fzt_key_ctrl_c:
    case fzt_key_ctrl_u:
    case fzt_key_other:
        return false;
    }
    return false;
}

static bool unified_effect(struct effect e, const struct fzt_state *s, const struct fzt_config *cfg,
                           const struct fzt_key_press *p, const struct fzt_rows *visible) {
    const struct fzt_context *ctx = fzt_top_c(s);
    const struct fzt_row *cur = ctx->tree_cursor >= 0 && (size_t)ctx->tree_cursor < visible->len
                                    ? &visible->items[ctx->tree_cursor]
                                    : nullptr;
    bool in_folder = ctx->scope.len > 1;
    bool backspace = p->key == fzt_key_backspace;

    if (p->key == fzt_key_ctrl_c) return effect(e, "close menu", STR("Close the menu"));
    if (p->key == fzt_key_ctrl_u) {
        if (ctx->query.len > 0) return effect(e, "clear search", STR("Clear the search"));
        return false;
    }
    if (fzt_tick_effect(s, p, cur, e.verb, e.desc)) return true;
    if (backspace && p->shift) {
        if (at_home(s)) return false;
        return effect(e, "go to top", STR("Leave every folder and clear the search"));
    }
    if (p->shift && p->key == fzt_key_enter) {
        if (cur != nullptr) return select_effect(e, fzt_row_item(ctx, *cur));
        if (ctx->filtered.len > 0) return select_effect(e, &ctx->all_items.items[ctx->filtered.items[0].idx]);
        return false;
    }
    if (ctx->nav_mode && backspace) {
        if (cur != nullptr) {
            const struct fzt_item *item = fzt_row_item(ctx, *cur);
            if (item->fields.len > 0) {
                str name = fzt_str(&item->fields.items[0]);
                if (fzt_rune_count(name) > 1) {
                    return effect_named(e, "type again", "Go back to typing, from ", drop_last_rune(name), "");
                }
            }
        }
        return effect(e, "search", STR("Go back to typing"));
    }
    if (!ctx->search_active) {
        if (p->key != fzt_key_rune) return tree_effect(e, s, cfg, p->key, visible, cur);
        if (p->ch == '`') {
            if (!ctx->nav_mode || (ctx->tree_cursor < 0 && visible->len > 0)) {
                return effect(e, "switch to normal mode", STR(NORMAL_MODE_DESC));
            }
            return false;
        }
        if (p->ch == ' ' && cur != nullptr && fzt_row_item(ctx, *cur)->has_children) {
            return effect_named(e, "open folder", "Open ", fzt_item_name(fzt_row_item(ctx, *cur)), "");
        }
        if (ctx->nav_mode) {
            enum fzt_key nav;
            str glyph;
            if (fzt_normal_mode_nav_binding(p->ch, &nav, &glyph)) return tree_effect(e, s, cfg, nav, visible, cur);
            return false;
        }
        return effect(e, "search", STR("Start a search by typing"));
    }
    return search_effect(e, s, cfg, p, visible, cur, in_folder);
}

static size_t rank(str verb) {
    size_t n = sizeof verb_order / sizeof verb_order[0];
    for (size_t i = 0; i < n; i++) {
        if (str_eq(verb, str_from(verb_order[i]))) return i;
    }
    return n;
}

static bool is_hjkl(uint32_t ch) {
    return ch == 'h' || ch == 'j' || ch == 'k' || ch == 'l';
}

void fzt_key_actions(const struct fzt_state *s, const struct fzt_config *cfg, struct fzt_key_actions *rows) {
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    struct buf verb = {0};
    struct buf desc = {0};
    struct effect e = {&verb, &desc};
    for (size_t k = 0; k < sizeof key_presses / sizeof key_presses[0]; k++) {
        struct fzt_key_press p = key_presses[k];
        if (!unified_effect(e, s, cfg, &p, &visible)) continue;
        bool typing = str_eq(fzt_str(&verb), STR("type")) || str_eq(fzt_str(&desc), STR("Start a search by typing"));
        if ((p.ch == ' ' && typing) || (p.ch != 'a' && p.key == fzt_key_rune && is_hjkl(p.ch) && typing)) p.label = "";
        str label = str_from(p.label);
        struct fzt_key_action *row = nullptr;
        for (size_t i = 0; i < rows->len && row == nullptr; i++) {
            if (str_eq(fzt_str(&rows->items[i].verb), fzt_str(&verb)) &&
                str_eq(fzt_str(&rows->items[i].desc), fzt_str(&desc))) {
                row = &rows->items[i];
            }
        }
        if (row == nullptr) {
            row = FZT_PUSH(rows);
            fzt_set(&row->verb, fzt_str(&verb));
            fzt_set(&row->desc, fzt_str(&desc));
        }
        *FZT_PUSH(&row->press) = p;
        if (label.len > 0) {
            row->has_keys = true;
            if (!fzt_strings_has(&row->keys, label)) fzt_strings_push(&row->keys, label);
        }
    }
    fzt_text_drop(&verb);
    fzt_text_drop(&desc);
    FZT_LIST_DROP(&visible);
    if (fzt_top_c(s)->nav_mode) {
        bool listed = false;
        for (size_t i = 0; i < rows->len; i++) {
            if (str_eq(fzt_str(&rows->items[i].verb), STR("search")) &&
                str_eq(fzt_str(&rows->items[i].desc), STR("Go back to typing"))) {
                listed = true;
            }
        }
        if (!listed) {
            struct fzt_key_action *row = FZT_PUSH(rows);
            fzt_set(&row->verb, STR("search"));
            fzt_set(&row->desc, STR("Go back to typing"));
            row->run = resume_typing;
        }
    }
    // Insertion sort, stable, as the Go fzt sorts them.
    for (size_t i = 1; i < rows->len; i++) {
        for (size_t j = i; j > 0 && rank(fzt_str(&rows->items[j].verb)) < rank(fzt_str(&rows->items[j - 1].verb)); j--) {
            struct fzt_key_action t = rows->items[j];
            rows->items[j] = rows->items[j - 1];
            rows->items[j - 1] = t;
        }
    }
}

void fzt_tab_step(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc, int64_t dir) {
    struct fzt_context *ctx = fzt_top(s);
    if (!ctx->has_tab_ranking) {
        bool locked = ctx->filtered.len > 0 && locked_in(ctx, &ctx->filtered.items[0]);
        if (dir < 0 && !locked) return;
        ctx->has_tab_ranking = ctx->filtered.len > 0;
        if (ctx->has_tab_ranking) fzt_matches_copy(&ctx->tab_ranking, &ctx->filtered);
        ctx->tab_at = locked ? 0 : -1;
    }
    if (!ctx->has_tab_ranking || ctx->tab_ranking.len == 0) return;
    struct fzt_matches ranking = {0};
    fzt_matches_copy(&ranking, &ctx->tab_ranking);
    int64_t n = (int64_t)ranking.len;
    int64_t next = ctx->tab_at + dir;
    if (ctx->tab_at < 0) {
        next = 0;
    } else if (n < 2) {
        fzt_matches_drop(&ranking);
        return;
    }
    next = (next + n) % n;
    const struct fzt_match *target = &ranking.items[next];
    if (dir > 0 && ctx->all_items.items[target->idx].has_children && fzt_picks_folders(s, cfg)) {
        ctx->has_tab_ranking = false;
        fzt_matches_clear(&ctx->tab_ranking);
        int64_t idx = fzt_find_in_all(ctx, target);
        fzt_matches_drop(&ranking);
        if (idx >= 0) fzt_push_scope(s, (size_t)idx, cfg, sc);
        return;
    }
    size_t target_idx = target->idx;
    fzt_runes_set(&ctx->query, fzt_item_name(&ctx->all_items.items[target_idx]));
    ctx->cursor = (int64_t)ctx->query.len;
    fzt_filter_items(s, cfg, sc);
    ctx = fzt_top(s);
    for (size_t i = 0; i < ctx->filtered.len; i++) {
        if (ctx->filtered.items[i].idx != target_idx) continue;
        struct fzt_match it = ctx->filtered.items[i];
        memmove(&ctx->filtered.items[1], &ctx->filtered.items[0], i * sizeof it);
        ctx->filtered.items[0] = it;
        break;
    }
    fzt_update_query_expansion(s);
    fzt_sync_tree_cursor_to_top_match(s);
    ctx = fzt_top(s);
    fzt_matches_drop(&ctx->tab_ranking);
    ctx->tab_ranking = ranking;
    ctx->has_tab_ranking = true;
    ctx->tab_at = next;
}

bool fzt_key_popup_open(const struct fzt_state *s) {
    return fzt_top_c(s)->kind == fzt_context_keys;
}

bool fzt_opens_key_popup(const struct fzt_state *s, enum fzt_key key, uint32_t ch) {
    return key == fzt_key_rune && ch == '/' && s->prompt_mode.len == 0 && !str_eq(fzt_str(&s->edit_mode), STR("rename"));
}

static void key_popup_title(const struct fzt_state *s, struct buf *out) {
    const struct fzt_context *ctx = fzt_top_c(s);
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    if (ctx->tree_cursor >= 0 && (size_t)ctx->tree_cursor < visible.len) {
        fzt_set(out, fzt_item_name(fzt_row_item(ctx, visible.items[ctx->tree_cursor])));
    } else if (ctx->search_active && ctx->filtered.len > 0) {
        fzt_set(out, fzt_item_name(&ctx->all_items.items[ctx->filtered.items[0].idx]));
    } else if (ctx->scope.len > 1) {
        fzt_set(out, folder_name(ctx));
    }
    FZT_LIST_DROP(&visible);
}

void fzt_open_key_popup(struct fzt_state *s, const struct fzt_config *cfg) {
    struct fzt_context popup = {0};
    fzt_key_actions(s, cfg, &popup.key_actions);
    for (size_t i = 0; i < popup.key_actions.len; i++) {
        const struct fzt_key_action *a = &popup.key_actions.items[i];
        struct fzt_item *it = fzt_items_push(&popup.all_items);
        fzt_strings_push(&it->fields, fzt_str(&a->verb));
        fzt_strings_push(&it->fields, fzt_str(&a->desc));
        it->has_keys = a->has_keys;
        fzt_strings_copy(&it->keys, &a->keys);
        it->parent_idx = -1;
        struct buf target = {0};
        fzt_addf(&target, "%zu", i);
        fzt_item_set_action(it, STR("key"), fzt_str(&target));
        fzt_text_drop(&target);
    }
    key_popup_title(s, &popup.key_for);
    fzt_root_items_of(&popup.all_items, &popup.items);
    popup.index = -1;
    popup.tree_cursor = 0;
    FZT_PUSH(&popup.scope)->parent_idx = -1;
    popup.kind = fzt_context_keys;
    popup.has_prompt_icon = true;
    popup.prompt_icon = '/';
    fzt_push_context(s, &popup);
}

str fzt_key_popup_for(const struct fzt_state *s) {
    return fzt_str(&fzt_top_c(s)->key_for);
}

// Shift+Backspace: every pushed context closed, every folder left, the search cleared.
void fzt_go_home(struct fzt_state *s, const struct fzt_config *cfg) {
    while (s->contexts.len > 1) fzt_pop_context(s);
    struct fzt_context *ctx = fzt_top(s);
    for (size_t i = 0; i < ctx->scope.len; i++) FZT_LIST_DROP(&ctx->scope.items[i].query);
    ctx->scope.len = 0;
    FZT_PUSH(&ctx->scope)->parent_idx = -1;
    if (cfg->tiered) fzt_root_items_of(&ctx->all_items, &ctx->items);
    ctx->query.len = 0;
    ctx->cursor = 0;
    ctx->tree_cursor = -1;
    ctx->tree_offset = 0;
    ctx->search_active = false;
    ctx->nav_mode = false;
    fzt_matches_clear(&ctx->filtered);
    ctx->has_tab_ranking = false;
    fzt_matches_clear(&ctx->tab_ranking);
    fzt_flags_clear(&ctx->query_expanded);
    fzt_flags_clear(&ctx->tree_expanded);
    fzt_rest_cursor(s, cfg);
    if (s->edit_mode.len == 0) fzt_set_title(s, STR("⌂"), 1);
}

// Does a pop-up row in the fzt on top: presses its first key, or runs what a row with no key of
// its own does.
static struct fzt_result run_key_action(struct fzt_state *s, const struct fzt_key_action *a, const struct fzt_config *cfg,
                                        const struct fzt_ints *sc) {
    if (a->run != nullptr) return a->run(s, cfg, sc);
    if (a->press.len == 0) return fzt_none();
    struct fzt_key_press p = a->press.items[0];
    if (p.key == fzt_key_backspace && p.shift) {
        fzt_go_home(s, cfg);
        return fzt_none();
    }
    return fzt_handle_unified_key(s, p.key, p.ch, p.shift, cfg, sc);
}

// Whether text is a whole decimal number, into n.
static bool parse_index(str text, size_t *n) {
    if (text.len == 0) return false;
    size_t v = 0;
    for (size_t i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c < '0' || c > '9') return false;
        if (ckd_mul(&v, v, 10) || ckd_add(&v, v, (size_t)(c - '0'))) return false;
    }
    *n = v;
    return true;
}

static struct fzt_result finish_key_popup(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc,
                                          struct fzt_result res) {
    if (!res.has_item || !fzt_item_action_is(&res.item, STR("key"))) return res;
    const struct fzt_context *ctx = fzt_top_c(s);
    size_t i = 0;
    bool ok = parse_index(fzt_str(&res.item.action_target), &i) && i < ctx->key_actions.len;
    fzt_result_drop(&res);
    if (!ok) return fzt_none();
    // The row goes with the pop-up: keep what running it needs.
    const struct fzt_key_action *row = &ctx->key_actions.items[i];
    struct fzt_key_action a = {.run = row->run};
    if (row->press.len > 0) *FZT_PUSH(&a.press) = row->press.items[0];
    fzt_pop_context(s);
    struct fzt_result out = run_key_action(s, &a, cfg, sc);
    FZT_LIST_DROP(&a.press);
    return out;
}

struct fzt_result fzt_handle_key_popup(struct fzt_state *s, enum fzt_key key, uint32_t ch, bool shift,
                                       const struct fzt_config *cfg, const struct fzt_ints *sc) {
    if (key == fzt_key_rune && ch == '/') {
        fzt_pop_context(s);
        return fzt_none();
    }
    struct fzt_result res = fzt_unified_key(s, key, ch, shift, cfg, sc);
    return finish_key_popup(s, cfg, sc, res);
}

static const struct fzt_ints *search_cols(const struct fzt_config *cfg) {
    return cfg->search_cols.len == 0 ? &cfg->nth : &cfg->search_cols;
}

struct fzt_result fzt_click_key_popup_row(struct fzt_state *s, int64_t vi, const struct fzt_config *cfg) {
    if (!fzt_key_popup_open(s)) return fzt_none();
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    if (vi < 0 || (size_t)vi >= visible.len) {
        FZT_LIST_DROP(&visible);
        return fzt_none();
    }
    struct fzt_result res = fzt_select_row(fzt_top_c(s), visible.items[vi], cfg);
    FZT_LIST_DROP(&visible);
    return finish_key_popup(s, cfg, search_cols(cfg), res);
}

int64_t fzt_key_popup_height(const struct fzt_state *s, int64_t h) {
    int64_t need = (int64_t)fzt_top_c(s)->all_items.len + 5;
    return need < h ? need : h;
}

int64_t fzt_first_item_row(const struct fzt_context *ctx, const struct fzt_config *cfg) {
    int64_t border = cfg->border ? 1 : 0;
    int64_t first = cfg->hide_prompt_bar ? border : border + 3;
    if (cfg->show_panel) first += FZT_PANEL_ROWS;
    if (ctx->headers.len > 0) first += 2;
    return first;
}

// The frame row the pop-up hangs from: the row it acts on, else the one above the list.
static int64_t popup_anchor(const struct fzt_context *under, int64_t first) {
    return under->tree_cursor >= 0 ? first + under->tree_cursor - under->tree_offset : first - 1;
}

struct fzt_box fzt_key_popup_box(const struct fzt_state *s, const struct fzt_config *cfg, int64_t w, int64_t h) {
    if (!fzt_key_popup_open(s) || s->contexts.len < 2) return (struct fzt_box){0};
    const struct fzt_context *popup = fzt_top_c(s);
    int64_t bw = w - 6 < 100 ? w - 6 : 100;
    if (bw < 30) bw = w;
    int64_t x = (w - bw) / 2;
    int64_t bh = (int64_t)popup->all_items.len + 5;
    if (bh > h) bh = h;
    const struct fzt_context *under = &s->contexts.items[s->contexts.len - 2];
    int64_t first = fzt_first_item_row(under, cfg);
    int64_t bottom = cfg->border ? h - 1 : h;
    int64_t anchor = popup_anchor(under, first);
    int64_t y = 0;
    if (anchor + 1 + bh <= bottom) {
        y = anchor + 1;
    } else if (anchor - bh >= first) {
        y = anchor - bh;
    } else {
        y = bottom - bh > 0 ? bottom - bh : 0;
    }
    return (struct fzt_box){x, y, bw, bh};
}

int64_t fzt_fit_rows(struct fzt_state *s, const struct fzt_config *cfg, int64_t h) {
    int64_t bottom = cfg->border ? 1 : 0;
    struct fzt_rows visible = {0};
    if (!fzt_key_popup_open(s) || s->contexts.len < 2) {
        fzt_tree_visible_items(s, &visible);
        int64_t need = fzt_first_item_row(fzt_top_c(s), cfg) + (int64_t)visible.len + bottom;
        FZT_LIST_DROP(&visible);
        return need < h ? need : h;
    }
    // The rows of the fzt under the pop-up, as if the pop-up were closed.
    int64_t bh = (int64_t)fzt_top_c(s)->all_items.len + 5;
    s->contexts.len--;
    const struct fzt_context *under = fzt_top_c(s);
    int64_t first = fzt_first_item_row(under, cfg);
    fzt_tree_visible_items(s, &visible);
    int64_t need = first + (int64_t)visible.len + bottom;
    int64_t anchor = popup_anchor(under, first);
    s->contexts.len++;
    FZT_LIST_DROP(&visible);
    int64_t with_popup = anchor + 1 + bh + bottom;
    if (with_popup > need) need = with_popup;
    return need < h ? need : h;
}

// A click while the pop-up is drawn in its box: on one of its rows it picks that row, outside it
// closes the pop-up.
static struct fzt_result click_key_popup(struct fzt_state *s, int64_t row, const struct fzt_config *cfg, int64_t h) {
    struct fzt_box box = fzt_key_popup_box(s, cfg, 0, h);
    if (row < box.y || row >= box.y + box.h) {
        fzt_pop_context(s);
        return fzt_none();
    }
    if (row < box.y + 4) return fzt_none();
    int64_t vi = row - (box.y + 4) + fzt_top_c(s)->tree_offset;
    return fzt_click_key_popup_row(s, vi, cfg);
}

static struct fzt_result click_unified_row(struct fzt_state *s, int64_t row, const struct fzt_config *cfg) {
    if (s->prompt_mode.len > 0 || s->frozen) return fzt_none();
    fzt_input_arrived(s);
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    struct fzt_context *ctx = fzt_top(s);
    int64_t item_row = row - fzt_first_item_row(ctx, cfg);
    int64_t vi = ctx->tree_offset + item_row;
    if (item_row < 0 || vi < 0 || (size_t)vi >= visible.len) {
        FZT_LIST_DROP(&visible);
        return fzt_none();
    }
    ctx->tree_cursor = vi;
    struct fzt_row tr = visible.items[vi];
    FZT_LIST_DROP(&visible);
    const struct fzt_item *item = fzt_row_item(ctx, tr);
    if (item->has_children && s->scoped_view) {
        fzt_push_scope(s, tr.idx, cfg, search_cols(cfg));
        return fzt_none();
    }
    if (item->has_children) {
        bool open = !fzt_expanded(ctx, tr.idx);
        fzt_flag_set(&ctx->tree_expanded, tr.idx, open);
        if (open) fzt_reveal_folder(s, tr.idx);
        return fzt_none();
    }
    if (fzt_is_check_row(ctx, item)) {
        fzt_toggle_tick(s, (int64_t)tr.idx);
        return fzt_none();
    }
    return fzt_select_row(ctx, tr, cfg);
}

struct fzt_result fzt_click_unified_row_result(struct fzt_state *s, int64_t row, const struct fzt_config *cfg,
                                               int64_t h) {
    struct fzt_result res;
    if (fzt_key_popup_open(s) && !cfg->hide_prompt_bar) {
        res = click_key_popup(s, row, cfg, h);
    } else {
        res = click_unified_row(s, row, cfg);
        if (fzt_key_popup_open(s)) res = finish_key_popup(s, cfg, search_cols(cfg), res);
    }
    fzt_with_ticks(s, cfg, &res);
    return res;
}
