// The `:` palette (the Rust's palette.rs; Go: fzt-frontend's command.go and tagmode.go): the
// folder of the app's own commands and fzt's, and what fzt's do.
#include "internal.h"

#define UNBUILT "ERROR: use go run ./build"

static str tag_mode_desc(bool on) {
    return on ? STR("Search by tag: on") : STR("Search by tag: off");
}

// fzt's own commands, after `version`.
struct core_command {
    str name;
    str desc;
    str action;
};

#define CORE_COMMANDS 3

static void core_commands(bool tag_mode, struct core_command out[CORE_COMMANDS]) {
    out[0] = (struct core_command){STR("updatetimer"), STR("Show time to next sync check"), STR("updatetimer")};
    out[1] = (struct core_command){STR("validate"), STR("Validate auth token"), STR("validate")};
    out[2] = (struct core_command){STR("tags"), tag_mode_desc(tag_mode), STR("tags")};
}

// A palette row appended to all: its name and description, depth and parent, and its command
// (none when action is empty).
static struct fzt_item *row(struct fzt_items *all, str name, str desc, int64_t depth, size_t parent, str action) {
    struct fzt_item *it = fzt_items_push(all);
    fzt_strings_push(&it->fields, name);
    fzt_strings_push(&it->fields, desc);
    it->depth = depth;
    it->parent_idx = (int64_t)parent;
    it->property_of = -1;
    if (action.len > 0) fzt_item_set_action(it, STR("command"), action);
    return it;
}

static struct fzt_item *folder(struct fzt_items *all, str desc, int64_t depth, int64_t parent) {
    struct fzt_item *it = fzt_items_push(all);
    fzt_strings_push(&it->fields, STR(":"));
    fzt_strings_push(&it->fields, desc);
    it->depth = depth;
    it->has_children = true;
    it->parent_idx = parent;
    it->property_of = -1;
    return it;
}

static str registry_at(const struct fzt_state *s, size_t i) {
    return i < s->version_registry.len ? fzt_str(&s->version_registry.items[i]) : STR("");
}

static void collect_subtree(const struct fzt_items *all, size_t idx, bool *out) {
    out[idx] = true;
    const struct fzt_indexes *children = &all->items[idx].children;
    for (size_t k = 0; k < children->len; k++) collect_subtree(all, children->items[k], out);
}

// Drops a top-level hidden `:` folder a menu carried in, renumbering the rest.
static void strip_client_palette(struct fzt_state *s) {
    struct fzt_context *ctx = fzt_top(s);
    struct fzt_items *all = &ctx->all_items;
    size_t n = all->len;
    if (n == 0) return;
    bool *removed = ALLOC_ZEROED(alloc_heap(), bool, n);
    bool any = false;
    for (size_t i = 0; i < n; i++) {
        const struct fzt_item *it = &all->items[i];
        if (it->depth == 0 && it->hidden && it->fields.len > 0 && str_eq(fzt_item_name(it), STR(":"))) {
            collect_subtree(all, i, removed);
            any = true;
        }
    }
    if (any) {
        int64_t *old_to_new = ALLOC(alloc_heap(), int64_t, n);
        struct fzt_items kept = {0};
        for (size_t i = 0; i < n; i++) {
            if (removed[i]) {
                old_to_new[i] = -1;
                fzt_item_drop(&all->items[i]);
            } else {
                old_to_new[i] = (int64_t)kept.len;
                *fzt_items_push(&kept) = all->items[i];
            }
        }
        for (size_t i = 0; i < kept.len; i++) {
            struct fzt_item *it = &kept.items[i];
            if (it->parent_idx >= 0) it->parent_idx = old_to_new[it->parent_idx];
            size_t to = 0;
            for (size_t k = 0; k < it->children.len; k++) {
                int64_t c = old_to_new[it->children.items[k]];
                if (c >= 0) it->children.items[to++] = (size_t)c;
            }
            it->children.len = to;
        }
        ALLOC_DROP(alloc_heap(), old_to_new, n);
        FZT_LIST_DROP(all);
        *all = kept;
        fzt_root_items_of(all, &ctx->items);
    }
    ALLOC_DROP(alloc_heap(), removed, n);
}

static void core_level_tree(const struct fzt_state *s, struct fzt_items *all) {
    size_t ctl = all->len;
    struct core_command cmds[CORE_COMMANDS];
    core_commands(s->tag_mode, cmds);
    struct fzt_item *f = folder(all, STR("commands"), 0, -1);
    for (size_t i = 0; i <= CORE_COMMANDS; i++) *FZT_PUSH(&f->children) = ctl + 1 + i;
    row(all, STR("version"), registry_at(s, 0), 1, ctl, STR("version"));
    for (size_t i = 0; i < CORE_COMMANDS; i++) row(all, cmds[i].name, cmds[i].desc, 1, ctl, cmds[i].action);
}

static void two_level_tree(const struct fzt_state *s, struct fzt_items *all) {
    size_t ctl = all->len;
    size_t idx = ctl + 1;
    struct fzt_indexes ctl_children = {0};
    *FZT_PUSH(&ctl_children) = idx;
    *FZT_PUSH(&ctl_children) = idx + 1;
    idx += 2;
    const struct fzt_command_items *fe = &s->frontend_commands;
    for (size_t i = 0; i < fe->len; i++) {
        *FZT_PUSH(&ctl_children) = idx;
        idx += 1 + fe->items[i].children.len;
    }
    size_t core_folder = idx;
    *FZT_PUSH(&ctl_children) = core_folder;
    struct core_command cmds[CORE_COMMANDS];
    core_commands(s->tag_mode, cmds);

    folder(all, STR("commands"), 0, -1)->children = ctl_children;
    row(all, STR("version"), registry_at(s, 0), 1, ctl, STR("version"));
    row(all, STR("whoami"), STR("Emit loaded identity as status"), 1, ctl, STR("whoami"));
    for (size_t i = 0; i < fe->len; i++) {
        const struct fzt_command_item *cmd = &fe->items[i];
        size_t cmd_idx = all->len;
        struct fzt_item *it =
            row(all, fzt_str(&cmd->name), fzt_str(&cmd->description), 1, ctl, fzt_str(&cmd->action));
        it->has_children = cmd->children.len > 0;
        for (size_t k = 0; k < cmd->children.len; k++) *FZT_PUSH(&it->children) = cmd_idx + 1 + k;
        for (size_t k = 0; k < cmd->children.len; k++) {
            const struct fzt_command_item *child = &cmd->children.items[k];
            row(all, fzt_str(&child->name), fzt_str(&child->description), 2, cmd_idx, fzt_str(&child->action));
        }
    }
    struct fzt_item *core = folder(all, STR("fzt core"), 1, (int64_t)ctl);
    for (size_t i = 0; i <= CORE_COMMANDS; i++) *FZT_PUSH(&core->children) = core_folder + 1 + i;
    row(all, STR("version"), registry_at(s, 1), 2, core_folder, STR("version"));
    for (size_t i = 0; i < CORE_COMMANDS; i++) row(all, cmds[i].name, cmds[i].desc, 2, core_folder, cmds[i].action);
}

void fzt_inject_command_folder(struct fzt_state *s, str core_version) {
    strip_client_palette(s);
    str core_ver = core_version.len == 0 || str_eq(core_version, STR("dev")) ? STR(UNBUILT) : core_version;
    fzt_strings_drop(&s->version_registry);
    bool has_frontend = s->frontend_name.len > 0;
    struct buf line = {0};
    if (has_frontend) {
        str fe = fzt_str(&s->frontend_version);
        if (fe.len == 0 || str_eq(fe, STR("UNSET"))) fe = STR(UNBUILT);
        fzt_set(&line, fzt_str(&s->frontend_name));
        fzt_add(&line, STR(" "));
        fzt_add(&line, fe);
        fzt_strings_push(&s->version_registry, fzt_str(&line));
    }
    fzt_set(&line, STR("fzt "));
    fzt_add(&line, core_ver);
    fzt_strings_push(&s->version_registry, fzt_str(&line));
    fzt_text_drop(&line);
    if (s->hide_palette) return;

    struct fzt_context *ctx = fzt_top(s);
    size_t base = ctx->all_items.len;
    if (has_frontend) {
        two_level_tree(s, &ctx->all_items);
    } else {
        core_level_tree(s, &ctx->all_items);
    }
    for (size_t i = base; i < ctx->all_items.len; i++) {
        ctx->all_items.items[i].injected = true;
        ctx->all_items.items[i].palette = true;
    }
    fzt_root_items_of(&ctx->all_items, &ctx->items);
}

void fzt_toggle_tag_mode(struct fzt_state *s) {
    s->tag_mode = !s->tag_mode;
    str desc = tag_mode_desc(s->tag_mode);
    for (size_t c = 0; c < s->contexts.len; c++) {
        struct fzt_items *all = &s->contexts.items[c].all_items;
        for (size_t i = 0; i < all->len; i++) {
            struct fzt_item *it = &all->items[i];
            if (it->has_action && str_eq(fzt_str(&it->action_target), STR("tags")) && it->fields.len > 1) {
                fzt_set(&it->fields.items[1], desc);
            }
        }
    }
    fzt_set_title(s, desc, 1);
}

// A title from text that may be the state's own (copied first, as fzt_set_title rewrites it).
static void title_of(struct fzt_state *s, str text, int32_t style) {
    struct buf copy = fzt_text(text);
    fzt_set_title(s, fzt_str(&copy), style);
    fzt_text_drop(&copy);
}

// The item editor's modes, by the palette command that starts each.
static const struct {
    const char *action;
    const char *mode;
    const char *title;
} edit_commands[] = {
    {"add-after", "add-after", "add after: navigate, Shift+Enter to place"},
    {"add-folder", "add-folder", "add folder: navigate, Shift+Enter to place"},
    {"rename", "inspect", "edit: navigate to item, Shift+Enter"},
    {"delete", "delete", "delete: navigate to item, Shift+Enter"},
    {"inspect", "inspect", "inspect: navigate to item, Shift+Enter"},
};

// fzt's own command action, run here: true when it is one.
static bool core_action(struct fzt_state *s, str action, const struct fzt_item *item, struct buf *answer) {
    if (str_eq(action, STR("version"))) {
        if (item->fields.len >= 2 && item->fields.items[1].len > 0) title_of(s, fzt_str(&item->fields.items[1]), 1);
        return true;
    }
    if (str_eq(action, STR("whoami"))) {
        title_of(s, s->identity_label.len == 0 ? STR("(not signed in)") : fzt_str(&s->identity_label), 1);
        return true;
    }
    if (str_eq(action, STR("updatetimer"))) {
        if (s->sync_timer_shown) {
            fzt_clear_title(s);
        } else {
            s->sync_timer_shown = true;
        }
        return true;
    }
    if (str_eq(action, STR("toggle-states"))) {
        s->states_banner_on = !s->states_banner_on;
        if (s->states_banner_on) {
            fzt_set_title(s, STR("states inspector on — actions suppressed"), 1);
        } else {
            fzt_set(&s->last_action_preview, STR(""));
            fzt_set_title(s, STR("states inspector off"), 0);
        }
        return true;
    }
    if (str_eq(action, STR("validate"))) {
        // The Go fzt reads this machine's sign-in here; it shows only in the title, which a
        // frame doesn't carry.
        fzt_set_title(s, STR("validate: no sign-in in this fzt"), 2);
        return true;
    }
    if (str_eq(action, STR("tags"))) {
        fzt_toggle_tag_mode(s);
        return true;
    }
    if (str_eq(action, STR("unload"))) {
        fzt_set(answer, STR("unloaded"));
        return true;
    }
    if (str_eq(action, STR("sync")) || str_eq(action, STR("save"))) {
        fzt_set_title(s, STR("no config directory set"), 2);
        return true;
    }
    for (size_t i = 0; i < sizeof edit_commands / sizeof edit_commands[0]; i++) {
        if (str_eq(action, str_from(edit_commands[i].action))) {
            fzt_set(&s->edit_mode, str_from(edit_commands[i].mode));
            fzt_set_title(s, str_from(edit_commands[i].title), 0);
            return true;
        }
    }
    if (str_eq(action, STR("update"))) {
        fzt_set(answer, STR("update"));
        return true;
    }
    return false;
}

static bool names_command(const struct fzt_command_item *cmd, str action) {
    return str_eq(fzt_str(&cmd->name), action) || str_eq(fzt_str(&cmd->action), action);
}

void fzt_handle_command_action(struct fzt_state *s, const struct fzt_item *item, struct buf *answer) {
    fzt_set(answer, STR(""));
    if (item->fields.len == 0) return;
    struct buf action = fzt_text(item->has_action ? fzt_str(&item->action_target) : STR(""));
    if (action.len == 0) fzt_set(&action, fzt_item_name(item));
    str a = fzt_str(&action);
    // The app's own handling first (Go: fzt-frontend's sync, save, validate and unload).
    const struct fzt_frontend *f = s->frontend;
    bool done = f != nullptr && f->command_action != nullptr && f->command_action(f->self, s, a, item, answer);
    if (!done) {
        fzt_set(answer, STR(""));
        done = core_action(s, a, item, answer);
    }
    const struct fzt_command_items *fe = &s->frontend_commands;
    for (size_t i = 0; !done && i < fe->len; i++) {
        const struct fzt_command_item *cmd = &fe->items[i];
        if (names_command(cmd, a)) {
            fzt_set(answer, fzt_str(&cmd->action));
            done = true;
        }
        for (size_t k = 0; !done && k < cmd->children.len; k++) {
            if (names_command(&cmd->children.items[k], a)) {
                fzt_set(answer, fzt_str(&cmd->children.items[k].action));
                done = true;
            }
        }
    }
    fzt_text_drop(&action);
}
