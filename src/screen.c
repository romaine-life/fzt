// The cell screen fzt draws on (the Rust's screen.rs; Go: render/canvas.go and render/ansi.go):
// the in-memory screen a headless session draws into, and its ANSI text, which the browser reads.
#include "internal.h"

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

void fzt_mem_screen_init(struct fzt_mem_screen *m, int64_t w, int64_t h) {
    *m = (struct fzt_mem_screen){.w = clamp(w, 1, 500), .h = clamp(h, 1, 200)};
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

static void color_sgr(struct buf *out, fzt_color c, bool fg) {
    if (c == FZT_COLOR_DEFAULT) return;
    if (fzt_color_is_rgb(c)) {
        fzt_addf(out, ";%d;2;%u;%u;%u", fg ? 38 : 48, (unsigned)(uint8_t)(c >> 16U), (unsigned)(uint8_t)(c >> 8U),
                 (unsigned)(uint8_t)c);
        return;
    }
    uint8_t idx = 0;
    (void)fzt_color_index(c, &idx);
    if (idx <= 7) {
        fzt_addf(out, ";%u", (fg ? 30U : 40U) + idx);
    } else if (idx <= 15) {
        fzt_addf(out, ";%u", (fg ? 90U : 100U) + idx - 8U);
    } else {
        fzt_addf(out, ";%d;5;%u", fg ? 38 : 48, (unsigned)idx);
    }
}

// A whole SGR sequence for a style: a reset, then its attributes and colours.
static void sgr(struct buf *out, struct fzt_style st) {
    static const struct {
        uint16_t bit;
        char code;
    } attrs[] = {{FZT_BOLD, '1'},    {FZT_DIM, '2'},     {FZT_ITALIC, '3'},
                 {FZT_UNDERLINE, '4'}, {FZT_REVERSE, '7'}, {FZT_STRIKETHROUGH, '9'}};
    fzt_add(out, STR("\x1b[0"));
    for (size_t i = 0; i < sizeof attrs / sizeof attrs[0]; i++) {
        if ((st.attrs & attrs[i].bit) != 0) {
            fzt_add_byte(out, ';');
            fzt_add_byte(out, attrs[i].code);
        }
    }
    color_sgr(out, st.fg, true);
    color_sgr(out, st.bg, false);
    fzt_add_byte(out, 'm');
}

void fzt_mem_screen_to_ansi(const struct fzt_mem_screen *m, struct buf *out) {
    for (int64_t y = 0; y < m->h; y++) {
        bool have_last = false;
        struct fzt_style last = {0};
        for (int64_t x = 0; x < m->w; x++) {
            const struct fzt_cell *c = at(m, x, y);
            if (c->text.len == 0) continue;
            if (!have_last || !fzt_style_eq(last, c->style)) {
                sgr(out, c->style);
                last = c->style;
                have_last = true;
            }
            fzt_add(out, fzt_str(&c->text));
        }
        fzt_add(out, STR("\x1b[0m"));
        if (y < m->h - 1) fzt_add_byte(out, '\n');
    }
}
