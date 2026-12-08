// What fzt's sources share and don't export.
#ifndef FZT_INTERNAL_H
#define FZT_INTERNAL_H

#include "fzt.h"

#include <uniseg.h>

// A text's characters at its byte offsets: fzt walks names character by character, as the
// Rust's Vec<char> did.
static inline bool fzt_rune_eq_fold_char(uint32_t a, uint32_t b) {
    return fzt_to_lower(a) == fzt_to_lower(b);
}

// Stable sort of n elements of size bytes by less (a merge sort: the Rust's sort_by is stable).
void fzt_stable_sort(void *items, size_t n, size_t size, bool (*less)(const void *a, const void *b, void *ctx),
                     void *ctx);

#endif
