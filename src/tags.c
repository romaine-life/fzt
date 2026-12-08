// Tag search: each query term matches every tag that starts with it, narrowing the results term
// by term.
#include "internal.h"

bool fzt_tag_search_active(const struct fzt_context *ctx) {
    return ctx->tag_terms.len > 0 && ctx->query.len > 0;
}

bool fzt_tag_search_on(const struct fzt_state *s) {
    if (s->tag_mode) return true;
    const struct fzt_context *ctx = fzt_top_c(s);
    for (size_t i = 0; i < ctx->scope.len; i++) {
        int64_t p = ctx->scope.items[i].parent_idx;
        if (p >= 0 && (size_t)p < ctx->all_items.len && ctx->all_items.items[p].tag_default) return true;
    }
    return false;
}

// An item's tags and its own name, unless a tag already is its name.
static void search_tags(const struct fzt_item *item, struct fzt_strings *out) {
    if (item->has_tags) {
        for (size_t i = 0; i < item->tags.len; i++) fzt_strings_push(out, fzt_str(&item->tags.items[i]));
    }
    str name = fzt_item_name(item);
    if (item->fields.len > 0 && name.len > 0 && !fzt_item_has_tag(item, name)) fzt_strings_push(out, name);
}

static bool has_search_tag(const struct fzt_item *item, str tag) {
    if (fzt_item_has_tag(item, tag)) return true;
    str name = fzt_item_name(item);
    return item->fields.len > 0 && name.len > 0 && str_eq(name, tag);
}

static void tag_vocabulary(const struct fzt_context *ctx, const struct fzt_indexes *pool, struct fzt_strings *vocab) {
    struct fzt_strings tags = {0};
    for (size_t p = 0; p < pool->len; p++) {
        search_tags(&ctx->all_items.items[pool->items[p]], &tags);
        for (size_t t = 0; t < tags.len; t++) {
            str tag = fzt_str(&tags.items[t]);
            if (!fzt_strings_has(vocab, tag)) fzt_strings_push(vocab, tag);
        }
        fzt_strings_drop(&tags);
    }
}

static void tags_starting_with(str term, const struct fzt_strings *vocab, const struct fzt_strings *taken,
                               struct fzt_strings *out) {
    for (size_t i = 0; i < vocab->len; i++) {
        str tag = fzt_str(&vocab->items[i]);
        if (fzt_strings_has(taken, tag) || tag.len < term.len) continue;
        if (fzt_equal_fold(str_slice(tag, 0, term.len), term)) fzt_strings_push(out, tag);
    }
}

static str shortest_tag(const struct fzt_strings *tags) {
    str best = {"", 0};
    for (size_t i = 0; i < tags->len; i++) {
        str tag = fzt_str(&tags->items[i]);
        if (best.len == 0 || tag.len < best.len || (tag.len == best.len && str_compare(tag, best) < 0)) best = tag;
    }
    return best;
}

bool fzt_filter_by_tags(struct fzt_context *ctx, const struct fzt_indexes *pool, str query) {
    if (str_starts_with(query, STR(":"))) return false;
    bool any = false;
    for (size_t i = 0; i < pool->len && !any; i++) {
        const struct fzt_item *it = &ctx->all_items.items[pool->items[i]];
        any = it->has_tags && it->tags.len > 0;
    }
    if (!any) return false;
    struct fzt_strings terms = {0};
    fzt_fields(query, &terms);
    fzt_tag_terms_clear(&ctx->tag_terms);
    struct fzt_indexes matching = {0};
    for (size_t i = 0; i < pool->len; i++) *FZT_PUSH(&matching) = pool->items[i];
    struct fzt_strings taken = {0};
    bool unresolved = false;
    for (size_t t = 0; t < terms.len; t++) {
        str term = fzt_str(&terms.items[t]);
        struct fzt_strings vocab = {0};
        tag_vocabulary(ctx, &matching, &vocab);
        struct fzt_strings tags = {0};
        tags_starting_with(term, &vocab, &taken, &tags);
        fzt_strings_drop(&vocab);
        struct fzt_tag_term *resolved = FZT_PUSH(&ctx->tag_terms);
        fzt_set(&resolved->term, term);
        fzt_set(&resolved->tag, shortest_tag(&tags));
        fzt_strings_copy(&resolved->tags, &tags);
        if (tags.len == 0) {
            unresolved = true;
            fzt_strings_drop(&tags);
            continue;
        }
        size_t kept = 0;
        for (size_t i = 0; i < matching.len; i++) {
            const struct fzt_item *it = &ctx->all_items.items[matching.items[i]];
            bool keep = false;
            for (size_t k = 0; k < tags.len && !keep; k++) keep = has_search_tag(it, fzt_str(&tags.items[k]));
            if (keep) matching.items[kept++] = matching.items[i];
        }
        matching.len = kept;
        for (size_t k = 0; k < tags.len; k++) {
            if (!fzt_strings_has(&taken, fzt_str(&tags.items[k]))) fzt_strings_push(&taken, fzt_str(&tags.items[k]));
        }
        fzt_strings_drop(&tags);
    }
    fzt_matches_clear(&ctx->filtered);
    if (!unresolved) {
        for (size_t i = 0; i < matching.len; i++) {
            struct fzt_match *m = FZT_PUSH(&ctx->filtered);
            m->idx = matching.items[i];
            size_t n = ctx->all_items.items[m->idx].fields.len;
            for (size_t f = 0; f < n; f++) (void)FZT_PUSH(&m->match_indices);
        }
    }
    fzt_strings_drop(&taken);
    FZT_LIST_DROP(&matching);
    fzt_strings_drop(&terms);
    return true;
}

void fzt_tag_result_rows(const struct fzt_context *ctx, struct fzt_rows *out) {
    for (size_t i = 0; i < ctx->filtered.len; i++) {
        int64_t idx = fzt_find_in_all(ctx, &ctx->filtered.items[i]);
        if (idx >= 0) *FZT_PUSH(out) = (struct fzt_row){.idx = (size_t)idx, .flat = true};
    }
}

// The last place needle occurs in s (Rust's str::rfind).
static bool rfind(str s, str needle, size_t *at) {
    if (needle.len > s.len) return false;
    for (size_t i = s.len - needle.len + 1; i-- > 0;) {
        if (str_eq(str_slice(s, i, needle.len), needle)) {
            *at = i;
            return true;
        }
    }
    return false;
}

bool fzt_completed_tag_query(const struct fzt_context *ctx, struct buf *out) {
    if (!fzt_tag_search_active(ctx)) return false;
    const struct fzt_tag_term *last = &ctx->tag_terms.items[ctx->tag_terms.len - 1];
    struct buf q = {0};
    fzt_query_text(ctx, &q);
    str qs = fzt_str(&q);
    str term = fzt_str(&last->term);
    size_t cut = 0;
    bool ok = rfind(qs, term, &cut) && last->tag.len > 0 && cut + term.len >= qs.len;
    if (ok) {
        fzt_add(out, str_slice(qs, 0, cut));
        fzt_add(out, fzt_str(&last->tag));
        fzt_add_byte(out, ' ');
    }
    fzt_text_drop(&q);
    return ok;
}

bool fzt_complete_tag_term(struct fzt_context *ctx) {
    struct buf q = {0};
    bool ok = fzt_completed_tag_query(ctx, &q);
    if (ok) {
        fzt_runes_set(&ctx->query, fzt_str(&q));
        ctx->cursor = (int64_t)ctx->query.len;
    }
    fzt_text_drop(&q);
    return ok;
}

void fzt_tag_ghost(const struct fzt_context *ctx, struct buf *out) {
    if (!fzt_tag_search_active(ctx)) return;
    const struct fzt_tag_term *last = &ctx->tag_terms.items[ctx->tag_terms.len - 1];
    struct buf q = {0};
    fzt_query_text(ctx, &q);
    str tag = fzt_str(&last->tag);
    str term = fzt_str(&last->term);
    if (str_ends_with(fzt_str(&q), term) && tag.len > term.len &&
        fzt_equal_fold(str_slice(tag, 0, term.len), term)) {
        fzt_byte_slice(out, tag, term.len, tag.len);
    }
    fzt_text_drop(&q);
}
