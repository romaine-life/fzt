// The terminal loop (the Rust's terminal.rs tests): keys reach the engine as tcell hands them over,
// picks end the menu as the Go one ends, and a served terminal's menu driven end to end.
#include "../src/internal.h"
#include "check.h"

#include <tui.h>

static struct fzt_terminal_key key(struct tui_key_code code, tui_key_modifiers mods) {
    struct fzt_terminal_key k = {0};
    CHECK(fzt_terminal_engine_key(tui_key_new(code, mods), &k));
    return k;
}

static bool is(struct fzt_terminal_key k, enum fzt_key want, uint32_t ch, bool shift) {
    return k.key == want && k.ch == ch && k.shift == shift;
}

static bool contains(const struct buf *b, void (*command)(struct buf *out)) {
    struct buf want = {0};
    fzt_add(&want, STR(""));
    command(&want);
    bool found = str_find(fzt_str(b), fzt_str(&want)) < b->len;
    fzt_text_drop(&want);
    return found;
}

static void push_keyboard(struct buf *out) {
    tui_cmd_push_keyboard_enhancement(out, TUI_KEYBOARD_DISAMBIGUATE_ESCAPE_CODES);
}

static void keys_reach_the_engine_as_tcell_hands_them_over(void) {
    CHECK(is(key(tui_char('a'), 0), fzt_key_rune, 'a', false));
    CHECK(is(key(tui_char('x'), TUI_KEY_ALT), fzt_key_rune, 'x', false));
    CHECK(is(key(tui_char('A'), TUI_KEY_SHIFT), fzt_key_rune, 'A', false));
    CHECK(is(key(tui_char('c'), TUI_KEY_CONTROL), fzt_key_ctrl_c, 0, false));
    CHECK(is(key(tui_char('u'), TUI_KEY_CONTROL), fzt_key_ctrl_u, 0, false));
    CHECK(is(key(tui_char('h'), TUI_KEY_CONTROL), fzt_key_backspace, 0, false));
    CHECK(is(key(tui_char('m'), TUI_KEY_CONTROL), fzt_key_enter, 0, false));
    CHECK(is(key(tui_char('w'), TUI_KEY_CONTROL), fzt_key_other, 0, false));
    CHECK(is(key(tui_key_code(tui_key_enter), TUI_KEY_SHIFT), fzt_key_enter, 0, true));
    CHECK(is(key(tui_key_code(tui_key_backspace), TUI_KEY_SHIFT), fzt_key_backspace, 0, true));
    CHECK(is(key(tui_key_code(tui_key_back_tab), TUI_KEY_SHIFT), fzt_key_backtab, 0, false));
    CHECK(is(key(tui_key_code(tui_key_insert), 0), fzt_key_other, 0, false));
    struct tui_key_event release = tui_key_new(tui_char('a'), 0);
    release.kind = tui_key_release;
    struct fzt_terminal_key k;
    CHECK(!fzt_terminal_engine_key(release, &k));

    struct buf on = {0}, off = {0};
    fzt_add(&on, STR(""));
    fzt_add(&off, STR(""));
    fzt_terminal_modes(&on, &off);
    CHECK(contains(&on, push_keyboard) && contains(&off, tui_cmd_pop_keyboard_enhancement));
    CHECK(contains(&on, tui_cmd_enable_mouse_ansi) && contains(&on, tui_cmd_enable_bracketed_paste));
    CHECK(contains(&on, tui_cmd_enter_alternate_screen) && contains(&off, tui_cmd_leave_alternate_screen));
    fzt_text_drop(&on);
    fzt_text_drop(&off);
}

static bool pick_is(const struct fzt_terminal_pick *p, const char *kind, const char *output) {
    return str_eq(fzt_str(&p->kind), str_from(kind)) && str_eq(fzt_str(&p->output), str_from(output));
}

static void picks_end_the_menu_as_the_go_one_ends(void) {
    struct fzt_result r = {0};
    struct fzt_terminal_pick p;
    CHECK(!fzt_terminal_ending_pick(STR(""), &r, &p));
    CHECK(fzt_terminal_ending_pick(STR("cancel"), &r, &p) && pick_is(&p, "cancel", ""));
    fzt_terminal_pick_drop(&p);
    CHECK(fzt_terminal_ending_pick(STR("abort"), &r, &p) && pick_is(&p, "cancel", ""));
    fzt_terminal_pick_drop(&p);
    CHECK(fzt_terminal_ending_pick(STR("select:😀 grinning face"), &r, &p) && pick_is(&p, "select", "😀 grinning face"));
    fzt_terminal_pick_drop(&p);
    CHECK(fzt_terminal_ending_pick(STR("synced"), &r, &p) && pick_is(&p, "command", "synced"));
    fzt_terminal_pick_drop(&p);
    CHECK(fzt_terminal_input_pick(STR("run"), nullptr, STR("prompt:run:hello"), &p));
    CHECK(pick_is(&p, "input", "run\thello") && str_eq(fzt_str(&p.text), STR("hello")));
    fzt_terminal_pick_drop(&p);
    CHECK(!fzt_terminal_input_pick(STR("run"), nullptr, STR("prompt:other:x"), &p));
    CHECK(!fzt_terminal_input_pick(STR(""), nullptr, STR("prompt:run:x"), &p));
}

// ---- a served terminal

static enum status collect(void *self, str bytes, struct error *err) {
    (void)err;
    fzt_add(self, bytes);
    return status_ok;
}

static void menu(struct fzt_items *items) {
    struct error err;
    *items = (struct fzt_items){0};
    CHECK(fzt_load_yaml(STR("- {name: radio, action: r}\n- {name: search, action: s}\n"), items, &err) == status_ok);
}

static void a_served_menu_picks_what_is_typed(void) {
    struct buf drawn = {0};
    fzt_add(&drawn, STR(""));
    struct fzt_served screen;
    struct fzt_served_input input;
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){&drawn, collect});
    fzt_served_input(&input, STR("se"));
    fzt_served_input(&input, STR("\r"));
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true, .border = true};
    struct fzt_terminal_pick p;
    struct error err;
    CHECK(fzt_terminal_run_on(&screen, &items, &cfg, STR("v1"), &p, &err) == status_ok);
    CHECK(str_eq(fzt_str(&p.kind), STR("select")));
    CHECK(p.has_item && str_eq(fzt_str(&p.item.fields.items[0]), STR("search")));
    // The terminal was asked for the menu's modes, and they were put back as it ended.
    CHECK(contains(&drawn, tui_cmd_enter_alternate_screen));
    struct buf off = {0};
    fzt_add(&off, STR(""));
    tui_cmd_leave_alternate_screen(&off);
    CHECK(str_ends_with(fzt_str(&drawn), fzt_str(&off)));
    fzt_text_drop(&off);
    // The menu has ended: what is sent now is dropped.
    fzt_served_input(&input, STR("x"));
    fzt_served_input_drop(&input);
    fzt_terminal_pick_drop(&p);
    fzt_text_drop(&drawn);
}

static void a_served_menu_hung_up_is_cancelled(void) {
    struct buf drawn = {0};
    fzt_add(&drawn, STR(""));
    struct fzt_served screen;
    struct fzt_served_input input;
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){&drawn, collect});
    fzt_served_input(&input, STR("ra"));
    fzt_served_hang_up(&input);
    fzt_served_input_drop(&input);
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true};
    struct fzt_terminal_pick p;
    struct error err;
    CHECK(fzt_terminal_run_on(&screen, &items, &cfg, STR("v1"), &p, &err) == status_ok);
    CHECK(pick_is(&p, "cancel", ""));
    fzt_terminal_pick_drop(&p);
    fzt_text_drop(&drawn);
}

// A loop app: it types through the menu's state, is handed each pick, and closes the menu after
// the second.
struct app {
    int picks;
    struct buf seen;
    bool updated;
    bool dropped;
};

static void mark_updated(void *ctx, struct fzt_state *s) {
    (void)s;
    ((struct app *)ctx)->updated = true;
}

static void mark_dropped(void *ctx) {
    ((struct app *)ctx)->dropped = true;
}

static void app_setup(void *self, struct fzt_live *live) {
    fzt_live_update(live, (struct fzt_live_call){mark_updated, mark_dropped, self});
}

static void app_pick(void *self, struct fzt_terminal_pick *pick, struct fzt_live *live) {
    struct app *a = self;
    a->picks++;
    fzt_add(&a->seen, fzt_str(&pick->kind));
    fzt_add(&a->seen, STR(";"));
    if (a->picks == 2) fzt_live_close(live);
}

static void a_loop_hands_every_pick_to_the_app(void) {
    struct buf drawn = {0};
    fzt_add(&drawn, STR(""));
    struct fzt_served screen;
    struct fzt_served_input input;
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){&drawn, collect});
    // A pick from a search, a resize, and a pick at rest; the app closes the menu after it, and
    // its update from setup has run by then.
    fzt_served_input(&input, STR("ra\r"));
    fzt_served_resize(&input, 50, 12);
    struct app a = {0};
    fzt_add(&a.seen, STR(""));
    struct fzt_terminal_app app = {&a, app_setup, app_pick};
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true};
    struct error err;
    fzt_served_input(&input, STR("\r"));
    CHECK(fzt_terminal_run_loop_on(&screen, &items, &cfg, STR("v1"), &app, &err) == status_ok);
    CHECK(a.updated && a.dropped);
    CHECK(a.picks == 2);
    CHECK(str_eq(fzt_str(&a.seen), STR("select;select;")));
    fzt_served_input_drop(&input);
    fzt_text_drop(&a.seen);
    fzt_text_drop(&drawn);
}

int main(void) {
    size_t live = alloc_live();
    keys_reach_the_engine_as_tcell_hands_them_over();
    picks_end_the_menu_as_the_go_one_ends();
    a_served_menu_picks_what_is_typed();
    a_served_menu_hung_up_is_cancelled();
    a_loop_hands_every_pick_to_the_app();
    CHECK(alloc_live() == live);
    return check_end("terminal_test");
}
