// Colours and styles as fzt draws with them, in tcell's numbering.
#include "internal.h"

fzt_color fzt_palette_index(int64_t i) {
    return (fzt_color)((uint64_t)i | FZT_COLOR_VALID);
}

bool fzt_color_is_rgb(fzt_color c) {
    return (c & FZT_COLOR_IS_RGB) != 0;
}

bool fzt_color_index(fzt_color c, uint8_t *index) {
    if ((c & FZT_COLOR_VALID) == 0 || fzt_color_is_rgb(c)) return false;
    *index = (uint8_t)(c & 0xffU);
    return true;
}

bool fzt_style_eq(struct fzt_style a, struct fzt_style b) {
    return a.fg == b.fg && a.bg == b.bg && a.attrs == b.attrs;
}

struct fzt_style fzt_fg(fzt_color c) {
    return (struct fzt_style){.fg = c};
}

