// house: counter
// Text with ANSI escapes, as fzt reads it from its input: fzt_strip_ansi takes the escapes out,
// fzt_parse_ansi turns the text into characters each carrying the style the escapes set. These
// are another program's escape codes in fzt's input (ORD-166's register).
#include "internal.h"

#include <stdckdint.h>

static bool is_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static bool is_alpha(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

// The length of the escape at b's byte at, if Go's pattern
// `\x1b\[[0-9;]*[a-zA-Z]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b[()][0-9A-Za-z]` matches one there.
static size_t escape_len(str s, size_t at) {
    const unsigned char *b = (const unsigned char *)s.ptr;
    size_t n = s.len;
    size_t next = fzt_size_add(at, 1);
    if (next >= n) return 0;
    switch (b[next]) {
    case '[': {
        size_t j = fzt_size_add(at, 2);
        while (j < n && (is_digit(b[j]) || b[j] == ';')) j++;
        return j < n && is_alpha(b[j]) ? fzt_size_sub(fzt_size_add(j, 1), at) : 0;
    }
    case ']': {
        size_t j = fzt_size_add(at, 2);
        while (j < n && b[j] != 0x07 && b[j] != 0x1b) j++;
        if (j >= n) return 0;
        if (b[j] == 0x07) return fzt_size_sub(fzt_size_add(j, 1), at);
        return fzt_size_add(j, 1) < n && b[fzt_size_add(j, 1)] == '\\' ? fzt_size_sub(fzt_size_add(j, 2), at) : 0;
    }
    case '(':
    case ')':
        return fzt_size_add(at, 2) < n && (is_digit(b[fzt_size_add(at, 2)]) || is_alpha(b[fzt_size_add(at, 2)])) ? 3 : 0;
    default:
        return 0;
    }
}

void fzt_strip_ansi(struct buf *out, str s) {
    size_t kept = 0;
    size_t i = 0;
    while (i < s.len) {
        if ((unsigned char)s.ptr[i] == 0x1b) {
            size_t len = escape_len(s, i);
            if (len > 0) {
                fzt_add(out, str_slice(s, kept, fzt_size_sub(i, kept)));
                i = fzt_size_add(i, len);
                kept = i;
                continue;
            }
        }
        i++;
    }
    fzt_add(out, fzt_str_tail(s, kept));
}

// Go's strconv.Atoi over a run of digits: the value and whether it parsed; one too big for an int
// is the largest int, with an error.
static int64_t atoi_go(str s, bool *ok) {
    *ok = false;
    if (s.len == 0) return 0;
    for (size_t i = 0; i < s.len; i++) {
        if (!is_digit((unsigned char)s.ptr[i])) return 0;
    }
    int64_t n = 0;
    for (size_t i = 0; i < s.len; i++) {
        if (ckd_mul(&n, n, 10) || ckd_add(&n, n, (int64_t)(s.ptr[i] - '0'))) return INT64_MAX;
    }
    *ok = true;
    return n;
}

static struct fzt_style set(struct fzt_style style, uint16_t attr, bool on) {
    style.attrs = on ? (uint16_t)(style.attrs | attr) : (uint16_t)(style.attrs & (uint16_t)~(unsigned)attr);
    return style;
}

// An RGB colour from Go ints, as tcell.NewRGBColor(int32(r), ...) makes it.
static fzt_color rgb(int64_t r, int64_t g, int64_t b) {
    return FZT_RGB((uint8_t)(int32_t)r, (uint8_t)(int32_t)g, (uint8_t)(int32_t)b);
}

// The style after an SGR escape's parameters (Go: applySGR).
static struct fzt_style apply_sgr(struct fzt_style style, str params) {
    if (params.len == 0 || str_eq(params, STR("0"))) return (struct fzt_style){0};
    // The parameters, split on ';'.
    struct fzt_strings parts = {0};
    size_t start = 0;
    for (size_t i = 0; i <= params.len; i++) {
        if (i == params.len || params.ptr[i] == ';') {
            fzt_strings_push(&parts, str_slice(params, start, fzt_size_sub(i, start)));
            start = fzt_size_add(i, 1);
        }
    }
    size_t n_parts = parts.len;
#define PART(k) fzt_str(&parts.items[(k)])
    bool ok = false;
    for (size_t i = 0; i < n_parts; i++) {
        int64_t n = atoi_go(PART(i), &ok);
        if (!ok) continue;
        if (n == 0) {
            style = (struct fzt_style){0};
        } else if (n == 1) {
            style = set(style, FZT_BOLD, true);
        } else if (n == 2) {
            style = set(style, FZT_DIM, true);
        } else if (n == 3) {
            style = set(style, FZT_ITALIC, true);
        } else if (n == 4) {
            style = set(style, FZT_UNDERLINE, true);
        } else if (n == 7) {
            style = set(style, FZT_REVERSE, true);
        } else if (n == 22) {
            style = set(set(style, FZT_BOLD, false), FZT_DIM, false);
        } else if (n == 23) {
            style = set(style, FZT_ITALIC, false);
        } else if (n == 24) {
            style = set(style, FZT_UNDERLINE, false);
        } else if (n == 27) {
            style = set(style, FZT_REVERSE, false);
        } else if (n >= 30 && n <= 37) {
            style.fg = fzt_palette_index(n - 30);
        } else if (n == 39) {
            style.fg = FZT_COLOR_DEFAULT;
        } else if (n >= 40 && n <= 47) {
            style.bg = fzt_palette_index(n - 40);
        } else if (n == 49) {
            style.bg = FZT_COLOR_DEFAULT;
        } else if (n >= 90 && n <= 97) {
            style.fg = fzt_palette_index(n - 90 + 8);
        } else if (n >= 100 && n <= 107) {
            style.bg = fzt_palette_index(n - 100 + 8);
        } else if ((n == 38 || n == 48) && fzt_size_add(i, 1) < n_parts) {
            int64_t mode = atoi_go(PART(fzt_size_add(i, 1)), &ok);
            bool have = false;
            fzt_color c = FZT_COLOR_DEFAULT;
            if (mode == 5 && fzt_size_add(i, 2) < n_parts) {
                c = fzt_palette_index(atoi_go(PART(fzt_size_add(i, 2)), &ok));
                have = true;
                i = fzt_size_add(i, 2);
            } else if (mode == 2 && fzt_size_add(i, 4) < n_parts) {
                c = rgb(atoi_go(PART(fzt_size_add(i, 2)), &ok), atoi_go(PART(fzt_size_add(i, 3)), &ok), atoi_go(PART(fzt_size_add(i, 4)), &ok));
                have = true;
                i = fzt_size_add(i, 4);
            }
            if (have) {
                if (n == 38) {
                    style.fg = c;
                } else {
                    style.bg = c;
                }
            }
        }
    }
#undef PART
    fzt_strings_drop(&parts);
    return style;
}

void fzt_parse_ansi(struct fzt_styled *out, str s) {
    struct fzt_runes runes = {0};
    fzt_runes_set(&runes, s);
    struct fzt_style style = {0};
    struct buf params = {0};
    size_t n = runes.len;
    size_t i = 0;
    while (i < n) {
        uint32_t c = runes.items[i];
        if (c == 0x1b && fzt_size_add(i, 1) < n && runes.items[fzt_size_add(i, 1)] == '[') {
            size_t j = fzt_size_add(i, 2);
            while (j < n && ((runes.items[j] >= '0' && runes.items[j] <= '9') || runes.items[j] == ';')) j++;
            if (j < n && runes.items[j] == 'm') {
                params.len = 0;
                for (size_t k = fzt_size_add(i, 2); k < j; k++) fzt_add_byte(&params, (char)runes.items[k]);
                style = apply_sgr(style, fzt_str(&params));
                i = fzt_size_add(j, 1);
                continue;
            }
            i = j < n ? fzt_size_add(j, 1) : j;
            continue;
        }
        if (c == 0x1b) {
            size_t j = fzt_size_add(i, 1);
            while (j < n && !(runes.items[j] < 0x80 && is_alpha((unsigned char)runes.items[j]))) j++;
            i = j < n ? fzt_size_add(j, 1) : j;
            continue;
        }
        *FZT_PUSH(out) = (struct fzt_styled_rune){.ch = c, .style = style};
        i++;
    }
    fzt_text_drop(&params);
    fzt_list_drop(&runes);
}
