// What fzt's sources share and don't export.
#ifndef FZT_INTERNAL_H
#define FZT_INTERNAL_H

#include "fzt.h"

#include <tui_event.h>
#include <uniseg.h>

// Stable sort of n elements of size bytes by less (a merge sort: the Rust's sort_by is stable).
void fzt_stable_sort(void *items, size_t n, size_t size, bool (*less)(const void *a, const void *b, void *ctx),
                     void *ctx);

// xterm's 256 colours as tcell has them.
struct fzt_rgb fzt_xterm_rgb(uint8_t n);
// Go's strconv.FormatFloat(f, 'g', -1, 64), as yaml.v3 writes a float (appended).
void fzt_format_float(struct buf *out, double f);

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

// Scrolls a context the way drawing it does: visible rows in space rows.
void fzt_scroll(struct fzt_context *ctx, size_t visible, int64_t space);
// What Tab would complete the query (query, as text) with: the rest of the top match's name when
// it starts with the query, case folded; set in out, false when there is none.
bool fzt_name_ghost(const struct fzt_context *ctx, str query, struct buf *out);

// The terminal loop's halves (terminal.c), for its tests.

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
// What a terminal is asked for while the menu is up, and what puts it back, appended.
void fzt_terminal_modes(struct buf *on, struct buf *off);

#endif
