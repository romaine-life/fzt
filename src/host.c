// A menu session for an app that draws the menu itself (the Rust's host.rs; Go: fzt-terminal's
// host package, which fzt.dll exposed): the app sends key presses and gets back what to draw as
// data, and what was picked. A frame is written as the JSON fzt.dll answered with.
//
// The version the `:` palette names comes from the caller, which takes it from its own build's
// stamp; the Rust read it from git while it built (ORD-166).
#include "internal.h"

#include <decl.h>

void fzt_host_options_drop(struct fzt_host_options *o) {
    fzt_text_drop(&o->title);
    fzt_text_drop(&o->frontend);
    fzt_text_drop(&o->version);
    for (size_t i = 0; i < o->commands.len; i++) {
        fzt_text_drop(&o->commands.items[i].name);
        fzt_text_drop(&o->commands.items[i].description);
        fzt_text_drop(&o->commands.items[i].action);
    }
    fzt_list_drop(&o->commands);
    fzt_text_drop(&o->title_pos);
    fzt_text_drop(&o->label);
    fzt_strings_drop(&o->header);
    fzt_text_drop(&o->focused_dir);
}

void fzt_pick_drop(struct fzt_pick *p) {
    fzt_text_drop(&p->kind);
    fzt_text_drop(&p->action);
    fzt_text_drop(&p->text);
    fzt_text_drop(&p->name);
}

void fzt_host_frame_drop(struct fzt_host_frame *f) {
    fzt_visible_rows_drop(&f->rows);
    fzt_prompt_state_drop(&f->prompt);
    fzt_ui_state_drop(&f->ui);
    fzt_pick_drop(&f->result);
    *f = (struct fzt_host_frame){0};
}

void fzt_host_open_items(struct fzt_host *h, struct fzt_items *items, const struct fzt_host_options *opts,
                         const struct fzt_provider *provider, str engine_version) {
    struct fzt_config cfg = {
        .tiered = true,
        .depth_penalty = 5,
        .border = opts->border,
        .hide_palette = opts->hide_palette,
        .hide_prompt_bar = opts->hide_prompt_bar,
        .fit_height = opts->fit_height,
        .scoped_view = opts->scoped_view,
        .folders_only = opts->folders_only,
        .provider = provider,
    };
    if (opts->header.len > 0) {
        // The column headers go first, as the menu's one header line.
        struct fzt_items with_header = {0};
        struct fzt_item *hdr = fzt_items_push(&with_header);
        fzt_strings_copy(&hdr->fields, &opts->header);
        hdr->depth = -1;
        for (size_t i = 0; i < items->len; i++) *fzt_items_push(&with_header) = items->items[i];
        fzt_list_drop(items);
        *items = with_header;
        cfg.header_lines = 1;
    }
    fzt_set(&cfg.title, fzt_str(&opts->title));
    fzt_set(&cfg.title_pos, fzt_str(&opts->title_pos));
    fzt_set(&cfg.label, fzt_str(&opts->label));
    fzt_set(&cfg.frontend_name, fzt_str(&opts->frontend));
    fzt_set(&cfg.frontend_version, fzt_str(&opts->version));
    for (size_t i = 0; i < opts->commands.len; i++) {
        const struct fzt_host_command *c = &opts->commands.items[i];
        struct fzt_command_item *t = FZT_PUSH(&cfg.frontend_commands);
        t->name = fzt_text(fzt_str(&c->name));
        t->description = fzt_text(fzt_str(&c->description));
        t->action = fzt_text(fzt_str(&c->action));
    }
    fzt_strings_push(&cfg.env_tags, STR("host"));
    fzt_set(&cfg.focused_dir, fzt_str(&opts->focused_dir));
    fzt_session_init(&h->view, items, &cfg, opts->width, opts->height, engine_version);
}

void fzt_host_drop(struct fzt_host *h) {
    fzt_session_drop(&h->view);
}

// What to draw now, with the pick (taken) when there is one.
static void build(const struct fzt_host *h, struct fzt_pick *result, struct fzt_host_frame *f) {
    fzt_host_frame_drop(f);
    fzt_visible_rows_data(&h->view.state, &f->rows);
    fzt_prompt_state(&h->view.state, &f->prompt);
    fzt_ui_state(&h->view.state, &h->view.cfg, &f->ui);
    if (result != nullptr) {
        f->has_result = true;
        f->result = *result;
        *result = (struct fzt_pick){0};
    }
}

// Draws the view, keeping only what the frame as data needs.
static void render(struct fzt_host *h) {
    struct fzt_session_frame sf = {0};
    fzt_session_render(&h->view, &sf);
    fzt_session_frame_drop(&sf);
}

enum status fzt_host_open(struct fzt_host *h, str menu, const struct fzt_host_options *opts, str engine_version,
                          struct fzt_host_frame *f, struct error *err) {
    struct fzt_items items = {0};
    struct error inner;
    if (fzt_load_yaml(menu, &items, &inner) != status_ok) {
        fzt_items_drop(&items);
        str why = error_text(&inner);
        error_set(err, "loading menu: %.*s", (int)why.len, why.ptr);
        return status_failed;
    }
    fzt_host_open_items(h, &items, opts, nullptr, engine_version);
    fzt_host_frame(h, f);
    return status_ok;
}

void fzt_host_frame(struct fzt_host *h, struct fzt_host_frame *f) {
    render(h);
    build(h, nullptr, f);
}

void fzt_host_resize(struct fzt_host *h, uint16_t width, uint16_t height, struct fzt_host_frame *f) {
    struct fzt_session_frame sf = {0};
    fzt_session_resize(&h->view, width, height, &sf);
    fzt_session_frame_drop(&sf);
    build(h, nullptr, f);
}

static void set_pick(struct fzt_pick *p, str kind, str action, str text, str name) {
    fzt_set(&p->kind, kind);
    fzt_set(&p->action, action);
    fzt_set(&p->text, text);
    fzt_set(&p->name, name);
}

// What a key or click picked: false when nothing was.
static bool pick(struct fzt_host *h, const struct fzt_result *r, struct fzt_pick *p) {
    str a = fzt_str(&r->action);
    if (a.len == 0) return false;
    if (str_eq(a, STR("cancel"))) {
        set_pick(p, STR("cancel"), STR(""), STR(""), STR(""));
        return true;
    }
    str prompt = STR("prompt:");
    if (str_starts_with(a, prompt)) {
        str rest = str_slice(a, prompt.len, a.len - prompt.len);
        size_t colon = str_find(rest, STR(":"));
        str text = colon < rest.len ? str_slice(rest, colon + 1, rest.len - colon - 1) : STR("");
        set_pick(p, STR("prompt"), str_slice(rest, 0, colon), text, STR(""));
        return true;
    }
    if (str_starts_with(a, STR("select:")) && r->has_item) {
        const struct fzt_item *item = &r->item;
        str name = item->fields.len > 0 ? fzt_str(&item->fields.items[0]) : STR("");
        if (item->palette) {
            struct buf action = {0};
            fzt_handle_command_action(&h->view.state, item, &action);
            bool picked = action.len > 0;
            if (picked) set_pick(p, STR("command"), fzt_str(&action), STR(""), name);
            fzt_text_drop(&action);
            return picked;
        }
        set_pick(p, STR("select"), item->has_action ? fzt_str(&item->action_target) : STR(""), STR(""), name);
        return true;
    }
    set_pick(p, STR("command"), a, STR(""), STR(""));
    return true;
}

static void build_picked(struct fzt_host *h, const struct fzt_result *res, struct fzt_host_frame *f) {
    struct fzt_pick p = {0};
    bool picked = pick(h, res, &p);
    build(h, picked ? &p : nullptr, f);
    fzt_pick_drop(&p);
}

static const struct {
    const char *name;
    enum fzt_key key;
} named_keys[] = {
    {"enter", fzt_key_enter},         {"esc", fzt_key_escape}, {"up", fzt_key_up},     {"down", fzt_key_down},
    {"left", fzt_key_left},           {"right", fzt_key_right}, {"tab", fzt_key_tab},  {"backtab", fzt_key_backtab},
    {"backspace", fzt_key_backspace}, {"delete", fzt_key_delete}, {"home", fzt_key_home}, {"end", fzt_key_end},
    {"pgup", fzt_key_pgup},           {"pgdn", fzt_key_pgdn},
};

// The engine's key for a key event; an error for one it doesn't know.
STATUS static enum status engine_key(const struct fzt_key_event *ev, enum fzt_key *key, uint32_t *ch, struct error *err) {
    str k = fzt_str(&ev->key);
    if (str_eq(k, STR("char"))) {
        str c = fzt_str(&ev->ch);
        size_t at = 0;
        uint32_t r = c.len > 0 ? fzt_utf8_next(c, &at) : 0;
        if (c.len == 0 || at != c.len) {
            struct buf q = {0};
            fzt_quote(&q, c);
            error_set(err, "char key needs one character, got %.*s", (int)q.len, fzt_str(&q).ptr);
            fzt_text_drop(&q);
            return status_failed;
        }
        *key = fzt_key_rune;
        *ch = r;
        return status_ok;
    }
    for (size_t i = 0; i < sizeof named_keys / sizeof named_keys[0]; i++) {
        if (str_eq(k, str_from(named_keys[i].name))) {
            *key = named_keys[i].key;
            *ch = 0;
            return status_ok;
        }
    }
    struct buf q = {0};
    fzt_quote(&q, k);
    error_set(err, "unknown key %.*s", (int)q.len, fzt_str(&q).ptr);
    fzt_text_drop(&q);
    return status_failed;
}

enum status fzt_host_key(struct fzt_host *h, const struct fzt_key_event *ev, struct fzt_host_frame *f,
                         struct error *err) {
    enum fzt_key key;
    uint32_t ch;
    if (engine_key(ev, &key, &ch, err) != status_ok) return status_failed;
    struct fzt_session_frame sf = {0};
    struct fzt_result res = fzt_session_handle_key(&h->view, key, ch, ev->shift, &sf);
    fzt_session_frame_drop(&sf);
    build_picked(h, &res, f);
    fzt_result_drop(&res);
    return status_ok;
}

void fzt_host_click(struct fzt_host *h, int64_t row, struct fzt_host_frame *f) {
    struct fzt_session_frame sf = {0};
    struct fzt_result res = fzt_session_click_row(&h->view, row, &sf);
    fzt_session_frame_drop(&sf);
    build_picked(h, &res, f);
    fzt_result_drop(&res);
}

void fzt_host_prompt(struct fzt_host *h, const struct fzt_host_prompt *p, struct fzt_host_frame *f) {
    str icon = fzt_str(&p->icon);
    size_t at = 0;
    bool has_icon = icon.len > 0;
    uint32_t first = has_icon ? fzt_utf8_next(icon, &at) : 0;
    fzt_enter_prompt_mode(&h->view.state, fzt_str(&p->mode), fzt_str(&p->action), has_icon, first,
                          fzt_str(&p->placeholder));
    render(h);
    build(h, nullptr, f);
}

void fzt_host_screen(struct fzt_host *h, struct fzt_session_frame *f) {
    h->view.state.pulse_until = 0;
    fzt_session_render(&h->view, f);
}

// --- The frame as JSON ------------------------------------------------------------------------------

static void json_strings(struct decl_json_writer *w, const struct fzt_strings *list) {
    decl_json_array_begin(w);
    for (size_t i = 0; i < list->len; i++) decl_json_string(w, fzt_str(&list->items[i]));
    decl_json_array_end(w);
}

// A list written as null where the Rust's is None.
static void json_strings_or_null(struct decl_json_writer *w, bool present, const struct fzt_strings *list) {
    if (present) {
        json_strings(w, list);
    } else {
        decl_json_null(w);
    }
}

static void json_field_string(struct decl_json_writer *w, const char *key, str value) {
    decl_json_key(w, str_from(key));
    decl_json_string(w, value);
}

static void json_field_bool(struct decl_json_writer *w, const char *key, bool value) {
    decl_json_key(w, str_from(key));
    decl_json_bool(w, value);
}

static void json_field_i64(struct decl_json_writer *w, const char *key, int64_t value) {
    decl_json_key(w, str_from(key));
    decl_json_i64(w, value);
}

static void json_row(struct decl_json_writer *w, const struct fzt_visible_row *r) {
    decl_json_object_begin(w);
    json_field_string(w, "name", fzt_str(&r->name));
    json_field_string(w, "description", fzt_str(&r->description));
    json_field_i64(w, "depth", r->depth);
    json_field_bool(w, "isFolder", r->is_folder);
    json_field_bool(w, "isSelected", r->is_selected);
    json_field_bool(w, "isTopMatch", r->is_top_match);
    decl_json_key(w, STR("nameMatchIndices"));
    decl_json_null(w);
    decl_json_key(w, STR("descMatchIndices"));
    decl_json_null(w);
    decl_json_key(w, STR("tags"));
    json_strings_or_null(w, r->has_tags, &r->tags);
    decl_json_key(w, STR("matchedTags"));
    json_strings_or_null(w, r->matched_tags.len > 0, &r->matched_tags);
    decl_json_key(w, STR("keys"));
    json_strings_or_null(w, r->has_keys, &r->keys);
    json_field_bool(w, "checkbox", r->checkbox);
    json_field_bool(w, "ticked", r->ticked);
    decl_json_object_end(w);
}

static void json_prompt(struct decl_json_writer *w, const struct fzt_prompt_state *p) {
    decl_json_object_begin(w);
    json_field_string(w, "mode", fzt_str(&p->mode));
    json_field_string(w, "icon", fzt_str(&p->icon));
    decl_json_key(w, STR("scopePath"));
    json_strings_or_null(w, p->scope_path.len > 0, &p->scope_path);
    json_field_string(w, "query", fzt_str(&p->query));
    json_field_i64(w, "cursor", p->cursor);
    json_field_string(w, "ghost", fzt_str(&p->ghost));
    json_field_string(w, "hint", fzt_str(&p->hint));
    decl_json_key(w, STR("tagTerms"));
    if (p->has_tag_terms) {
        decl_json_array_begin(w);
        for (size_t i = 0; i < p->tag_terms.len; i++) {
            const struct fzt_tag_term *t = &p->tag_terms.items[i];
            decl_json_object_begin(w);
            json_field_string(w, "term", fzt_str(&t->term));
            json_field_string(w, "tag", fzt_str(&t->tag));
            decl_json_key(w, STR("tags"));
            json_strings_or_null(w, t->tags.len > 0, &t->tags);
            decl_json_object_end(w);
        }
        decl_json_array_end(w);
    } else {
        decl_json_null(w);
    }
    json_field_bool(w, "keyPopup", p->key_popup);
    json_field_string(w, "keyPopupFor", fzt_str(&p->key_popup_for));
    decl_json_object_end(w);
}

static void json_ui(struct decl_json_writer *w, const struct fzt_ui_state *u) {
    decl_json_object_begin(w);
    json_field_string(w, "title", fzt_str(&u->title));
    json_field_string(w, "titlePos", fzt_str(&u->title_pos));
    json_field_string(w, "label", fzt_str(&u->label));
    json_field_bool(w, "border", u->border);
    json_field_i64(w, "treeOffset", u->tree_offset);
    json_field_i64(w, "totalVisible", u->total_visible);
    decl_json_object_end(w);
}

// A field left out when it is empty.
static void json_field_unless_empty(struct decl_json_writer *w, const char *key, const struct buf *value) {
    if (value->len > 0) json_field_string(w, key, fzt_str(value));
}

void fzt_host_frame_json(const struct fzt_host_frame *f, struct buf *out) {
    fzt_add(out, STR("")); // out takes the heap, as decl's writer needs an allocated buf
    struct decl_json_writer w;
    decl_json_writer_init(&w, out, decl_json_compact);
    decl_json_object_begin(&w);
    decl_json_key(&w, STR("rows"));
    decl_json_array_begin(&w);
    for (size_t i = 0; i < f->rows.len; i++) json_row(&w, &f->rows.items[i]);
    decl_json_array_end(&w);
    decl_json_key(&w, STR("prompt"));
    json_prompt(&w, &f->prompt);
    decl_json_key(&w, STR("ui"));
    json_ui(&w, &f->ui);
    if (f->has_result) {
        decl_json_key(&w, STR("result"));
        decl_json_object_begin(&w);
        json_field_string(&w, "kind", fzt_str(&f->result.kind));
        json_field_unless_empty(&w, "action", &f->result.action);
        json_field_unless_empty(&w, "text", &f->result.text);
        json_field_unless_empty(&w, "name", &f->result.name);
        decl_json_object_end(&w);
    }
    decl_json_object_end(&w);
}
