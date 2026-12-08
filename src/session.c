// A headless fzt (the Rust's session.rs; Go: fzt's render.Session, with fzt-terminal's
// tui.NewTreeSession and ProcessAction over it): a tree view drawn into an in-memory screen, fed
// key presses, clicks and resizes, answering with ANSI frames and data. The host session uses it.
#include "internal.h"

void fzt_apply_frontend_config(struct fzt_state *s, const struct fzt_config *cfg) {
    if (cfg->frontend_name.len > 0) fzt_set(&s->frontend_name, fzt_str(&cfg->frontend_name));
    if (cfg->frontend_version.len > 0) fzt_set(&s->frontend_version, fzt_str(&cfg->frontend_version));
    if (cfg->frontend_commands.len > 0) fzt_command_items_copy(&s->frontend_commands, &cfg->frontend_commands);
    s->hide_palette = cfg->hide_palette;
    if (cfg->env_tags.len > 0) fzt_strings_copy(&s->env_tags, &cfg->env_tags);
    if (cfg->provider != nullptr) s->provider = cfg->provider;
    if (cfg->config_dir.len > 0) fzt_set(&s->config_dir, fzt_str(&cfg->config_dir));
    if (cfg->initial_menu_version > 0) s->menu_version = cfg->initial_menu_version;
    if (cfg->frontend != nullptr) s->frontend = cfg->frontend;
}

void fzt_session_init(struct fzt_session *v, struct fzt_items *items, struct fzt_config *cfg, int64_t w, int64_t h,
                      str engine_version) {
    *v = (struct fzt_session){.cfg = *cfg, .width = w, .height = h};
    *cfg = (struct fzt_config){0};
    fzt_state_new(&v->state, items, &v->cfg, &v->search_cols);
    if (v->cfg.provider != nullptr) v->state.provider = v->cfg.provider;
    fzt_rest_cursor(&v->state, &v->cfg);
    fzt_top(&v->state)->tree_offset = 0;
    // A start path opens before the palette is added, as Go's render.NewTreeSession opens it
    // before tui.NewTreeSession adds it.
    if (v->cfg.focused_dir.len > 0 && v->state.provider != nullptr) {
        (void)fzt_expand_to_path(&v->state, fzt_str(&v->cfg.focused_dir), &v->cfg, &v->search_cols);
    }
    fzt_apply_frontend_config(&v->state, &v->cfg);
    fzt_inject_command_folder(&v->state, engine_version);
    fzt_mem_screen_init(&v->screen, w, h);
}

void fzt_session_drop(struct fzt_session *v) {
    fzt_state_drop(&v->state);
    fzt_config_drop(&v->cfg);
    fzt_list_drop(&v->search_cols);
    fzt_mem_screen_drop(&v->screen);
}

void fzt_session_frame_drop(struct fzt_session_frame *f) {
    fzt_text_drop(&f->ansi);
}

void fzt_session_render(struct fzt_session *v, struct fzt_session_frame *f) {
    int64_t h = v->height;
    if (v->cfg.fit_height) h = fzt_fit_rows(&v->state, &v->cfg, v->height);
    // As the Go session: a size the screen was held to (under 1, over 500 by 200) never matches,
    // so such a screen is made again, its cursor back at the top left.
    if (v->screen.w != v->width || v->screen.h != h) {
        fzt_mem_screen_drop(&v->screen);
        fzt_mem_screen_init(&v->screen, v->width, h);
    } else {
        fzt_mem_screen_clear(&v->screen);
    }
    struct fzt_canvas c = fzt_mem_screen_canvas(&v->screen);
    fzt_draw_unified(&c, &v->state, &v->cfg, v->width, 0, h);
    fzt_set(&f->ansi, STR(""));
    fzt_mem_screen_to_ansi(&v->screen, &f->ansi);
    f->cursor_x = v->screen.cursor_x;
    f->cursor_y = v->screen.cursor_y;
}

void fzt_session_resize(struct fzt_session *v, int64_t w, int64_t h, struct fzt_session_frame *f) {
    v->width = w;
    v->height = h;
    fzt_mem_screen_drop(&v->screen);
    fzt_mem_screen_init(&v->screen, w, h);
    fzt_session_render(v, f);
}

struct fzt_result fzt_session_handle_key(struct fzt_session *v, enum fzt_key key, uint32_t ch, bool shift,
                                         struct fzt_session_frame *f) {
    struct fzt_result res = fzt_handle_unified_key(&v->state, key, ch, shift, &v->cfg, &v->search_cols);
    fzt_session_render(v, f);
    return res;
}

struct fzt_result fzt_session_click_row(struct fzt_session *v, int64_t row, struct fzt_session_frame *f) {
    struct fzt_result res = fzt_click_unified_row_result(&v->state, row, &v->cfg, v->screen.h);
    fzt_session_render(v, f);
    return res;
}

void fzt_session_set_label(struct fzt_session *v, str label) {
    fzt_set(&v->cfg.label, label);
}

static bool action_is_url(const struct fzt_item *it) {
    return it->has_action && str_eq(fzt_str(&it->action_kind), STR("url"));
}

void fzt_session_selected_url(const struct fzt_session *v, struct buf *out) {
    const struct fzt_context *ctx = fzt_top_c(&v->state);
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(&v->state, &visible);
    if (ctx->tree_cursor >= 0 && (size_t)ctx->tree_cursor < visible.len) {
        const struct fzt_item *it = fzt_row_item(ctx, visible.items[ctx->tree_cursor]);
        if (action_is_url(it)) fzt_set(out, fzt_str(&it->action_target));
    }
    fzt_list_drop(&visible);
}

void fzt_action_url(const struct fzt_result *res, struct buf *out) {
    if (res->has_item && action_is_url(&res->item)) fzt_set(out, fzt_str(&res->item.action_target));
}

// The row a pick came from, copied into out: the cursor's, else the top match (Go:
// findSelectedItem).
static void find_selected_item(const struct fzt_state *s, struct fzt_item *out) {
    const struct fzt_context *ctx = fzt_top_c(s);
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    if (ctx->tree_cursor >= 0 && (size_t)ctx->tree_cursor < visible.len) {
        struct fzt_row row = visible.items[ctx->tree_cursor];
        fzt_item_copy(out, fzt_row_item(ctx, row));
        if (row.flat) out->depth = 0;
    } else if (ctx->filtered.len > 0) {
        fzt_item_copy(out, &ctx->all_items.items[ctx->filtered.items[0].idx]);
    }
    fzt_list_drop(&visible);
}

void fzt_process_action(struct fzt_state *s, str action_in, struct buf *out) {
    struct buf action = fzt_text(action_in);
    str a = fzt_str(&action);
    str prefix = STR("select:");
    if (!str_starts_with(a, prefix) || a.len == prefix.len) {
        fzt_set(out, a);
        fzt_text_drop(&action);
        return;
    }
    str rest = str_slice(a, prefix.len, a.len - prefix.len);
    struct fzt_item item = {0};
    find_selected_item(s, &item);
    fzt_set(out, STR(""));
    if (item.palette) {
        fzt_handle_command_action(s, &item, out);
        if (out->len == 0) {
            struct fzt_context *ctx = fzt_top(s);
            ctx->query.len = 0;
            ctx->cursor = 0;
            fzt_matches_clear(&ctx->filtered);
            ctx->search_active = false;
            fzt_flags_clear(&ctx->query_expanded);
        }
    } else if (s->states_banner_on) {
        fzt_set(&s->last_action_preview, STR(""));
        if (item.has_action) {
            fzt_add(&s->last_action_preview, fzt_str(&item.action_kind));
            fzt_add(&s->last_action_preview, STR(":"));
            fzt_add(&s->last_action_preview, fzt_str(&item.action_target));
        } else {
            fzt_add(&s->last_action_preview, STR("select "));
            fzt_add(&s->last_action_preview, rest);
        }
    } else if (item.has_action && str_eq(fzt_str(&item.action_kind), STR("input"))) {
        fzt_enter_prompt_mode(s, STR(FZT_INPUT_MODE), rest, false, 0, fzt_str(&item.action_target));
    } else if (item.input.len > 0) {
        fzt_enter_prompt_mode(s, STR(FZT_INPUT_MODE), rest, false, 0, fzt_str(&item.input));
    } else {
        fzt_set(out, a);
    }
    fzt_item_drop(&item);
    fzt_text_drop(&action);
}
