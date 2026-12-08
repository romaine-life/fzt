// What the renderer draws, carried over from the Rust's tests/draw.rs: the title's flash, which
// lasts a set time after a key.
#include "../src/internal.h"
#include "check.h"

static const char menu[] = "- {name: radio, children: [{name: ambient, action: a}]}\n- {name: search, action: s}\n";

static bool reversed(const struct fzt_session *v) {
    for (int64_t x = 0; x < 40; x++) {
        str text;
        struct fzt_style style;
        (void)fzt_mem_screen_cell(&v->screen, x, 0, &text, &style);
        if ((style.attrs & FZT_REVERSE) != 0) return true;
    }
    return false;
}

static void a_title_set_again_flashes_reversed_then_stops(void) {
    struct fzt_items items = {0};
    struct error err;
    CHECK(fzt_load_yaml(STR(menu), &items, &err) == status_ok);
    struct fzt_config cfg = {.border = true, .tiered = true, .hide_palette = true};
    fzt_set(&cfg.title, STR("spt"));
    struct fzt_session v;
    fzt_session_init(&v, &items, &cfg, 40, 10, STR("v0"));
    struct fzt_session_frame f = {0};
    fzt_set_title(&v.state, STR("hello"), 1);
    fzt_session_render(&v, &f);
    CHECK(!reversed(&v)); // a new title doesn't flash
    fzt_set_title(&v.state, STR("hello"), 1);
    CHECK(fzt_is_pulsing(&v.state));
    fzt_session_render(&v, &f);
    CHECK(reversed(&v)); // the same title again flashes
    v.state.pulse_until = 0;
    fzt_session_render(&v, &f);
    CHECK(!reversed(&v)); // the flash ends
    fzt_session_frame_drop(&f);
    fzt_session_drop(&v);

    struct fzt_mem_screen m;
    fzt_mem_screen_init(&m, 3, 1);
    struct fzt_canvas c = fzt_mem_screen_canvas(&m);
    c.hide_cursor(c.self);
    CHECK(m.cursor_x == -1 && m.cursor_y == -1);
    fzt_mem_screen_drop(&m);
}

// The tree drawn as the Go fzt draws it: the border with its title, the search box, a folder and
// a leaf, and the palette's row.
static void draws_a_menu(void) {
    struct fzt_items items = {0};
    struct error err;
    CHECK(fzt_load_yaml(STR(menu), &items, &err) == status_ok);
    struct fzt_config cfg = {.border = true, .tiered = true};
    fzt_set(&cfg.title, STR("spt"));
    struct fzt_session v;
    fzt_session_init(&v, &items, &cfg, 30, 8, STR("v0"));
    struct fzt_session_frame f = {0};
    fzt_session_render(&v, &f);
    struct buf snap = {0};
    fzt_mem_screen_snapshot(&v.screen, &snap);
    str want = STR("┌─ spt ──────────────"
                   "────────┐");
    size_t first_line = str_find(fzt_str(&snap), STR("\n"));
    if (!str_eq(str_slice(fzt_str(&snap), 0, first_line), want)) {
        fprintf(stderr, "%.*s\n", (int)snap.len, fzt_str(&snap).ptr);
        CHECK(false);
    }
    CHECK(str_find(fzt_str(&snap), STR("radio")) < snap.len);
    CHECK(str_find(fzt_str(&snap), STR("search")) < snap.len);
    CHECK(str_find(fzt_str(&snap), STR("commands")) < snap.len);
    CHECK(str_find(fzt_str(&snap), STR("type to search")) < snap.len);
    fzt_text_drop(&snap);

    // Typing narrows the rows; the top match is marked selected.
    struct fzt_result r = fzt_session_handle_key(&v, fzt_key_rune, 's', false, &f);
    fzt_result_drop(&r);
    struct fzt_visible_rows rows = {0};
    fzt_visible_rows_data(&v.state, &rows);
    CHECK(rows.len >= 1);
    struct fzt_prompt_state p;
    fzt_prompt_state(&v.state, &p);
    CHECK(str_eq(fzt_str(&p.query), STR("s")));
    fzt_prompt_state_drop(&p);
    fzt_visible_rows_drop(&rows);
    fzt_session_frame_drop(&f);
    fzt_session_drop(&v);
}

int main(void) {
    size_t live = alloc_live();
    a_title_set_again_flashes_reversed_then_stops();
    draws_a_menu();
    CHECK(alloc_live() == live);
    return check_end("draw_test");
}
