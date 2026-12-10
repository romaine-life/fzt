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
// Down; a paste's characters are keys.
static void mouse_and_paste(void) {
    const struct fzt_terminal_input want[] = {
        {.kind = fzt_terminal_input_click, .col = 4, .row = 2},
        {.kind = fzt_terminal_input_wheel_up},
        {.kind = fzt_terminal_input_wheel_down},
        KEY(fzt_key_rune, 'h', false),
        KEY(fzt_key_rune, 'i', false),
        KEY(fzt_key_enter, 0, false),
    };
    CHECK(scans_to("^[[<0;5;3M^[[<0;5;3m^[[<64;1;1M^[[<65;200;200M^[[200~hi\r^[[201~", want,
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

// ---- a native pane, over a fake connection to the world (ix/tui's native tests' fake)

// A connection whose reads are in's bytes, then its end; what is written is appended to out.
struct fake_conn {
    struct lang_conn base;
    struct buf in;
    size_t at;
    struct buf *out;
};

STATUS static enum status fake_read(struct lang_conn *c, void *buffer, size_t cap, size_t *got, struct error *err) {
    struct fake_conn *f = (struct fake_conn *)c;
    str in = buf_str(&f->in);
    if (f->at == in.len) {
        error_set(err, "the fake connection ended");
        return status_failed;
    }
    size_t n = in.len - f->at < cap ? in.len - f->at : cap;
    memcpy(buffer, &in.ptr[f->at], n);
    f->at += n;
    *got = n;
    return status_ok;
}

STATUS static enum status fake_write(struct lang_conn *c, str bytes, struct error *err) {
    (void)err;
    buf_put(((struct fake_conn *)c)->out, bytes);
    return status_ok;
}

static void fake_shutdown(struct lang_conn *c) {
    (void)c;
}

static void fake_free(struct lang_conn *c) {
    struct fake_conn *f = (struct fake_conn *)c;
    buf_drop(&f->in);
    ALLOC_DROP(alloc_heap(), f, 1);
}

static struct fake_conn *fake_new(struct buf *out) {
    struct fake_conn *f = ALLOC_ZEROED(alloc_heap(), struct fake_conn, 1);
    f->base = (struct lang_conn){.read = fake_read, .write = fake_write, .shutdown = fake_shutdown, .free = fake_free};
    buf_init(&f->in, alloc_heap());
    f->out = out;
    return f;
}

// FromSessions{pane: to} on f's reads (to taken).
static void say(struct fake_conn *f, struct lang_to_pane *to) {
    struct allocator *a = alloc_heap();
    struct lang_from_sessions *from = lang_new(a, &lang_from_sessions_desc);
    lang_from_sessions_set_pane(from, to);
    struct buf payload;
    buf_init(&payload, a);
    lang_encode(&lang_from_sessions_desc, from, &payload);
    lang_append_frame(&f->in, LANG_MSG_PANE, 0, buf_str(&payload));
    buf_drop(&payload);
    lang_free(a, &lang_from_sessions_desc, from);
}

static void say_started(struct fake_conn *f, uint32_t cols, uint32_t rows) {
    struct allocator *a = alloc_heap();
    struct lang_pane_started *s = lang_new(a, &lang_pane_started_desc);
    s->pane = 7;
    s->size = lang_new(a, &lang_resize_desc);
    s->size->cols = cols;
    s->size->rows = rows;
    struct lang_to_pane *to = lang_new(a, &lang_to_pane_desc);
    lang_to_pane_set_started(to, s);
    say(f, to);
}

static void say_text(struct fake_conn *f, str text) {
    struct allocator *a = alloc_heap();
    struct lang_key *k = lang_new(a, &lang_key_desc);
    lang_key_set_text(k, lang_str_copy(a, text));
    struct lang_to_pane *to = lang_new(a, &lang_to_pane_desc);
    lang_to_pane_set_key(to, k);
    say(f, to);
}

static void say_enter(struct fake_conn *f) {
    struct allocator *a = alloc_heap();
    struct lang_key *k = lang_new(a, &lang_key_desc);
    lang_key_set_named(k, lang_key_enter);
    struct lang_to_pane *to = lang_new(a, &lang_to_pane_desc);
    lang_to_pane_set_key(to, k);
    say(f, to);
}

static const struct lang_caller_facts pane_caller = {.pid = 4242, .tty = {"", 0}, .working_directory = {"/w", 2}};

// The pane over the fake in ctx; the world takes it.
STATUS static enum status fake_pane_open(void *ctx, struct tui_native **out, bool *taken, struct error *err) {
    struct fake_conn *f = ctx;
    return tui_native_over(alloc_heap(), &f->base, &pane_caller, out, taken, err);
}

// The cells the menu drew in the pane: each Run's text at its row, in a w by h grid of text.
static void drawn_cells(str bytes, size_t w, size_t h, struct buf *grid, size_t *frames) {
    struct allocator *a = alloc_heap();
    struct buf none = {0};
    fzt_add(&none, STR(""));
    struct fake_conn *f = fake_new(&none);
    buf_put(&f->in, bytes);
    struct buf payload;
    buf_init(&payload, a);
    struct buf rows[16];
    for (size_t y = 0; y < h; y++) {
        buf_init(&rows[y], a);
        for (size_t x = 0; x < w; x++) buf_put_byte(&rows[y], ' ');
    }
    *frames = 0;
    for (;;) {
        uint32_t type = 0;
        buf_clear(&payload);
        struct error err;
        if (lang_read_frame(&f->base, &type, &payload, &err) != status_ok) break;
        struct lang_to_sessions *m = lang_new(a, &lang_to_sessions_desc);
        if (lang_decode(a, &lang_to_sessions_desc, buf_str(&payload), m, &err) == status_ok) {
            struct lang_from_pane *from = lang_to_sessions_get_pane(m);
            struct lang_draw *d = from != nullptr ? lang_from_pane_get_draw(from) : nullptr;
            if (d != nullptr) (*frames)++;
            for (size_t i = 0; d != nullptr && i < d->ops.len; i++) {
                const struct lang_run *r = lang_draw_op_get_run(&d->ops.items[i]);
                if (r == nullptr || r->row >= h) continue;
                size_t x = r->col;
                for (size_t c = 0; c < r->cells.len && x < w; c++) {
                    str t = r->cells.items[c].text;
                    // ASCII only in this menu: a cell a byte.
                    if (t.len == 1) rows[r->row].ptr[x] = t.ptr[0];
                    x += r->cells.items[c].width > 0 ? r->cells.items[c].width : 1;
                }
            }
        }
        lang_free(a, &lang_to_sessions_desc, m);
    }
    for (size_t y = 0; y < h; y++) {
        buf_put(grid, buf_str(&rows[y]));
        buf_put_byte(grid, '\n');
        buf_drop(&rows[y]);
    }
    buf_drop(&payload);
    f->base.free(&f->base);
    fzt_text_drop(&none);
}

// In a native pane the menu draws cells and takes the pane's keys: "se" and Enter pick search.
static void a_native_pane_draws_the_menus_cells_and_takes_its_keys(void) {
    struct buf out = {0};
    fzt_add(&out, STR(""));
    struct fake_conn *f = fake_new(&out);
    say_started(f, 30, 8);
    say_text(f, STR("s"));
    say_text(f, STR("e"));
    say_enter(f);
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true, .border = true};
    struct fzt_terminal_pick p;
    struct error err;
    bool taken = false;
    CHECK(fzt_terminal_run_pane(fake_pane_open, f, &items, &cfg, STR("v1"), nullptr, &p, &taken, &err) == status_ok);
    CHECK(taken);
    CHECK(pick_is(&p, "select", "search"));
    struct buf grid = {0};
    fzt_add(&grid, STR(""));
    size_t frames = 0;
    drawn_cells(fzt_str(&out), 30, 8, &grid, &frames);
    CHECK(frames >= 2);
    CHECK(str_find(fzt_str(&grid), STR("radio")) < grid.len);
    CHECK(str_find(fzt_str(&grid), STR("search")) < grid.len);
    if (str_find(fzt_str(&grid), STR("search")) == grid.len) fprintf(stderr, "%.*s", (int)grid.len, grid.ptr);
    fzt_text_drop(&grid);
    fzt_terminal_pick_drop(&p);
    fzt_text_drop(&out);
}

// A world that ends the pane cancels the menu.
static void a_native_pane_ended_cancels_the_menu(void) {
    struct buf out = {0};
    fzt_add(&out, STR(""));
    struct fake_conn *f = fake_new(&out);
    say_started(f, 30, 8);
    struct fzt_items items;
    menu(&items);
    struct fzt_config cfg = {.tiered = true};
    struct fzt_terminal_pick p;
    struct error err;
    bool taken = false;
    CHECK(fzt_terminal_run_pane(fake_pane_open, f, &items, &cfg, STR("v1"), nullptr, &p, &taken, &err) == status_ok);
    CHECK(taken);
    CHECK(str_eq(fzt_str(&p.kind), STR("cancel")));
    fzt_terminal_pick_drop(&p);
    fzt_text_drop(&out);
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
    a_cell_screen_draws_cells_and_takes_typed_keys();
    a_native_pane_draws_the_menus_cells_and_takes_its_keys();
    a_native_pane_ended_cancels_the_menu();
    a_refused_pane_takes_nothing();
    CHECK(alloc_live() == live);
    return check_end("terminal_test");
}
