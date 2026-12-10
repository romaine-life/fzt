// The cell screen fzt draws on (the Rust's screen.rs; Go: render/canvas.go and render/ansi.go):
// the in-memory screen a headless session draws into, and its ANSI text, which the browser reads.
#include "internal.h"

#include <tui.h>

static void mem_set_content(void *self, int64_t x, int64_t y, str cluster, struct fzt_style style) {
    fzt_mem_screen_set_content(self, x, y, cluster, style);
}

static void mem_size(void *self, int64_t *w, int64_t *h) {
    const struct fzt_mem_screen *m = self;
    *w = m->w;
    *h = m->h;
}

static void mem_show_cursor(void *self, int64_t x, int64_t y) {
    struct fzt_mem_screen *m = self;
    m->cursor_x = x;
    m->cursor_y = y;
}

static void mem_hide_cursor(void *self) {
    struct fzt_mem_screen *m = self;
    m->cursor_x = -1;
    m->cursor_y = -1;
}

static int64_t clamp(int64_t v, int64_t lo, int64_t hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

void fzt_mem_screen_fit(int64_t *w, int64_t *h) {
    *w = clamp(*w, 1, 500);
    *h = clamp(*h, 1, 200);
}

void fzt_mem_screen_init(struct fzt_mem_screen *m, int64_t w, int64_t h) {
    fzt_mem_screen_fit(&w, &h);
    *m = (struct fzt_mem_screen){.w = w, .h = h};
    size_t n = (size_t)(m->w * m->h);
    m->cells = ALLOC_ZEROED(alloc_heap(), struct fzt_cell, n);
    for (size_t i = 0; i < n; i++) fzt_set(&m->cells[i].text, STR(" "));
}

void fzt_mem_screen_drop(struct fzt_mem_screen *m) {
    if (m->cells == nullptr) return;
    size_t n = (size_t)(m->w * m->h);
    for (size_t i = 0; i < n; i++) fzt_text_drop(&m->cells[i].text);
    ALLOC_DROP(alloc_heap(), m->cells, n);
    *m = (struct fzt_mem_screen){0};
}

struct fzt_canvas fzt_mem_screen_canvas(struct fzt_mem_screen *m) {
    return (struct fzt_canvas){
        .self = m,
        .set_content = mem_set_content,
        .size = mem_size,
        .show_cursor = mem_show_cursor,
        .hide_cursor = mem_hide_cursor,
    };
}

static struct fzt_cell *at(const struct fzt_mem_screen *m, int64_t x, int64_t y) {
    return &m->cells[y * m->w + x];
}

// Blanks cell (x, y) and whatever part of a wide cluster it shared.
static void clear_cell(struct fzt_mem_screen *m, int64_t x, int64_t y) {
    if (at(m, x, y)->text.len == 0 && x > 0) fzt_set(&at(m, x - 1, y)->text, STR(" "));
    if (x + 1 < m->w && at(m, x + 1, y)->text.len == 0) fzt_set(&at(m, x + 1, y)->text, STR(" "));
    fzt_set(&at(m, x, y)->text, STR(" "));
}

size_t fzt_mem_screen_cell(const struct fzt_mem_screen *m, int64_t x, int64_t y, str *text,
                           struct fzt_style *style) {
    if (x < 0 || x >= m->w || y < 0 || y >= m->h) {
        *text = STR(" ");
        *style = (struct fzt_style){0};
        return 1;
    }
    const struct fzt_cell *c = at(m, x, y);
    *style = c->style;
    if (c->text.len == 0) {
        *text = STR(" ");
        return 0;
    }
    *text = fzt_str(&c->text);
    return x + 1 < m->w && at(m, x + 1, y)->text.len == 0 ? 2 : 1;
}

void fzt_mem_screen_clear(struct fzt_mem_screen *m) {
    size_t n = (size_t)(m->w * m->h);
    for (size_t i = 0; i < n; i++) {
        fzt_set(&m->cells[i].text, STR(" "));
        m->cells[i].style = (struct fzt_style){0};
    }
}

// One wider than a column takes the next cell too, or becomes a space at the right edge; writing
// over either half of a wide cluster blanks the other half.
void fzt_mem_screen_set_content(struct fzt_mem_screen *m, int64_t x, int64_t y, str cluster,
                                struct fzt_style style) {
    if (x < 0 || x >= m->w || y < 0 || y >= m->h) return;
    bool wide = fzt_width(cluster) > 1;
    if (wide && x + 1 >= m->w) {
        cluster = STR(" ");
        wide = false;
    }
    clear_cell(m, x, y);
    fzt_set(&at(m, x, y)->text, cluster);
    at(m, x, y)->style = style;
    if (wide) {
        clear_cell(m, x + 1, y);
        fzt_set(&at(m, x + 1, y)->text, STR(""));
        at(m, x + 1, y)->style = style;
    }
}

// A line's text appended to out from start, its trailing spaces trimmed.
static void trim_line(struct buf *out, size_t start) {
    while (out->len > start && out->ptr[out->len - 1] == ' ') out->len--;
}

void fzt_mem_screen_snapshot(const struct fzt_mem_screen *m, struct buf *out) {
    for (int64_t y = 0; y < m->h; y++) {
        if (y > 0) fzt_add_byte(out, '\n');
        size_t start = out->len;
        for (int64_t x = 0; x < m->w; x++) fzt_add(out, fzt_str(&at(m, x, y)->text));
        trim_line(out, start);
    }
}

void fzt_mem_screen_styled_snapshot(const struct fzt_mem_screen *m, struct buf *out) {
    for (int64_t y = 0; y < m->h; y++) {
        if (y > 0) fzt_add_byte(out, '\n');
        size_t start = out->len;
        for (int64_t x = 0; x < m->w; x++) {
            const struct fzt_cell *c = at(m, x, y);
            if (c->text.len == 0) continue;
            bool hl = c->style.fg == FZT_GREEN && (c->style.attrs & FZT_BOLD) != 0;
            bool sel = c->style.bg == FZT_DARK_BLUE;
            if (hl && sel) {
                fzt_add(out, STR("[*]"));
            } else if (hl) {
                fzt_add(out, STR("[H]"));
            } else if (sel) {
                fzt_add(out, STR("[S]"));
            }
            fzt_add(out, fzt_str(&c->text));
        }
        trim_line(out, start);
    }
}

// A style as ix/tui's commands: a reset, the colours, then the attributes.
// A colour as ix/tui takes it; false for the terminal's default.
static bool term_color(fzt_color c, struct tui_color *out) {
    if (fzt_color_is_rgb(c)) {
        *out = tui_rgb((uint8_t)((c >> 16U) & 0xffU), (uint8_t)((c >> 8U) & 0xffU), (uint8_t)(c & 0xffU));
        return true;
    }
    uint8_t n;
    if (!fzt_color_index(c, &n)) return false;
    *out = tui_indexed(n);
    return true;
}

void fzt_style_commands(struct buf *out, struct fzt_style st) {
    static const struct {
        uint16_t bit;
        enum tui_attribute attr;
    } attrs[] = {
        {FZT_BOLD, tui_attr_bold},
        {FZT_DIM, tui_attr_dim},
        {FZT_ITALIC, tui_attr_italic},
        {FZT_UNDERLINE, tui_attr_underlined},
        {FZT_REVERSE, tui_attr_reverse},
        {FZT_STRIKETHROUGH, tui_attr_crossed_out},
        {FZT_BLINK, tui_attr_slow_blink},
    };
    // ix/tui's commands write to a buf with its allocator; out may be fzt's {0}.
    fzt_add(out, STR(""));
    // The reset leaves the default colours, so only the others are written.
    tui_cmd_set_attribute(out, tui_attr_reset);
    struct tui_color c;
    if (term_color(st.fg, &c)) tui_cmd_set_foreground(out, c);
    if (term_color(st.bg, &c)) tui_cmd_set_background(out, c);
    for (size_t i = 0; i < sizeof attrs / sizeof attrs[0]; i++) {
        if ((st.attrs & attrs[i].bit) != 0) tui_cmd_set_attribute(out, attrs[i].attr);
    }
}

void fzt_mem_screen_to_buffer(const struct fzt_mem_screen *m, struct tui_buffer *b) {
    static const struct {
        uint16_t bit;
        tui_modifier mod;
    } mods[] = {
        {FZT_BOLD, TUI_BOLD},           {FZT_DIM, TUI_DIM},         {FZT_ITALIC, TUI_ITALIC},
        {FZT_UNDERLINE, TUI_UNDERLINED}, {FZT_REVERSE, TUI_REVERSED}, {FZT_STRIKETHROUGH, TUI_CROSSED_OUT},
        {FZT_BLINK, TUI_SLOW_BLINK},
    };
    int64_t w = m->w < (int64_t)b->area.width ? m->w : (int64_t)b->area.width;
    int64_t h = m->h < (int64_t)b->area.height ? m->h : (int64_t)b->area.height;
    for (int64_t y = 0; y < h; y++) {
        for (int64_t x = 0; x < w; x++) {
            const struct fzt_cell *c = at(m, x, y);
            if (c->text.len == 0) continue; // a wide cluster's right half, which its left writes
            // The whole style, so a cell keeps nothing of what was drawn there before.
            struct tui_style s = tui_style_reset();
            struct tui_color colour;
            if (term_color(c->style.fg, &colour)) s.fg = colour;
            if (term_color(c->style.bg, &colour)) s.bg = colour;
            for (size_t i = 0; i < sizeof mods / sizeof mods[0]; i++) {
                if ((c->style.attrs & mods[i].bit) != 0) s = tui_style_add(s, mods[i].mod);
            }
            tui_buffer_set_string(b, (uint16_t)(b->area.x + x), (uint16_t)(b->area.y + y), fzt_str(&c->text), s);
        }
    }
}

void fzt_mem_screen_to_ansi(const struct fzt_mem_screen *m, struct buf *out) {
    // ix/tui's commands write to a buf with its allocator; out may be fzt's {0}.
    fzt_add(out, STR(""));
    for (int64_t y = 0; y < m->h; y++) {
        bool have_last = false;
        struct fzt_style last = {0};
        for (int64_t x = 0; x < m->w; x++) {
            const struct fzt_cell *c = at(m, x, y);
            if (c->text.len == 0) continue;
            if (!have_last || !fzt_style_eq(last, c->style)) {
                fzt_style_commands(out, c->style);
                last = c->style;
                have_last = true;
            }
            fzt_add(out, fzt_str(&c->text));
        }
        tui_cmd_set_attribute(out, tui_attr_reset);
        if (y < m->h - 1) fzt_add_byte(out, '\n');
    }
}
