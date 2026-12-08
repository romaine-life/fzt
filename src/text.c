// Lists and text: fzt's growable arrays, its owned strings, and Go's string rules where fzt's
// results depend on them (unicode.ToLower, IsSpace, strings.Fields, EqualFold, strconv.Quote).
#include "internal.h"

#include <stdarg.h>
#include <stdckdint.h>
#include <string.h>

// --- Lists

void fzt_list_reserve_(void *items, size_t len, size_t *cap, size_t need, size_t size, size_t align) {
    (void)len;
    if (need <= *cap) return;
    size_t more = *cap < 4 ? 4 : *cap;
    while (more < need) {
        if (ckd_mul(&more, more, 2)) fault("a list can't hold %zu items", need);
    }
    void **p = (void **)items;
    *p = *p == nullptr ? alloc_grab(alloc_heap(), more, size, align, ALLOC_SITE)
                       : alloc_resize(alloc_heap(), *p, *cap, more, size, align, ALLOC_SITE);
    *cap = more;
}

void *fzt_list_grow_(void *items, size_t *len, size_t *cap, size_t size, size_t align) {
    size_t need = 0;
    if (ckd_add(&need, *len, 1)) fault("a list can't grow past %zu items", *len);
    fzt_list_reserve_(items, *len, cap, need, size, align);
    unsigned char *array = *(void **)items;
    unsigned char *slot = &array[*len * size];
    memset(slot, 0, size);
    *len = need;
    return slot;
}

// --- Owned text

static void ready(struct buf *b) {
    if (b->a == nullptr) b->a = alloc_heap();
}

void fzt_set(struct buf *b, str s) {
    ready(b);
    // s may be some of b's own bytes.
    uintptr_t from = (uintptr_t)s.ptr;
    uintptr_t start = (uintptr_t)b->ptr;
    if (b->ptr != nullptr && s.len > 0 && from >= start && from < start + b->len) {
        memmove(b->ptr, s.ptr, s.len);
        b->len = s.len;
        return;
    }
    buf_clear(b);
    buf_put(b, s);
}

void fzt_add(struct buf *b, str s) {
    ready(b);
    buf_put(b, s);
}

void fzt_add_byte(struct buf *b, char c) {
    ready(b);
    buf_put_byte(b, c);
}

void fzt_add_rune(struct buf *b, uint32_t r) {
    ready(b);
    char u[4];
    size_t n = 0;
    if (r > 0x10ffff || (r >= 0xd800 && r <= 0xdfff)) r = 0xfffd;
    if (r < 0x80) {
        u[n++] = (char)r;
    } else if (r < 0x800) {
        u[n++] = (char)(0xc0U | (r >> 6U));
        u[n++] = (char)(0x80U | (r & 0x3fU));
    } else if (r < 0x10000) {
        u[n++] = (char)(0xe0U | (r >> 12U));
        u[n++] = (char)(0x80U | ((r >> 6U) & 0x3fU));
        u[n++] = (char)(0x80U | (r & 0x3fU));
    } else {
        u[n++] = (char)(0xf0U | (r >> 18U));
        u[n++] = (char)(0x80U | ((r >> 12U) & 0x3fU));
        u[n++] = (char)(0x80U | ((r >> 6U) & 0x3fU));
        u[n++] = (char)(0x80U | (r & 0x3fU));
    }
    buf_put(b, (str){u, n});
}

void fzt_addf(struct buf *b, const char *format, ...) {
    ready(b);
    va_list args;
    va_start(args, format);
    buf_vformat(b, format, args);
    va_end(args);
}

void fzt_text_drop(struct buf *b) {
    if (b->ptr != nullptr) buf_drop(b);
    *b = (struct buf){0};
}

struct buf fzt_text(str s) {
    struct buf b = {0};
    fzt_set(&b, s);
    return b;
}

str fzt_str(const struct buf *b) {
    return b->ptr == nullptr ? (str){"", 0} : buf_str(b);
}

void fzt_strings_push(struct fzt_strings *list, str s) {
    struct buf *b = FZT_PUSH(list);
    fzt_set(b, s);
}

void fzt_strings_drop(struct fzt_strings *list) {
    for (size_t i = 0; i < list->len; i++) fzt_text_drop(&list->items[i]);
    FZT_LIST_DROP(list);
}

void fzt_strings_copy(struct fzt_strings *to, const struct fzt_strings *from) {
    fzt_strings_drop(to);
    for (size_t i = 0; i < from->len; i++) fzt_strings_push(to, fzt_str(&from->items[i]));
}

bool fzt_strings_has(const struct fzt_strings *list, str s) {
    for (size_t i = 0; i < list->len; i++) {
        if (str_eq(fzt_str(&list->items[i]), s)) return true;
    }
    return false;
}

void fzt_strings_join(struct buf *out, const struct fzt_strings *list, str sep) {
    for (size_t i = 0; i < list->len; i++) {
        if (i > 0) fzt_add(out, sep);
        fzt_add(out, fzt_str(&list->items[i]));
    }
}

void fzt_runes_set(struct fzt_runes *r, str s) {
    r->len = 0;
    for (size_t at = 0; at < s.len;) *FZT_PUSH(r) = fzt_utf8_next(s, &at);
}

void fzt_runes_text(const struct fzt_runes *r, struct buf *out) {
    for (size_t i = 0; i < r->len; i++) fzt_add_rune(out, r->items[i]);
}

void fzt_runes_insert(struct fzt_runes *r, size_t at, uint32_t c) {
    if (at > r->len) at = r->len;
    (void)FZT_PUSH(r);
    memmove(&r->items[at + 1], &r->items[at], (r->len - 1 - at) * sizeof *r->items);
    r->items[at] = c;
}

void fzt_runes_remove(struct fzt_runes *r, size_t at, size_t count) {
    if (at >= r->len) return;
    if (count > r->len - at) count = r->len - at;
    memmove(&r->items[at], &r->items[at + count], (r->len - at - count) * sizeof *r->items);
    r->len -= count;
}

void fzt_runes_copy(struct fzt_runes *to, const struct fzt_runes *from) {
    to->len = 0;
    FZT_RESERVE(to, from->len);
    if (from->len > 0) memcpy(to->items, from->items, from->len * sizeof *from->items);
    to->len = from->len;
}

// --- Go's string rules

uint32_t fzt_utf8_next(str s, size_t *at) {
    const unsigned char *p = (const unsigned char *)s.ptr;
    size_t i = *at;
    size_t left = s.len - i;
    uint32_t c = p[i];
    if (c < 0x80) {
        *at = i + 1;
        return c;
    }
    size_t n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc2 ? 2 : 0;
    if (n == 0 || c > 0xf4 || left < n) {
        *at = i + 1;
        return 0xfffd;
    }
    uint32_t r = c & (0x7fU >> n);
    for (size_t k = 1; k < n; k++) {
        if ((p[i + k] & 0xc0U) != 0x80U) {
            *at = i + 1;
            return 0xfffd;
        }
        r = (r << 6U) | (p[i + k] & 0x3fU);
    }
    // Overlong forms, surrogates and runes past U+10FFFF are invalid.
    if ((n == 3 && r < 0x800) || (n == 4 && (r < 0x10000 || r > 0x10ffff)) || (r >= 0xd800 && r <= 0xdfff)) {
        *at = i + 1;
        return 0xfffd;
    }
    *at = i + n;
    return r;
}

size_t fzt_rune_count(str s) {
    size_t n = 0;
    for (size_t at = 0; at < s.len; n++) (void)fzt_utf8_next(s, &at);
    return n;
}

bool fzt_is_space(uint32_t r) {
    switch (r) {
    case '\t': case '\n': case '\v': case '\f': case '\r': case ' ': case 0x85: case 0xa0:
    case 0x1680: case 0x2028: case 0x2029: case 0x202f: case 0x205f: case 0x3000:
        return true;
    default:
        return r >= 0x2000 && r <= 0x200a;
    }
}

// Unicode's simple lower case for Latin, Greek, Cyrillic and fullwidth Latin (guitar-tabs'
// table). Other scripts keep their case: a listed difference from Go's full tables.
uint32_t fzt_to_lower(uint32_t r) {
    if (r < 0x80) return (r >= 'A' && r <= 'Z') ? r + 32 : r;
    if (r >= 0xc0 && r <= 0xde && r != 0xd7) return r + 32;
    if (r == 0x130) return 'i';
    if (r == 0x178) return 0xff;
    if ((r >= 0x100 && r <= 0x12f) || (r >= 0x132 && r <= 0x137) || (r >= 0x14a && r <= 0x177) ||
        (r >= 0x460 && r <= 0x481) || (r >= 0x48a && r <= 0x4bf) || (r >= 0x1e00 && r <= 0x1e95) ||
        (r >= 0x1ea0 && r <= 0x1eff)) {
        return (r % 2 == 0) ? r + 1 : r;
    }
    if ((r >= 0x139 && r <= 0x148) || (r >= 0x179 && r <= 0x17e)) return (r % 2 == 1) ? r + 1 : r;
    if (r == 0x386) return 0x3ac;
    if (r >= 0x388 && r <= 0x38a) return r + 37;
    if (r == 0x38c) return 0x3cc;
    if (r == 0x38e || r == 0x38f) return r + 63;
    if ((r >= 0x391 && r <= 0x3a1) || (r >= 0x3a3 && r <= 0x3ab)) return r + 32;
    if (r >= 0x400 && r <= 0x40f) return r + 80;
    if (r >= 0x410 && r <= 0x42f) return r + 32;
    if (r >= 0xff21 && r <= 0xff3a) return r + 32;
    return r;
}

// The same table read the other way.
uint32_t fzt_to_upper(uint32_t r) {
    if (r < 0x80) return (r >= 'a' && r <= 'z') ? r - 32 : r;
    if (r >= 0xe0 && r <= 0xfe && r != 0xf7) return r - 32;
    if (r == 0xff) return 0x178;
    if ((r >= 0x101 && r <= 0x12f) || (r >= 0x133 && r <= 0x137) || (r >= 0x14b && r <= 0x177) ||
        (r >= 0x461 && r <= 0x481) || (r >= 0x48b && r <= 0x4bf) || (r >= 0x1e01 && r <= 0x1e95) ||
        (r >= 0x1ea1 && r <= 0x1eff)) {
        return (r % 2 == 1) ? r - 1 : r;
    }
    if ((r >= 0x13a && r <= 0x148) || (r >= 0x17a && r <= 0x17e)) return (r % 2 == 0) ? r - 1 : r;
    if (r == 0x3ac) return 0x386;
    if (r >= 0x3ad && r <= 0x3af) return r - 37;
    if (r == 0x3cc) return 0x38c;
    if (r == 0x3cd || r == 0x3ce) return r - 63;
    if ((r >= 0x3b1 && r <= 0x3c1) || (r >= 0x3c3 && r <= 0x3cb)) return r - 32;
    if (r == 0x3c2) return 0x3a3;
    if (r >= 0x450 && r <= 0x45f) return r - 80;
    if (r >= 0x430 && r <= 0x44f) return r - 32;
    if (r >= 0xff41 && r <= 0xff5a) return r - 32;
    return r;
}

void fzt_fields(str s, struct fzt_strings *out) {
    size_t at = 0;
    while (at < s.len) {
        size_t start = at;
        size_t probe = at;
        if (fzt_is_space(fzt_utf8_next(s, &probe))) {
            at = probe;
            continue;
        }
        size_t end = start;
        while (end < s.len) {
            probe = end;
            if (fzt_is_space(fzt_utf8_next(s, &probe))) break;
            end = probe;
        }
        fzt_strings_push(out, str_slice(s, start, end - start));
        at = end;
    }
}

// Go's unicode.SimpleFold orbit, for the table above: a character folds with its lower and upper
// case.
static bool fold_eq(uint32_t a, uint32_t b) {
    if (a == b) return true;
    return fzt_to_lower(a) == fzt_to_lower(b) || fzt_to_upper(a) == fzt_to_upper(b);
}

bool fzt_equal_fold(str s, str t) {
    size_t i = 0;
    size_t j = 0;
    while (i < s.len && j < t.len) {
        uint32_t a = fzt_utf8_next(s, &i);
        uint32_t b = fzt_utf8_next(t, &j);
        if (!fold_eq(a, b)) return false;
    }
    return i == s.len && j == t.len;
}

// Go's unicode.IsPrint, near enough for menu text: letters, marks, numbers, punctuation and
// symbols, and the ASCII space.
static bool is_print(uint32_t r) {
    if (r < 0x80) return r >= 0x20 && r < 0x7f;
    if (r <= 0xa0 || r == 0xad) return false;
    if ((r >= 0x2000 && r <= 0x200f) || (r >= 0x2028 && r <= 0x202f) || (r >= 0x205f && r <= 0x206f)) return false;
    if (r == 0x3000 || r == 0xfeff || r == 0x1680 || (r >= 0xfff9 && r <= 0xfffb)) return false;
    if ((r >= 0xd800 && r <= 0xf8ff) || r >= 0xf0000) return false;
    return (r & 0xfffeU) != 0xfffeU;
}

void fzt_quote(struct buf *out, str s) {
    static const char hex[] = "0123456789abcdef";
    fzt_add_byte(out, '"');
    for (size_t at = 0; at < s.len;) {
        size_t before = at;
        uint32_t r = fzt_utf8_next(s, &at);
        if (r == 0xfffd && at - before == 1) {
            unsigned char c = (unsigned char)s.ptr[before];
            fzt_add(out, STR("\\x"));
            fzt_add_byte(out, hex[c >> 4U]);
            fzt_add_byte(out, hex[c & 15U]);
            continue;
        }
        if (r == '"' || r == '\\') {
            fzt_add_byte(out, '\\');
            fzt_add_byte(out, (char)r);
            continue;
        }
        if (is_print(r)) {
            fzt_add_rune(out, r);
            continue;
        }
        switch (r) {
        case '\a': fzt_add(out, STR("\\a")); continue;
        case '\b': fzt_add(out, STR("\\b")); continue;
        case '\f': fzt_add(out, STR("\\f")); continue;
        case '\n': fzt_add(out, STR("\\n")); continue;
        case '\r': fzt_add(out, STR("\\r")); continue;
        case '\t': fzt_add(out, STR("\\t")); continue;
        case '\v': fzt_add(out, STR("\\v")); continue;
        default: break;
        }
        if (r < ' ' || r == 0x7f) {
            fzt_add(out, STR("\\x"));
            fzt_add_byte(out, hex[r >> 4U]);
            fzt_add_byte(out, hex[r & 15U]);
        } else if (r < 0x10000) {
            fzt_addf(out, "\\u%04x", (unsigned)r);
        } else {
            fzt_addf(out, "\\U%08x", (unsigned)r);
        }
    }
    fzt_add_byte(out, '"');
}

str fzt_trim_space(str s) {
    size_t start = 0;
    while (start < s.len) {
        size_t at = start;
        if (!fzt_is_space(fzt_utf8_next(s, &at))) break;
        start = at;
    }
    size_t end = start;
    for (size_t at = start; at < s.len;) {
        if (!fzt_is_space(fzt_utf8_next(s, &at))) end = at;
    }
    return str_slice(s, start, end - start);
}

void fzt_byte_slice(struct buf *out, str s, size_t from, size_t to) {
    if (to > s.len) to = s.len;
    if (from > to) from = to;
    str part = str_slice(s, from, to - from);
    for (size_t at = 0; at < part.len;) {
        size_t before = at;
        uint32_t r = fzt_utf8_next(part, &at);
        if (r == 0xfffd && at - before == 1) {
            fzt_add(out, STR("\xef\xbf\xbd"));
        } else {
            fzt_add(out, str_slice(part, before, at - before));
        }
    }
}

size_t fzt_width(str s) {
    return uniseg_string_width(s);
}
