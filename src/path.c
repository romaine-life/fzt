// Go's path/filepath on either system's rules (the house's gopath, ATT-52): Clean, Join and Split,
// as fzt joins a folder's names into a path and walks a path to open a menu at it. Text only;
// the filesystem is platform's.
#include "internal.h"

static bool is_sep(char c, bool windows) {
    return c == '/' || (windows && c == '\\');
}

static bool has_prefix_fold(str s, str prefix, bool windows) {
    if (s.len < prefix.len) return false;
    for (size_t i = 0; i < prefix.len; i++) {
        char a = s.ptr[i];
        char b = prefix.ptr[i];
        if (is_sep(a, windows) && is_sep(b, windows)) continue;
        if (a >= 'a' && a <= 'z') a = (char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (char)(b - 32);
        if (a != b) return false;
    }
    return true;
}

static size_t unc_len(str path, size_t prefix_len) {
    size_t count = 0;
    for (size_t i = prefix_len; i < path.len; i++) {
        if (is_sep(path.ptr[i], true) && ++count == 2) return i;
    }
    return path.len;
}

// The length of path's volume name (Go: volumeNameLen); 0 on Unix.
static size_t volume_len(str path, bool windows) {
    if (!windows) return 0;
    if (path.len >= 2 && path.ptr[1] == ':') return 2;
    if (path.len == 0 || !is_sep(path.ptr[0], true)) return 0;
    if (has_prefix_fold(path, STR("\\\\.\\UNC"), true)) return unc_len(path, 8);
    if (has_prefix_fold(path, STR("\\\\."), true) || has_prefix_fold(path, STR("\\\\?"), true) ||
        has_prefix_fold(path, STR("\\??"), true)) {
        if (path.len == 3) return 3;
        if (path.len < 4) return path.len;
        str rest = str_slice(path, 4, path.len - 4);
        for (size_t i = 0; i < rest.len; i++) {
            if (is_sep(rest.ptr[i], true)) return 4 + i;
        }
        return path.len;
    }
    if (path.len >= 2 && is_sep(path.ptr[1], true)) return unc_len(path, 2);
    return 0;
}

void fzt_path_clean(struct buf *out, str original, bool windows) {
    char sep = windows ? '\\' : '/';
    size_t vol_len = volume_len(original, windows);
    str path = str_slice(original, vol_len, original.len - vol_len);
    if (path.len == 0) {
        if (vol_len > 1 && is_sep(original.ptr[0], windows) && is_sep(original.ptr[1], windows)) {
            for (size_t i = 0; i < original.len; i++) fzt_add_byte(out, original.ptr[i] == '/' && windows ? '\\' : original.ptr[i]);
            return;
        }
        fzt_add(out, original);
        fzt_add_byte(out, '.');
        return;
    }
    // The volume, then the cleaned path; w counts the path's bytes written.
    for (size_t i = 0; i < vol_len; i++) fzt_add_byte(out, original.ptr[i] == '/' && windows ? '\\' : original.ptr[i]);
    size_t base = out->len;
    bool rooted = is_sep(path.ptr[0], windows);
    size_t n = path.len;
    size_t r = 0;
    size_t dotdot = 0;
    if (rooted) {
        fzt_add_byte(out, sep);
        r = 1;
        dotdot = 1;
    }
#define W (out->len - base)
    while (r < n) {
        // A separator, or a "." element: skipped.
        if (is_sep(path.ptr[r], windows) ||
            (path.ptr[r] == '.' && (r + 1 == n || is_sep(path.ptr[r + 1], windows)))) {
            r++;
        } else if (path.ptr[r] == '.' && r + 1 < n && path.ptr[r + 1] == '.' &&
                   (r + 2 == n || is_sep(path.ptr[r + 2], windows))) {
            r += 2;
            if (W > dotdot) {
                out->len--;
                while (W > dotdot && !is_sep(out->ptr[out->len], windows)) out->len--;
            } else if (!rooted) {
                if (W > 0) fzt_add_byte(out, sep);
                fzt_add(out, STR(".."));
                dotdot = W;
            }
        } else {
            if ((rooted && W != 1) || (!rooted && W != 0)) fzt_add_byte(out, sep);
            for (; r < n && !is_sep(path.ptr[r], windows); r++) fzt_add_byte(out, windows && path.ptr[r] == '/' ? '\\' : path.ptr[r]);
        }
    }
    if (W == 0) fzt_add_byte(out, '.');
    // Windows: a first element holding a colon would read as a volume, so it gains .\ (Go's
    // postClean).
    if (windows && vol_len == 0) {
        str cleaned = str_slice(fzt_str(out), base, W);
        for (size_t i = 0; i < cleaned.len && !is_sep(cleaned.ptr[i], true); i++) {
            if (cleaned.ptr[i] == ':') {
                struct buf rest = fzt_text(cleaned);
                out->len = base;
                fzt_add(out, STR(".\\"));
                fzt_add(out, fzt_str(&rest));
                fzt_text_drop(&rest);
                break;
            }
        }
    }
#undef W
}

void fzt_path_join(struct buf *out, const struct fzt_strings *parts, bool windows) {
    struct buf joined = {0};
    if (!windows) {
        for (size_t i = 0; i < parts->len; i++) {
            str e = fzt_str(&parts->items[i]);
            if (e.len == 0) continue;
            if (joined.len > 0) fzt_add_byte(&joined, '/');
            fzt_add(&joined, e);
        }
    } else {
        char last = 0;
        for (size_t i = 0; i < parts->len; i++) {
            str e = fzt_str(&parts->items[i]);
            // The first non-empty element goes in unchanged, and after C: an element is C:f,
            // relative to that drive's folder.
            if (joined.len > 0 && is_sep(last, true)) {
                // No UNC path from elements that aren't one.
                while (e.len > 0 && is_sep(e.ptr[0], true)) e = str_slice(e, 1, e.len - 1);
                if (joined.len == 1 && str_starts_with(e, STR("??")) && (e.len == 2 || is_sep(e.ptr[2], true))) {
                    fzt_add(&joined, STR(".\\"));
                }
            } else if (joined.len > 0 && last != ':') {
                fzt_add_byte(&joined, '\\');
                last = '\\';
            }
            if (e.len > 0) {
                fzt_add(&joined, e);
                last = e.ptr[e.len - 1];
            }
        }
    }
    if (joined.len > 0) fzt_path_clean(out, fzt_str(&joined), windows);
    fzt_text_drop(&joined);
}

void fzt_path_split(str path, bool windows, str *dir, str *file) {
    size_t vol = volume_len(path, windows);
    size_t i = path.len;
    while (i > vol && !is_sep(path.ptr[i - 1], windows)) i--;
    *dir = str_slice(path, 0, i);
    *file = str_slice(path, i, path.len - i);
}

void fzt_split_path_os(str p, bool windows, struct fzt_strings *out) {
    char sep = windows ? '\\' : '/';
    struct fzt_strings parts = {0};
    struct buf cur = fzt_text(p);
    for (;;) {
        str dir;
        str file;
        str whole = fzt_str(&cur);
        fzt_path_split(whole, windows, &dir, &file);
        if (file.len > 0) fzt_strings_push(&parts, file);
        if (dir.len == whole.len) {
            size_t end = dir.len;
            while (end > 0 && dir.ptr[end - 1] == sep) end--;
            if (end > 0) {
                fzt_strings_push(&parts, str_slice(dir, 0, end));
            } else if (!windows) {
                fzt_strings_push(&parts, STR("/"));
            }
            break;
        }
        size_t end = dir.len;
        while (end > 0 && dir.ptr[end - 1] == sep) end--;
        fzt_set(&cur, str_slice(dir, 0, end));
    }
    fzt_text_drop(&cur);
    // parts runs leaf first; out takes it root first.
    for (size_t i = parts.len; i-- > 0;) fzt_strings_push(out, fzt_str(&parts.items[i]));
    fzt_strings_drop(&parts);
}

void fzt_split_path(str p, struct fzt_strings *out) {
    fzt_split_path_os(p, fzt_is_windows(), out);
}
