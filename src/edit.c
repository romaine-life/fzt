// The item editor (the Rust's edit.rs; the Go's AddItemAfter, AddChildTo, DeleteItem, CanDelete
// and SerializeTree, handleRenameKey, and fzt-terminal's handleShiftEnter and cleanupInspect):
// the `:` palette's edit commands put the menu in a mode, Shift+Enter acts on the row under the
// cursor, and a rename or a property edit types into the search box until Enter or Escape.
// fzt_serialize_tree is the menu as the menu service stores it, for the palette's save.
#include "internal.h"

#include <string.h>

// Takes item.
static size_t push_item(struct fzt_context *ctx, struct fzt_item *item) {
    *fzt_items_push(&ctx->all_items) = *item;
    *item = (struct fzt_item){0};
    return ctx->all_items.len - 1;
}

static void indexes_insert(struct fzt_indexes *list, size_t at, size_t v) {
    if (at > list->len) at = list->len;
    (void)FZT_PUSH(list);
    memmove(&list->items[at + 1], &list->items[at], (list->len - 1 - at) * sizeof *list->items);
    list->items[at] = v;
}

static void indexes_remove(struct fzt_indexes *list, size_t at) {
    memmove(&list->items[at], &list->items[at + 1], (list->len - at - 1) * sizeof *list->items);
    list->len--;
}

int64_t fzt_add_item_after(struct fzt_context *ctx, int64_t cursor_idx, struct fzt_item *new_item) {
    if (cursor_idx < 0 || (size_t)cursor_idx >= ctx->all_items.len) {
        fzt_item_drop(new_item);
        return -1;
    }
    const struct fzt_item *cursor = &ctx->all_items.items[cursor_idx];
    int64_t parent = cursor->parent_idx;
    new_item->parent_idx = parent;
    new_item->depth = cursor->depth;
    size_t new_idx = push_item(ctx, new_item);
    if (parent >= 0) {
        struct fzt_indexes *children = &ctx->all_items.items[parent].children;
        size_t at = children->len;
        for (size_t i = 0; i < children->len; i++) {
            if (children->items[i] == (size_t)cursor_idx) {
                at = i + 1;
                break;
            }
        }
        indexes_insert(children, at, new_idx);
    }
    return (int64_t)new_idx;
}

int64_t fzt_add_child_to(struct fzt_context *ctx, int64_t parent_idx, struct fzt_item *new_item) {
    if (parent_idx < 0 || (size_t)parent_idx >= ctx->all_items.len) {
        fzt_item_drop(new_item);
        return -1;
    }
    new_item->parent_idx = parent_idx;
    new_item->depth = ctx->all_items.items[parent_idx].depth + 1;
    size_t new_idx = push_item(ctx, new_item);
    indexes_insert(&ctx->all_items.items[parent_idx].children, 0, new_idx);
    ctx->all_items.items[parent_idx].has_children = true;
    return (int64_t)new_idx;
}

static void hide(struct fzt_items *all, size_t i) {
    all->items[i].hidden = true;
    for (size_t k = 0; k < all->items[i].children.len; k++) hide(all, all->items[i].children.items[k]);
}

void fzt_delete_item(struct fzt_context *ctx, int64_t idx) {
    if (idx < 0 || (size_t)idx >= ctx->all_items.len) return;
    hide(&ctx->all_items, (size_t)idx);
    int64_t parent = ctx->all_items.items[idx].parent_idx;
    if (parent < 0) return;
    struct fzt_item *p = &ctx->all_items.items[parent];
    for (size_t i = 0; i < p->children.len; i++) {
        if (p->children.items[i] == (size_t)idx) {
            indexes_remove(&p->children, i);
            break;
        }
    }
    if (p->children.len == 0) p->has_children = false;
}

bool fzt_can_delete(const struct fzt_state *s, int64_t idx) {
    const struct fzt_context *ctx = fzt_top_c(s);
    for (size_t i = 0; i < ctx->scope.len; i++) {
        if (ctx->scope.items[i].parent_idx == idx) return false;
    }
    return true;
}

// --- The menu as the menu service stores it

// A JSON string as serde_json writes one.
static void json_string(struct buf *out, str s) {
    fzt_add_byte(out, '"');
    for (size_t i = 0; i < s.len; i++) {
        unsigned char c = (unsigned char)s.ptr[i];
        switch (c) {
        case '"': fzt_add(out, STR("\\\"")); break;
        case '\\': fzt_add(out, STR("\\\\")); break;
        case '\n': fzt_add(out, STR("\\n")); break;
        case '\r': fzt_add(out, STR("\\r")); break;
        case '\t': fzt_add(out, STR("\\t")); break;
        case '\b': fzt_add(out, STR("\\b")); break;
        case '\f': fzt_add(out, STR("\\f")); break;
        default:
            if (c < 0x20) {
                fzt_addf(out, "\\u%04x", c);
            } else {
                fzt_add_byte(out, (char)c);
            }
        }
    }
    fzt_add_byte(out, '"');
}

static bool serialized(const struct fzt_item *item) {
    return !item->is_property && !item->injected;
}

// One row and what is under it, as an object whose keys come in encoding/json's order.
static void entry(const struct fzt_context *ctx, size_t idx, struct buf *out) {
    const struct fzt_item *item = &ctx->all_items.items[idx];
    bool first = true;
#define KEY(k)                                                                                                         \
    do {                                                                                                               \
        if (!first) fzt_add_byte(out, ',');                                                                           \
        first = false;                                                                                                 \
        json_string(out, STR(k));                                                                                      \
        fzt_add_byte(out, ':');                                                                                        \
    } while (0)
    fzt_add_byte(out, '{');
    if (item->has_action && !fzt_item_action_is(item, STR("url")) && item->action_target.len > 0) {
        KEY("action");
        json_string(out, fzt_str(&item->action_target));
    }
    bool any_child = false;
    for (size_t k = 0; k < item->children.len; k++) {
        if (serialized(&ctx->all_items.items[item->children.items[k]])) any_child = true;
    }
    if (any_child) {
        KEY("children");
        fzt_add_byte(out, '[');
        bool first_child = true;
        for (size_t k = 0; k < item->children.len; k++) {
            size_t c = item->children.items[k];
            if (!serialized(&ctx->all_items.items[c])) continue;
            if (!first_child) fzt_add_byte(out, ',');
            first_child = false;
            entry(ctx, c, out);
        }
        fzt_add_byte(out, ']');
    }
    if (item->fields.len > 1 && item->fields.items[1].len > 0) {
        KEY("description");
        json_string(out, fzt_str(&item->fields.items[1]));
    }
    if (item->hidden) {
        KEY("hidden");
        fzt_add(out, STR("true"));
    }
    if (item->input.len > 0) {
        KEY("input");
        json_string(out, fzt_str(&item->input));
    }
    if (item->fields.len > 0) {
        KEY("name");
        json_string(out, fzt_str(&item->fields.items[0]));
    }
    if (item->quick) {
        KEY("quick");
        fzt_add(out, STR("true"));
    }
    if (item->has_tags && item->tags.len > 0) {
        KEY("tags");
        fzt_add_byte(out, '[');
        for (size_t t = 0; t < item->tags.len; t++) {
            if (t > 0) fzt_add_byte(out, ',');
            json_string(out, fzt_str(&item->tags.items[t]));
        }
        fzt_add_byte(out, ']');
    }
    if (fzt_item_action_is(item, STR("url"))) {
        KEY("url");
        json_string(out, fzt_str(&item->action_target));
    }
#undef KEY
    fzt_add_byte(out, '}');
}

void fzt_serialize_tree(const struct fzt_context *ctx, struct buf *out) {
    fzt_add_byte(out, '[');
    bool first = true;
    for (size_t i = 0; i < ctx->all_items.len; i++) {
        const struct fzt_item *it = &ctx->all_items.items[i];
        if (it->depth != 0 || !serialized(it)) continue;
        if (!first) fzt_add_byte(out, ',');
        first = false;
        entry(ctx, i, out);
    }
    fzt_add_byte(out, ']');
}

// --- Properties typed into the editor

bool fzt_parse_quick(str v, bool *quick) {
    str t = fzt_trim_space(v);
    struct buf lower = {0};
    for (size_t at = 0; at < t.len;) fzt_add_rune(&lower, fzt_to_lower(fzt_utf8_next(t, &at)));
    str l = fzt_str(&lower);
    bool ok = true;
    if (str_eq(l, STR("true")) || str_eq(l, STR("yes")) || str_eq(l, STR("1"))) {
        *quick = true;
    } else if (str_eq(l, STR("false")) || str_eq(l, STR("no")) || str_eq(l, STR("0")) || l.len == 0) {
        *quick = false;
    } else {
        ok = false;
    }
    fzt_text_drop(&lower);
    return ok;
}

str fzt_format_quick(bool quick) {
    return quick ? STR("true") : STR("false");
}

void fzt_parse_tags(str s, struct fzt_strings *out) {
    size_t start = 0;
    size_t at = 0;
    while (at <= s.len) {
        size_t here = at;
        bool sep = true;
        if (at < s.len) {
            uint32_t c = fzt_utf8_next(s, &at);
            sep = c == ',' || fzt_is_space(c);
        } else {
            at++;
        }
        if (!sep) continue;
        str t = str_slice(s, start, here - start);
        if (t.len > 0 && !fzt_strings_has(out, t)) fzt_strings_push(out, t);
        start = at;
    }
}

void fzt_format_tags(const struct fzt_strings *tags, struct buf *out) {
    fzt_strings_join(out, tags, STR(" "));
}

// The second field (a property's value), made if missing.
static struct buf *second_field(struct fzt_item *it) {
    while (it->fields.len < 2) fzt_strings_push(&it->fields, STR(""));
    return &it->fields.items[1];
}

static void end_edit(struct fzt_state *s) {
    s->edit_mode.len = 0;
    s->edit_buffer.len = 0;
    fzt_clear_title(s);
}

// Enter while renaming: writes the text back.
static void confirm_rename(struct fzt_state *s) {
    int64_t target = s->edit_target_idx;
    struct buf new_val = {0};
    fzt_runes_text(&s->edit_buffer, &new_val);
    bool dirty = false;
    bool refused = false;
    struct fzt_context *ctx = fzt_top(s);
    if (target >= 0 && (size_t)target < ctx->all_items.len) {
        struct fzt_item *it = &ctx->all_items.items[target];
        int64_t of = it->property_of;
        if (it->is_property && of >= 0 && (size_t)of < ctx->all_items.len) {
            struct fzt_item *parent = &ctx->all_items.items[of];
            str key = fzt_str(&it->property_key);
            str v = fzt_str(&new_val);
            if (str_eq(key, STR("name"))) {
                if (parent->fields.len > 0) fzt_set(&parent->fields.items[0], v);
            } else if (str_eq(key, STR("description"))) {
                fzt_set(second_field(parent), v);
            } else if (str_eq(key, STR("url"))) {
                fzt_item_set_action(parent, STR("url"), v);
            } else if (str_eq(key, STR("action"))) {
                if (parent->has_action) {
                    fzt_set(&parent->action_target, v);
                } else {
                    fzt_item_set_action(parent, STR("command"), v);
                }
            } else if (str_eq(key, STR("quick"))) {
                bool q = false;
                if (fzt_parse_quick(v, &q)) {
                    parent->quick = q;
                    fzt_set(&new_val, fzt_format_quick(q));
                } else {
                    refused = true;
                }
            } else if (str_eq(key, STR("input"))) {
                fzt_set(&parent->input, v);
            } else if (str_eq(key, STR("tags"))) {
                struct fzt_strings tags = {0};
                fzt_parse_tags(v, &tags);
                new_val.len = 0;
                fzt_format_tags(&tags, &new_val);
                fzt_strings_drop(&parent->tags);
                parent->tags = tags;
                parent->has_tags = true;
            }
            if (!refused) {
                fzt_set(second_field(it), fzt_str(&new_val));
                dirty = true;
            }
        } else if (new_val.len > 0) {
            fzt_set(&it->fields.items[0], fzt_str(&new_val));
            dirty = true;
        }
    }
    fzt_text_drop(&new_val);
    if (refused) {
        fzt_set_title(s, STR("quick is true or false"), 2);
        return;
    }
    if (dirty) s->dirty = true;
    end_edit(s);
}

void fzt_handle_rename_key(struct fzt_state *s, enum fzt_key key, uint32_t ch) {
    switch (key) {
    case fzt_key_enter:
        confirm_rename(s);
        return;
    case fzt_key_escape: {
        int64_t target = s->edit_target_idx;
        struct fzt_context *ctx = fzt_top(s);
        if (target >= 0 && (size_t)target < ctx->all_items.len) {
            struct fzt_item *it = &ctx->all_items.items[target];
            if (it->is_property) {
                fzt_set(second_field(it), fzt_str(&s->edit_orig_name));
            } else if (s->edit_orig_name.len > 0) {
                fzt_set(&it->fields.items[0], fzt_str(&s->edit_orig_name));
            }
        }
        end_edit(s);
        return;
    }
    case fzt_key_backspace:
        if (s->edit_buffer.len > 0) s->edit_buffer.len--;
        return;
    case fzt_key_ctrl_u:
        s->edit_buffer.len = 0;
        return;
    case fzt_key_rune:
        *FZT_PUSH(&s->edit_buffer) = ch;
        return;
    case fzt_key_up:
    case fzt_key_down:
    case fzt_key_left:
    case fzt_key_right:
    case fzt_key_tab:
    case fzt_key_backtab:
    case fzt_key_delete:
    case fzt_key_home:
    case fzt_key_end:
    case fzt_key_pgup:
    case fzt_key_pgdn:
    case fzt_key_ctrl_c:
    case fzt_key_other:
        return;
    }
}

// Starts a rename of the row at idx, its text text.
static void start_rename(struct fzt_state *s, int64_t idx, str text, str title) {
    fzt_set(&s->edit_mode, STR("rename"));
    s->edit_target_idx = idx;
    fzt_set(&s->edit_orig_name, text);
    fzt_runes_set(&s->edit_buffer, text);
    fzt_set_title(s, title, 0);
}

static struct fzt_item named(str name, bool folder) {
    struct fzt_item it = {0};
    fzt_strings_push(&it.fields, name);
    it.has_children = folder;
    it.parent_idx = -1;
    it.property_of = -1;
    return it;
}

// Shows the row at row_idx's properties as rows under it.
static void inspect(struct fzt_state *s, int64_t row_idx, const struct fzt_item *item) {
    fzt_cleanup_inspect(s);
    s->has_inspect_target = true;
    s->inspect_target = (size_t)row_idx;
    struct fzt_strings keys = {0};
    struct fzt_strings vals = {0};
    fzt_strings_push(&keys, STR("name"));
    fzt_strings_push(&vals, fzt_item_name(item));
    if (item->fields.len > 1 && item->fields.items[1].len > 0) {
        fzt_strings_push(&keys, STR("description"));
        fzt_strings_push(&vals, fzt_str(&item->fields.items[1]));
    }
    if (item->has_action) {
        if (fzt_item_action_is(item, STR("url"))) {
            fzt_strings_push(&keys, STR("url"));
            fzt_strings_push(&vals, fzt_str(&item->action_target));
        } else if (item->action_target.len > 0) {
            fzt_strings_push(&keys, STR("action"));
            fzt_strings_push(&vals, fzt_str(&item->action_target));
            fzt_strings_push(&keys, STR("quick"));
            fzt_strings_push(&vals, fzt_format_quick(item->quick));
            fzt_strings_push(&keys, STR("input"));
            fzt_strings_push(&vals, fzt_str(&item->input));
        }
    }
    struct buf tags = {0};
    fzt_format_tags(&item->tags, &tags);
    fzt_strings_push(&keys, STR("tags"));
    fzt_strings_push(&vals, fzt_str(&tags));
    fzt_text_drop(&tags);
    struct fzt_context *ctx = fzt_top(s);
    struct fzt_indexes idxs = {0};
    for (size_t i = 0; i < keys.len; i++) {
        *FZT_PUSH(&idxs) = ctx->all_items.len;
        struct fzt_item *p = fzt_items_push(&ctx->all_items);
        fzt_strings_push(&p->fields, fzt_str(&keys.items[i]));
        fzt_strings_push(&p->fields, fzt_str(&vals.items[i]));
        p->depth = item->depth + 1;
        p->parent_idx = row_idx;
        p->is_property = true;
        p->property_of = row_idx;
        fzt_set(&p->property_key, fzt_str(&keys.items[i]));
    }
    struct fzt_item *target = &ctx->all_items.items[row_idx];
    struct fzt_indexes children = {0};
    for (size_t i = 0; i < idxs.len; i++) *FZT_PUSH(&children) = idxs.items[i];
    for (size_t i = 0; i < target->children.len; i++) *FZT_PUSH(&children) = target->children.items[i];
    fzt_list_drop(&target->children);
    target->children = children;
    target->has_children = true;
    fzt_flag_set(&ctx->tree_expanded, (size_t)row_idx, true);
    fzt_list_drop(&s->inspect_item_idxs);
    s->inspect_item_idxs = idxs;
    s->edit_mode.len = 0;
    struct buf title = fzt_text(STR("inspecting: "));
    fzt_add(&title, fzt_item_name(item));
    fzt_set_title(s, fzt_str(&title), 0);
    fzt_text_drop(&title);
    fzt_strings_drop(&keys);
    fzt_strings_drop(&vals);
}

void fzt_handle_shift_enter(struct fzt_state *s) {
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    int64_t cursor = fzt_top(s)->tree_cursor;
    if (cursor < 0 || (size_t)cursor >= visible.len) {
        fzt_list_drop(&visible);
        return;
    }
    int64_t row_idx = (int64_t)visible.items[cursor].idx;
    fzt_list_drop(&visible);
    // A copy: the rows below may move as rows are added.
    struct fzt_item item = {0};
    fzt_item_copy(&item, &fzt_top(s)->all_items.items[row_idx]);
    str mode = fzt_str(&s->edit_mode);

    if (item.is_property && item.property_of >= 0) {
        struct buf title = fzt_text(STR("edit "));
        fzt_add(&title, fzt_str(&item.property_key));
        fzt_add(&title, STR(", Enter to confirm"));
        start_rename(s, row_idx, item.fields.len > 1 ? fzt_str(&item.fields.items[1]) : STR(""), fzt_str(&title));
        fzt_text_drop(&title);
    } else if (str_eq(mode, STR("add-after"))) {
        struct fzt_item fresh = named(STR("new-item"), false);
        int64_t idx = fzt_add_item_after(fzt_top(s), row_idx, &fresh);
        if (idx >= 0) start_rename(s, idx, STR("new-item"), STR("type name, Enter to confirm"));
    } else if (str_eq(mode, STR("add-folder"))) {
        struct fzt_item folder = named(STR("new-folder"), true);
        int64_t idx = fzt_add_item_after(fzt_top(s), row_idx, &folder);
        if (idx >= 0) {
            struct fzt_item child = named(STR("new-item"), false);
            (void)fzt_add_child_to(fzt_top(s), idx, &child);
            start_rename(s, idx, STR("new-folder"), STR("type folder name, Enter to confirm"));
        }
    } else if (str_eq(mode, STR("delete"))) {
        if (!fzt_can_delete(s, row_idx)) {
            fzt_set_title(s, STR("cannot delete: item is in active scope"), 2);
        } else {
            fzt_delete_item(fzt_top(s), row_idx);
            s->dirty = true;
            s->edit_mode.len = 0;
            struct buf title = fzt_text(STR("deleted: "));
            fzt_add(&title, fzt_item_name(&item));
            fzt_set_title(s, fzt_str(&title), 1);
            fzt_text_drop(&title);
        }
    } else if (str_eq(mode, STR("inspect"))) {
        inspect(s, row_idx, &item);
    }
    fzt_item_drop(&item);
}

void fzt_cleanup_inspect(struct fzt_state *s) {
    if (!s->has_inspect_target || s->inspect_item_idxs.len == 0) return;
    struct fzt_indexes props = s->inspect_item_idxs;
    s->inspect_item_idxs = (struct fzt_indexes){0};
    struct fzt_context *ctx = fzt_top(s);
    size_t target = s->inspect_target;
    if (target < ctx->all_items.len) {
        struct fzt_indexes *children = &ctx->all_items.items[target].children;
        size_t kept = 0;
        for (size_t i = 0; i < children->len; i++) {
            bool prop = false;
            for (size_t k = 0; k < props.len; k++) prop = prop || props.items[k] == children->items[i];
            if (!prop) children->items[kept++] = children->items[i];
        }
        children->len = kept;
        if (kept == 0) ctx->all_items.items[target].has_children = false;
    }
    for (size_t k = 0; k < props.len; k++) {
        if (props.items[k] < ctx->all_items.len) ctx->all_items.items[props.items[k]].hidden = true;
    }
    fzt_list_drop(&props);
    s->has_inspect_target = false;
}
