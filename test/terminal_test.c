// The terminal loop (the Rust's terminal.rs tests): keys reach the engine as tcell hands them over,
// picks end the menu as the Go one ends, and a served terminal's menu driven end to end.
#include "../src/internal.h"
#include "check.h"

#include <string.h>

#include <tui.h>
#include <tui_native.h>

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

STATUS static enum status collect(void *self, str bytes, struct error *err) {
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
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){.self = &drawn, .write = collect});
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
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){.self = &drawn, .write = collect});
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
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){.self = &drawn, .write = collect});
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

// An app whose menu is another one by the time he has typed in it.
struct renewed {
    struct fzt_served_input input;
    struct buf picked;
};

static void renewed_setup(void *self, struct fzt_live *live) {
    struct renewed *r = self;
    struct fzt_items items;
    menu(&items);
    fzt_live_reload(live, &items);
    fzt_served_input(&r->input, STR("\r"));
}

static void renewed_pick(void *self, struct fzt_terminal_pick *pick, struct fzt_live *live) {
    struct renewed *r = self;
    if (pick->has_item) fzt_set(&r->picked, fzt_str(&pick->item.fields.items[0]));
    fzt_live_close(live);
}

static void a_reload_keeps_what_he_typed(void) {
    struct buf drawn = {0};
    fzt_add(&drawn, STR(""));
    struct fzt_served screen;
    struct renewed r = {0};
    fzt_add(&r.picked, STR(""));
    fzt_served_open(&screen, &r.input, 40, 10, (struct fzt_served_output){.self = &drawn, .write = collect});
    fzt_served_input(&r.input, STR("se"));
    struct fzt_terminal_app app = {&r, renewed_setup, renewed_pick};
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true};
    struct error err;
    CHECK(fzt_terminal_run_loop_on(&screen, &items, &cfg, STR("v1"), &app, &err) == status_ok);
    CHECK(str_eq(fzt_str(&r.picked), STR("search")));
    fzt_served_input_drop(&r.input);
    fzt_text_drop(&r.picked);
    fzt_text_drop(&drawn);
}

// Longer than its box, plain letters and then wide ones, with the cursor in it all the way.
static void a_long_search_keeps_its_cursor_in_the_box(void) {
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.border = true, .tiered = true};
    struct fzt_session v;
    fzt_session_init(&v, &items, &cfg, 40, 10, STR("v1"));
    bool inside = true;
    for (size_t i = 0; i < 80; i++) {
        struct fzt_session_frame f;
        (void)fzt_session_handle_key(&v, fzt_key_rune, i < 50 ? 'q' : 0x5B57, false, &f);
        inside = inside && f.cursor_x > 0 && f.cursor_x < 39;
        fzt_session_frame_drop(&f);
    }
    CHECK(inside);
    fzt_session_drop(&v);
}

// An app that is busy with each pick, and ends the menu after the first.
static void freeze(void *ctx, struct fzt_state *s) {
    (void)ctx;
    s->frozen = true;
}

static void busy_pick(void *self, struct fzt_terminal_pick *pick, struct fzt_live *live) {
    (void)pick;
    int *picks = self;
    (*picks)++;
    fzt_live_update(live, (struct fzt_live_call){.run = freeze});
    fzt_live_close(live);
}

static void a_second_enter_waits_for_what_the_first_did(void) {
    struct buf drawn = {0};
    fzt_add(&drawn, STR(""));
    struct fzt_served screen;
    struct fzt_served_input input;
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){.self = &drawn, .write = collect});
    fzt_served_input(&input, STR("se\r\r"));
    fzt_served_input(&input, STR("\r"));
    int picks = 0;
    struct fzt_terminal_app app = {.self = &picks, .on_pick = busy_pick};
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true};
    struct error err;
    CHECK(fzt_terminal_run_loop_on(&screen, &items, &cfg, STR("v1"), &app, &err) == status_ok);
    CHECK(picks == 1);
    fzt_served_input_drop(&input);
    fzt_text_drop(&drawn);
}

// He is on the menu's second row as a new row comes above it, or as it goes: Enter takes it, or nothing.
static void changed_menu(struct renewed *r, const char *yaml) {
    struct fzt_state s;
    struct fzt_ints sc = {0};
    struct fzt_config cfg = {.tiered = true};
    struct fzt_items items;
    menu(&items);
    fzt_state_new(&s, &items, &cfg, &sc);
    fzt_top(&s)->tree_cursor = 1;
    struct fzt_spot spot;
    fzt_spot_take(&s, &spot);
    fzt_state_drop(&s);
    struct error err;
    items = (struct fzt_items){0};
    CHECK(fzt_load_yaml(str_from(yaml), &items, &err) == status_ok);
    fzt_state_new(&s, &items, &cfg, &sc);
    fzt_top(&s)->tree_cursor = 0;
    fzt_spot_back(&s, &spot);
    struct fzt_result res = fzt_handle_unified_key(&s, fzt_key_enter, 0, false, &cfg, &sc);
    fzt_set(&r->picked, res.has_item ? fzt_str(&res.item.fields.items[0]) : STR(""));
    fzt_result_drop(&res);
    res = fzt_handle_unified_key(&s, fzt_key_enter, 0, false, &cfg, &sc);
    CHECK(res.has_item);
    fzt_result_drop(&res);
    fzt_state_drop(&s);
    FZT_LIST_DROP(&sc);
    fzt_config_drop(&cfg);
}

static void enter_takes_the_row_he_was_on_or_nothing(void) {
    struct renewed r = {0};
    fzt_add(&r.picked, STR(""));
    changed_menu(&r, "- {name: mail, action: m}\n- {name: radio, action: r}\n- {name: search, action: s}\n");
    CHECK(str_eq(fzt_str(&r.picked), STR("search")));
    changed_menu(&r, "- {name: mail, action: m}\n- {name: radio, action: r}\n");
    CHECK(r.picked.len == 0);
    fzt_text_drop(&r.picked);
}

// ---- what a terminal sends, as the engine gets it (the Rust's vt.rs tests, through ix/tui's parser)

// What a terminal sends, written in caret notation: ^[ is Escape (the house keeps escape literals in
// ix/tui).
static void sent(struct buf *out, const char *notation) {
    str n = str_from(notation);
    fzt_set(out, STR(""));
    for (size_t i = 0; i < n.len; i++) {
        if (n.ptr[i] == '^' && i + 1 < n.len && n.ptr[i + 1] == '[') {
            fzt_add_byte(out, (char)27);
            i++;
        } else {
            fzt_add_byte(out, n.ptr[i]);
        }
    }
}

#define KEY(k, c, sh) {.kind = fzt_terminal_input_key, .key = {.key = (k), .ch = (c), .shift = (sh)}}

static bool scans_to(const char *notation, const struct fzt_terminal_input *want, size_t n) {
    struct buf b = {0};
    sent(&b, notation);
    struct fzt_terminal_inputs got = {0};
    (void)fzt_terminal_scan(fzt_str(&b), true, &got);
    bool ok = got.len == n;
    for (size_t i = 0; ok && i < n; i++) {
        const struct fzt_terminal_input *g = &got.items[i];
        const struct fzt_terminal_input *w = &want[i];
        ok = g->kind == w->kind && g->key.key == w->key.key && g->key.ch == w->key.ch &&
             g->key.shift == w->key.shift && g->col == w->col && g->row == w->row;
    }
    if (!ok) {
        fprintf(stderr, "terminal_test: %s gave", notation);
        for (size_t i = 0; i < got.len; i++) {
            const struct fzt_terminal_input *g = &got.items[i];
            fprintf(stderr, " [%d key %d ch %u shift %d at %lld,%lld]", (int)g->kind, (int)g->key.key,
                    (unsigned)g->key.ch, (int)g->key.shift, (long long)g->col, (long long)g->row);
        }
        fprintf(stderr, "\n");
    }
    FZT_LIST_DROP(&got);
    fzt_text_drop(&b);
    return ok;
}

static void plain_keys(void) {
    const struct fzt_terminal_input want[] = {
        KEY(fzt_key_rune, 'a', false), KEY(fzt_key_backspace, 0, false), KEY(fzt_key_enter, 0, false),
        KEY(fzt_key_tab, 0, false),    KEY(fzt_key_backtab, 0, false),   KEY(fzt_key_ctrl_u, 0, false),
        KEY(fzt_key_ctrl_c, 0, false), KEY(fzt_key_rune, 0xe9, false),
    };
    CHECK(scans_to("a\x7f\r\t^[[Z\x15\x03" "\xc3\xa9", want, sizeof want / sizeof want[0]));
}

static void named_keys_and_their_modifiers(void) {
    // Ctrl on a named key isn't the engine's: Ctrl+PgUp is PgUp. F5 is no key of the engine's.
    const struct fzt_terminal_input want[] = {
        KEY(fzt_key_up, 0, false),   KEY(fzt_key_up, 0, true),    KEY(fzt_key_delete, 0, false),
        KEY(fzt_key_pgup, 0, false), KEY(fzt_key_home, 0, false), KEY(fzt_key_home, 0, false),
        KEY(fzt_key_end, 0, false),  KEY(fzt_key_other, 0, false),
    };
    CHECK(scans_to("^[[A^[[1;2A^[[3~^[[5;5~^[OH^[[1~^[[4~^[[15~", want, sizeof want / sizeof want[0]));
}

// The Rust asked for three protocols and read each; the C asks for kitty's, the one ix/tui reads
// (README), so its forms are what carry Shift with Backspace and Enter.
static void the_keyboard_protocol_carries_shift(void) {
    const struct fzt_terminal_input want[] = {KEY(fzt_key_backspace, 0, true), KEY(fzt_key_enter, 0, true)};
    CHECK(scans_to("^[[127;2u^[[13;2u", want, 2));
}

static void escape_alone_waits_and_alt_keys(void) {
    struct buf b = {0};
    sent(&b, "^[");
    struct fzt_terminal_inputs got = {0};
    CHECK(fzt_terminal_scan(fzt_str(&b), false, &got));
    CHECK(got.len == 0);
    CHECK(!fzt_terminal_scan(fzt_str(&b), true, &got));
    CHECK(got.len == 1 && got.items[0].kind == fzt_terminal_input_key && got.items[0].key.key == fzt_key_escape);
    FZT_LIST_DROP(&got);
    fzt_text_drop(&b);
    // Alt and a key reaches the engine as the key, as tcell handed it over.
    const struct fzt_terminal_input want[] = {KEY(fzt_key_rune, 'x', false)};
    CHECK(scans_to("^[x", want, 1));
}

// A press of the left button is a click on its cell, its release nothing; the wheel moves as Up and
// Down; a paste's characters are typed, its line breaks never an Enter.
static void mouse_and_paste(void) {
    const struct fzt_terminal_input want[] = {
        {.kind = fzt_terminal_input_click, .col = 4, .row = 2},
        {.kind = fzt_terminal_input_wheel_up},
        {.kind = fzt_terminal_input_wheel_down},
        KEY(fzt_key_rune, 'h', false),
        KEY(fzt_key_rune, 'i', false),
        KEY(fzt_key_rune, ' ', false),
        KEY(fzt_key_rune, 'x', false),
    };
    CHECK(scans_to("^[[<0;5;3M^[[<0;5;3m^[[<64;1;1M^[[<65;200;200M^[[200~hi\r\nx\r\n^[[201~", want,
                   sizeof want / sizeof want[0]));
}

// A served screen of cells, with its input typed: each frame comes as cells, the first whole and
// the rest against what was shown, and no terminal bytes are written.
struct cells {
    int frames;
    int whole;
    bool saw_search;
};

STATUS static enum status take_cells(void *self, const struct fzt_mem_screen *frame, const struct fzt_mem_screen *shown,
                                     struct error *err) {
    (void)err;
    struct cells *c = self;
    c->frames++;
    if (shown == nullptr) c->whole++;
    else CHECK(shown->w == frame->w && shown->h == frame->h);
    struct buf text = {0};
    fzt_add(&text, STR(""));
    fzt_mem_screen_snapshot(frame, &text);
    str t = fzt_str(&text);
    if (str_find(t, STR("search")) < t.len) c->saw_search = true;
    fzt_text_drop(&text);
    return status_ok;
}

static void typed(struct fzt_served_input *input, struct tui_key_code code) {
    struct tui_event e = {.kind = tui_event_key, .key = tui_key_new(code, 0)};
    fzt_served_event(input, &e);
}

static void a_cell_screen_draws_cells_and_takes_typed_keys(void) {
    struct cells c = {0};
    struct fzt_served screen;
    struct fzt_served_input input;
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){.self = &c, .draw = take_cells});
    typed(&input, tui_char('s'));
    typed(&input, tui_char('e'));
    // A clipboard read's answer, which fzt never asks for, types nothing.
    struct tui_event clip = {.kind = tui_event_clipboard};
    buf_init(&clip.paste, alloc_heap());
    buf_put(&clip.paste, STR("zz"));
    fzt_served_event(&input, &clip);
    fzt_served_resize(&input, 44, 11);
    typed(&input, tui_key_code(tui_key_enter));
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true, .border = true};
    struct fzt_terminal_pick p;
    struct error err;
    CHECK(fzt_terminal_run_on(&screen, &items, &cfg, STR("v1"), &p, &err) == status_ok);
    CHECK(pick_is(&p, "select", "search"));
    CHECK(c.saw_search);
    CHECK(c.frames >= 3);
    CHECK(c.whole == 2); // the first frame, and the first after the resize
    // An event typed after the menu ended is dropped with its text.
    struct tui_event paste = {.kind = tui_event_paste};
    buf_init(&paste.paste, alloc_heap());
    buf_put(&paste.paste, STR("late"));
    fzt_served_event(&input, &paste);
    fzt_served_input_drop(&input);
    fzt_terminal_pick_drop(&p);
}

// ---- a native pane, on an in-process World whose core is the test's (ix/tui's native tests' core)

// The core, as sessions' native panes are: it answers a pane channel's opening with Started (pane 7,
// cols by rows), then says what its script holds, and ends the channel after when end is set. It
// keeps every other envelope for the test to read once the menu is done. The menu's threads post.
struct core {
    struct platform_mutex lock;
    struct lang_envelope *inbox[256];
    size_t len;
    struct lang_outlet *outlet;
    uint32_t cols, rows;
    struct lang_to_pane *script[8];
    size_t script_len;
    bool end;
};

static void core_post(void *ctx, struct lang_envelope *e) {
    struct core *c = ctx;
    platform_mutex_lock(&c->lock);
    if (lang_envelope_step(e) == lang_channel_opened && lang_envelope_channel(e) == (uint32_t)lang_channel_pane) {
        c->outlet = lang_envelope_outlet(e);
        lang_envelope_free(e);
        struct allocator *a = lang_outlet_allocator(c->outlet);
        struct lang_pane_started *s = lang_new(a, &lang_pane_started_desc);
        s->pane = 7;
        s->size = lang_new(a, &lang_resize_desc);
        s->size->cols = c->cols;
        s->size->rows = c->rows;
        struct lang_to_pane *to = lang_new(a, &lang_to_pane_desc);
        lang_to_pane_set_started(to, s);
        CHECK(lang_outlet_send(c->outlet, to));
        // The script is the heap's, as the outlet's allocator is.
        for (size_t i = 0; i < c->script_len; i++) CHECK(lang_outlet_send(c->outlet, c->script[i]));
        c->script_len = 0;
        if (c->end) lang_outlet_end(c->outlet);
    } else if (c->len < 256) {
        c->inbox[c->len++] = e;
    } else {
        CHECK(c->len < 256);
        lang_envelope_free(e);
    }
    platform_mutex_unlock(&c->lock);
}

static void core_say(struct core *c, struct lang_to_pane *to) {
    CHECK(c->script_len < 8);
    if (c->script_len < 8) c->script[c->script_len++] = to;
}

static void say_text(struct core *c, str text) {
    struct allocator *a = alloc_heap();
    struct lang_key *k = lang_new(a, &lang_key_desc);
    lang_key_set_text(k, lang_str_copy(a, text));
    struct lang_to_pane *to = lang_new(a, &lang_to_pane_desc);
    lang_to_pane_set_key(to, k);
    core_say(c, to);
}

static void say_enter(struct core *c) {
    struct allocator *a = alloc_heap();
    struct lang_key *k = lang_new(a, &lang_key_desc);
    lang_key_set_named(k, lang_key_enter);
    struct lang_to_pane *to = lang_new(a, &lang_to_pane_desc);
    lang_to_pane_set_key(to, k);
    core_say(c, to);
}

// A World in process on c's door, as ix.exe's entry makes one for an app.
struct world {
    struct lang_door *door;
    struct lang_world *w;
};

static void world_open(struct world *w, struct core *c) {
    platform_mutex_init(&c->lock);
    w->door = lang_door_new(alloc_heap(), core_post, c);
    w->w = nullptr;
    struct lang_world_error werr;
    CHECK(lang_world_in_process(alloc_heap(), w->door, nullptr, &w->w, &werr) == status_ok);
}

static void world_close(struct world *w, struct core *c) {
    lang_world_free(w->w);
    for (size_t i = 0; i < c->len; i++) lang_envelope_free(c->inbox[i]);
    c->len = 0;
    for (size_t i = 0; i < c->script_len; i++) lang_free(alloc_heap(), &lang_to_pane_desc, c->script[i]);
    lang_outlet_free(c->outlet);
    lang_door_free(w->door);
    platform_mutex_finish(&c->lock);
}

// The pane on the World in ctx, as the menu's own world_pane_open asks for it.
STATUS static enum status in_process_open(void *ctx, struct tui_native **out, bool *taken, struct error *err) {
    return tui_native_in(alloc_heap(), ctx, out, taken, err);
}

// The cells the menu drew in the pane: each published frame's Runs, in order, at their rows in a w
// by h grid of text. A frame merged into a later one is taken with it, so *frames counts the takes.
static void drawn_cells(struct core *c, size_t w, size_t h, struct buf *grid, size_t *frames) {
    struct allocator *a = alloc_heap();
    struct buf rows[16];
    for (size_t y = 0; y < h; y++) {
        buf_init(&rows[y], a);
        for (size_t x = 0; x < w; x++) buf_put_byte(&rows[y], ' ');
    }
    *frames = 0;
    for (size_t i = 0; i < c->len; i++) {
        struct lang_envelope *e = c->inbox[i];
        if (lang_envelope_step(e) != lang_channel_frame) continue;
        struct lang_from_pane *from = lang_envelope_take_frame(e);
        struct lang_draw *d = from != nullptr ? lang_from_pane_get_draw(from) : nullptr;
        if (d != nullptr) (*frames)++;
        for (size_t k = 0; d != nullptr && k < d->ops.len; k++) {
            const struct lang_run *r = lang_draw_op_get_run(&d->ops.items[k]);
            if (r == nullptr || r->row >= h) continue;
            size_t x = r->col;
            for (size_t n = 0; n < r->cells.len && x < w; n++) {
                str t = r->cells.items[n].text;
                // ASCII only in this menu: a cell a byte.
                if (t.len == 1) rows[r->row].ptr[x] = t.ptr[0];
                x += r->cells.items[n].width > 0 ? r->cells.items[n].width : 1;
            }
        }
        lang_free(lang_envelope_allocator(e), &lang_from_pane_desc, from);
    }
    for (size_t y = 0; y < h; y++) {
        buf_put(grid, buf_str(&rows[y]));
        buf_put_byte(grid, '\n');
        buf_drop(&rows[y]);
    }
}

// In a native pane the menu draws cells and takes the pane's keys: "se" and Enter pick search.
static void a_native_pane_draws_the_menus_cells_and_takes_its_keys(void) {
    struct core c = {.cols = 30, .rows = 8};
    struct world w;
    world_open(&w, &c);
    say_text(&c, STR("s"));
    say_text(&c, STR("e"));
    say_enter(&c);
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true, .border = true};
    struct fzt_terminal_pick p;
    struct error err;
    bool taken = false;
    CHECK(fzt_terminal_run_pane(in_process_open, w.w, &items, &cfg, STR("v1"), nullptr, &p, &taken, &err) ==
          status_ok);
    CHECK(taken);
    CHECK(pick_is(&p, "select", "search"));
    struct buf grid = {0};
    fzt_add(&grid, STR(""));
    size_t frames = 0;
    drawn_cells(&c, 30, 8, &grid, &frames);
    CHECK(frames >= 1);
    CHECK(str_find(fzt_str(&grid), STR("radio")) < grid.len);
    CHECK(str_find(fzt_str(&grid), STR("search")) < grid.len);
    if (str_find(fzt_str(&grid), STR("search")) == grid.len) fprintf(stderr, "%.*s", (int)grid.len, grid.ptr);
    fzt_text_drop(&grid);
    fzt_terminal_pick_drop(&p);
    world_close(&w, &c);
}

// A world that ends the pane cancels the menu.
static void a_native_pane_ended_cancels_the_menu(void) {
    struct core c = {.cols = 30, .rows = 8, .end = true};
    struct world w;
    world_open(&w, &c);
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true};
    struct fzt_terminal_pick p;
    struct error err;
    bool taken = false;
    CHECK(fzt_terminal_run_pane(in_process_open, w.w, &items, &cfg, STR("v1"), nullptr, &p, &taken, &err) ==
          status_ok);
    CHECK(taken);
    CHECK(str_eq(fzt_str(&p.kind), STR("cancel")));
    fzt_terminal_pick_drop(&p);
    world_close(&w, &c);
}

// A world that refuses the pane leaves the menu to the process's own terminal, nothing taken.
STATUS static enum status refusing_open(void *ctx, struct tui_native **out, bool *taken, struct error *err) {
    (void)ctx;
    (void)err;
    *out = nullptr;
    *taken = false;
    return status_ok;
}

static void a_refused_pane_takes_nothing(void) {
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true};
    struct fzt_terminal_pick p = {0};
    struct error err;
    bool taken = true;
    CHECK(fzt_terminal_run_pane(refusing_open, nullptr, &items, &cfg, STR("v1"), nullptr, &p, &taken, &err) ==
          status_ok);
    CHECK(!taken);
    CHECK(items.len == 2);
    fzt_items_drop(&items);
    fzt_config_drop(&cfg);
}

int main(void) {
    size_t live = alloc_live();
    keys_reach_the_engine_as_tcell_hands_them_over();
    plain_keys();
    named_keys_and_their_modifiers();
    the_keyboard_protocol_carries_shift();
    escape_alone_waits_and_alt_keys();
    mouse_and_paste();
    picks_end_the_menu_as_the_go_one_ends();
    a_served_menu_picks_what_is_typed();
    a_served_menu_hung_up_is_cancelled();
    a_loop_hands_every_pick_to_the_app();
    a_reload_keeps_what_he_typed();
    a_second_enter_waits_for_what_the_first_did();
    enter_takes_the_row_he_was_on_or_nothing();
    a_long_search_keeps_its_cursor_in_the_box();
    a_cell_screen_draws_cells_and_takes_typed_keys();
    a_native_pane_draws_the_menus_cells_and_takes_its_keys();
    a_native_pane_ended_cancels_the_menu();
    a_refused_pane_takes_nothing();
    CHECK(alloc_live() == live);
    return check_end("terminal_test");
}
