// Rows read as delimited lines (Go: core/column.go's ParseLines), as fzt's command line reads
// what is piped in.
#include "internal.h"

// Go's strings.Split: an empty separator splits after each character.
static void split(str s, str sep, struct fzt_strings *out) {
    if (sep.len == 0) {
        for (size_t at = 0; at < s.len;) {
            size_t before = at;
            (void)fzt_utf8_next(s, &at);
            fzt_strings_push(out, str_slice(s, before, at - before));
        }
        return;
    }
    size_t start = 0;
    for (;;) {
        str rest = str_slice(s, start, s.len - start);
        size_t at = str_find(rest, sep);
        if (at == rest.len) {
            fzt_strings_push(out, rest);
            return;
        }
        fzt_strings_push(out, str_slice(rest, 0, at));
        start += at + sep.len;
    }
}

static void remove_first(struct fzt_strings *list) {
    if (list->len == 0) return;
    fzt_text_drop(&list->items[0]);
    for (size_t i = 1; i < list->len; i++) list->items[i - 1] = list->items[i];
    list->len--;
}

static void parse_line(str line, str delimiter, bool tiered, bool ansi, struct fzt_item *item) {
    struct buf stripped = {0};
    fzt_strip_ansi(&stripped, line);
    struct fzt_strings clean = {0};
    split(fzt_str(&stripped), delimiter, &clean);
    struct fzt_strings display = {0};
    split(line, delimiter, &display);
    int64_t depth = 0;
    if (tiered && clean.len > 1) {
        uint64_t d = 0; // wrapping, as the Rust's
        str first = fzt_str(&clean.items[0]);
        for (size_t at = 0; at < first.len;) {
            uint32_t c = fzt_utf8_next(first, &at);
            if (c >= '0' && c <= '9') d = d * 10U + (c - '0');
        }
        depth = (int64_t)d;
        remove_first(&clean);
        remove_first(&display);
    }
    if (ansi) {
        for (size_t i = 0; i < display.len; i++) fzt_parse_ansi(FZT_PUSH(&item->styled_fields), fzt_str(&display.items[i]));
    }
    item->fields = clean;
    item->depth = depth;
    fzt_set(&item->original, line);
    item->parent_idx = -1;
    fzt_strings_drop(&display);
    fzt_text_drop(&stripped);
}

void fzt_parse_lines(const struct fzt_strings *lines, str delimiter, bool tiered, bool ansi, struct fzt_items *out) {
    for (size_t i = 0; i < lines->len; i++) {
        parse_line(fzt_str(&lines->items[i]), delimiter, tiered, ansi, fzt_items_push(out));
    }
}
