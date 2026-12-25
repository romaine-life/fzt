// Fuzzy scoring: the per-character match and the three-tier item score.
#include "internal.h"

int fzt_score_compare(struct fzt_score a, struct fzt_score b) {
    if (a.typed != b.typed) return a.typed < b.typed ? -1 : 1;
    // The deeper a row lies, the more its name loses (fzt_filter_items). With nothing left, a name that has the word
    // still comes before what only a description has.
    if (a.name < 1 && b.name < 1 && a.whole != b.whole) return a.whole ? 1 : -1;
    if (a.name != b.name) return a.name < b.name ? -1 : 1;
    if (a.desc != b.desc) return a.desc < b.desc ? -1 : 1;
    if (a.ancestor != b.ancestor) return a.ancestor < b.ancestor ? -1 : 1;
    return 0;
}

void fzt_index_lists_drop(struct fzt_index_lists *l) {
    for (size_t i = 0; i < l->len; i++) FZT_LIST_DROP(&l->items[i]);
    FZT_LIST_DROP(l);
}

void fzt_fuzzy_drop(struct fzt_fuzzy *f) {
    FZT_LIST_DROP(&f->indices);
}

static bool is_hyphen_or_space(uint32_t r) {
    return r == '-' || r == ' ';
}

// A hyphen and a space count as the same character.
static bool runes_match(uint32_t t, uint32_t q) {
    return t == q || (is_hyphen_or_space(t) && is_hyphen_or_space(q));
}

static bool is_word_boundary(uint32_t r) {
    return utf8_is_space(r) || r == ' ' || r == '/' || r == '-' || r == '_' || r == '>';
}

// How well query matches text, left to right, both lowered one character at a time by uniseg
// (no Final_Sigma: Σ is σ, as Go's ToLower had it): +1 a matched character, +2 instead when it
// follows the last match, +3 at the start or after a word boundary. The indices are characters of
// text as it is, not of its lower case: a character that lowers to more than one (İ to i and
// U+0307) is one index and scores once however many of its lowered characters the query matches.
struct fzt_fuzzy fzt_fuzzy_match(str text, str query) {
    struct fzt_fuzzy res = {.found = true};
    if (query.len == 0) return res;
    struct buf low = {0};
    buf_init(&low, alloc_heap());
    struct fzt_runes q = {0};
    for (size_t at = 0; at < query.len;) {
        size_t start = at;
        (void)utf8_next(query, &at);
        str l = fzt_case_of(&low, str_slice(query, start, at - start), false);
        for (size_t k = 0; k < l.len;) *FZT_PUSH(&q) = utf8_next(l, &k);
    }
    size_t qi = 0;
    int64_t last = -1;
    uint32_t before = 0;
    size_t i = 0;
    for (size_t at = 0; at < text.len && qi < q.len; i++) {
        size_t start = at;
        uint32_t orig = utf8_next(text, &at);
        str l = fzt_case_of(&low, str_slice(text, start, at - start), false);
        bool matched = false;
        for (size_t k = 0; k < l.len && qi < q.len;) {
            if (runes_match(utf8_next(l, &k), q.items[qi])) {
                matched = true;
                qi++;
            }
        }
        if (matched) {
            *FZT_PUSH(&res.indices) = i;
            res.score += last == (int64_t)i - 1 ? 2 : 1;
            if (i == 0 || is_word_boundary(before)) res.score += 3;
            last = (int64_t)i;
        }
        before = orig;
    }
    if (qi < q.len) {
        res.found = false;
        res.score = 0;
        FZT_LIST_DROP(&res.indices);
    }
    FZT_LIST_DROP(&q);
    buf_drop(&low);
    return res;
}

// Whether field i (0-based) is in the 1-based search_cols, all fields when it is empty.
static bool should_search(size_t i, const struct fzt_ints *cols) {
    if (cols == nullptr || cols->len == 0) return true;
    for (size_t k = 0; k < cols->len; k++) {
        if (cols->items[k] - 1 == (int64_t)i) return true;
    }
    return false;
}

// Whether query, every word of which name has, is name or its beginning.
static enum fzt_typed typed_of(str name, str query) {
    struct fzt_fuzzy r = fzt_fuzzy_match(name, query);
    const size_t n = r.indices.len;
    const bool begins = n > 0 && r.indices.items[n - 1] == n - 1; // each character right after the one before
    fzt_fuzzy_drop(&r);
    return !begins ? fzt_typed_neither : n == utf8_count(name) ? fzt_typed_name : fzt_typed_start;
}

static void ensure_lists(struct fzt_index_lists *indices, size_t n) {
    while (indices->len < n) (void)FZT_PUSH(indices);
}

bool fzt_score_item(const struct fzt_strings *fields, str query, const struct fzt_ints *search_cols,
                    const struct fzt_strings *ancestor_names, struct fzt_score *score,
                    struct fzt_index_lists *indices) {
    *score = (struct fzt_score){0};
    ensure_lists(indices, fields->len);
    struct fzt_strings terms = {0};
    fzt_fields(query, &terms);
    bool found = true;
    size_t in_name = 0;
    for (size_t t = 0; t < terms.len && found; t++) {
        str term = fzt_str(&terms.items[t]);
        struct fzt_fuzzy best_name = {0};
        size_t name_field = 0;
        struct fzt_fuzzy best_desc = {0};
        size_t desc_field = 0;
        int64_t best_ancestor = 0;
        for (size_t i = 0; i < fields->len; i++) {
            struct fzt_fuzzy r = fzt_fuzzy_match(fzt_str(&fields->items[i]), term);
            if (!r.found) continue;
            if (i == 0 && should_search(i, search_cols)) {
                if (r.score > best_name.score) {
                    fzt_fuzzy_drop(&best_name);
                    best_name = r;
                    name_field = i;
                    continue;
                }
            } else if (i > 0 && r.score > best_desc.score) {
                fzt_fuzzy_drop(&best_desc);
                best_desc = r;
                desc_field = i;
                continue;
            }
            fzt_fuzzy_drop(&r);
        }
        for (size_t k = 0; ancestor_names != nullptr && k < ancestor_names->len; k++) {
            struct fzt_fuzzy r = fzt_fuzzy_match(fzt_str(&ancestor_names->items[k]), term);
            if (r.found && r.score > best_ancestor) best_ancestor = r.score;
            fzt_fuzzy_drop(&r);
        }
        if (best_name.score > 0) {
            score->name += best_name.score;
            in_name++;
            struct fzt_indexes *into = &indices->items[name_field];
            const struct fzt_indexes *at = &best_name.indices;
            for (size_t k = 0; k < at->len; k++) *FZT_PUSH(into) = at->items[k];
            if (at->len > 1 && at->items[at->len - 1] - at->items[0] == at->len - 1) score->whole = true;
        } else if (best_desc.score > 0) {
            score->desc += best_desc.score;
            struct fzt_indexes *into = &indices->items[desc_field];
            for (size_t k = 0; k < best_desc.indices.len; k++) *FZT_PUSH(into) = best_desc.indices.items[k];
        } else if (best_ancestor > 0) {
            score->ancestor += best_ancestor;
        } else {
            found = false;
        }
        fzt_fuzzy_drop(&best_name);
        fzt_fuzzy_drop(&best_desc);
    }
    if (found && in_name > 0 && in_name == terms.len) score->typed = typed_of(fzt_str(&fields->items[0]), fzt_trim_space(query));
    fzt_strings_drop(&terms);
    if (!found) {
        *score = (struct fzt_score){0};
        fzt_index_lists_drop(indices);
    }
    return found;
}
