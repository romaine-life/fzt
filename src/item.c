// Items, results, commands and the config: what they own, copied and given back.
#include "internal.h"

#include <string.h>

str fzt_item_name(const struct fzt_item *it) {
    return it->fields.len == 0 ? (str){"", 0} : fzt_str(&it->fields.items[0]);
}

bool fzt_item_has_tag(const struct fzt_item *it, str tag) {
    return it->has_tags && fzt_strings_has(&it->tags, tag);
}

bool fzt_item_action_is(const struct fzt_item *it, str kind) {
    return it->has_action && str_eq(fzt_str(&it->action_kind), kind);
}

void fzt_item_set_action(struct fzt_item *it, str kind, str target) {
    it->has_action = true;
    fzt_set(&it->action_kind, kind);
    fzt_set(&it->action_target, target);
}

static void styled_copy(struct fzt_styled_fields *to, const struct fzt_styled_fields *from) {
    for (size_t i = 0; i < from->len; i++) {
        struct fzt_styled *s = FZT_PUSH(to);
        FZT_RESERVE(s, from->items[i].len);
        if (from->items[i].len > 0) memcpy(s->items, from->items[i].items, from->items[i].len * sizeof *s->items);
        s->len = from->items[i].len;
    }
}

static void styled_drop(struct fzt_styled_fields *f) {
    for (size_t i = 0; i < f->len; i++) FZT_LIST_DROP(&f->items[i]);
    FZT_LIST_DROP(f);
}

void fzt_item_copy(struct fzt_item *to, const struct fzt_item *from) {
    fzt_item_drop(to);
    *to = *from;
    to->fields = (struct fzt_strings){0};
    fzt_strings_copy(&to->fields, &from->fields);
    to->children = (struct fzt_indexes){0};
    FZT_RESERVE(&to->children, from->children.len);
    if (from->children.len > 0) {
        memcpy(to->children.items, from->children.items, from->children.len * sizeof *from->children.items);
    }
    to->children.len = from->children.len;
    to->path = fzt_text(fzt_str(&from->path));
    to->input = fzt_text(fzt_str(&from->input));
    to->action_kind = fzt_text(fzt_str(&from->action_kind));
    to->action_target = fzt_text(fzt_str(&from->action_target));
    to->display_condition = fzt_text(fzt_str(&from->display_condition));
    to->tags = (struct fzt_strings){0};
    fzt_strings_copy(&to->tags, &from->tags);
    to->keys = (struct fzt_strings){0};
    fzt_strings_copy(&to->keys, &from->keys);
    to->original = fzt_text(fzt_str(&from->original));
    to->property_key = fzt_text(fzt_str(&from->property_key));
    to->styled_fields = (struct fzt_styled_fields){0};
    styled_copy(&to->styled_fields, &from->styled_fields);
}

void fzt_item_drop(struct fzt_item *it) {
    fzt_strings_drop(&it->fields);
    FZT_LIST_DROP(&it->children);
    fzt_text_drop(&it->path);
    fzt_text_drop(&it->input);
    fzt_text_drop(&it->action_kind);
    fzt_text_drop(&it->action_target);
    fzt_text_drop(&it->display_condition);
    fzt_strings_drop(&it->tags);
    fzt_strings_drop(&it->keys);
    fzt_text_drop(&it->original);
    fzt_text_drop(&it->property_key);
    styled_drop(&it->styled_fields);
    *it = (struct fzt_item){0};
}

void fzt_items_drop(struct fzt_items *list) {
    for (size_t i = 0; i < list->len; i++) fzt_item_drop(&list->items[i]);
    FZT_LIST_DROP(list);
}

struct fzt_item *fzt_items_push(struct fzt_items *list) {
    return FZT_PUSH(list);
}

void fzt_items_push_command(struct fzt_items *items, str name, str about, str action) {
    struct fzt_item *it = fzt_items_push(items);
    it->parent_idx = -1;
    fzt_strings_push(&it->fields, name);
    fzt_strings_push(&it->fields, about);
    fzt_item_set_action(it, STR("command"), action);
}

void fzt_result_drop(struct fzt_result *r) {
    fzt_text_drop(&r->action);
    fzt_item_drop(&r->item);
    fzt_items_drop(&r->items);
    *r = (struct fzt_result){0};
}

void fzt_command_items_drop(struct fzt_command_items *c) {
    for (size_t i = 0; i < c->len; i++) {
        struct fzt_command_item *it = &c->items[i];
        fzt_text_drop(&it->name);
        fzt_text_drop(&it->description);
        fzt_text_drop(&it->action);
        fzt_command_items_drop(&it->children);
    }
    FZT_LIST_DROP(c);
}

void fzt_command_items_copy(struct fzt_command_items *to, const struct fzt_command_items *from) {
    fzt_command_items_drop(to);
    for (size_t i = 0; i < from->len; i++) {
        const struct fzt_command_item *f = &from->items[i];
        struct fzt_command_item *t = FZT_PUSH(to);
        t->name = fzt_text(fzt_str(&f->name));
        t->description = fzt_text(fzt_str(&f->description));
        t->action = fzt_text(fzt_str(&f->action));
        fzt_command_items_copy(&t->children, &f->children);
    }
}

void fzt_config_drop(struct fzt_config *cfg) {
    FZT_LIST_DROP(&cfg->nth);
    FZT_LIST_DROP(&cfg->accept_nth);
    FZT_LIST_DROP(&cfg->search_cols);
    fzt_text_drop(&cfg->title);
    fzt_text_drop(&cfg->title_pos);
    fzt_text_drop(&cfg->label);
    fzt_text_drop(&cfg->frontend_name);
    fzt_text_drop(&cfg->frontend_version);
    fzt_command_items_drop(&cfg->frontend_commands);
    fzt_strings_drop(&cfg->env_tags);
    fzt_text_drop(&cfg->focused_dir);
    fzt_strings_drop(&cfg->start_folder);
    fzt_text_drop(&cfg->query);
    fzt_text_drop(&cfg->config_dir);
    *cfg = (struct fzt_config){0};
}

void fzt_matches_clear(struct fzt_matches *m) {
    for (size_t i = 0; i < m->len; i++) fzt_index_lists_drop(&m->items[i].match_indices);
    m->len = 0;
}

void fzt_matches_drop(struct fzt_matches *m) {
    fzt_matches_clear(m);
    FZT_LIST_DROP(m);
}

void fzt_matches_copy(struct fzt_matches *to, const struct fzt_matches *from) {
    fzt_matches_clear(to);
    for (size_t i = 0; i < from->len; i++) {
        const struct fzt_match *f = &from->items[i];
        struct fzt_match *t = FZT_PUSH(to);
        t->idx = f->idx;
        t->score = f->score;
        for (size_t k = 0; k < f->match_indices.len; k++) {
            const struct fzt_indexes *fi = &f->match_indices.items[k];
            struct fzt_indexes *ti = FZT_PUSH(&t->match_indices);
            for (size_t j = 0; j < fi->len; j++) *FZT_PUSH(ti) = fi->items[j];
        }
    }
}

bool fzt_flag(const struct fzt_flags *f, size_t idx) {
    return idx < f->len && f->on[idx] == 2;
}

void fzt_flag_set(struct fzt_flags *f, size_t idx, bool on) {
    if (idx >= f->len) {
        size_t len = idx + 1 < 16 ? 16 : idx + 1;
        if (len < f->len * 2) len = f->len * 2;
        uint8_t *grown = ALLOC_ZEROED(alloc_heap(), uint8_t, len);
        if (f->on != nullptr) {
            memcpy(grown, f->on, f->len);
            ALLOC_DROP(alloc_heap(), f->on, f->len);
        }
        f->on = grown;
        f->len = len;
    }
    f->on[idx] = on ? 2 : 1;
}

void fzt_flag_remove(struct fzt_flags *f, size_t idx) {
    if (idx < f->len) f->on[idx] = 0;
}

bool fzt_flags_empty(const struct fzt_flags *f) {
    for (size_t i = 0; i < f->len; i++) {
        if (f->on[i] != 0) return false;
    }
    return true;
}

void fzt_flags_clear(struct fzt_flags *f) {
    if (f->on != nullptr) memset(f->on, 0, f->len);
}

void fzt_flags_drop(struct fzt_flags *f) {
    if (f->on != nullptr) ALLOC_DROP(alloc_heap(), f->on, f->len);
    *f = (struct fzt_flags){0};
}

void fzt_tag_terms_clear(struct fzt_tag_terms *t) {
    for (size_t i = 0; i < t->len; i++) {
        fzt_text_drop(&t->items[i].term);
        fzt_text_drop(&t->items[i].tag);
        fzt_strings_drop(&t->items[i].tags);
    }
    t->len = 0;
}

void fzt_key_actions_drop(struct fzt_key_actions *a) {
    for (size_t i = 0; i < a->len; i++) {
        fzt_text_drop(&a->items[i].verb);
        fzt_text_drop(&a->items[i].desc);
        fzt_strings_drop(&a->items[i].keys);
        FZT_LIST_DROP(&a->items[i].press);
    }
    FZT_LIST_DROP(a);
}

// A merge sort over n elements of size bytes, stable as the Rust's sort_by.
void fzt_stable_sort(void *items, size_t n, size_t size, bool (*less)(const void *a, const void *b, void *ctx),
                     void *ctx) {
    if (n < 2) return;
    unsigned char *a = items;
    unsigned char *tmp = ALLOC(alloc_heap(), unsigned char, n * size);
    for (size_t width = 1; width < n; width *= 2) {
        for (size_t lo = 0; lo < n; lo += 2 * width) {
            size_t mid = lo + width < n ? lo + width : n;
            size_t hi = lo + 2 * width < n ? lo + 2 * width : n;
            size_t i = lo;
            size_t j = mid;
            size_t k = lo;
            while (i < mid && j < hi) {
                // Take from the right only when it is strictly less, so equal elements keep order.
                if (less(&a[j * size], &a[i * size], ctx)) {
                    memcpy(&tmp[k * size], &a[j * size], size);
                    j++;
                } else {
                    memcpy(&tmp[k * size], &a[i * size], size);
                    i++;
                }
                k++;
            }
            if (i < mid) memcpy(&tmp[k * size], &a[i * size], (mid - i) * size);
            k += mid > i ? mid - i : 0;
            if (j < hi) memcpy(&tmp[k * size], &a[j * size], (hi - j) * size);
        }
        memcpy(a, tmp, n * size);
    }
    ALLOC_DROP(alloc_heap(), tmp, n * size);
}
