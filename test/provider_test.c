// Folders loaded as they are entered (the Rust's tests/provider.rs; Go: core/provider_test.go,
// core/expand_path_test.go, core/volatile_test.go, core/enter_folder_test.go): the filesystem's
// folders, opening at a path, volatile folders and entering a folder by name.
#include "../src/internal.h"
#include "check.h"

#include <platform.h>

// --- A folder of its own under the system's temp folder ----------------------------------------------

// Removes path and everything under it; a missing path is fine.
static void remove_all(str path) {
    if (!platform_is_dir(path)) {
        struct error err;
        if (platform_file_exists(path)) (void)platform_file_remove(path, &err);
        return;
    }
    struct platform_buf_list names;
    platform_buf_list_init(&names, alloc_heap());
    struct error err;
    if (platform_dir_list(path, &names, &err) == status_ok) {
        for (size_t i = 0; i < names.len; i++) {
            struct buf child;
            buf_init(&child, alloc_heap());
            platform_path_join(&child, path, buf_str(&names.items[i]));
            remove_all(buf_str(&child));
            buf_drop(&child);
        }
    }
    platform_buf_list_drop(&names);
    (void)platform_dir_remove(path, &err);
}

// A new folder, by its long name (a runner's TEMP can be an 8.3 short name, which no folder listing
// shows), named apart from another run's by where this run's stack is and a count.
static void temp_dir(struct buf *out) {
    static unsigned n;
    int here = 0;
    struct buf base;
    buf_init(&base, alloc_heap());
    platform_temp_dir(&base);
    struct buf name;
    buf_init(&name, alloc_heap());
    buf_format(&name, "fzt-provider-%llx-%u", (unsigned long long)(uintptr_t)&here, n++);
    struct buf p;
    buf_init(&p, alloc_heap());
    platform_path_join(&p, buf_str(&base), buf_str(&name));
    remove_all(buf_str(&p));
    struct error err;
    CHECK(platform_dir_create_all(buf_str(&p), &err) == status_ok);
    fzt_set(out, STR(""));
    struct buf long_name;
    buf_init(&long_name, alloc_heap());
    CHECK(platform_canonicalize(buf_str(&p), &long_name, &err) == status_ok);
    fzt_add(out, buf_str(&long_name));
    buf_drop(&long_name);
    buf_drop(&p);
    buf_drop(&name);
    buf_drop(&base);
}

// rel under dir, its parts split on /.
static void join(struct buf *out, const struct buf *dir, const char *rel) {
    fzt_set(out, fzt_str(dir));
    str r = str_from(rel);
    while (r.len > 0) {
        size_t slash = str_find(r, STR("/"));
        str part = str_slice(r, 0, slash);
        struct buf next;
        buf_init(&next, alloc_heap());
        platform_path_join(&next, fzt_str(out), part);
        fzt_set(out, buf_str(&next));
        buf_drop(&next);
        r = slash < r.len ? str_slice(r, slash + 1, r.len - slash - 1) : STR("");
    }
}

static void make_dir(const struct buf *dir, const char *rel) {
    struct buf p = {0};
    join(&p, dir, rel);
    struct error err;
    CHECK(platform_dir_create_all(fzt_str(&p), &err) == status_ok);
    fzt_text_drop(&p);
}

static void make_file(const struct buf *dir, const char *rel) {
    struct buf p = {0};
    join(&p, dir, rel);
    struct error err;
    CHECK(platform_file_write(fzt_str(&p), STR(""), &err) == status_ok);
    fzt_text_drop(&p);
}

static void dir_drop(struct buf *dir) {
    remove_all(fzt_str(dir));
    fzt_text_drop(dir);
}

// --- The filesystem's folders ------------------------------------------------------------------------

// A link at rel under dir to target (a path under dir), a folder's link when dir_link.
STATUS static enum status make_link(const struct buf *dir, const char *target, const char *rel, bool dir_link) {
    struct buf t = {0}, l = {0};
    join(&t, dir, target);
    join(&l, dir, rel);
    struct error err;
    enum status st = platform_symlink(fzt_str(&t), fzt_str(&l), dir_link, &err);
    fzt_text_drop(&t);
    fzt_text_drop(&l);
    return st;
}

// Removes a link, not what it points at.
static void remove_link(const struct buf *dir, const char *rel, bool dir_link) {
    struct buf l = {0};
    join(&l, dir, rel);
    struct error err;
#ifdef _WIN32
    if (dir_link) {
        (void)platform_dir_remove(fzt_str(&l), &err);
    } else {
        (void)platform_file_remove(fzt_str(&l), &err);
    }
#else
    (void)dir_link;
    (void)platform_file_remove(fzt_str(&l), &err);
#endif
    fzt_text_drop(&l);
}

static void dir_provider_follows_links(void) {
    struct buf dir = {0};
    temp_dir(&dir);
    make_dir(&dir, "real");
    make_file(&dir, "file.txt");
    // A folder's link is a junction on Windows, which needs no privilege, so it is made everywhere.
    CHECK(make_link(&dir, "real", "dirlink", true) == status_ok);
    // A file's link is a symbolic link, which Windows makes only with Developer Mode or elevation
    // (kept off in the house): without, those rows aren't checked there, as the Rust's test found.
    bool file_links = make_link(&dir, "file.txt", "filelink", false) == status_ok;
    // A link to nothing: made as a file link, as Go's os.Symlink makes one when its target isn't
    // there.
    if (file_links) file_links = make_link(&dir, "missing", "broken", false) == status_ok;
#ifdef _WIN32
    if (!file_links) fprintf(stderr, "provider_test: dir_provider_follows_links' file links SKIPPED: Windows refused them\n");
#else
    CHECK(file_links);
#endif

    struct fzt_dir_provider dp;
    fzt_dir_provider_init(&dp);
    struct fzt_items rows = {0};
    dp.provider.load_children(dp.provider.self, fzt_str(&dir), &rows);
    const struct {
        const char *name;
        bool has_children;
    } want[] = {{"real", true}, {"dirlink", true}, {"file.txt", false}, {"filelink", false}, {"broken", false}};
    size_t wanted = file_links ? sizeof want / sizeof want[0] : 3;
    for (size_t w = 0; w < wanted; w++) {
        bool found = false;
        for (size_t i = 0; i < rows.len; i++) {
            if (str_eq(fzt_str(&rows.items[i].fields.items[0]), str_from(want[w].name))) {
                found = rows.items[i].has_children == want[w].has_children;
            }
        }
        if (!found) fprintf(stderr, "provider_test: %s\n", want[w].name);
        CHECK(found);
    }
    fzt_items_drop(&rows);
    fzt_dir_provider_drop(&dp);
    // The links go first, so nothing is removed through them.
    remove_link(&dir, "dirlink", true);
    if (file_links) {
        remove_link(&dir, "filelink", false);
        remove_link(&dir, "broken", false);
    }
    dir_drop(&dir);
}

static void dir_provider_lists_folders_then_files_and_leaves_out_git(void) {
    struct buf dir = {0};
    temp_dir(&dir);
    const char *folders[] = {"b", "a", ".git", "node_modules"};
    for (size_t i = 0; i < 4; i++) make_dir(&dir, folders[i]);
    make_file(&dir, "z.txt");
    make_file(&dir, "B.txt");

    struct fzt_dir_provider dp;
    fzt_dir_provider_init(&dp);
    struct fzt_items rows = {0};
    dp.provider.load_children(dp.provider.self, fzt_str(&dir), &rows);
    struct buf b_txt = {0};
    struct buf z_txt = {0};
    join(&b_txt, &dir, "B.txt");
    join(&z_txt, &dir, "z.txt");
    CHECK(rows.len == 4);
    if (rows.len == 4) {
        CHECK(rows.items[0].fields.len == 1 && str_eq(fzt_str(&rows.items[0].fields.items[0]), STR("a")));
        CHECK(rows.items[1].fields.len == 1 && str_eq(fzt_str(&rows.items[1].fields.items[0]), STR("b")));
        CHECK(rows.items[2].fields.len == 2 && str_eq(fzt_str(&rows.items[2].fields.items[0]), STR("B.txt")) &&
              str_eq(fzt_str(&rows.items[2].fields.items[1]), fzt_str(&b_txt)));
        CHECK(rows.items[3].fields.len == 2 && str_eq(fzt_str(&rows.items[3].fields.items[0]), STR("z.txt")) &&
              str_eq(fzt_str(&rows.items[3].fields.items[1]), fzt_str(&z_txt)));
    }
    fzt_items_drop(&rows);

    struct buf nothing = {0};
    join(&nothing, &dir, "nothing-here");
    dp.provider.load_children(dp.provider.self, fzt_str(&nothing), &rows);
    CHECK(rows.len == 0);
    fzt_items_drop(&rows);

    fzt_text_drop(&nothing);
    fzt_text_drop(&b_txt);
    fzt_text_drop(&z_txt);
    fzt_dir_provider_drop(&dp);
    dir_drop(&dir);
}

// A scoped folder picker over the real drive roots, as fzt-picker builds it.
struct picker {
    struct fzt_dir_provider dp;
    struct fzt_config cfg;
    struct fzt_state s;
    struct fzt_ints sc;
};

static void picker_open(struct picker *p) {
    *p = (struct picker){0};
    fzt_dir_provider_init(&p->dp);
    p->cfg = (struct fzt_config){
        .tiered = true, .scoped_view = true, .folders_only = true, .provider = &p->dp.provider};
    struct fzt_items roots = {0};
    fzt_list_drive_roots(&roots);
    fzt_state_new(&p->s, &roots, &p->cfg, &p->sc);
    p->s.provider = p->cfg.provider;
    fzt_top(&p->s)->tree_cursor = -1;
}

static void picker_drop(struct picker *p) {
    fzt_state_drop(&p->s);
    fzt_config_drop(&p->cfg);
    fzt_list_drop(&p->sc);
    fzt_dir_provider_drop(&p->dp);
}

static void press(struct fzt_state *s, enum fzt_key key, uint32_t ch, const struct fzt_config *cfg,
                  const struct fzt_ints *sc) {
    struct fzt_result r = fzt_handle_unified_key(s, key, ch, false, cfg, sc);
    fzt_result_drop(&r);
}

static void type(struct fzt_state *s, const char *text, const struct fzt_config *cfg, const struct fzt_ints *sc) {
    for (size_t i = 0; text[i] != 0; i++) press(s, fzt_key_rune, (uint32_t)text[i], cfg, sc);
}

static void scope_folder(const struct fzt_state *s, struct buf *out) {
    const struct fzt_context *ctx = fzt_top_c(s);
    fzt_set(out, STR(""));
    fzt_item_full_path(ctx, ctx->scope.items[ctx->scope.len - 1].parent_idx, out);
}

static void expand_to_path_reaches_the_folder(void) {
    struct buf dir = {0};
    temp_dir(&dir);
    make_dir(&dir, "a/b");
    struct picker p;
    picker_open(&p);
    struct buf target = {0};
    join(&target, &dir, "a/b");
    CHECK(fzt_expand_to_path(&p.s, fzt_str(&target), &p.cfg, &p.sc));
    struct buf got = {0};
    scope_folder(&p.s, &got);
    CHECK(str_eq(fzt_str(&got), fzt_str(&target)));
    CHECK(p.s.title_override.len == 0);
    fzt_text_drop(&got);
    fzt_text_drop(&target);
    picker_drop(&p);
    dir_drop(&dir);
}

static void expand_to_path_says_when_a_folder_is_missing(void) {
    struct buf dir = {0};
    temp_dir(&dir);
    make_dir(&dir, "a/b");
    struct picker p;
    picker_open(&p);
    struct buf target = {0};
    join(&target, &dir, "a/gone/deeper");
    CHECK(!fzt_expand_to_path(&p.s, fzt_str(&target), &p.cfg, &p.sc));
    struct buf got = {0};
    scope_folder(&p.s, &got);
    struct buf a = {0};
    join(&a, &dir, "a");
    CHECK(str_eq(fzt_str(&got), fzt_str(&a)));
    struct buf want = {0};
    fzt_add(&want, STR("no folder "));
    fzt_add(&want, fzt_str(&target));
    CHECK(str_eq(fzt_str(&p.s.title_override), fzt_str(&want)));
    CHECK(p.s.title_style == 2);
    press(&p.s, fzt_key_down, 0, &p.cfg, &p.sc);
    CHECK(p.s.title_override.len == 0);
    fzt_text_drop(&want);
    fzt_text_drop(&a);
    fzt_text_drop(&got);
    fzt_text_drop(&target);
    picker_drop(&p);
    dir_drop(&dir);
}

static void notice_clears_on_click(void) {
    struct picker p;
    picker_open(&p);
    fzt_set_notice(&p.s, STR("no folder X"), 2);
    struct fzt_result r = fzt_click_unified_row_result(&p.s, 0, &p.cfg, 20);
    fzt_result_drop(&r);
    CHECK(p.s.title_override.len == 0);
    picker_drop(&p);
}

// A title set as a message (a command's result) stays through keys; only a notice goes at the next
// one.
static void title_message_outlives_a_key(void) {
    struct picker p;
    picker_open(&p);
    fzt_set_notice(&p.s, STR("no folder X"), 2);
    fzt_set_title(&p.s, STR("ran it"), 1);
    press(&p.s, fzt_key_down, 0, &p.cfg, &p.sc);
    CHECK(str_eq(fzt_str(&p.s.title_override), STR("ran it")));
    picker_drop(&p);
}

// --- Volatile folders --------------------------------------------------------------------------------

// Stands in for fzt-automate's open-windows folder: each load returns whatever windows are open now.
struct windows_provider {
    struct fzt_provider provider;
    struct fzt_strings open;
    size_t loads;
    bool is_volatile;
};

static void windows_load(void *self, str parent_path, struct fzt_items *out) {
    (void)parent_path;
    struct windows_provider *w = self;
    w->loads++;
    for (size_t i = 0; i < w->open.len; i++) {
        struct fzt_item *it = fzt_items_push(out);
        it->property_of = -1;
        fzt_strings_push(&it->fields, fzt_str(&w->open.items[i]));
    }
}

static bool windows_volatile(void *self, str parent_path) {
    (void)parent_path;
    return ((struct windows_provider *)self)->is_volatile;
}

static void windows_init(struct windows_provider *w, bool is_volatile, const char *const *open, size_t n) {
    *w = (struct windows_provider){.is_volatile = is_volatile};
    w->provider = (struct fzt_provider){.self = w, .load_children = windows_load, .is_volatile = windows_volatile};
    for (size_t i = 0; i < n; i++) fzt_strings_push(&w->open, str_from(open[i]));
}

struct windows_menu {
    struct fzt_config cfg;
    struct fzt_state s;
    struct fzt_ints sc;
};

static void windows_menu_open(struct windows_menu *m, const struct windows_provider *w) {
    *m = (struct windows_menu){.cfg = {.tiered = true}};
    struct fzt_items items = {0};
    struct fzt_item *it = fzt_items_push(&items);
    fzt_strings_push(&it->fields, STR("windows"));
    it->has_children = true;
    it->parent_idx = -1;
    it->property_of = -1;
    fzt_state_new(&m->s, &items, &m->cfg, &m->sc);
    m->s.provider = &w->provider;
    fzt_top(&m->s)->tree_cursor = -1;
}

static void windows_menu_drop(struct windows_menu *m) {
    fzt_state_drop(&m->s);
    fzt_config_drop(&m->cfg);
    fzt_list_drop(&m->sc);
}

// The windows folder's rows, read by going in and back out.
static void enter_windows(struct windows_menu *m, struct fzt_strings *names) {
    fzt_strings_drop(names);
    fzt_push_scope(&m->s, 0, &m->cfg, &m->sc);
    struct fzt_rows visible = {0};
    fzt_tree_visible_items(&m->s, &visible);
    for (size_t i = 0; i < visible.len; i++) {
        const struct fzt_item *it = fzt_row_item(fzt_top_c(&m->s), visible.items[i]);
        if (it->depth == 1) fzt_strings_push(names, fzt_str(&it->fields.items[0]));
    }
    fzt_list_drop(&visible);
    fzt_pop_scope(&m->s, &m->cfg, &m->sc);
}

static bool search_finds(const struct fzt_state *s, const char *name) {
    const struct fzt_context *ctx = fzt_top_c(s);
    for (size_t i = 0; i < ctx->filtered.len; i++) {
        const struct fzt_item *it = &ctx->all_items.items[ctx->filtered.items[i].idx];
        if (it->fields.len > 0 && str_eq(fzt_str(&it->fields.items[0]), str_from(name))) return true;
    }
    return false;
}

static void volatile_folder_reloads_on_every_entry(void) {
    const char *open[] = {"Chrome", "Discord"};
    struct windows_provider w;
    windows_init(&w, true, open, 2);
    struct windows_menu m;
    windows_menu_open(&m, &w);
    struct fzt_strings got = {0};
    enter_windows(&m, &got);
    CHECK(got.len == 2);
    fzt_set(&w.open.items[1], STR("Steam"));
    enter_windows(&m, &got);
    CHECK(w.loads == 2);
    CHECK(got.len == 2 && str_eq(fzt_str(&got.items[0]), STR("Chrome")) &&
          str_eq(fzt_str(&got.items[1]), STR("Steam")));
    // A closed window's old row is gone from search too.
    type(&m.s, "discord", &m.cfg, &m.sc);
    CHECK(!search_finds(&m.s, "Discord"));
    fzt_strings_drop(&got);
    windows_menu_drop(&m);
    fzt_strings_drop(&w.open);
}

static void plain_provider_loads_once(void) {
    const char *open[] = {"Chrome"};
    struct windows_provider w;
    windows_init(&w, false, open, 1);
    struct windows_menu m;
    windows_menu_open(&m, &w);
    struct fzt_strings got = {0};
    enter_windows(&m, &got);
    enter_windows(&m, &got);
    CHECK(w.loads == 1);
    fzt_strings_drop(&got);
    windows_menu_drop(&m);
    fzt_strings_drop(&w.open);
}

// --- Entering a folder by name -----------------------------------------------------------------------

static void scoped_menu_open(struct windows_menu *m, bool scoped) {
    *m = (struct windows_menu){.cfg = {.tiered = true, .scoped_view = scoped}};
    struct fzt_items items = {0};
    struct error err;
    CHECK(fzt_load_yaml(STR("- name: repos\n"
                            "  children:\n"
                            "    - name: fzt\n"
                            "      children:\n"
                            "        - name: core\n"
                            "          children:\n"
                            "            - name: deep\n"
                            "    - name: fzt-picker\n"
                            "      children:\n"
                            "        - name: windows\n"
                            "- name: games\n"
                            "  children:\n"
                            "    - name: spire\n"),
                        &items, &err) == status_ok);
    fzt_state_new(&m->s, &items, &m->cfg, &m->sc);
    fzt_rest_cursor(&m->s, &m->cfg);
}

static void path_of(struct fzt_strings *out, const char *const *parts, size_t n) {
    for (size_t i = 0; i < n; i++) fzt_strings_push(out, str_from(parts[i]));
}

static void enter_folder_opens_inside_and_backs_out_to_root(void) {
    for (int scoped = 0; scoped <= 1; scoped++) {
        struct windows_menu m;
        scoped_menu_open(&m, scoped == 1);
        const char *parts[] = {"repos", "fzt"};
        struct fzt_strings path = {0};
        path_of(&path, parts, 2);
        CHECK(fzt_enter_folder(&m.s, &path, &m.cfg, &m.sc));
        CHECK(fzt_top_c(&m.s)->scope.len == 3);
        type(&m.s, "games", &m.cfg, &m.sc);
        CHECK(!search_finds(&m.s, "games"));
        // Escape unwinds one layer per press (the query, then each folder), so the root comes
        // before the menu would close.
        for (int i = 0; i < 6 && fzt_top_c(&m.s)->scope.len > 1; i++) {
            press(&m.s, fzt_key_escape, 0, &m.cfg, &m.sc);
        }
        CHECK(fzt_top_c(&m.s)->scope.len == 1 && !m.s.cancelled);
        press(&m.s, fzt_key_escape, 0, &m.cfg, &m.sc);
        CHECK(m.s.cancelled);
        fzt_strings_drop(&path);
        windows_menu_drop(&m);
    }
}

static void enter_folder_missing_leaves_the_root(void) {
    const char *tmux[] = {"tmux"};
    const char *nope[] = {"repos", "nope"};
    const char *deep[] = {"repos", "fzt", "core", "deep"};
    const struct {
        const char *const *parts;
        size_t n;
    } paths[] = {{tmux, 1}, {nope, 2}, {deep, 4}};
    for (size_t i = 0; i < 3; i++) {
        struct windows_menu m;
        scoped_menu_open(&m, false);
        struct fzt_strings path = {0};
        path_of(&path, paths[i].parts, paths[i].n);
        CHECK(!fzt_enter_folder(&m.s, &path, &m.cfg, &m.sc));
        CHECK(fzt_top_c(&m.s)->scope.len == 1);
        fzt_strings_drop(&path);
        windows_menu_drop(&m);
    }
}

// A pick returns what the item stands for when it says, with no columns chosen (Go: FormatOutput),
// so a file picker answers a full path.
static void a_pick_returns_the_items_original(void) {
    struct fzt_item item = {0};
    fzt_strings_push(&item.fields, STR("notes.txt"));
    fzt_strings_push(&item.fields, STR("described"));
    fzt_set(&item.original, STR("C:\\Users\\nelson\\notes.txt"));
    struct fzt_config cfg = {0};
    struct buf out = {0};
    fzt_format_output(&item, &cfg, &out);
    CHECK(str_eq(fzt_str(&out), STR("C:\\Users\\nelson\\notes.txt")));

    struct fzt_item plain = {0};
    fzt_strings_copy(&plain.fields, &item.fields);
    fzt_set(&out, STR(""));
    fzt_format_output(&plain, &cfg, &out);
    CHECK(str_eq(fzt_str(&out), STR("notes.txt\tdescribed")));

    struct fzt_config cols = {0};
    *FZT_PUSH(&cols.accept_nth) = 1;
    fzt_set(&out, STR(""));
    fzt_format_output(&item, &cols, &out);
    CHECK(str_eq(fzt_str(&out), STR("notes.txt")));

    fzt_text_drop(&out);
    fzt_item_drop(&item);
    fzt_item_drop(&plain);
    fzt_config_drop(&cfg);
    fzt_config_drop(&cols);
}

int main(void) {
    size_t live = alloc_live();
    dir_provider_follows_links();
    dir_provider_lists_folders_then_files_and_leaves_out_git();
    expand_to_path_reaches_the_folder();
    expand_to_path_says_when_a_folder_is_missing();
    notice_clears_on_click();
    title_message_outlives_a_key();
    volatile_folder_reloads_on_every_entry();
    plain_provider_loads_once();
    enter_folder_opens_inside_and_backs_out_to_root();
    enter_folder_missing_leaves_the_root();
    a_pick_returns_the_items_original();
    CHECK(alloc_live() == live);
    return check_end("provider_test");
}
