// The cell screen's tests, carried over from the Rust's screen.rs, and the `:` palette's tree.
#include "../src/internal.h"
#include "check.h"

#include <tui.h>

static bool snapshot_is(const struct fzt_mem_screen *m, const char *want) {
    struct buf out = {0};
    fzt_mem_screen_snapshot(m, &out);
    bool ok = str_eq(fzt_str(&out), str_from(want));
    if (!ok) fprintf(stderr, "snapshot: [%.*s], want [%s]\n", (int)out.len, fzt_str(&out).ptr, want);
    fzt_text_drop(&out);
    return ok;
}

static size_t width_at(const struct fzt_mem_screen *m, int64_t x) {
    str text;
    struct fzt_style style;
    return fzt_mem_screen_cell(m, x, 0, &text, &style);
}

static void a_wide_cluster_takes_two_cells_and_is_written_once(void) {
    struct fzt_mem_screen m;
    fzt_mem_screen_init(&m, 6, 1);
    fzt_mem_screen_set_content(&m, 0, 0, STR("a"), (struct fzt_style){0});
    fzt_mem_screen_set_content(&m, 1, 0, STR("🎵"), (struct fzt_style){.fg = FZT_YELLOW, .attrs = FZT_BOLD});
    fzt_mem_screen_set_content(&m, 3, 0, STR("b"), (struct fzt_style){.bg = FZT_PROMPT_SURFACE_BG});
    CHECK(snapshot_is(&m, "a🎵b"));
    CHECK(width_at(&m, 1) == 2);
    CHECK(width_at(&m, 2) == 0);
    struct buf ansi = {0};
    fzt_mem_screen_to_ansi(&m, &ansi);
    // A style's codes where the style changes (the wide cluster's second cell writes nothing), and a
    // reset at the line's end; the codes are ix/tui's.
    struct buf want = {0};
    fzt_add(&want, STR(""));
    fzt_style_commands(&want, (struct fzt_style){0});
    fzt_add(&want, STR("a"));
    fzt_style_commands(&want, (struct fzt_style){.fg = FZT_YELLOW, .attrs = FZT_BOLD});
    fzt_add(&want, STR("🎵"));
    fzt_style_commands(&want, (struct fzt_style){.bg = FZT_PROMPT_SURFACE_BG});
    fzt_add(&want, STR("b"));
    fzt_style_commands(&want, (struct fzt_style){0});
    fzt_add(&want, STR("  "));
    tui_cmd_set_attribute(&want, tui_attr_reset);
    CHECK(str_eq(fzt_str(&ansi), fzt_str(&want)));
    fzt_text_drop(&want);
    fzt_text_drop(&ansi);
    fzt_mem_screen_drop(&m);
}

static void writing_over_half_a_wide_cluster_blanks_the_other_half(void) {
    struct fzt_mem_screen m;
    fzt_mem_screen_init(&m, 4, 1);
    fzt_mem_screen_set_content(&m, 0, 0, STR("🎵"), (struct fzt_style){0});
    fzt_mem_screen_set_content(&m, 1, 0, STR("x"), (struct fzt_style){0});
    CHECK(snapshot_is(&m, " x"));
    fzt_mem_screen_set_content(&m, 3, 0, STR("🎵"), (struct fzt_style){0});
    CHECK(snapshot_is(&m, " x"));
    fzt_mem_screen_drop(&m);
}

int main(void) {
    size_t live = alloc_live();
    a_wide_cluster_takes_two_cells_and_is_written_once();
    writing_over_half_a_wide_cluster_blanks_the_other_half();
    CHECK(alloc_live() == live);
    return check_end("screen_test");
}
