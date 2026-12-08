# fzt

> A library of [ix](https://forgejo.romaine.life/ix/ix), in C: ix is its first consumer, and what
> ix needs decides a change here.

fzt (fuzzy tiered) is the world's menu: tiered fuzzy scoring, a tree of folders searched by depth
and by ancestor, the keys that move through it, the `:` palette, the `/` pop-up that lists what
each key does, and the renderer that draws it onto a cell screen. It is ported to C from its Rust
(the Rust lives in this repository's history) for the C world (ORD-129, ORD-180). The Rust was a
conversion of the Go fzt, and its rules are kept: a name match outranks a description match, which
outranks an ancestor match, and equal scores go to the shallower row and then to the menu's order.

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
the version the caller hands in (Ammon's `--stamp`). fzt doesn't read it from git.

| Part | What it gives |
| --- | --- |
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
- **libyaml reads the menu** (vendored, `outside.pin`), so a bad menu's error wording is libyaml's,
  not yaml-rust2's. The tests check that a bad menu fails, and the host's `loading menu: ` prefix,
  not libyaml's words.
- **Case mapping** uses the house's simple case tables, not Go's full ones.
- **The ancestor walk** is bounded by a step count, not by a set of rows already seen.

The full-screen terminal loop (the Rust's `terminal.rs` and `vt.rs`) is ported onto ix/tui once
ix/tui has C (ORD-155).

## Pieces

- `include/fzt.h`: the interface.
- `src/`: the library, a file per Rust module (`scorer.c` from `scorer.rs`, `draw.c` from
  `draw.rs`, and so on); `internal.h` is what they share. OS calls go through ix/platform
  (`provider.c`).
- `test/`: the Rust's tests, ported: `engine_test.c` (the inline tests of the engine's modules),
  `screen_test.c`, `draw_test.c` (`tests/draw.rs` and a drawn menu), `host_test.c`, `fill_test.c`
  (`tests/fill.rs`) and `provider_test.c` (`tests/provider.rs`, all but
  `dir_provider_follows_links`, as ix/platform makes no symbolic links).
- `outside.pin`: libyaml 0.2.5, pinned by URL and SHA-256 (kb c-world-outside-code), until the
  world's list of outside libraries takes it (ORD-154).
- `prefix`: the prefix every non-static name carries, `fzt_` (and `FZT_` for macros).
- `uses`: the components it uses: ix/base, ix/decl, ix/platform and ix/uniseg.

## Build and test

With Ammon and its pinned toolchain (romaine-life/ammon), beside checkouts of what `uses` names
and ix/logline (ix/platform's headers read it):

    ammon . --name fzt --with base=<ix/base> --with decl=<ix/decl> --with platform=<ix/platform> --with logline=<ix/logline> --with uniseg=<ix/uniseg>

The tests run under ASan and UBSan, and a test that leaks fails.

## Licence

MIT, as `LICENSE` says.
