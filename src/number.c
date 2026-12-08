// Numbers to and from text, through the C library's, which finds a string's end by its zero: the
// text is copied into a buffer of ours that ends in one.
#include "internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A decimal float, all of s or nothing (Rust's str::parse::<f64> on what reaches it).
bool fzt_parse_decimal(str s, double *f) {
    if (s.len == 0 || s.len > 400) return false;
    for (size_t i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-')) return false;
    }
    char text[401];
    memcpy(text, s.ptr, s.len);
    text[s.len] = 0;
    char *end = nullptr;
    *f = strtod(text, &end);
    // The text is ours and ends in the zero written above: all of it was read when that is next.
    return end != nullptr && *end == 0;
}

// Go's strconv.FormatFloat(f, 'g', -1, 64) as yaml.v3 writes it.
void fzt_format_float(struct buf *out, double f) {
    if (isnan(f)) {
        fzt_add(out, STR(".nan"));
        return;
    }
    if (isinf(f)) {
        fzt_add(out, f > 0 ? STR(".inf") : STR("-.inf"));
        return;
    }
    if (f == 0) {
        fzt_add(out, signbit(f) ? STR("-0") : STR("0"));
        return;
    }
    // The shortest digits that read back as f.
    char sci[64];
    for (int prec = 0; prec < 17; prec++) {
        (void)snprintf(sci, sizeof sci, "%.*e", prec, fabs(f));
        if (strtod(sci, nullptr) == fabs(f)) break;
    }
    char digits[32] = {0};
    size_t nd = 0;
    size_t i = 0;
    for (; sci[i] != 0 && sci[i] != 'e'; i++) {
        if (sci[i] != '.') digits[nd++] = sci[i];
    }
    int exp = (int)strtol(&sci[i + 1], nullptr, 10);
    if (f < 0) fzt_add_byte(out, '-');
    if (exp < -4 || exp >= 6) {
        fzt_add_byte(out, digits[0]);
        if (nd > 1) {
            fzt_add_byte(out, '.');
            fzt_add(out, (str){&digits[1], nd - 1});
        }
        fzt_addf(out, "e%c%02d", exp < 0 ? '-' : '+', exp < 0 ? -exp : exp);
        return;
    }
    int dp = exp + 1;
    if (dp <= 0) {
        fzt_add(out, STR("0."));
        for (int k = 0; k < -dp; k++) fzt_add_byte(out, '0');
        fzt_add(out, (str){digits, nd});
    } else if ((size_t)dp >= nd) {
        fzt_add(out, (str){digits, nd});
        for (size_t k = nd; k < (size_t)dp; k++) fzt_add_byte(out, '0');
    } else {
        fzt_add(out, (str){digits, (size_t)dp});
        fzt_add_byte(out, '.');
        fzt_add(out, (str){&digits[dp], nd - (size_t)dp});
    }
}
