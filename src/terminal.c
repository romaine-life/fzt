// fzt full screen in a terminal (the Rust's terminal.rs; Go: fzt-terminal's tui.Run, tui.RunLoop
// and tui.Live, with their event loop sessionLoop): the menu drawn on the terminal, keys, clicks,
// the wheel and pastes taken, until a pick ends it. fzt_terminal_run returns the pick;
// fzt_terminal_run_loop hands every pick to the app with the menu still on screen, and the app
// changes the menu through struct fzt_live from any thread.
//
// fzt_terminal_run_on and fzt_terminal_run_loop_on draw on a served terminal instead of this
// process's own (Go: tui.RunOn, tui.RunLoopOn): bytes out, keys handed in. The loop also runs the
// item editor's Shift+Enter, Escape and Shift+Backspace, and the background check for a newer menu.
//
// The terminal is opened by name through ix/platform (CONIN$ and CONOUT$, /dev/tty), never through
// standard input and output, so a caller that captures the program's output gets only the pick.
// In a native pane (kb c-world-native-panes-now) there is no terminal: fzt_terminal_run and
// fzt_terminal_run_loop draw the menu's cells there through ix/tui's native backend and take the
// pane's keys, clicks and size as typed events.
// What it sends is parsed by ix/tui (crossterm's parser), and everything written to it is ix/tui's
// commands: fzt holds no escape code (kb c-world-strangers-enforced).
#include "internal.h"

#include <stdckdint.h>

#include <language.h>
#include <platform/core.h>
#include <platform/file.h>
#include <platform/thread.h>
#include <platform/tty.h>
#include <tui.h>
#include <tui_event.h>
#include <tui_native.h>
#include <tui_term.h>

// The prompt action of a fzt_live_ask question.
#define ASK_ACTION "ask"
// How often the menu is checked against the menu service, in seconds (Go: syncInterval).
#define SYNC_INTERVAL ((int64_t)20 * 60)
// A newer menu waits; the check failed (drawn red).
#define SYNC_ICON "⟳"
#define SYNC_FAILED_ICON "!"
// How long a lone Escape waits for the rest of a sequence before it is the Escape key.
#define ESC_WAIT_MS 50

// ---- picks

void fzt_terminal_pick_drop(struct fzt_terminal_pick *p) {
    fzt_text_drop(&p->kind);
    if (p->has_item) fzt_item_drop(&p->item);
    p->has_item = false;
    fzt_text_drop(&p->text);
    fzt_text_drop(&p->output);
    fzt_items_drop(&p->items);
}

static void copy_items(struct fzt_items *to, const struct fzt_items *from) {
    for (size_t i = 0; i < from->len; i++) fzt_item_copy(fzt_items_push(to), &from->items[i]);
}

bool fzt_terminal_input_pick(str pending, const struct fzt_item *item, str action, struct fzt_terminal_pick *out) {
    if (pending.len == 0) return false;
    struct buf prefix = {0};
    fzt_set(&prefix, STR("prompt:"));
    fzt_add(&prefix, pending);
    fzt_add(&prefix, STR(":"));
    bool ok = str_starts_with(action, fzt_str(&prefix));
    if (ok) {
        str text = str_slice(action, prefix.len, action.len - prefix.len);
        *out = (struct fzt_terminal_pick){0};
        fzt_set(&out->kind, STR("input"));
        if (item != nullptr) {
            out->has_item = true;
            fzt_item_copy(&out->item, item);
        }
        fzt_set(&out->text, text);
        fzt_set(&out->output, pending);
        fzt_add(&out->output, STR("\t"));
        fzt_add(&out->output, text);
    }
    fzt_text_drop(&prefix);
    return ok;
}

bool fzt_terminal_ending_pick(str action, const struct fzt_result *r, struct fzt_terminal_pick *out) {
    if (action.len == 0) return false;
    *out = (struct fzt_terminal_pick){0};
    if (str_eq(action, STR("cancel")) || str_eq(action, STR("abort"))) {
        fzt_set(&out->kind, STR("cancel"));
    } else if (str_starts_with(action, STR("select:"))) {
        fzt_set(&out->kind, STR("select"));
        if (r->has_item) {
            out->has_item = true;
            fzt_item_copy(&out->item, &r->item);
        }
        fzt_set(&out->output, str_slice(action, 7, action.len - 7));
        copy_items(&out->items, &r->items);
    } else {
        fzt_set(&out->kind, STR("command"));
        fzt_set(&out->output, action);
    }
    return true;
}

static void cancel_pick(struct fzt_terminal_pick *p) {
    *p = (struct fzt_terminal_pick){0};
    fzt_set(&p->kind, STR("cancel"));
}

// ---- keys

// Ctrl and a letter as the engine takes it (tcell's KeyCtrl… codes): Ctrl+H is Backspace, Ctrl+I
// Tab and Ctrl+M Enter, as in the Go fzt.
static enum fzt_key ctrl_key(uint32_t letter) {
    switch (letter | 0x20U) {
    case 'c':
        return fzt_key_ctrl_c;
    case 'u':
        return fzt_key_ctrl_u;
    case 'h':
        return fzt_key_backspace;
    case 'i':
        return fzt_key_tab;
    case 'm':
        return fzt_key_enter;
    default:
        return fzt_key_other;
    }
}

static bool ascii_letter(uint32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// A control character as the key tcell's NewEventKey makes of it.
static enum fzt_key control_char_key(uint32_t c) {
    switch (c) {
    case 0x08:
    case 0x7f:
        return fzt_key_backspace;
    case 0x09:
        return fzt_key_tab;
    case 0x0d:
        return fzt_key_enter;
    case 0x1b:
        return fzt_key_escape;
    default:
        return c >= 0x01 && c <= 0x1a ? ctrl_key(c + 0x60) : fzt_key_other;
    }
}

bool fzt_terminal_engine_key(struct tui_key_event ev, struct fzt_terminal_key *out) {
    if (ev.kind == tui_key_release) return false;
    tui_key_modifiers mods = ev.modifiers;
    bool shift = (mods & TUI_KEY_SHIFT) != 0;
    *out = (struct fzt_terminal_key){.key = fzt_key_other, .shift = shift};
    switch (ev.code.key) {
    case tui_key_char: {
        uint32_t c = ev.code.ch;
        if ((mods & TUI_KEY_CONTROL) != 0) {
            out->key = ascii_letter(c) ? ctrl_key(c) : fzt_key_other;
        } else if (c < 0x20 || c == 0x7f) {
            out->key = control_char_key(c);
        } else {
            out->key = fzt_key_rune;
            out->ch = c;
            // A shifted character comes without its Shift, as tcell hands it over.
            if (mods == TUI_KEY_SHIFT) out->shift = false;
        }
        return true;
    }
    case tui_key_enter:
        out->key = fzt_key_enter;
        return true;
    case tui_key_esc:
        out->key = fzt_key_escape;
        return true;
    case tui_key_tab:
        out->key = shift ? fzt_key_backtab : fzt_key_tab;
        if (shift) out->shift = false;
        return true;
    case tui_key_back_tab:
        out->key = fzt_key_backtab;
        out->shift = false;
        return true;
    case tui_key_backspace:
        out->key = fzt_key_backspace;
        return true;
    case tui_key_delete:
        out->key = fzt_key_delete;
        return true;
    case tui_key_up:
        out->key = fzt_key_up;
        return true;
    case tui_key_down:
        out->key = fzt_key_down;
        return true;
    case tui_key_left:
        out->key = fzt_key_left;
        return true;
    case tui_key_right:
        out->key = fzt_key_right;
        return true;
    case tui_key_home:
        out->key = fzt_key_home;
        return true;
    case tui_key_end:
        out->key = fzt_key_end;
        return true;
    case tui_key_page_up:
        out->key = fzt_key_pgup;
        return true;
    case tui_key_page_down:
        out->key = fzt_key_pgdn;
        return true;
    case tui_key_insert:
    case tui_key_f:
    case tui_key_null:
    case tui_key_caps_lock:
    case tui_key_scroll_lock:
    case tui_key_num_lock:
    case tui_key_print_screen:
    case tui_key_pause:
    case tui_key_menu:
    case tui_key_keypad_begin:
    case tui_key_media:
    case tui_key_modifier:
        return true;
    }
    return true;
}

// ---- what a terminal is asked for

void fzt_terminal_modes(struct buf *on, struct buf *off) {
    // As tcell asks a terminal as a screen starts: the alternate screen, the cursor hidden, no
    // automatic margin, the screen cleared, mouse reports in SGR form, bracketed paste, and the
    // keyboard protocol that reports Shift with Enter and Backspace (kitty's, the one ix/tui reads).
    tui_cmd_enter_alternate_screen(on);
    tui_cmd_hide_cursor(on);
    tui_cmd_disable_line_wrap(on);
    tui_cmd_move_to(on, 0, 0);
    tui_cmd_clear(on, tui_clear_kind_all);
    tui_cmd_enable_mouse_ansi(on);
    tui_cmd_enable_bracketed_paste(on);
    tui_cmd_push_keyboard_enhancement(on, TUI_KEYBOARD_DISAMBIGUATE_ESCAPE_CODES);

    tui_cmd_pop_keyboard_enhancement(off);
    tui_cmd_disable_bracketed_paste(off);
    tui_cmd_disable_mouse_ansi(off);
    tui_cmd_set_attribute(off, tui_attr_reset);
    tui_cmd_reset_color(off);
    tui_cmd_enable_line_wrap(off);
    tui_cmd_show_cursor(off);
    tui_cmd_leave_alternate_screen(off);
}

// ---- events

enum ev_kind : uint8_t {
    ev_bytes,   // what the terminal sent, as UTF-8
    ev_resize,  // the terminal's size changed (served: to cols by rows)
    ev_live,    // a fzt_live call
    ev_fill,    // a searched folder's rows, loaded in the background (FT-19)
    ev_synced,  // the background check for a newer menu answered
    ev_hung_up, // a served terminal has gone
    ev_typed,   // a served terminal's typed event (event)
    ev_gone,    // the process's own terminal can't be read any more
};

enum live_kind : uint8_t {
    live_update,
    live_reload,
    live_show,
    live_ask,
    live_abort,
    live_input,
    live_close,
    live_answered, // the app has handled a pick: what it did about it came before this
};

// One event on the menu's queue. What it holds is its own until it is handled or dropped.
struct ev {
    enum ev_kind kind;
    enum live_kind live;
    struct buf bytes;
    struct tui_event event;
    int64_t cols, rows;
    struct fzt_live_call call;
    struct fzt_live_hook hook;
    struct fzt_items items;
    struct fzt_config cfg;
    struct buf path;
    struct buf hint;
    struct buf text;
    int64_t selected;
    bool stale;
    bool failed;
    struct buf reason;
    // A fill's one event: the thread that sent it, and the menu it was loaded for (the loop's
    // generation then).
    uint64_t thread_id;
    uint64_t generation;
};

static void ev_drop(struct ev *e) {
    fzt_text_drop(&e->bytes);
    if (e->kind == ev_typed) tui_event_drop(&e->event);
    e->event = (struct tui_event){0};
    if (e->call.drop != nullptr) e->call.drop(e->call.ctx);
    if (e->hook.drop != nullptr) e->hook.drop(e->hook.ctx);
    e->call = (struct fzt_live_call){0};
    e->hook = (struct fzt_live_hook){0};
    fzt_items_drop(&e->items);
    fzt_config_drop(&e->cfg);
    fzt_text_drop(&e->path);
    fzt_text_drop(&e->hint);
    fzt_text_drop(&e->text);
    fzt_text_drop(&e->reason);
}

// Sends e, or drops it when the menu has ended.
static void ev_send(struct platform_queue *q, struct ev *e) {
    if (!platform_queue_send(q, e)) ev_drop(e);
}

static struct platform_queue *ev_queue(void) {
    return platform_queue_new(alloc_heap(), sizeof(struct ev));
}

// ---- fzt_live

static void live_post(const struct fzt_live *live, struct ev *e) {
    e->kind = ev_live;
    ev_send(live->queue, e);
}

void fzt_live_clone(const struct fzt_live *live, struct fzt_live *out) {
    out->queue = platform_queue_ref(live->queue);
}

void fzt_live_drop(struct fzt_live *live) {
    if (live->queue != nullptr) platform_queue_unref(live->queue);
    live->queue = nullptr;
}

void fzt_live_update(const struct fzt_live *live, struct fzt_live_call call) {
    struct ev e = {.live = live_update, .call = call};
    live_post(live, &e);
}

void fzt_live_reload(const struct fzt_live *live, struct fzt_items *items) {
    struct ev e = {.live = live_reload, .items = *items};
    *items = (struct fzt_items){0};
    live_post(live, &e);
}

void fzt_live_show(const struct fzt_live *live, struct fzt_items *items, struct fzt_config *cfg) {
    struct ev e = {.live = live_show, .items = *items, .cfg = *cfg};
    *items = (struct fzt_items){0};
    *cfg = (struct fzt_config){0};
    live_post(live, &e);
}

void fzt_live_ask(const struct fzt_live *live, str hint, str text, int64_t selected) {
    struct ev e = {.live = live_ask, .selected = selected};
    fzt_set(&e.hint, hint);
    fzt_set(&e.text, text);
    live_post(live, &e);
}

void fzt_live_close(const struct fzt_live *live) {
    struct ev e = {.live = live_close};
    live_post(live, &e);
}

void fzt_live_on_abort(const struct fzt_live *live, struct fzt_live_hook hook) {
    struct ev e = {.live = live_abort, .hook = hook};
    live_post(live, &e);
}

void fzt_live_on_input(const struct fzt_live *live, struct fzt_live_hook hook) {
    struct ev e = {.live = live_input, .hook = hook};
    live_post(live, &e);
}

// ---- served terminals

void fzt_served_open(struct fzt_served *screen, struct fzt_served_input *input, int64_t cols, int64_t rows,
                     struct fzt_served_output out) {
    *screen = (struct fzt_served){.queue = ev_queue(), .cols = cols, .rows = rows, .out = out};
    input->queue = platform_queue_ref(screen->queue);
}

void fzt_served_drop(struct fzt_served *screen) {
    if (screen->queue != nullptr) platform_queue_unref(screen->queue);
    screen->queue = nullptr;
}

void fzt_served_input_clone(const struct fzt_served_input *input, struct fzt_served_input *out) {
    out->queue = platform_queue_ref(input->queue);
}

void fzt_served_input_drop(struct fzt_served_input *input) {
    if (input->queue != nullptr) platform_queue_unref(input->queue);
    input->queue = nullptr;
}

void fzt_served_input(const struct fzt_served_input *input, str bytes) {
    struct ev e = {.kind = ev_bytes};
    fzt_set(&e.bytes, bytes);
    ev_send(input->queue, &e);
}

void fzt_served_event(const struct fzt_served_input *input, struct tui_event *event) {
    struct ev e = {.kind = ev_typed, .event = *event};
    *event = (struct tui_event){0};
    ev_send(input->queue, &e);
}

void fzt_served_resize(const struct fzt_served_input *input, int64_t cols, int64_t rows) {
    struct ev e = {.kind = ev_resize, .cols = cols, .rows = rows};
    ev_send(input->queue, &e);
}

void fzt_served_hang_up(const struct fzt_served_input *input) {
    struct ev e = {.kind = ev_hung_up};
    ev_send(input->queue, &e);
}

// ---- where frames go

struct screen_io {
    // The process's own terminal; else served.
    bool own;
    struct platform_terminal *terminal;
    // A native pane's terminal, drawn as cells (own is false); null for none.
    struct tui_terminal *native;
    struct fzt_served_output served;
    // A served terminal's size, as its last resize said.
    int64_t cols, rows;
};

STATUS static enum status io_write(struct screen_io *io, str bytes, struct error *err) {
    if (bytes.len == 0 || (!io->own && io->served.write == nullptr)) return status_ok;
    if (io->own) return platform_terminal_write(io->terminal, bytes, err);
    return io->served.write(io->served.self, bytes, err);
}

STATUS static enum status io_size(struct screen_io *io, int64_t *w, int64_t *h, struct error *err) {
    if (io->native != nullptr) {
        struct tui_size size;
        if (tui_terminal_size(io->native, &size, err) != status_ok) return status_failed;
        *w = size.width;
        *h = size.height;
        return status_ok;
    }
    if (!io->own) {
        *w = io->cols;
        *h = io->rows;
        return status_ok;
    }
    struct tui_size size;
    if (tui_term_size(&size, err) != status_ok) return status_failed;
    *w = size.width;
    *h = size.height;
    return status_ok;
}

// ---- the painter: frames drawn on the terminal, writing only the cells that changed

struct painter {
    bool has_frame;
    struct fzt_mem_screen frame;
    bool has_shown;
    struct fzt_mem_screen shown;
};

static void painter_invalidate(struct painter *p) {
    if (p->has_shown) fzt_mem_screen_drop(&p->shown);
    p->has_shown = false;
}

static void painter_drop(struct painter *p) {
    painter_invalidate(p);
    if (p->has_frame) fzt_mem_screen_drop(&p->frame);
    p->has_frame = false;
}

static struct fzt_cell *cell_at(const struct fzt_mem_screen *m, int64_t x, int64_t y) {
    return &m->cells[(size_t)y * (size_t)m->w + (size_t)x];
}

static bool cell_eq(const struct fzt_cell *a, const struct fzt_cell *b) {
    return str_eq(fzt_str(&a->text), fzt_str(&b->text)) && fzt_style_eq(a->style, b->style);
}

static void painter_shown(struct painter *p);

STATUS static enum status paint(struct painter *p, struct screen_io *io, struct fzt_state *s,
                                const struct fzt_config *cfg, struct error *err) {
    int64_t w, h;
    if (io_size(io, &w, &h, err) != status_ok) return status_failed;
    // The frame is the size a screen holds at most, which a terminal larger than that is drawn in.
    fzt_mem_screen_fit(&w, &h);
    if (p->has_frame && p->frame.w == w && p->frame.h == h) {
        fzt_mem_screen_clear(&p->frame);
    } else {
        // A new size keeps the cursor where it was, as a terminal's.
        struct fzt_mem_screen f;
        fzt_mem_screen_init(&f, w, h);
        if (p->has_frame) {
            f.cursor_x = p->frame.cursor_x;
            f.cursor_y = p->frame.cursor_y;
            fzt_mem_screen_drop(&p->frame);
        }
        p->frame = f;
        p->has_frame = true;
        painter_invalidate(p);
    }
    struct fzt_mem_screen *frame = &p->frame;
    struct fzt_canvas c = fzt_mem_screen_canvas(frame);
    fzt_draw_unified(&c, s, cfg, w, 0, h);

    if (io->native != nullptr) {
        // ix/tui keeps what the pane shows and sends only the cells that changed.
        struct tui_frame f;
        enum status st = tui_terminal_begin(io->native, &f, err);
        if (st == status_ok) {
            fzt_mem_screen_to_buffer(frame, f.buffer);
            if (frame->cursor_x >= 0 && frame->cursor_y >= 0 && frame->cursor_x < frame->w &&
                frame->cursor_y < frame->h) {
                f.has_cursor = true;
                f.cursor = (struct tui_position){.x = (uint16_t)frame->cursor_x, .y = (uint16_t)frame->cursor_y};
            }
            st = tui_terminal_end(io->native, &f, err);
        }
        painter_shown(p);
        return st;
    }
    if (!io->own && io->served.draw != nullptr) {
        enum status st = io->served.draw(io->served.self, frame, p->has_shown ? &p->shown : nullptr, err);
        painter_shown(p);
        return st;
    }
    struct buf out = {0};
    fzt_add(&out, STR(""));
    tui_cmd_hide_cursor(&out);
    if (!p->has_shown) {
        tui_cmd_reset_color(&out);
        tui_cmd_set_attribute(&out, tui_attr_reset);
        tui_cmd_clear(&out, tui_clear_kind_all);
    }
    bool styled = false;
    struct fzt_style last = {0};
    for (int64_t y = 0; y < frame->h; y++) {
        for (int64_t x = 0; x < frame->w; x++) {
            const struct fzt_cell *cell = cell_at(frame, x, y);
            if (cell->text.len == 0) continue;
            if (p->has_shown) {
                bool next_same = x + 1 >= frame->w || cell_eq(cell_at(frame, x + 1, y), cell_at(&p->shown, x + 1, y));
                if (cell_eq(cell_at(&p->shown, x, y), cell) && next_same) continue;
            }
            tui_cmd_move_to(&out, (uint16_t)x, (uint16_t)y);
            if (!styled || !fzt_style_eq(last, cell->style)) {
                fzt_style_commands(&out, cell->style);
                last = cell->style;
                styled = true;
            }
            fzt_add(&out, fzt_str(&cell->text));
        }
    }
    tui_cmd_set_attribute(&out, tui_attr_reset);
    tui_cmd_reset_color(&out);
    if (frame->cursor_x >= 0 && frame->cursor_y >= 0 && frame->cursor_x < frame->w && frame->cursor_y < frame->h) {
        tui_cmd_move_to(&out, (uint16_t)frame->cursor_x, (uint16_t)frame->cursor_y);
        tui_cmd_show_cursor(&out);
    }
    enum status st = io_write(io, fzt_str(&out), err);
    fzt_text_drop(&out);
    painter_shown(p);
    return st;
}

// What was drawn is now what is shown; the screen shown before is the next frame's, cleared as it
// starts, with this frame's cursor.
static void painter_shown(struct painter *p) {
    if (!p->has_shown) {
        fzt_mem_screen_init(&p->shown, p->frame.w, p->frame.h);
        p->has_shown = true;
    }
    struct fzt_mem_screen drawn = p->frame;
    p->frame = p->shown;
    p->shown = drawn;
    p->frame.cursor_x = drawn.cursor_x;
    p->frame.cursor_y = drawn.cursor_y;
}

// ---- the menu's state

// The menu's state from items, taken (Go: newLoopState).
static void new_loop_state(struct fzt_state *s, struct fzt_ints *sc, struct fzt_items *items,
                           const struct fzt_config *cfg, str engine_version) {
    fzt_state_new(s, items, cfg, sc);
    fzt_apply_frontend_config(s, cfg);
    fzt_inject_command_folder(s, engine_version);
    fzt_rest_cursor(s, cfg);
}

// A fresh state for items, keeping the panel and the rows that overran it.
static void renew_state(struct fzt_state *s, struct fzt_ints *sc, struct fzt_items *items,
                        const struct fzt_config *cfg, str engine_version) {
    struct fzt_panel panel = s->panel;
    struct fzt_strings overruns = s->overruns;
    s->panel = (struct fzt_panel){0};
    s->overruns = (struct fzt_strings){0};
    fzt_state_drop(s);
    FZT_LIST_DROP(sc);
    new_loop_state(s, sc, items, cfg, engine_version);
    fzt_strings_drop(&s->panel.lines);
    fzt_strings_drop(&s->overruns);
    s->panel = panel;
    s->overruns = overruns;
}

// Puts the top of the menu back at rest.
static void clear_search(struct fzt_state *s, const struct fzt_config *cfg) {
    struct fzt_context *ctx = fzt_top(s);
    fzt_runes_set(&ctx->query, STR(""));
    ctx->cursor = 0;
    fzt_matches_clear(&ctx->filtered);
    ctx->search_active = false;
    ctx->nav_mode = false;
    fzt_flags_clear(&ctx->query_expanded);
    fzt_rest_cursor(s, cfg);
}

// The selection waiting on an input leaf's text, or "".
static void pending_input(const struct fzt_state *s, struct buf *out) {
    fzt_set(out, STR(""));
    if (str_eq(fzt_str(&s->prompt_mode), STR(FZT_INPUT_MODE))) fzt_set(out, fzt_str(&s->prompt_action));
}

// ---- the background check for a newer menu

struct sync_job {
    const struct fzt_frontend *frontend;
    struct buf dir;
    struct platform_queue *queue;
};

static void sync_run(void *arg) {
    struct sync_job *job = arg;
    struct ev e = {.kind = ev_synced};
    struct error err;
    if (job->frontend->check_menu_stale(job->frontend->self, fzt_str(&job->dir), &e.stale, &err) != status_ok) {
        e.failed = true;
        fzt_set(&e.reason, error_text(&err));
    }
    ev_send(job->queue, &e);
    platform_queue_unref(job->queue);
    fzt_text_drop(&job->dir);
    ALLOC_DROP(alloc_heap(), job, 1);
}

// The folder loads the loop started. Each sends one event as it ends and is joined when that event is
// handled; those still running when the menu ends are joined then.
struct running {
    uint64_t id;
    struct platform_thread *thread;
};

struct threads {
    struct running *items;
    size_t len;
    size_t cap;
    uint64_t next_id;
};

// Starts run(job) on a thread of its own, its event to carry id; false when it couldn't start.
static bool threads_start(struct threads *t, void (*run)(void *), void *job, const char *name, uint64_t id) {
    struct platform_thread *thread = nullptr;
    struct error err;
    if (platform_thread_start(run, job, 0, name, &thread, &err) != status_ok) return false;
    *FZT_PUSH(t) = (struct running){.id = id, .thread = thread};
    return true;
}

// The thread that sent its last event: it has ended or is ending.
static void threads_join_one(struct threads *t, uint64_t id) {
    for (size_t i = 0; i < t->len; i++) {
        if (t->items[i].id == id) {
            platform_thread_join(t->items[i].thread);
            t->items[i] = t->items[t->len - 1];
            t->len--;
            return;
        }
    }
}

static void threads_join(struct threads *t) {
    for (size_t i = 0; i < t->len; i++) platform_thread_join(t->items[i].thread);
    FZT_LIST_DROP(t);
}

// Go: initSyncCheck. With a config folder and an app that can check, the next check's time comes
// from the last one kept in fzt's save (synced.c), and a check that is due runs on a thread of its
// own, its answer posted back to the menu. The menu doesn't wait for it as it closes: the check may
// ask another PC that is slow to answer, and what it holds is its own.
static void init_sync_check(struct fzt_state *s, const struct fzt_config *cfg, struct platform_queue *q) {
    if (cfg->config_dir.len == 0 || cfg->frontend == nullptr || cfg->frontend->check_menu_stale == nullptr) return;
    s->sync_next_check = fzt_sync_checked(fzt_str(&cfg->config_dir)) + SYNC_INTERVAL;
    if (fzt_now_ms() / 1000 < s->sync_next_check) return;
    struct sync_job *job = ALLOC(alloc_heap(), struct sync_job, 1);
    *job = (struct sync_job){.frontend = cfg->frontend, .queue = platform_queue_ref(q)};
    fzt_set(&job->dir, fzt_str(&cfg->config_dir));
    struct platform_thread *thread = nullptr;
    struct error err;
    if (platform_thread_start(sync_run, job, 0, "fzt sync check", &thread, &err) != status_ok) {
        platform_queue_unref(job->queue);
        fzt_text_drop(&job->dir);
        ALLOC_DROP(alloc_heap(), job, 1);
        return;
    }
    platform_thread_detach(thread);
}

// How old the menu on screen is: "menu 7h old" (Go: cacheAge).
static void cache_age(str config_dir, struct buf *out) {
    struct buf path = {0};
    fzt_add(&path, STR(""));
    platform_path_join(&path, config_dir, STR("menu-cache.yaml"));
    int64_t modified;
    struct error err;
    enum status st = platform_file_modified(fzt_str(&path), &modified, &err);
    fzt_text_drop(&path);
    fzt_set(out, STR(""));
    if (st != status_ok) {
        fzt_set(out, STR("no menu synced yet"));
        return;
    }
    int64_t secs = fzt_now_ms() / 1000 - modified;
    if (secs < 0) secs = 0;
    if (secs < 3600) {
        buf_format(out, "menu %lldm old", (long long)(secs / 60));
    } else if (secs < (int64_t)48 * 3600) {
        buf_format(out, "menu %lldh old", (long long)(secs / 3600));
    } else {
        buf_format(out, "menu %lld days old", (long long)(secs / 3600 / 24));
    }
}

// The check's answer on the menu (Go: initSyncCheck's goroutine): a newer menu shows its icon and
// the check is recorded; a failure shows its reason in the title and the red icon, and isn't
// recorded, so the next menu checks again.
static void apply_sync_check(struct fzt_state *s, const struct fzt_config *cfg, const struct ev *e) {
    if (e->failed) {
        fzt_set(&s->sync_icon, STR(SYNC_FAILED_ICON));
        struct buf title = {0};
        cache_age(fzt_str(&cfg->config_dir), &title);
        fzt_add(&title, STR(" · "));
        fzt_add(&title, fzt_str(&e->reason));
        fzt_set_title(s, fzt_str(&title), 2);
        fzt_text_drop(&title);
        return;
    }
    if (e->stale) fzt_set(&s->sync_icon, STR(SYNC_ICON));
    int64_t now = fzt_now_ms() / 1000;
    fzt_sync_record(fzt_str(&cfg->config_dir), now);
    s->sync_next_check = now + SYNC_INTERVAL;
}

// The next moment (unix milliseconds) the menu's look changes with no event: a title flash ending,
// or the sync countdown's next second (Go: nextRedraw). False for none.
static bool next_redraw(const struct fzt_state *s, int64_t *at) {
    int64_t now = fzt_now_ms();
    bool has = false;
    if (s->pulse_until > now) {
        *at = s->pulse_until;
        has = true;
    }
    if (s->sync_timer_shown && s->sync_next_check > now / 1000) {
        int64_t second = (now / 1000 + 1) * 1000;
        if (!has || second < *at) *at = second;
        has = true;
    }
    return has;
}

// ---- searched folders, loaded as a search starts (FT-19)

struct fill_job {
    const struct fzt_provider *provider;
    struct buf path;
    struct platform_queue *queue;
    uint64_t id;
    uint64_t generation;
};

static void fill_run(void *arg) {
    struct fill_job *job = arg;
    struct ev e = {.kind = ev_fill, .path = job->path, .thread_id = job->id, .generation = job->generation};
    job->provider->load_children(job->provider->self, fzt_str(&job->path), &e.items);
    ev_send(job->queue, &e);
    platform_queue_unref(job->queue);
    ALLOC_DROP(alloc_heap(), job, 1);
}

static bool strings_has(const struct fzt_strings *list, str s) {
    for (size_t i = 0; i < list->len; i++) {
        if (str_eq(fzt_str(&list->items[i]), s)) return true;
    }
    return false;
}

static void strings_remove(struct fzt_strings *list, str s) {
    for (size_t i = 0; i < list->len; i++) {
        if (str_eq(fzt_str(&list->items[i]), s)) {
            fzt_text_drop(&list->items[i]);
            list->items[i] = list->items[list->len - 1];
            list->len--;
            return;
        }
    }
}

// Loads the provider's searched folders on threads of their own, each posting its rows back; a
// folder still loading isn't asked again (Go: loadSearched).
static void load_searched(const struct fzt_state *s, struct platform_queue *q, struct fzt_strings *loading,
                          uint64_t generation, struct threads *threads) {
    const struct fzt_provider *p = s->provider;
    if (p == nullptr || p->searched_folders == nullptr) return;
    struct fzt_strings paths = {0};
    p->searched_folders(p->self, &paths);
    for (size_t i = 0; i < paths.len; i++) {
        str path = fzt_str(&paths.items[i]);
        if (strings_has(loading, path)) continue;
        struct fill_job *job = ALLOC(alloc_heap(), struct fill_job, 1);
        *job = (struct fill_job){
            .provider = p, .queue = platform_queue_ref(q), .id = threads->next_id++, .generation = generation};
        fzt_set(&job->path, path);
        if (!threads_start(threads, fill_run, job, "fzt fill", job->id)) {
            platform_queue_unref(job->queue);
            fzt_text_drop(&job->path);
            ALLOC_DROP(alloc_heap(), job, 1);
            continue;
        }
        fzt_strings_push(loading, path);
    }
    fzt_strings_drop(&paths);
}

// ---- the input parser: bytes to events, through ix/tui

struct parser {
    struct buf pending;
    // A lone Escape waits this long (platform_timer_ms) for the rest of a sequence; 0 for no wait.
    uint64_t esc_deadline;
};

struct events {
    struct tui_event *items;
    size_t len;
    size_t cap;
    size_t next;
};

static void events_drop(struct events *q) {
    for (size_t i = q->next; i < q->len; i++) tui_event_drop(&q->items[i]);
    FZT_LIST_DROP(q);
    q->next = 0;
}

static void parser_feed(struct parser *p, str bytes, bool more_may_follow, struct events *out) {
    for (size_t i = 0; i < bytes.len; i++) {
        buf_put_byte(&p->pending, (char)bytes.ptr[i]);
        struct tui_parsed parsed;
        // Every byte is parsed as if more may follow, so a lone Escape waits for its sequence's
        // rest as tcell's does, until the deadline.
        bool available = i + 1 < bytes.len || more_may_follow;
        switch (tui_parse_event(buf_str(&p->pending), available, true, alloc_heap(), &parsed)) {
        case tui_parse_found:
            if (parsed.kind == tui_parsed_event) {
                *FZT_PUSH(out) = parsed.event;
            } else {
                tui_event_drop(&parsed.event);
            }
            buf_clear(&p->pending);
            break;
        case tui_parse_more:
            break;
        case tui_parse_bad:
            buf_clear(&p->pending);
            break;
        }
    }
}

// The Escape wait is over: what is pending is parsed with nothing more to come.
static void parser_esc_timeout(struct parser *p, struct events *out) {
    struct buf rest = p->pending;
    buf_init(&p->pending, alloc_heap());
    parser_feed(p, buf_str(&rest), false, out);
    buf_drop(&rest);
}

// What a terminal event hands the engine, appended: a key (none for a release), a left click, the
// wheel, or a paste's characters as typed. A paste is one line of text: its line breaks and other
// controls are one space between words and nothing at its end, never the Enter or Escape they are as
// keys, which would start what the text happens to find. Other buttons, releases, motion, focus, resizes and a clipboard read's answer (fzt asks for none) hand it nothing.
static void event_inputs(const struct tui_event *e, struct fzt_terminal_inputs *out) {
    switch (e->kind) {
    case tui_event_key: {
        struct fzt_terminal_key k;
        if (fzt_terminal_engine_key(e->key, &k)) {
            *FZT_PUSH(out) = (struct fzt_terminal_input){.kind = fzt_terminal_input_key, .key = k};
        }
        return;
    }
    case tui_event_mouse: {
        const struct tui_mouse_event *m = &e->mouse;
        if (m->kind == tui_mouse_down && m->button == tui_mouse_left) {
            *FZT_PUSH(out) = (struct fzt_terminal_input){
                .kind = fzt_terminal_input_click, .col = m->column, .row = m->row};
        } else if (m->kind == tui_mouse_scroll_up) {
            *FZT_PUSH(out) = (struct fzt_terminal_input){.kind = fzt_terminal_input_wheel_up};
        } else if (m->kind == tui_mouse_scroll_down) {
            *FZT_PUSH(out) = (struct fzt_terminal_input){.kind = fzt_terminal_input_wheel_down};
        }
        return;
    }
    case tui_event_paste: {
        str text = buf_str(&e->paste);
        size_t at = 0;
        bool typed = false;
        bool space = false;
        while (at < text.len) {
            uint32_t c = utf8_next(text, &at);
            if (c < 0x20 || c == 0x7f) {
                space = typed;
                continue;
            }
            if (space) {
                *FZT_PUSH(out) = (struct fzt_terminal_input){
                    .kind = fzt_terminal_input_key, .key = {.key = fzt_key_rune, .ch = ' '}};
            }
            *FZT_PUSH(out) = (struct fzt_terminal_input){
                .kind = fzt_terminal_input_key, .key = {.key = fzt_key_rune, .ch = c}};
            typed = true;
            space = false;
        }
        return;
    }
    case tui_event_resize:
    case tui_event_clipboard:
    case tui_event_focus_gained:
    case tui_event_focus_lost:
        return;
    }
}

bool fzt_terminal_scan(str bytes, bool wait_over, struct fzt_terminal_inputs *out) {
    struct parser p = {0};
    buf_init(&p.pending, alloc_heap());
    struct events q = {0};
    parser_feed(&p, bytes, true, &q);
    if (wait_over) parser_esc_timeout(&p, &q);
    for (size_t i = 0; i < q.len; i++) event_inputs(&q.items[i], out);
    bool waiting = p.pending.len > 0;
    events_drop(&q);
    buf_drop(&p.pending);
    return waiting;
}

// ---- the loop

struct pick_sink {
    void *self;
    // Takes a pick; true ends the menu.
    bool (*take)(void *self, struct fzt_terminal_pick *pick);
};

struct loop {
    struct fzt_state s;
    struct fzt_ints sc;
    struct fzt_config cfg;
    str version;
    struct fzt_live *live;
    struct pick_sink sink;
    bool has_input_item;
    struct fzt_item input_item;
    bool asking;
    struct buf ask_hint;
    bool stepped;
    struct fzt_live_hook abort;
    struct fzt_live_hook input;
    // The searched folders loading, and which menu they load for: a reload or another menu shown
    // starts a new generation, and what the last one loads is dropped as it arrives.
    struct fzt_strings loading;
    uint64_t generation;
    bool searching;  // a search is on at the top, and its folders were loaded for it
    bool answering;  // a pick is with the app: what he presses waits for what it does about it
    bool command;    // what the search holds found the command that was run last
};

static void hook_set(struct fzt_live_hook *slot, struct fzt_live_hook *with) {
    if (slot->drop != nullptr) slot->drop(slot->ctx);
    *slot = *with;
    *with = (struct fzt_live_hook){0};
}

static void hook_run(struct fzt_live_hook *h) {
    if (h->run != nullptr) h->run(h->ctx);
}

static void new_generation(struct loop *l) {
    l->generation++;
    fzt_strings_drop(&l->loading);
    l->loading = (struct fzt_strings){0};
    l->searching = false;
}

// query in the search, as typed there.
static void search_for(struct loop *l, const struct fzt_runes *query) {
    struct fzt_context *ctx = fzt_top(&l->s);
    fzt_runes_copy(&ctx->query, query);
    ctx->cursor = (int64_t)query->len;
    ctx->search_active = true;
    fzt_filter_items(&l->s, &l->cfg, &l->sc);
    fzt_update_query_expansion(&l->s);
    fzt_sync_tree_cursor_to_top_match(&l->s);
}

// Where the config has the menu open: in its folder, with its words in the search.
static void open_as_configured(struct loop *l) {
    fzt_enter_configured_folder(&l->s, &l->cfg, &l->sc);
    if (l->cfg.query.len > 0) {
        struct fzt_runes query = {0};
        fzt_runes_set(&query, fzt_str(&l->cfg.query));
        search_for(l, &query);
        FZT_LIST_DROP(&query);
    }
}

// The same menu with other items. Keys can be taken between the reload's sending and its turn here, so what they typed
// in the search stays, and finds its rows among the new ones, and he stays on his row: an Enter behind it would run
// whatever came first.
static void reload(struct loop *l, struct fzt_items *items) {
    struct fzt_state *s = &l->s;
    struct fzt_runes query = {0};
    struct fzt_spot spot = {0};
    const bool elsewhere = !l->command && (s->contexts.len > 1 || fzt_top(s)->scope.len > 1);
    if (!l->command) fzt_spot_take(s, &spot);
    if (s->contexts.len == 1 && s->prompt_mode.len == 0 && s->edit_mode.len == 0 && !l->command) {
        fzt_runes_copy(&query, &fzt_top(s)->query);
    }
    new_generation(l);
    renew_state(s, &l->sc, items, &l->cfg, l->version);
    if (query.len > 0) search_for(l, &query);
    FZT_LIST_DROP(&query);
    fzt_spot_back(s, &spot);
    s->row_gone = s->row_gone || elsewhere;
}

static void clear_input_item(struct loop *l) {
    if (l->has_input_item) fzt_item_drop(&l->input_item);
    l->has_input_item = false;
}

// A loop app is handed the cancel too, with the search cleared, and ends the menu itself; each
// pick leaves the menu at rest. True ends the menu.
static bool end_with(struct loop *l, struct fzt_terminal_pick *p) {
    l->command = str_eq(fzt_str(&p->kind), STR("command"));
    if (l->live != nullptr && !l->command) clear_search(&l->s, &l->cfg);
    bool done = l->sink.take(l->sink.self, p);
    fzt_terminal_pick_drop(p);
    if (l->live != nullptr && !done) {
        struct ev e = {.live = live_answered};
        live_post(l->live, &e);
        l->answering = true;
    }
    return done;
}

static bool end_cancelled(struct loop *l) {
    struct fzt_terminal_pick p;
    cancel_pick(&p);
    return end_with(l, &p);
}

// After a key or click's result: its palette command run, an input leaf's row kept, and the pick
// it ends the menu with handed over. True ends the menu.
static bool finish_action(struct loop *l, struct fzt_result *r, str pending) {
    struct buf action = {0};
    fzt_process_action(&l->s, fzt_str(&r->action), &action);
    struct buf now = {0};
    pending_input(&l->s, &now);
    if (pending.len == 0 && now.len > 0) {
        clear_input_item(l);
        if (r->has_item) {
            fzt_item_copy(&l->input_item, &r->item);
            l->has_input_item = true;
        }
    }
    fzt_text_drop(&now);
    bool done = false;
    struct fzt_terminal_pick p;
    if (fzt_terminal_ending_pick(fzt_str(&action), r, &p)) done = end_with(l, &p);
    fzt_text_drop(&action);
    return done;
}

// A key. True ends the menu.
static bool on_key(struct loop *l, struct fzt_terminal_key k) {
    struct fzt_state *s = &l->s;
    if (s->frozen) {
        if ((k.key == fzt_key_escape || k.key == fzt_key_ctrl_c) && l->live != nullptr) hook_run(&l->abort);
        return false;
    }
    hook_run(&l->input);
    // Shift+Enter acts in the item editor's modes; Shift+Backspace goes home; Escape closes an
    // inspection or leaves an edit mode the palette started (Go: handleShortcut).
    if (k.key == fzt_key_enter && k.shift && (s->edit_mode.len > 0 || s->has_inspect_target)) {
        fzt_handle_shift_enter(s);
        return false;
    }
    if (k.key == fzt_key_backspace && k.shift) {
        if (s->has_inspect_target) fzt_cleanup_inspect(s);
        fzt_go_home(s, &l->cfg);
        return false;
    }
    if (k.key == fzt_key_escape && s->has_inspect_target) {
        fzt_cleanup_inspect(s);
        fzt_clear_title(s);
        return false;
    }
    if (k.key == fzt_key_escape && s->edit_mode.len > 0 && !str_eq(fzt_str(&s->edit_mode), STR("rename"))) {
        fzt_set(&s->edit_mode, STR(""));
        fzt_clear_title(s);
        return false;
    }
    if (l->stepped && k.key == fzt_key_escape && s->prompt_mode.len == 0 && !fzt_key_popup_open(s)) {
        if (fzt_top(s)->query.len > 0) {
            clear_search(s, &l->cfg);
            return false;
        }
        return end_cancelled(l);
    }
    bool was_renaming = str_eq(fzt_str(&s->edit_mode), STR("rename"));
    struct buf pending = {0};
    pending_input(s, &pending);
    struct fzt_result r = fzt_handle_unified_key(s, k.key, k.ch, k.shift, &l->cfg, &l->sc);
    if (l->stepped) fzt_clear_title(s);
    bool done = false;
    struct fzt_terminal_pick p;
    if (fzt_terminal_input_pick(fzt_str(&pending), l->has_input_item ? &l->input_item : nullptr, fzt_str(&r.action),
                                &p)) {
        l->asking = false;
        done = end_with(l, &p);
    } else if (l->asking && s->prompt_mode.len == 0) {
        if (k.key == fzt_key_escape) {
            l->asking = false;
            done = end_cancelled(l);
        } else {
            fzt_enter_prompt_mode(s, STR(FZT_INPUT_MODE), STR(ASK_ACTION), false, 0, fzt_str(&l->ask_hint));
        }
    } else {
        // A confirmed property edit closes the inspection.
        if (was_renaming && s->edit_mode.len == 0 && s->has_inspect_target) fzt_cleanup_inspect(s);
        done = finish_action(l, &r, fzt_str(&pending));
    }
    fzt_result_drop(&r);
    fzt_text_drop(&pending);
    return done;
}

// A mouse report on frame row y of a frame h tall. True ends the menu.
// What an input does. True ends the menu.
static bool on_input(struct loop *l, const struct fzt_terminal_input *in, int64_t h) {
    l->command = false;
    if (in->kind == fzt_terminal_input_key) return on_key(l, in->key);
    struct fzt_state *s = &l->s;
    if (s->edit_mode.len > 0 || s->frozen) return false;
    hook_run(&l->input);
    s->row_gone = false;
    struct fzt_result r = in->kind == fzt_terminal_input_click
                              ? fzt_click_unified_row_result(s, in->row, &l->cfg, h)
                              : fzt_handle_unified_key(s, in->kind == fzt_terminal_input_wheel_up ? fzt_key_up : fzt_key_down,
                                                       0, false, &l->cfg, &l->sc);
    struct buf pending = {0};
    pending_input(s, &pending);
    bool done = finish_action(l, &r, fzt_str(&pending));
    fzt_text_drop(&pending);
    fzt_result_drop(&r);
    return done;
}

// What a terminal event does. True ends the menu.
static bool on_term_event(struct loop *l, struct tui_event *e, int64_t h, struct painter *painter) {
    if (e->kind == tui_event_resize) {
        painter_invalidate(painter);
        return false;
    }
    struct fzt_terminal_inputs inputs = {0};
    event_inputs(e, &inputs);
    bool done = false;
    for (size_t i = 0; i < inputs.len && !done; i++) done = on_input(l, &inputs.items[i], h);
    FZT_LIST_DROP(&inputs);
    return done;
}

// A fzt_live call. True ends the menu.
static bool on_live(struct loop *l, struct ev *e) {
    switch (e->live) {
    case live_update:
        if (e->call.run != nullptr) e->call.run(e->call.ctx, &l->s);
        return false;
    case live_reload:
        reload(l, &e->items);
        clear_input_item(l);
        l->asking = false;
        return false;
    case live_show:
        new_generation(l);
        fzt_config_drop(&l->cfg);
        l->cfg = e->cfg;
        e->cfg = (struct fzt_config){0};
        l->stepped = true;
        renew_state(&l->s, &l->sc, &e->items, &l->cfg, l->version);
        clear_input_item(l);
        l->asking = false;
        open_as_configured(l);
        return false;
    case live_ask:
        fzt_enter_prompt_mode(&l->s, STR(FZT_INPUT_MODE), STR(ASK_ACTION), false, 0, fzt_str(&e->hint));
        fzt_set_prompt_text(&l->s, fzt_str(&e->text), e->selected);
        l->asking = true;
        fzt_set(&l->ask_hint, fzt_str(&e->hint));
        return false;
    case live_abort:
        hook_set(&l->abort, &e->hook);
        return false;
    case live_input:
        hook_set(&l->input, &e->hook);
        return false;
    case live_close:
        return true;
    case live_answered:
        l->answering = false;
        return false;
    }
    return false;
}

// Draws the menu and handles input until the sink takes a pick that ends it (Go: sessionLoop).
// live is null for a one-shot run. The provider's searched folders load each time a search starts
// at the top, so what it finds there is never older than the search (FT-19).
STATUS static enum status session_loop(struct screen_io *io, struct platform_queue *q, struct fzt_items *items,
                                       struct fzt_config *cfg, str version, struct fzt_live *live,
                                       struct pick_sink sink, struct error *err) {
    struct loop l = {.cfg = *cfg, .version = version, .live = live, .sink = sink};
    *cfg = (struct fzt_config){0};
    new_loop_state(&l.s, &l.sc, items, &l.cfg, version);
    open_as_configured(&l);
    struct threads threads = {0};
    init_sync_check(&l.s, &l.cfg, q);
    struct painter painter = {0};
    struct parser parser = {0};
    buf_init(&parser.pending, alloc_heap());
    struct events queued = {0};
    enum status st = status_ok;
    bool done = false;

    while (!done) {
        bool searching = l.s.contexts.len == 1 && fzt_top(&l.s)->query.len > 0;
        if (searching && !l.searching) load_searched(&l.s, q, &l.loading, l.generation, &threads);
        l.searching = searching;
        l.s.loading = l.loading.len > 0;
        // The menu is drawn before each event, as the Go loop draws before each poll: drawing
        // scrolls, and the next key or click reads that.
        if (paint(&painter, io, &l.s, &l.cfg, err) != status_ok) {
            st = status_failed;
            break;
        }
        int64_t h = painter.frame.h;
        if (queued.next < queued.len && !l.answering) {
            struct tui_event e = queued.items[queued.next++];
            if (queued.next == queued.len) {
                queued.len = 0;
                queued.next = 0;
            }
            done = on_term_event(&l, &e, h, &painter);
            tui_event_drop(&e);
            continue;
        }
        // What changes with time and no event (a title's flash ending, the sync countdown's next
        // second) wakes the loop at that moment, never on a heartbeat (Go: armRedraw).
        bool timed = false;
        uint64_t wait = 0;
        int64_t redraw_at;
        if (next_redraw(&l.s, &redraw_at)) {
            int64_t ms = redraw_at - fzt_now_ms();
            wait = ms > 0 ? (uint64_t)ms : 0;
            timed = true;
        }
        if (parser.esc_deadline != 0) {
            uint64_t now = platform_timer_ms();
            uint64_t esc = parser.esc_deadline > now ? parser.esc_deadline - now : 0;
            if (!timed || esc < wait) wait = esc;
            timed = true;
        }
        // The menu's stopping spot for a move, in the world's process: the pane is read on another thread,
        // so this wait says so itself (language.h).
        struct lang_world *world = lang_world_current();
        if (world != nullptr) lang_world_idle(world);
        struct ev e;
        if (timed) {
            enum platform_recv got = platform_queue_recv_ms(q, &e, wait);
            if (world != nullptr) lang_world_awake(world, got == platform_recv_got);
            if (got == platform_recv_closed) break;
            if (got == platform_recv_timeout) {
                if (parser.esc_deadline != 0 && parser.esc_deadline <= platform_timer_ms()) {
                    parser.esc_deadline = 0;
                    parser_esc_timeout(&parser, &queued);
                }
                continue;
            }
        } else {
            bool got = platform_queue_recv(q, &e);
            if (world != nullptr) lang_world_awake(world, got);
            if (!got) break;
        }
        switch (e.kind) {
        case ev_bytes:
            parser_feed(&parser, fzt_str(&e.bytes), true, &queued);
            break;
        case ev_resize:
            if (!io->own) {
                io->cols = e.cols;
                io->rows = e.rows;
            }
            painter_invalidate(&painter);
            break;
        case ev_live:
            done = on_live(&l, &e);
            break;
        case ev_fill:
            threads_join_one(&threads, e.thread_id);
            if (e.generation == l.generation) {
                strings_remove(&l.loading, fzt_str(&e.path));
                (void)fzt_fill_folder(&l.s, fzt_str(&e.path), &e.items, &l.cfg, &l.sc);
            }
            break;
        case ev_synced:
            apply_sync_check(&l.s, &l.cfg, &e);
            break;
        case ev_typed:
            *FZT_PUSH(&queued) = e.event;
            e.event = (struct tui_event){0};
            break;
        case ev_hung_up:
            // Nobody can see or answer the menu any more.
            (void)end_cancelled(&l);
            done = true;
            break;
        case ev_gone:
            error_set(err, "the terminal can't be read any more");
            st = status_failed;
            done = true;
            break;
        }
        ev_drop(&e);
        if (parser.pending.len == 0) {
            parser.esc_deadline = 0;
        } else if (parser.esc_deadline == 0) {
            parser.esc_deadline = platform_timer_ms() + ESC_WAIT_MS;
        }
    }

    // The loads still running end before what they read from goes.
    platform_queue_close(q);
    threads_join(&threads);
    struct ev left;
    while (platform_queue_try_recv(q, &left)) ev_drop(&left);
    events_drop(&queued);
    buf_drop(&parser.pending);
    fzt_strings_drop(&l.loading);
    painter_drop(&painter);
    clear_input_item(&l);
    fzt_text_drop(&l.ask_hint);
    struct fzt_live_hook none = {0};
    hook_set(&l.abort, &none);
    hook_set(&l.input, &none);
    fzt_state_drop(&l.s);
    FZT_LIST_DROP(&l.sc);
    fzt_config_drop(&l.cfg);
    return st;
}

// ---- the process's own terminal

// Carries what the terminal's reader delivers onto the menu's queue, until the reader's queue
// closes.
struct relay {
    struct platform_queue *from;
    struct platform_queue *to;
};

static void relay_run(void *arg) {
    struct relay *r = arg;
    struct utf16_decoder units = {0}; // a high surrogate waits for its pair
    struct platform_term_raw raw;
    while (platform_queue_recv(r->from, &raw)) {
        struct ev e = {0};
        switch (raw.kind) {
        case platform_term_utf8:
            e.kind = ev_bytes;
            fzt_set(&e.bytes, (str){.ptr = raw.data, .len = raw.count});
            break;
        case platform_term_utf16:
            e.kind = ev_bytes;
            fzt_add(&e.bytes, STR(""));
            utf16_decode_units(&units, &e.bytes, raw.data, raw.count);
            break;
        case platform_term_resize:
            e.kind = ev_resize;
            break;
        case platform_term_gone:
            e.kind = ev_gone;
            break;
        }
        platform_term_raw_free(&raw);
        ev_send(r->to, &e);
    }
}

// The terminal taken over for the menu: raw mode, tcell's console modes, the modes above, and the
// reader that delivers what it sends.
struct own_screen {
    struct platform_terminal terminal;
    struct platform_queue *raw;
    struct platform_term_reader *reader;
    struct relay relay;
    struct platform_thread *relay_thread;
    struct buf off;
};

STATUS static enum status own_start(struct own_screen *o, struct platform_queue *q, struct error *err) {
    *o = (struct own_screen){0};
    if (tui_term_enable_raw_mode(err) != status_ok) return status_failed;
    if (platform_terminal_open(&o->terminal, err) != status_ok) {
        (void)tui_term_disable_raw_mode(err);
        return status_failed;
    }
    struct error ignored;
    if (platform_terminal_set_modes(&o->terminal, err) != status_ok) {
        platform_terminal_close(&o->terminal);
        (void)tui_term_disable_raw_mode(&ignored);
        return status_failed;
    }
    struct buf on = {0};
    fzt_add(&on, STR(""));
    fzt_add(&o->off, STR(""));
    fzt_terminal_modes(&on, &o->off);
    enum status st = platform_terminal_write(&o->terminal, fzt_str(&on), err);
    fzt_text_drop(&on);
    if (st == status_ok) {
        o->raw = platform_queue_new(alloc_heap(), sizeof(struct platform_term_raw));
        st = platform_term_reader_start(&o->terminal, platform_queue_ref(o->raw), &o->reader, err);
        if (st == status_ok) {
            o->relay = (struct relay){.from = o->raw, .to = q};
            st = platform_thread_start(relay_run, &o->relay, 0, "fzt terminal", &o->relay_thread, err);
            if (st != status_ok) {
                platform_term_reader_stop(o->reader);
                o->reader = nullptr;
            }
        }
        if (st != status_ok) {
            platform_queue_unref(o->raw);
            o->raw = nullptr;
            (void)platform_terminal_write(&o->terminal, fzt_str(&o->off), &ignored);
        }
    }
    if (st != status_ok) {
        fzt_text_drop(&o->off);
        platform_terminal_restore_modes(&o->terminal);
        platform_terminal_close(&o->terminal);
        (void)tui_term_disable_raw_mode(&ignored);
    }
    return st;
}

// Gives the terminal back and stops the reader.
static void own_stop(struct own_screen *o) {
    struct error ignored;
    (void)platform_terminal_write(&o->terminal, fzt_str(&o->off), &ignored);
    platform_term_reader_stop(o->reader);
    platform_queue_close(o->raw);
    platform_thread_join(o->relay_thread);
    struct platform_term_raw raw;
    while (platform_queue_try_recv(o->raw, &raw)) platform_term_raw_free(&raw);
    platform_queue_unref(o->raw);
    platform_terminal_restore_modes(&o->terminal);
    platform_terminal_close(&o->terminal);
    (void)tui_term_disable_raw_mode(&ignored);
    fzt_text_drop(&o->off);
}

// ---- a native pane

// The menu in a native pane. ix/tui gives a pane's messages to the thread that opened it, so a
// thread of the menu's own opens the pane, carries its events onto the menu's queue, and frees it
// once the menu is done drawing; the menu draws on the pane's terminal from its own thread.
struct native_screen {
    fzt_pane_open open;
    void *ctx;
    struct platform_queue *q;
    struct platform_mutex lock;
    struct platform_cond cond;
    bool opened; // the pane was asked for: taken, refused or failed
    bool taken;
    bool done; // the menu draws no more: the pane may go
    enum status st;
    struct error err;
    struct tui_native *pane;
    struct platform_thread *thread;
};

static void native_run(void *arg) {
    struct native_screen *ns = arg;
    struct tui_native *pane = nullptr;
    bool taken = false;
    struct error err = {0};
    enum status st = ns->open(ns->ctx, &pane, &taken, &err);
    platform_mutex_lock(&ns->lock);
    ns->opened = true;
    ns->st = st;
    ns->err = err;
    ns->taken = st == status_ok && taken;
    ns->pane = ns->taken ? pane : nullptr;
    platform_cond_broadcast(&ns->cond);
    platform_mutex_unlock(&ns->lock);
    if (!ns->taken) return;
    tui_native_mouse_mode(pane, lang_mouse_mode_standard); // a drag selects text
    for (;;) {
        bool ready = false;
        struct error ended;
        if (tui_event_poll(UINT64_MAX, &ready, &ended) != status_ok) {
            // The world ended the pane: nobody can see or answer the menu any more.
            struct ev e = {.kind = ev_hung_up};
            ev_send(ns->q, &e);
            break;
        }
        platform_mutex_lock(&ns->lock);
        bool done = ns->done;
        platform_mutex_unlock(&ns->lock);
        if (done) break;
        if (!ready) continue;
        struct ev e = {.kind = ev_typed};
        if (tui_event_read(&e.event, &ended) != status_ok) {
            e = (struct ev){.kind = ev_hung_up};
            ev_send(ns->q, &e);
            break;
        }
        ev_send(ns->q, &e);
    }
    platform_mutex_lock(&ns->lock);
    while (!ns->done) platform_cond_wait(&ns->cond, &ns->lock);
    platform_mutex_unlock(&ns->lock);
    tui_native_free(pane);
}

// Whether the menu goes in a native pane: on an app's thread in the world's one process, whose
// World is the thread's. A native pane's program is always an app there (ORD-565), so a process of
// its own never asks for one.
static bool native_wanted(struct lang_world **world) {
    *world = lang_world_current();
    return *world != nullptr;
}

// Opens the menu's native pane, its events going onto q. False, with *ns given back, when the
// world refused it or there is none: the menu takes the process's own terminal then.
STATUS static enum status native_start(struct native_screen *ns, fzt_pane_open open, void *ctx,
                                       struct platform_queue *q, bool *taken, struct error *err) {
    *ns = (struct native_screen){.open = open, .ctx = ctx, .q = q};
    *taken = false;
    platform_mutex_init(&ns->lock);
    platform_cond_init(&ns->cond);
    if (platform_thread_start(native_run, ns, 0, "fzt pane", &ns->thread, err) != status_ok) {
        platform_cond_finish(&ns->cond);
        platform_mutex_finish(&ns->lock);
        return status_failed;
    }
    platform_mutex_lock(&ns->lock);
    while (!ns->opened) platform_cond_wait(&ns->cond, &ns->lock);
    platform_mutex_unlock(&ns->lock);
    if (ns->taken) {
        *taken = true;
        return status_ok;
    }
    platform_thread_join(ns->thread);
    platform_cond_finish(&ns->cond);
    platform_mutex_finish(&ns->lock);
    if (ns->st != status_ok) {
        *err = ns->err;
        return status_failed;
    }
    return status_ok;
}

// The menu draws no more: its reader stops and the pane is hung up and freed.
static void native_stop(struct native_screen *ns) {
    platform_mutex_lock(&ns->lock);
    ns->done = true;
    platform_cond_broadcast(&ns->cond);
    platform_mutex_unlock(&ns->lock);
    // Wakes the pane's reader, a thread of this app.
    tui_event_wake();
    platform_thread_join(ns->thread);
    platform_cond_finish(&ns->cond);
    platform_mutex_finish(&ns->lock);
}

// ---- the entry points

static bool take_once(void *self, struct fzt_terminal_pick *pick) {
    struct fzt_terminal_pick *ended = self;
    fzt_terminal_pick_drop(ended);
    *ended = *pick;
    *pick = (struct fzt_terminal_pick){0};
    return true;
}

struct loop_app {
    const struct fzt_terminal_app *app;
    struct fzt_live *live;
};

static bool take_for_app(void *self, struct fzt_terminal_pick *pick) {
    struct loop_app *a = self;
    a->app->on_pick(a->app->self, pick, a->live);
    return false;
}

// The menu on a native pane taken for it: drawn as cells, its keys typed events.
STATUS static enum status run_native(struct native_screen *ns, struct platform_queue *q, struct fzt_items *items,
                                     struct fzt_config *cfg, str engine_version, const struct fzt_terminal_app *app,
                                     struct fzt_terminal_pick *out, struct error *err) {
    struct tui_terminal terminal;
    struct tui_viewport full = {.kind = tui_viewport_fullscreen};
    enum status st = tui_terminal_init(&terminal, alloc_heap(), tui_native_backend(ns->pane), full, err);
    if (st != status_ok) {
        native_stop(ns);
        fzt_items_drop(items);
        fzt_config_drop(cfg);
        return st;
    }
    struct screen_io io = {.native = &terminal};
    struct fzt_live live = {.queue = q};
    struct loop_app la = {.app = app, .live = &live};
    struct pick_sink sink = app ? (struct pick_sink){&la, take_for_app} : (struct pick_sink){out, take_once};
    if (app != nullptr && app->setup != nullptr) app->setup(app->self, &live);
    st = session_loop(&io, q, items, cfg, engine_version, app ? &live : nullptr, sink, err);
    tui_terminal_drop(&terminal);
    native_stop(ns);
    return st;
}

enum status fzt_terminal_run_pane(fzt_pane_open open, void *ctx, struct fzt_items *items, struct fzt_config *cfg,
                                  str engine_version, const struct fzt_terminal_app *app,
                                  struct fzt_terminal_pick *out, bool *taken, struct error *err) {
    // The pick starts empty, as fzt_terminal_run's: a pick that ends the menu replaces it.
    if (out != nullptr) *out = (struct fzt_terminal_pick){0};
    struct platform_queue *q = ev_queue();
    struct native_screen ns;
    enum status st = native_start(&ns, open, ctx, q, taken, err);
    if (st == status_ok && *taken) {
        st = run_native(&ns, q, items, cfg, engine_version, app, out, err);
    }
    platform_queue_unref(q);
    return st;
}

// The world's pane, on the World of the app's thread in the one process.
STATUS static enum status world_pane_open(void *ctx, struct tui_native **out, bool *taken, struct error *err) {
    return tui_native_in(alloc_heap(), ctx, out, taken, err);
}

STATUS static enum status run_own(struct fzt_items *items, struct fzt_config *cfg, str engine_version,
                                  const struct fzt_terminal_app *app, struct fzt_terminal_pick *out,
                                  struct error *err) {
    struct lang_world *world = nullptr;
    if (native_wanted(&world)) {
        bool taken = false;
        enum status st = fzt_terminal_run_pane(world_pane_open, world, items, cfg, engine_version, app, out, &taken, err);
        if (st != status_ok && !taken) {
            fzt_items_drop(items);
            fzt_config_drop(cfg);
        }
        if (st != status_ok || taken) return st;
    }
    struct platform_queue *q = ev_queue();
    struct own_screen o;
    if (own_start(&o, q, err) != status_ok) {
        platform_queue_unref(q);
        fzt_items_drop(items);
        fzt_config_drop(cfg);
        return status_failed;
    }
    struct screen_io io = {.own = true, .terminal = &o.terminal};
    struct fzt_live live = {.queue = q};
    struct loop_app la = {.app = app, .live = &live};
    struct pick_sink sink = app ? (struct pick_sink){&la, take_for_app} : (struct pick_sink){out, take_once};
    if (app != nullptr && app->setup != nullptr) app->setup(app->self, &live);
    enum status st = session_loop(&io, q, items, cfg, engine_version, app ? &live : nullptr, sink, err);
    own_stop(&o);
    platform_queue_unref(q);
    return st;
}

enum status fzt_terminal_run(struct fzt_items *items, struct fzt_config *cfg, str engine_version,
                             struct fzt_terminal_pick *out, struct error *err) {
    *out = (struct fzt_terminal_pick){0};
    return run_own(items, cfg, engine_version, nullptr, out, err);
}

enum status fzt_terminal_run_loop(struct fzt_items *items, struct fzt_config *cfg, str engine_version,
                                  const struct fzt_terminal_app *app, struct error *err) {
    return run_own(items, cfg, engine_version, app, nullptr, err);
}

STATUS static enum status run_served(struct fzt_served *screen, struct fzt_items *items, struct fzt_config *cfg,
                                     str engine_version, const struct fzt_terminal_app *app,
                                     struct fzt_terminal_pick *out, struct error *err) {
    struct screen_io io = {.served = screen->out, .cols = screen->cols, .rows = screen->rows};
    struct buf on = {0}, off = {0};
    fzt_add(&on, STR(""));
    fzt_add(&off, STR(""));
    fzt_terminal_modes(&on, &off);
    enum status st = io_write(&io, fzt_str(&on), err);
    fzt_text_drop(&on);
    if (st != status_ok) {
        fzt_text_drop(&off);
        fzt_items_drop(items);
        fzt_config_drop(cfg);
        fzt_served_drop(screen);
        return st;
    }
    struct fzt_live live = {.queue = screen->queue};
    struct loop_app la = {.app = app, .live = &live};
    struct pick_sink sink = app ? (struct pick_sink){&la, take_for_app} : (struct pick_sink){out, take_once};
    if (app != nullptr && app->setup != nullptr) app->setup(app->self, &live);
    st = session_loop(&io, screen->queue, items, cfg, engine_version, app ? &live : nullptr, sink, err);
    struct error ignored;
    (void)io_write(&io, fzt_str(&off), &ignored);
    fzt_text_drop(&off);
    fzt_served_drop(screen);
    return st;
}

enum status fzt_terminal_run_on(struct fzt_served *screen, struct fzt_items *items, struct fzt_config *cfg,
                                str engine_version, struct fzt_terminal_pick *out, struct error *err) {
    *out = (struct fzt_terminal_pick){0};
    return run_served(screen, items, cfg, engine_version, nullptr, out, err);
}

enum status fzt_terminal_run_loop_on(struct fzt_served *screen, struct fzt_items *items, struct fzt_config *cfg,
                                     str engine_version, const struct fzt_terminal_app *app, struct error *err) {
    return run_served(screen, items, cfg, engine_version, app, nullptr, err);
}
