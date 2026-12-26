// What fzt's sources share and don't export.
#ifndef FZT_INTERNAL_H
#define FZT_INTERNAL_H

#include "fzt.h"

#include <stdckdint.h>
#include <tui_event.h>
#include <tui_native.h>
#include <uniseg.h>

#include "base/codec.h"
#include "base/dates.h"
#include "base/utf16.h"
#include "base/utf8.h"

// Stable sort of n elements of size bytes by less (a merge sort: the Rust's sort_by is stable).
void fzt_stable_sort(void *items, size_t n, size_t size, bool (*less)(const void *a, const void *b, void *ctx),
                     void *ctx);

// One character's lower or upper case from ix/uniseg (Rust's char::to_lowercase or
// to_uppercase), in scratch (set up with buf_init), which the result points into. c is the bytes of
// one character; anything else (an invalid byte) cases as U+FFFD. One character may case to more
// than one: İ lowers to i and U+0307, ß uppers to SS.
str fzt_case_of(struct buf *scratch, str c, bool upper);

// Leaves every folder gone into: no level is left.
void fzt_scopes_clear(struct fzt_scopes *scope);

// Go's strconv.FormatFloat(f, 'g', -1, 64), as yaml.v3 writes a float (appended).
void fzt_format_float(struct buf *out, double f);
// A decimal float, all of s or nothing (number.c).
bool fzt_parse_decimal(str s, double *f);

// When the menu service was last asked about config_dir's menu, in unix seconds, from fzt's save:
// 0 when never, or when the save can't be had (synced.c).
int64_t fzt_sync_checked(str config_dir);
// Keeps at as that time; nothing when the save can't be had.
void fzt_sync_record(str config_dir, int64_t at);

// The `/` pop-up's half of key handling (keys.c).
bool fzt_opens_key_popup(const struct fzt_state *s, enum fzt_key key, uint32_t ch);
struct fzt_result fzt_handle_key_popup(struct fzt_state *s, enum fzt_key key, uint32_t ch, bool shift,
                                       const struct fzt_config *cfg, const struct fzt_ints *sc);
// Tab (1) or Shift+Tab (-1) in a search: complete, then step through the ranking.
void fzt_tab_step(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc, int64_t dir);

// A key while renaming or editing a property: it goes to the text (edit.c).
void fzt_handle_rename_key(struct fzt_state *s, enum fzt_key key, uint32_t ch);

// A row picked: its item as the row shows it (depth 0 when flat).
struct fzt_result fzt_select_row(const struct fzt_context *ctx, struct fzt_row row, const struct fzt_config *cfg);

// The rows the command panel takes: none while cfg doesn't show it from the start and nothing was said on it.
int64_t fzt_panel_rows(const struct fzt_state *s, const struct fzt_config *cfg);

// Scrolls a context the way drawing it does: visible rows in space rows.
void fzt_scroll(struct fzt_context *ctx, size_t visible, int64_t space);
// What Tab would complete the query (query, as text) with: the rest of the top match's name when
// it starts with the query, case folded; set in out, false when there is none.
bool fzt_name_ghost(const struct fzt_context *ctx, str query, struct buf *out);
// Whether query, all of which name has in its order, is name or its beginning.
enum fzt_typed fzt_typed_of(str name, str query);
// Whether a row that a tiered search in folder parent (-1: the top) looks through has a name that typed is, or begins.
bool fzt_name_starts(const struct fzt_state *s, const struct fzt_config *cfg, int64_t parent, str typed);

// --- Sizes in counter files, overflow-checked (the counter's rule, kb c-world-zones-and-rules). No real
// input reaches an overflow, so one is a fault.

static inline size_t fzt_size_add(size_t a, size_t b) {
    size_t r;
    if (ckd_add(&r, a, b)) fault("fzt: a size past SIZE_MAX");
    return r;
}

static inline size_t fzt_size_sub(size_t a, size_t b) {
    size_t r;
    if (ckd_sub(&r, a, b)) fault("fzt: a size below zero");
    return r;
}

// s from byte at on.
static inline str fzt_str_tail(str s, size_t at) {
    return str_slice(s, at, fzt_size_sub(s.len, at));
}

// A style as ix/tui's commands, appended: a reset, the colours, then the attributes (screen.c).
void fzt_style_commands(struct buf *out, struct fzt_style st);
// w and h as a screen holds them: 1 to 500 columns and 1 to 200 rows.
void fzt_mem_screen_fit(int64_t *w, int64_t *h);
// m's cells written into b from its top left, as far as both reach: each cluster in its style, a
// wide one over its two cells (a native pane's frame, drawn through ix/tui).
void fzt_mem_screen_to_buffer(const struct fzt_mem_screen *m, struct tui_buffer *b);

// The terminal loop's halves (terminal.c), for its tests.

// Opens a native pane for the menu, on the thread that will read it: *taken when the world took it
// (*out then the pane's), false when it refused or there is no world.
typedef enum status (*fzt_pane_open)(void *ctx, struct tui_native **out, bool *taken, struct error *err);
// fzt_terminal_run (app null, the pick in out) or fzt_terminal_run_loop on the native pane open
// opens. *taken false (items and cfg left as they were) when there is none to run on.
STATUS enum status fzt_terminal_run_pane(fzt_pane_open open, void *ctx, struct fzt_items *items, struct fzt_config *cfg,
                                         str engine_version, const struct fzt_terminal_app *app,
                                         struct fzt_terminal_pick *out, bool *taken, struct error *err);

// A key as the engine takes it.
struct fzt_terminal_key {
    enum fzt_key key;
    uint32_t ch;
    bool shift;
};

// A terminal's key event as the engine takes it, as tcell hands keys over: Ctrl and a letter is
// its Ctrl key (Ctrl+H Backspace, Ctrl+I Tab, Ctrl+M Enter), a shifted character comes without its
// Shift, Shift+Tab is Backtab. False for a key's release.
bool fzt_terminal_engine_key(struct tui_key_event ev, struct fzt_terminal_key *out);
// The pick an action ends the menu with, if it ends it.
bool fzt_terminal_ending_pick(str action, const struct fzt_result *r, struct fzt_terminal_pick *out);
// An input leaf's prompt result as its pick: the selection, a tab, the text.
bool fzt_terminal_input_pick(str pending, const struct fzt_item *item, str action, struct fzt_terminal_pick *out);
// What the loop hands the engine for something a terminal sent: a key, a left click on a cell, or
// the wheel turned up or down (which move as Up and Down do).
enum fzt_terminal_input_kind : uint8_t {
    fzt_terminal_input_key,
    fzt_terminal_input_click,
    fzt_terminal_input_wheel_up,
    fzt_terminal_input_wheel_down,
};

struct fzt_terminal_input {
    int64_t col, row;
    struct fzt_terminal_key key;
    enum fzt_terminal_input_kind kind;
};

struct fzt_terminal_inputs {
    struct fzt_terminal_input *items;
    size_t len;
    size_t cap;
};

// What bytes a terminal sent hand the engine, as the loop hands it over, appended to out. True when
// a lone Escape is left waiting for the rest of a sequence; with wait_over the wait has ended, and
// what waited is read as it stands.
bool fzt_terminal_scan(str bytes, bool wait_over, struct fzt_terminal_inputs *out);
// What a terminal is asked for while the menu is up, and what puts it back, appended.
void fzt_terminal_modes(struct buf *on, struct buf *off);

#endif
