// Folders loaded when they are entered, from the filesystem or anywhere else: the provider a
// state holds, the filesystem's provider, the drive roots, an item's full path, and opening a
// menu at a path or a folder by name.
#include "internal.h"

#include <platform/file.h>
#include <platform/text.h>

bool fzt_is_windows(void) {
    return platform_path_separator() == '\\';
}

// --- The filesystem's folders

static bool name_before(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const struct fzt_item *x = a;
    const struct fzt_item *y = b;
    return str_compare(fzt_item_name(x), fzt_item_name(y)) < 0;
}

static void dir_load_children(void *self, str parent_path, struct fzt_items *out) {
    const struct fzt_dir_provider *p = self;
    struct platform_buf_list names;
    platform_buf_list_init(&names, alloc_heap());
    struct error err;
    if (platform_dir_list(parent_path, &names, &err) != status_ok) {
        platform_buf_list_drop(&names);
        return;
    }
    struct fzt_items dirs = {0};
    struct fzt_items files = {0};
    bool windows = fzt_is_windows();
    struct fzt_strings parts = {0};
    for (size_t i = 0; i < names.len; i++) {
        str name = buf_str(&names.items[i]);
        if (fzt_strings_has(&p->exclude_dirs, name)) continue;
        fzt_strings_drop(&parts);
        fzt_strings_push(&parts, parent_path);
        fzt_strings_push(&parts, name);
        struct buf full = {0};
        fzt_path_join(&full, &parts, windows);
        // A link or junction counts as what it leads to.
        bool is_dir = platform_is_dir(fzt_str(&full));
        struct fzt_item *item = fzt_items_push(is_dir ? &dirs : &files);
        fzt_strings_push(&item->fields, name);
        item->has_children = is_dir;
        item->parent_idx = -1;
        if (!is_dir) fzt_strings_push(&item->fields, fzt_str(&full));
        fzt_text_drop(&full);
    }
    fzt_strings_drop(&parts);
    platform_buf_list_drop(&names);
    fzt_stable_sort(dirs.items, dirs.len, sizeof *dirs.items, name_before, nullptr);
    fzt_stable_sort(files.items, files.len, sizeof *files.items, name_before, nullptr);
    for (size_t i = 0; i < dirs.len; i++) *fzt_items_push(out) = dirs.items[i];
    for (size_t i = 0; i < files.len; i++) *fzt_items_push(out) = files.items[i];
    FZT_LIST_DROP(&dirs);
    FZT_LIST_DROP(&files);
}

void fzt_dir_provider_init(struct fzt_dir_provider *p) {
    *p = (struct fzt_dir_provider){0};
    p->provider = (struct fzt_provider){.self = p, .load_children = dir_load_children};
    fzt_strings_push(&p->exclude_dirs, STR(".git"));
    fzt_strings_push(&p->exclude_dirs, STR("node_modules"));
    fzt_strings_push(&p->exclude_dirs, STR("$Recycle.Bin"));
    fzt_strings_push(&p->exclude_dirs, STR("System Volume Information"));
}

void fzt_dir_provider_drop(struct fzt_dir_provider *p) {
    fzt_strings_drop(&p->exclude_dirs);
}

void fzt_list_drive_roots(struct fzt_items *out) {
    if (!fzt_is_windows()) {
        struct fzt_item *root = fzt_items_push(out);
        fzt_strings_push(&root->fields, STR("/"));
        root->has_children = true;
        root->parent_idx = -1;
        return;
    }
    for (int d = 'A'; d <= 'Z'; d++) {
        char path[4] = {(char)d, ':', '\\', 0};
        if (!platform_is_dir((str){path, 3})) continue;
        struct fzt_item *root = fzt_items_push(out);
        fzt_strings_push(&root->fields, (str){path, 2});
        root->has_children = true;
        root->parent_idx = -1;
    }
}

// --- Paths in the menu

void fzt_item_full_path(const struct fzt_context *ctx, int64_t idx, struct buf *out) {
    struct fzt_strings leaf_first = {0};
    for (int64_t i = idx; i >= 0 && (size_t)i < ctx->all_items.len; i = ctx->all_items.items[i].parent_idx) {
        const struct fzt_item *item = &ctx->all_items.items[i];
        if (item->fields.len > 0) fzt_strings_push(&leaf_first, fzt_str(&item->fields.items[0]));
    }
    if (leaf_first.len == 0) return;
    bool windows = fzt_is_windows();
    struct fzt_strings parts = {0};
    for (size_t i = leaf_first.len; i-- > 0;) fzt_strings_push(&parts, fzt_str(&leaf_first.items[i]));
    // A bare drive (D:) gains its separator.
    str first = fzt_str(&parts.items[0]);
    if (first.len == 2 && first.ptr[1] == ':') fzt_add_byte(&parts.items[0], windows ? '\\' : '/');
    fzt_path_join(out, &parts, windows);
    fzt_strings_drop(&parts);
    fzt_strings_drop(&leaf_first);
}

void fzt_splice_children(struct fzt_context *ctx, size_t parent, struct fzt_items *rows) {
    int64_t depth = ctx->all_items.items[parent].depth;
    size_t base = ctx->all_items.len;
    for (size_t i = 0; i < rows->len; i++) {
        rows->items[i].parent_idx = (int64_t)parent;
        rows->items[i].depth = depth + 1;
        *FZT_PUSH(&ctx->all_items.items[parent].children) = base + i;
    }
    for (size_t i = 0; i < rows->len; i++) *fzt_items_push(&ctx->all_items) = rows->items[i];
    FZT_LIST_DROP(rows);
}

// Takes a row and everything under it out of the tree.
static void drop_tree(struct fzt_context *ctx, size_t idx) {
    ctx->all_items.items[idx].dropped = true;
    const struct fzt_indexes *children = &ctx->all_items.items[idx].children;
    for (size_t k = 0; k < children->len; k++) drop_tree(ctx, children->items[k]);
}

static void drop_children(struct fzt_context *ctx, size_t idx) {
    struct fzt_indexes children = ctx->all_items.items[idx].children;
    ctx->all_items.items[idx].children = (struct fzt_indexes){0};
    for (size_t k = 0; k < children.len; k++) drop_tree(ctx, children.items[k]);
    FZT_LIST_DROP(&children);
}

// The row at path that holds rows (Go: folderAt).
static bool folder_at(const struct fzt_context *ctx, str path, size_t *idx) {
    struct buf full = {0};
    bool found = false;
    for (size_t i = 0; i < ctx->all_items.len && !found; i++) {
        const struct fzt_item *item = &ctx->all_items.items[i];
        if (!item->has_children || item->dropped) continue;
        full.len = 0;
        fzt_item_full_path(ctx, (int64_t)i, &full);
        if (str_eq(fzt_str(&full), path)) {
            *idx = i;
            found = true;
        }
    }
    fzt_text_drop(&full);
    return found;
}

// Whether the row at idx is the row at ancestor or under it.
static bool is_under(const struct fzt_items *all, int64_t idx, size_t ancestor) {
    while (idx >= 0 && (size_t)idx < all->len) {
        if ((size_t)idx == ancestor) return true;
        idx = all->items[idx].parent_idx;
    }
    return false;
}

// Whether the folder at idx, or one under it, was gone into: its rows stay as they are.
static bool entered(const struct fzt_context *ctx, size_t idx) {
    for (size_t i = 0; i < ctx->scope.len; i++) {
        if (is_under(&ctx->all_items, ctx->scope.items[i].parent_idx, idx)) return true;
    }
    return false;
}

void fzt_spot_take(const struct fzt_state *s, struct fzt_spot *spot) {
    *spot = (struct fzt_spot){0};
    const struct fzt_context *ctx = fzt_top_c(s);
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(s, &visible);
    if (ctx->tree_cursor >= 0 && (size_t)ctx->tree_cursor < visible.len) {
        const size_t idx = visible.items[ctx->tree_cursor].idx;
        fzt_item_full_path(ctx, (int64_t)idx, &spot->path);
        fzt_set(&spot->target, fzt_str(&ctx->all_items.items[idx].action_target));
        spot->on = true;
    }
    FZT_LIST_DROP(&visible);
}

// The item that is what spot was taken of, or -1.
static int64_t spot_find(const struct fzt_context *ctx, const struct fzt_spot *spot) {
    struct buf path = {0};
    int64_t found = -1;
    for (size_t i = 0; i < ctx->all_items.len && found < 0; i++) {
        const struct fzt_item *item = &ctx->all_items.items[i];
        if (item->dropped || !str_eq(fzt_str(&item->action_target), fzt_str(&spot->target))) continue;
        path.len = 0;
        fzt_item_full_path(ctx, (int64_t)i, &path);
        if (str_eq(fzt_str(&path), fzt_str(&spot->path))) found = (int64_t)i;
    }
    fzt_text_drop(&path);
    return found;
}

void fzt_spot_back(struct fzt_state *s, struct fzt_spot *spot) {
    struct fzt_context *ctx = fzt_top(s);
    const int64_t idx = spot->on ? spot_find(ctx, spot) : -1;
    bool back = false;
    if (idx >= 0) {
        // A search opens the folders above its best match alone, which may be another now.
        for (int64_t p = ctx->all_items.items[idx].parent_idx; p >= 0 && ctx->query.len > 0;
             p = ctx->all_items.items[p].parent_idx) {
            fzt_flag_set(&ctx->query_expanded, (size_t)p, true);
        }
        struct fzt_rows visible = {0};
        fzt_tree_visible_items(s, &visible);
        for (size_t vi = 0; vi < visible.len && !back; vi++) {
            if ((int64_t)visible.items[vi].idx == idx) {
                ctx->tree_cursor = (int64_t)vi;
                ctx->tree_reveal = false;
                back = true;
            }
        }
        FZT_LIST_DROP(&visible);
    }
    s->row_gone = s->row_gone || (spot->on && !back);
    fzt_text_drop(&spot->path);
    fzt_text_drop(&spot->target);
    *spot = (struct fzt_spot){0};
}

bool fzt_fill_folder(struct fzt_state *s, str path, struct fzt_items *rows, const struct fzt_config *cfg,
                     const struct fzt_ints *sc) {
    struct fzt_context *ctx = &s->contexts.items[0];
    size_t idx = 0;
    if (!folder_at(ctx, path, &idx)) {
        fzt_items_drop(rows);
        return false;
    }
    if (entered(ctx, idx)) {
        fzt_items_drop(rows);
        return false;
    }
    bool top = s->contexts.len == 1;
    if (top && ctx->nav_mode) {
        struct fzt_rows visible = {0};
        fzt_tree_visible_items(s, &visible);
        int64_t tc = ctx->tree_cursor;
        if (tc >= 0 && (size_t)tc < visible.len) {
            size_t c = visible.items[tc].idx;
            if (c != idx && is_under(&ctx->all_items, (int64_t)c, idx)) {
                FZT_LIST_DROP(&visible);
                fzt_items_drop(rows);
                return false;
            }
        }
        FZT_LIST_DROP(&visible);
    }
    // An Enter on its way is for the row he saw selected, not for what these rows put in its place.
    struct fzt_spot spot = {0};
    if (top) fzt_spot_take(s, &spot);
    drop_children(ctx, idx);
    fzt_splice_children(ctx, idx, rows);
    if (!top) return true;
    // The name of the row, which the arrows write into the search box, is no search: one by tag would leave that row
    // alone.
    const bool walked = ctx->nav_mode && ctx->filtered.len == 0 && ctx->tag_terms.len == 0;
    if (ctx->query.len > 0 && !walked) {
        fzt_filter_items(s, cfg, sc);
        if (!ctx->nav_mode) {
            fzt_update_query_expansion(s);
            fzt_sync_tree_cursor_to_top_match(s);
        }
    }
    fzt_spot_back(s, &spot);
    return true;
}

void fzt_load_on_entry(struct fzt_state *s, size_t idx) {
    const struct fzt_provider *p = s->provider;
    if (p == nullptr) return;
    struct fzt_context *ctx = fzt_top(s);
    struct buf path = {0};
    fzt_item_full_path(ctx, (int64_t)idx, &path);
    if (p->is_volatile != nullptr && p->is_volatile(p->self, fzt_str(&path))) drop_children(ctx, idx);
    if (ctx->all_items.items[idx].children.len == 0) {
        struct fzt_items rows = {0};
        p->load_children(p->self, fzt_str(&path), &rows);
        fzt_splice_children(ctx, idx, &rows);
    }
    fzt_text_drop(&path);
}

void fzt_open_folder(struct fzt_state *s, size_t idx) {
    if (!entered(fzt_top_c(s), idx)) fzt_load_on_entry(s, idx);
    fzt_flag_set(&fzt_top(s)->tree_expanded, idx, true);
    fzt_reveal_folder(s, idx);
}

// The child of parent (-1: a top row) named name, any case.
static int64_t find_child(const struct fzt_items *all, int64_t parent, str name) {
    if (parent < 0) {
        for (size_t i = 0; i < all->len; i++) {
            const struct fzt_item *it = &all->items[i];
            if (it->depth == 0 && it->fields.len > 0 && fzt_equal_fold(fzt_str(&it->fields.items[0]), name)) {
                return (int64_t)i;
            }
        }
        return -1;
    }
    const struct fzt_indexes *children = &all->items[parent].children;
    for (size_t k = 0; k < children->len; k++) {
        size_t c = children->items[k];
        if (c < all->len && all->items[c].fields.len > 0 && fzt_equal_fold(fzt_str(&all->items[c].fields.items[0]), name)) {
            return (int64_t)c;
        }
    }
    return -1;
}

static bool unreached(struct fzt_state *s, str target) {
    struct buf msg = fzt_text(STR("no folder "));
    fzt_add(&msg, target);
    fzt_set_notice(s, fzt_str(&msg), 2);
    fzt_text_drop(&msg);
    return false;
}

bool fzt_expand_to_path(struct fzt_state *s, str target_in, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    struct buf target = {0};
    fzt_path_clean(&target, target_in, fzt_is_windows());
    struct fzt_strings segments = {0};
    fzt_split_path(fzt_str(&target), &segments);
    bool ok = true;
    int64_t parent = -1;
    for (size_t i = 0; i < segments.len && ok; i++) {
        str seg = fzt_str(&segments.items[i]);
        int64_t child = find_child(&fzt_top(s)->all_items, parent, seg);
        if (child < 0) {
            if (!s->scoped_view) fzt_root_items_of(&fzt_top(s)->all_items, &fzt_top(s)->items);
            ok = unreached(s, fzt_str(&target));
            break;
        }
        if (s->scoped_view) {
            fzt_push_scope(s, (size_t)child, cfg, sc);
        } else {
            struct fzt_context *ctx = fzt_top(s);
            if (ctx->all_items.items[child].children.len == 0 && s->provider != nullptr) {
                struct buf path = {0};
                fzt_item_full_path(ctx, child, &path);
                struct fzt_items rows = {0};
                s->provider->load_children(s->provider->self, fzt_str(&path), &rows);
                fzt_splice_children(ctx, (size_t)child, &rows);
                fzt_text_drop(&path);
            }
            fzt_flag_set(&fzt_top(s)->tree_expanded, (size_t)child, true);
        }
        parent = child;
    }
    if (ok && !s->scoped_view && segments.len > 0) fzt_root_items_of(&fzt_top(s)->all_items, &fzt_top(s)->items);
    fzt_strings_drop(&segments);
    fzt_text_drop(&target);
    return ok;
}

bool fzt_enter_folder(struct fzt_state *s, const struct fzt_strings *path, const struct fzt_config *cfg,
                      const struct fzt_ints *sc) {
    struct fzt_indexes idxs = {0};
    int64_t parent = -1;
    for (size_t i = 0; i < path->len; i++) {
        const struct fzt_items *all = &fzt_top(s)->all_items;
        int64_t child = find_child(all, parent, fzt_str(&path->items[i]));
        if (child < 0 || !all->items[child].has_children) {
            FZT_LIST_DROP(&idxs);
            return false;
        }
        *FZT_PUSH(&idxs) = (size_t)child;
        parent = child;
    }
    for (size_t i = 0; i < idxs.len; i++) fzt_push_scope(s, idxs.items[i], cfg, sc);
    bool entered = idxs.len > 0;
    FZT_LIST_DROP(&idxs);
    return entered;
}

void fzt_enter_configured_folder(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    if (cfg->focused_dir.len > 0 && s->provider != nullptr) {
        (void)fzt_expand_to_path(s, fzt_str(&cfg->focused_dir), cfg, sc);
    }
    if (cfg->start_folder.len == 0) return;
    if (!fzt_enter_folder(s, &cfg->start_folder, cfg, sc)) {
        struct buf msg = fzt_text(STR("no folder "));
        fzt_strings_join(&msg, &cfg->start_folder, STR("/"));
        fzt_add(&msg, STR(" in this menu"));
        fzt_set_title(s, fzt_str(&msg), 2);
        fzt_text_drop(&msg);
    }
}
