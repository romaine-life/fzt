# fzt

> A library of [ix](https://forgejo.romaine.life/ix/ix), in C: ix is its first consumer, and what
> ix needs decides a change here.

fzt (fuzzy tiered) is the world's menu: tiered fuzzy scoring, a tree of folders searched by depth
and by ancestor, the keys that move through it, the `:` palette, the `/` pop-up that lists what
each key does, and the renderer that draws it onto a cell screen. It is ported to C from its Rust
(the Rust lives in this repository's history) for the C world (ORD-129, ORD-180). The Rust was a
conversion of the Go fzt, and its rules are kept: a name match outranks a description match, which
outranks an ancestor match, and equal scores go to the shallower row and then to the menu's order.
Before all that comes a name typed in full, then one that begins with what was typed (2026-12-24).

## Use

Everything is in `include/fzt.h`. Text is ix/base's `str`, and owned text is `struct buf`.

An app that draws the menu itself opens a host session, sends keys and reads back frames:

```c
#include "fzt.h"

struct fzt_host_options opts = {.width = 60, .height = 20, .border = true};
struct fzt_host h;
struct fzt_host_frame f = {0};
struct error err;
if (fzt_host_open(&h, STR("- {name: radio, action: r}\n"), &opts, STR(FZT_VERSION), &f, &err) != status_ok) {
    // error_text(&err): "loading menu: ..."
}
struct fzt_key_event ev = {0};
fzt_set(&ev.key, STR("enter"));
if (fzt_host_key(&h, &ev, &f, &err) == status_ok && f.has_result) {
    // f.result.kind "select", f.result.action "r"
}
fzt_text_drop(&ev.key);
fzt_host_frame_drop(&f);
fzt_host_drop(&h);
```

`FZT_VERSION` above stands for the caller's own build stamp: the `:` palette's `version` row names
the version the caller hands in (a release's stamp). fzt doesn't read it from git.

| Part | What it gives |
| --- | --- |
| `fzt_terminal_*`, `struct fzt_live`, `fzt_served_*` | the menu full screen on this process's terminal, a native pane or a served one (its frames as bytes or as cells, its input as bytes or typed events), one pick or a loop the app changes from any thread |
| `fzt_host_*` | a menu opened from YAML, with keys, clicks, resizes and prompts in, and frames and picks out. `fzt_host_frame_json` writes a frame in the JSON shapes fzt.dll answered with |
| `fzt_session_*` | the headless session: the menu drawn into an in-memory screen, answered as ANSI text and cells |
| `fzt_mem_screen_*`, `struct fzt_canvas` | the cell screen fzt draws on, and its ANSI text |
| `fzt_draw_*` | the renderer: the tree view, its prompt bar, borders, title and the `/` pop-up |
| `fzt_state_new`, `fzt_handle_unified_key`, `fzt_filter_items` and the rest | the engine: tree state, scoring, filtering and keys |
| `struct fzt_provider`, `struct fzt_dir_provider` | folders loaded as they are entered, the filesystem's included |
| `fzt_load_yaml`, `fzt_serialize_tree` | a menu in fzt's YAML tree format, read and written back |

Each list is `{items, len, cap}`, and each `_drop` gives back what a value owns. A call that fills an
out-parameter replaces what it held.

Where the C differs from the Rust:

- **The version** is handed in by the caller, from its build's stamp, not read from git while
  building. `tests/version.rs` went with it.
- **libyaml reads the menu** (vendored, pinned on the world's list), so a bad menu's error wording is libyaml's,
  not yaml-rust2's. The tests check that a bad menu fails, and the host's `loading menu: ` prefix,
  not libyaml's words.
- **Case mapping** uses the house's simple case tables, not Go's full ones.
- **The ancestor walk** is bounded by a step count, not by a set of rows already seen.
- **The terminal loop** (`terminal.rs`) draws and reads through ix/tui, and `vt.rs`, the Rust's
  port of tcell's input processor, went with it: what a terminal sends is read by ix/tui's parser
  (crossterm's). So the terminal is asked for kitty's keyboard protocol, the one that parser reads,
  for Shift+Enter and Shift+Backspace, not also xterm's modifyOtherKeys and win32-input-mode; its
  mouse modes are crossterm's, which report motion too (the loop ignores it); application keypad
  mode isn't asked for (the parser reads both forms of the cursor keys). Colours 0 to 15 are written
  by number (`38;5;n`), as ix/tui writes every palette colour, not by their classic codes. A paste
  arrives whole and is typed as one line: its line breaks and other controls are a space between
  words, never the Enter tcell made of them.
- **A native pane** (new with the C, ORD-732; kb c-world-native-panes-now): where the world runs
  fzt in a native pane, on an app's thread in the one process (the thread's World opens a pane
  channel; a process of its own never asks for one, ORD-565), `fzt_terminal_run` and
  `fzt_terminal_run_loop` draw the menu's cells there through ix/tui's native backend and take the
  pane's keys, clicks and size as typed events; a pane the world ends cancels the menu. A refused
  pane, or none, leaves the menu on the process's own terminal as before.
- **The screen's ANSI text** (`fzt_mem_screen_to_ansi`, MemScreen.ToANSI) is written with ix/tui's
  commands, as the terminal loop draws: a style is a reset, its colours (none for the default),
  then its attributes, each its own sequence, with palette colours by number, where the Rust wrote
  one combined SGR sequence. It reads the same.
- **The heartbeat** is gone: the Rust's loop also woke every 200 ms; the C wakes only for an event,
  a title's flash ending or the sync countdown (ORD-166).
- **The loop's background loads** (the searched folders, the menu check) are waited for as the menu
  ends, since the provider and the app's frontend aren't the loop's to keep alive; each is joined
  as soon as its answer arrives. A load for a menu that a reload or another shown menu has replaced
  is dropped as it arrives.

## Pieces

- `include/fzt.h`: the interface; `include/fzt_tcell.h`, fzt's key from a tcell key (`src/tcell.c`), for an
  app that reads its keys as ix/tcell-types' and hands them to a session.
- `src/`: the library, a file per Rust module (`scorer.c` from `scorer.rs`, `draw.c` from
  `draw.rs`, and so on); `internal.h` is what they share. OS calls go through ix/platform
  (`provider.c`).
- `test/`: the Rust's tests, ported: `engine_test.c` (the inline tests of the engine's modules),
  `screen_test.c`, `draw_test.c` (`tests/draw.rs` and a drawn menu), `host_test.c`, `fill_test.c`
  (`tests/fill.rs`), `provider_test.c` (`tests/provider.rs`; `dir_provider_follows_links`' file links
  are skipped where Windows refuses them, its folder link, a junction there, made everywhere) and
  `terminal_test.c` (`terminal.rs`'s tests, but `the_console_gets_whole_characters`, whose writer
  ix/platform has; `vt.rs`'s, from what a terminal sends to what the engine gets, through ix/tui's
  parser, with kitty's protocol for the three `the_three_keyboard_protocols_carry_shift` read; a
  served menu driven end to end; and a menu in a native pane on an in-process World whose core is
  the test's, its cells read back from the frames it published).
- `uses`: what fzt builds with: ix/base, ix/decl, ix/language (a native pane's World),
  ix/logline (ix/platform's header reads it), ix/platform, ix/tcell-types, ix/tui and ix/uniseg, and libyaml, which the world's list of outside code (ix/ix
  `release/outside.pin`, kb c-world-outside-code) pins.
- `prefix`: the prefix every non-static name carries, `fzt_` (and `FZT_` for macros).

## Build and test

In a session in ix, ix's `build` tool checks this part, builds it and runs its tests from the session's files; outside ix
`genesis part ix/fzt:<branch>` does, from a pushed branch. `pull-request land` hands the branch in: nobody merges.

The tests run under ASan and UBSan, and a test that leaks fails.

## Licence

MIT, as `LICENSE` says.
