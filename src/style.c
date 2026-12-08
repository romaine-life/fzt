// Colours and styles as fzt draws with them: tcell's numbering, the Catppuccin Mocha roles, and
// RGB values for a renderer that paints pixels.
#include "internal.h"

#include <stdlib.h>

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

// A named colour's Catppuccin Mocha RGB.
static bool palette_rgb(fzt_color c, struct fzt_rgb *rgb) {
    static const struct {
        fzt_color c;
        struct fzt_rgb rgb;
    } named[] = {
        {FZT_BLACK, {0x45, 0x47, 0x5a}},  {FZT_MAROON, {0xeb, 0xa0, 0xac}},  {FZT_GREEN, {0xa6, 0xe3, 0xa1}},
        {FZT_OLIVE, {0xf9, 0xe2, 0xaf}},  {FZT_NAVY, {0x89, 0xb4, 0xfa}},    {FZT_PURPLE, {0xf5, 0xc2, 0xe7}},
        {FZT_TEAL, {0x94, 0xe2, 0xd5}},   {FZT_SILVER, {0xba, 0xc2, 0xde}},  {FZT_GRAY, {0x58, 0x5b, 0x70}},
        {FZT_RED, {0xf3, 0x8b, 0xa8}},    {FZT_LIME, {0xa6, 0xe3, 0xa1}},    {FZT_YELLOW, {0xf9, 0xe2, 0xaf}},
        {FZT_BLUE, {0x89, 0xb4, 0xfa}},   {FZT_FUCHSIA, {0xcb, 0xa6, 0xf7}}, {FZT_AQUA, {0x89, 0xdc, 0xeb}},
        {FZT_WHITE, {0xcd, 0xd6, 0xf4}},  {FZT_DARK_BLUE, {0x89, 0xb4, 0xfa}}, {FZT_DARK_CYAN, {0x94, 0xe2, 0xd5}},
        {FZT_DARK_GRAY, {0x58, 0x5b, 0x70}},
    };
    for (size_t i = 0; i < sizeof named / sizeof named[0]; i++) {
        if (named[i].c == c) {
            *rgb = named[i].rgb;
            return true;
        }
    }
    return false;
}

// The xterm 256-colour palette's RGB for entry n (tcell's colour table).
struct fzt_rgb fzt_xterm_rgb(uint8_t n) {
    static const struct fzt_rgb sixteen[16] = {
        {0x00, 0x00, 0x00}, {0x80, 0x00, 0x00}, {0x00, 0x80, 0x00}, {0x80, 0x80, 0x00},
        {0x00, 0x00, 0x80}, {0x80, 0x00, 0x80}, {0x00, 0x80, 0x80}, {0xc0, 0xc0, 0xc0},
        {0x80, 0x80, 0x80}, {0xff, 0x00, 0x00}, {0x00, 0xff, 0x00}, {0xff, 0xff, 0x00},
        {0x00, 0x00, 0xff}, {0xff, 0x00, 0xff}, {0x00, 0xff, 0xff}, {0xff, 0xff, 0xff},
    };
    if (n < 16) return sixteen[n];
    if (n <= 231) {
        unsigned v = n - 16U;
        unsigned parts[3] = {v / 36, (v / 6) % 6, v % 6};
        uint8_t level[3];
        for (size_t i = 0; i < 3; i++) level[i] = parts[i] == 0 ? 0 : (uint8_t)(0x37 + 0x28 * parts[i]);
        return (struct fzt_rgb){level[0], level[1], level[2]};
    }
    uint8_t v = (uint8_t)(8 + 10 * (n - 232));
    return (struct fzt_rgb){v, v, v};
}

struct fzt_rgb fzt_color_to_rgb(fzt_color c) {
    if (c == FZT_COLOR_DEFAULT) return FZT_TEXT_FG_RGB;
    struct fzt_rgb rgb;
    if (palette_rgb(c, &rgb)) return rgb;
    if (fzt_color_is_rgb(c)) return (struct fzt_rgb){(uint8_t)(c >> 16U), (uint8_t)(c >> 8U), (uint8_t)c};
    uint8_t index = 0;
    (void)fzt_color_index(c, &index);
    return fzt_xterm_rgb(index);
}
