// house: counter
// Menus in fzt's YAML tree format, read through libyaml's events as yaml.v3 reads them into the Go
// fzt's fields: at the top level a scalar is its text as written; under `children`, which the Go
// fzt decoded generically and encoded again, a number or boolean comes back in yaml.v3's spelling
// (`0x1F` as `31`, `True` as `true`).
#include "internal.h"

#include <yaml.h>

#include <math.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- The document as nodes

enum node_kind : uint8_t {
    node_scalar,
    node_seq,
    node_map,
};

// A node: a scalar's text and whether it is plain (unquoted, not tagged !!str) so it resolves to a
// type; a sequence's items or a mapping's keys and values, in turn, as node indexes.
struct node {
    enum node_kind kind;
    bool plain;
    struct buf text;
    struct fzt_indexes kids;
};

struct anchor {
    struct buf name;
    size_t node;
};

struct doc {
    struct {
        struct node *items;
        size_t len;
        size_t cap;
    } nodes;
    struct {
        struct anchor *items;
        size_t len;
        size_t cap;
    } anchors;
    // The open sequences and mappings, innermost last, with their anchors.
    struct fzt_indexes open;
    struct fzt_strings open_anchors;
    bool has_root;
    size_t root;
    size_t docs;
};

static void doc_drop(struct doc *d) {
    for (size_t i = 0; i < d->nodes.len; i++) {
        fzt_text_drop(&d->nodes.items[i].text);
        fzt_list_drop(&d->nodes.items[i].kids);
    }
    fzt_list_drop(&d->nodes);
    for (size_t i = 0; i < d->anchors.len; i++) fzt_text_drop(&d->anchors.items[i].name);
    fzt_list_drop(&d->anchors);
    fzt_list_drop(&d->open);
    fzt_strings_drop(&d->open_anchors);
}

static size_t new_node(struct doc *d, enum node_kind kind) {
    FZT_PUSH(&d->nodes)->kind = kind;
    return d->nodes.len - 1;
}

static str c_text(const yaml_char_t *s) {
    return s == nullptr ? (str){"", 0} : str_from((const char *)s);
}

// A finished node goes into what is open, or is the first document's root.
static void finish(struct doc *d, size_t node, str anchor) {
    if (anchor.len > 0) {
        struct anchor *a = FZT_PUSH(&d->anchors);
        fzt_set(&a->name, anchor);
        a->node = node;
    }
    if (d->open.len > 0) {
        size_t parent = d->open.items[d->open.len - 1];
        *FZT_PUSH(&d->nodes.items[parent].kids) = node;
        return;
    }
    if (d->docs == 1 && !d->has_root) {
        d->has_root = true;
        d->root = node;
    }
}

static void open_node(struct doc *d, enum node_kind kind, str anchor) {
    *FZT_PUSH(&d->open) = new_node(d, kind);
    fzt_strings_push(&d->open_anchors, anchor);
}

static void close_node(struct doc *d) {
    if (d->open.len == 0) return;
    size_t node = d->open.items[--d->open.len];
    struct buf anchor = d->open_anchors.items[--d->open_anchors.len];
    finish(d, node, fzt_str(&anchor));
    fzt_text_drop(&anchor);
}

static bool on_event(struct doc *d, const yaml_event_t *ev) {
    switch (ev->type) {
    case YAML_DOCUMENT_START_EVENT:
        d->docs++;
        return true;
    case YAML_SCALAR_EVENT: {
        size_t n = new_node(d, node_scalar);
        struct node *node = &d->nodes.items[n];
        fzt_set(&node->text, (str){(const char *)ev->data.scalar.value, ev->data.scalar.length});
        bool tagged_str = str_eq(c_text(ev->data.scalar.tag), STR("tag:yaml.org,2002:str"));
        node->plain = ev->data.scalar.style == YAML_PLAIN_SCALAR_STYLE && !tagged_str;
        finish(d, n, c_text(ev->data.scalar.anchor));
        return true;
    }
    case YAML_SEQUENCE_START_EVENT:
        open_node(d, node_seq, c_text(ev->data.sequence_start.anchor));
        return true;
    case YAML_MAPPING_START_EVENT:
        open_node(d, node_map, c_text(ev->data.mapping_start.anchor));
        return true;
    case YAML_SEQUENCE_END_EVENT:
    case YAML_MAPPING_END_EVENT:
        close_node(d);
        return true;
    case YAML_ALIAS_EVENT: {
        str name = c_text(ev->data.alias.anchor);
        for (size_t i = d->anchors.len; i-- > 0;) {
            if (str_eq(fzt_str(&d->anchors.items[i].name), name)) {
                finish(d, d->anchors.items[i].node, STR(""));
                return true;
            }
        }
        // An anchor not (yet) defined reads as an empty plain scalar.
        size_t n = new_node(d, node_scalar);
        d->nodes.items[n].plain = true;
        finish(d, n, STR(""));
        return true;
    }
    case YAML_STREAM_END_EVENT:
        return false;
    case YAML_NO_EVENT:
    case YAML_STREAM_START_EVENT:
    case YAML_DOCUMENT_END_EVENT:
        return true;
    }
    return true;
}

static enum status parse(str content, struct doc *d, struct error *err) {
    yaml_parser_t parser;
    if (!yaml_parser_initialize(&parser)) {
        error_set(err, "parsing YAML: out of memory");
        return status_failed;
    }
    yaml_parser_set_input_string(&parser, (const unsigned char *)content.ptr, content.len);
    enum status st = status_ok;
    for (bool more = true; more;) {
        yaml_event_t ev;
        if (!yaml_parser_parse(&parser, &ev)) {
            if (parser.context != nullptr) {
                error_set(err, "parsing YAML: %s %s at line %zu column %zu", parser.context, parser.problem,
                          parser.problem_mark.line + 1, parser.problem_mark.column + 1);
            } else {
                error_set(err, "parsing YAML: %s at line %zu column %zu",
                          parser.problem != nullptr ? parser.problem : "bad input", parser.problem_mark.line + 1,
                          parser.problem_mark.column + 1);
            }
            st = status_failed;
            break;
        }
        more = on_event(d, &ev);
        yaml_event_delete(&ev);
    }
    yaml_parser_delete(&parser);
    return st;
}

// --- What yaml.v3 resolves a plain scalar to

enum resolved_kind : uint8_t {
    resolved_null,
    resolved_bool,
    resolved_int,
    resolved_float,
    resolved_str,
};

struct resolved {
    enum resolved_kind kind;
    bool b;
    bool negative; // an int's sign, and its magnitude in u
    uint64_t u;
    double f;
};

static bool one_of(str s, const char *const *words) {
    for (size_t i = 0; words[i] != nullptr; i++) {
        if (str_eq(s, str_from(words[i]))) return true;
    }
    return false;
}

static bool yaml_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static int digit_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

// Go's strconv.ParseInt(s, 0, 64), then ParseUint(s, 0, 64).
static bool parse_go_int(str s, struct resolved *r) {
    if (s.len == 0) return false;
    bool neg = s.ptr[0] == '-';
    bool plus = s.ptr[0] == '+';
    str digits = (neg || plus) ? str_slice(s, 1, s.len - 1) : s;
    unsigned radix = 10;
    str body = digits;
    if (digits.len >= 2 && digits.ptr[0] == '0' && (digits.ptr[1] == 'x' || digits.ptr[1] == 'X')) {
        radix = 16;
        body = str_slice(digits, 2, digits.len - 2);
    } else if (digits.len >= 2 && digits.ptr[0] == '0' && (digits.ptr[1] == 'o' || digits.ptr[1] == 'O')) {
        radix = 8;
        body = str_slice(digits, 2, digits.len - 2);
    } else if (digits.len >= 2 && digits.ptr[0] == '0' && (digits.ptr[1] == 'b' || digits.ptr[1] == 'B')) {
        radix = 2;
        body = str_slice(digits, 2, digits.len - 2);
    } else if (digits.len > 1 && digits.ptr[0] == '0') {
        radix = 8;
        body = str_slice(digits, 1, digits.len - 1);
    }
    if (body.len == 0) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < body.len; i++) {
        int d = digit_value(body.ptr[i]);
        if (d >= (int)radix) return false;
        // Past u64 it is not an int, whatever the sign.
        if (ckd_mul(&v, v, radix) || ckd_add(&v, v, (uint64_t)d)) return false;
    }
    if (neg) {
        if (v > (uint64_t)INT64_MAX + 1) return false;
    } else if (plus && v > (uint64_t)INT64_MAX) {
        return false;
    }
    r->kind = resolved_int;
    r->negative = neg && v != 0;
    r->u = v;
    return true;
}

// yaml.v3's float pattern: ^[-+]?(\.[0-9]+|[0-9]+(\.[0-9]*)?)([eE][-+]?[0-9]+)?$
static bool is_yaml_float(str s) {
    size_t i = 0;
    size_t n = s.len;
    if (i < n && (s.ptr[i] == '-' || s.ptr[i] == '+')) i++;
    size_t start = 0;
    if (i < n && s.ptr[i] == '.') {
        i++;
        start = i;
        while (i < n && yaml_is_digit(s.ptr[i])) i++;
        if (i == start) return false;
    } else {
        start = i;
        while (i < n && yaml_is_digit(s.ptr[i])) i++;
        if (i == start) return false;
        if (i < n && s.ptr[i] == '.') {
            i++;
            while (i < n && yaml_is_digit(s.ptr[i])) i++;
        }
    }
    if (i < n && (s.ptr[i] == 'e' || s.ptr[i] == 'E')) {
        i++;
        if (i < n && (s.ptr[i] == '-' || s.ptr[i] == '+')) i++;
        start = i;
        while (i < n && yaml_is_digit(s.ptr[i])) i++;
        if (i == start) return false;
    }
    return i == n;
}

// A decimal float, all of s or nothing (Rust's str::parse::<f64> on what reaches it).
static bool parse_float(str s, double *f) {
    if (s.len == 0 || s.len > 400) return false;
    for (size_t i = 0; i < s.len; i++) {
        char c = s.ptr[i];
        if (!(yaml_is_digit(c) || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-')) return false;
    }
    char text[401];
    memcpy(text, s.ptr, s.len);
    text[s.len] = 0;
    char *end = nullptr;
    *f = strtod(text, &end);
    // The text is ours and ends in the zero written above: all of it was read when that is next.
    return end != nullptr && *end == 0;
}

static struct resolved resolve(str text) {
    static const char *const nulls[] = {"", "~", "null", "Null", "NULL", nullptr};
    static const char *const trues[] = {"true", "True", "TRUE", nullptr};
    static const char *const falses[] = {"false", "False", "FALSE", nullptr};
    static const char *const infs[] = {".inf", ".Inf", ".INF", "+.inf", "+.Inf", "+.INF", nullptr};
    static const char *const neg_infs[] = {"-.inf", "-.Inf", "-.INF", nullptr};
    static const char *const nans[] = {".nan", ".NaN", ".NAN", nullptr};
    struct resolved r = {.kind = resolved_str};
    if (one_of(text, nulls)) return (struct resolved){.kind = resolved_null};
    if (one_of(text, trues)) return (struct resolved){.kind = resolved_bool, .b = true};
    if (one_of(text, falses)) return (struct resolved){.kind = resolved_bool, .b = false};
    if (one_of(text, infs)) return (struct resolved){.kind = resolved_float, .f = INFINITY};
    if (one_of(text, neg_infs)) return (struct resolved){.kind = resolved_float, .f = -INFINITY};
    if (one_of(text, nans)) return (struct resolved){.kind = resolved_float, .f = NAN};
    char first = text.ptr[0];
    if (first == '.') {
        if (parse_float(text, &r.f)) r.kind = resolved_float;
        return r;
    }
    if (!(yaml_is_digit(first) || first == '+' || first == '-')) return r;
    struct buf plain = {0};
    for (size_t i = 0; i < text.len; i++) {
        if (text.ptr[i] != '_') fzt_add_byte(&plain, text.ptr[i]);
    }
    str p = fzt_str(&plain);
    if (!parse_go_int(p, &r) && is_yaml_float(p) && parse_float(p, &r.f)) r.kind = resolved_float;
    fzt_text_drop(&plain);
    return r;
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
    char digits[32];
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

// --- Entries

struct entry {
    struct buf name;
    struct buf description;
    struct buf url;
    struct buf action;
    bool hidden;
    bool quick;
    struct buf input;
    bool has_tags;
    struct fzt_strings tags;
    bool checklist;
    bool ticked;
    bool has_children;
    size_t children;
};

static void entry_drop(struct entry *e) {
    fzt_text_drop(&e->name);
    fzt_text_drop(&e->description);
    fzt_text_drop(&e->url);
    fzt_text_drop(&e->action);
    fzt_text_drop(&e->input);
    fzt_strings_drop(&e->tags);
}

struct entries {
    struct entry *items;
    size_t len;
    size_t cap;
};

static void entries_drop(struct entries *list) {
    for (size_t i = 0; i < list->len; i++) entry_drop(&list->items[i]);
    fzt_list_drop(list);
}

static const char *kind_name(const struct node *n) {
    switch (n->kind) {
    case node_scalar: return "!!str";
    case node_seq: return "!!seq";
    case node_map: return "!!map";
    }
    return "!!str";
}

static bool is_null(const struct node *n) {
    return n->kind == node_scalar && n->plain && resolve(fzt_str(&n->text)).kind == resolved_null;
}

// A scalar read into a string field: its text, or with generic (under `children`) yaml.v3's
// spelling of what it resolves to. Null leaves the field empty.
static enum status string_field(const struct node *n, bool generic, struct buf *out, struct error *err) {
    if (n->kind != node_scalar) {
        error_set(err, "cannot unmarshal %s into string", kind_name(n));
        return status_failed;
    }
    str text = fzt_str(&n->text);
    out->len = 0;
    if (!n->plain) {
        fzt_set(out, text);
        return status_ok;
    }
    struct resolved r = resolve(text);
    switch (r.kind) {
    case resolved_null:
        return status_ok;
    case resolved_bool:
        fzt_set(out, generic ? (r.b ? STR("true") : STR("false")) : text);
        return status_ok;
    case resolved_int:
        if (!generic) {
            fzt_set(out, text);
        } else {
            fzt_addf(out, "%s%llu", r.negative ? "-" : "", (unsigned long long)r.u);
        }
        return status_ok;
    case resolved_float:
        if (!generic) {
            fzt_set(out, text);
        } else {
            fzt_format_float(out, r.f);
        }
        return status_ok;
    case resolved_str:
        fzt_set(out, text);
        return status_ok;
    }
    return status_ok;
}

static enum status bool_field(const struct node *n, bool *out, struct error *err) {
    if (n->kind != node_scalar) {
        error_set(err, "cannot unmarshal %s into bool", kind_name(n));
        return status_failed;
    }
    str text = fzt_str(&n->text);
    if (n->plain) {
        struct resolved r = resolve(text);
        if (r.kind == resolved_null) {
            *out = false;
            return status_ok;
        }
        if (r.kind == resolved_bool) {
            *out = r.b;
            return status_ok;
        }
    }
    static const char *const yes[] = {"y", "Y", "yes", "Yes", "YES", "on", "On", "ON", nullptr};
    static const char *const no[] = {"n", "N", "no", "No", "NO", "off", "Off", "OFF", nullptr};
    if (one_of(text, yes)) {
        *out = true;
        return status_ok;
    }
    if (one_of(text, no)) {
        *out = false;
        return status_ok;
    }
    error_set(err, "cannot unmarshal !!str `%.*s` into bool", (int)text.len, text.ptr);
    return status_failed;
}

STATUS static enum status read_entries(const struct doc *d, size_t node, bool generic, struct entries *out,
                                       struct error *err);

STATUS static enum status read_entry(const struct doc *d, size_t node, bool generic, struct entry *e,
                                     struct error *err) {
    const struct node *n = &d->nodes.items[node];
    if (is_null(n)) return status_ok;
    if (n->kind == node_scalar) {
        error_set(err, "cannot unmarshal !!str `%.*s` into core.YAMLEntry", (int)n->text.len, fzt_str(&n->text).ptr);
        return status_failed;
    }
    if (n->kind == node_seq) {
        error_set(err, "cannot unmarshal !!seq into core.YAMLEntry");
        return status_failed;
    }
    struct fzt_strings seen = {0};
    enum status st = status_ok;
    for (size_t k = 0; k + 1 < n->kids.len && st == status_ok; k += 2) {
        const struct node *key = &d->nodes.items[n->kids.items[k]];
        const struct node *value = &d->nodes.items[n->kids.items[k + 1]];
        if (key->kind != node_scalar) continue;
        str name = fzt_str(&key->text);
        if (fzt_strings_has(&seen, name)) {
            error_set(err, "mapping key \"%.*s\" already defined", (int)name.len, name.ptr);
            st = status_failed;
            break;
        }
        fzt_strings_push(&seen, name);
        if (str_eq(name, STR("name"))) {
            st = string_field(value, generic, &e->name, err);
        } else if (str_eq(name, STR("description"))) {
            st = string_field(value, generic, &e->description, err);
        } else if (str_eq(name, STR("url"))) {
            st = string_field(value, generic, &e->url, err);
        } else if (str_eq(name, STR("action"))) {
            st = string_field(value, generic, &e->action, err);
        } else if (str_eq(name, STR("input"))) {
            st = string_field(value, generic, &e->input, err);
        } else if (str_eq(name, STR("hidden"))) {
            st = bool_field(value, &e->hidden, err);
        } else if (str_eq(name, STR("quick"))) {
            st = bool_field(value, &e->quick, err);
        } else if (str_eq(name, STR("checklist"))) {
            st = bool_field(value, &e->checklist, err);
        } else if (str_eq(name, STR("ticked"))) {
            st = bool_field(value, &e->ticked, err);
        } else if (str_eq(name, STR("tags"))) {
            fzt_strings_drop(&e->tags);
            e->has_tags = false;
            if (is_null(value)) continue;
            if (value->kind != node_seq) {
                error_set(err, "cannot unmarshal %s into []string", kind_name(value));
                st = status_failed;
                break;
            }
            e->has_tags = true;
            struct buf tag = {0};
            for (size_t t = 0; t < value->kids.len && st == status_ok; t++) {
                st = string_field(&d->nodes.items[value->kids.items[t]], generic, &tag, err);
                if (st == status_ok) fzt_strings_push(&e->tags, fzt_str(&tag));
            }
            fzt_text_drop(&tag);
        } else if (str_eq(name, STR("children"))) {
            e->has_children = !is_null(value);
            e->children = n->kids.items[k + 1];
        }
    }
    fzt_strings_drop(&seen);
    return st;
}

STATUS static enum status read_entries(const struct doc *d, size_t node, bool generic, struct entries *out,
                                       struct error *err) {
    const struct node *n = &d->nodes.items[node];
    if (is_null(n)) return status_ok;
    if (n->kind != node_seq) {
        error_set(err, "cannot unmarshal %s into []core.YAMLEntry", kind_name(n));
        return status_failed;
    }
    for (size_t i = 0; i < n->kids.len; i++) {
        if (read_entry(d, n->kids.items[i], generic, FZT_PUSH(out), err) != status_ok) return status_failed;
    }
    return status_ok;
}

// yaml.v3's parseTimestamp: four digits and a dash, then what Go's time.Parse takes for one of
// `2006-1-2T15:4:5.999999999Z07:00`, the same with `t`, `2006-1-2 15:4:5.999999999` or `2006-1-2`.
// Go's getnum: one digit, or two when the second is one.
static bool num(str v, size_t *at, unsigned *out) {
    if (*at >= v.len || !yaml_is_digit(v.ptr[*at])) return false;
    unsigned a = (unsigned)(v.ptr[*at] - '0');
    (*at)++;
    if (*at < v.len && yaml_is_digit(v.ptr[*at])) {
        a = a * 10 + (unsigned)(v.ptr[*at] - '0');
        (*at)++;
    }
    *out = a;
    return true;
}

static bool lit(str v, size_t *at, char c) {
    if (*at >= v.len || v.ptr[*at] != c) return false;
    (*at)++;
    return true;
}

static bool clock(str v, size_t *at) {
    unsigned h = 0;
    unsigned m = 0;
    unsigned sec = 0;
    if (!num(v, at, &h) || !lit(v, at, ':') || !num(v, at, &m) || !lit(v, at, ':') || !num(v, at, &sec)) return false;
    if (h >= 24 || m >= 60 || sec >= 60) return false;
    // An optional fraction: a period or comma and digits.
    if (*at + 1 < v.len && (v.ptr[*at] == '.' || v.ptr[*at] == ',') && yaml_is_digit(v.ptr[*at + 1])) {
        (*at)++;
        while (*at < v.len && yaml_is_digit(v.ptr[*at])) (*at)++;
    }
    return true;
}

static bool zone(str v) {
    if (str_eq(v, STR("Z"))) return true;
    if (v.len != 6 || !(v.ptr[0] == '+' || v.ptr[0] == '-') || v.ptr[3] != ':') return false;
    if (!yaml_is_digit(v.ptr[1]) || !yaml_is_digit(v.ptr[2]) || !yaml_is_digit(v.ptr[4]) || !yaml_is_digit(v.ptr[5])) return false;
    int h = (v.ptr[1] - '0') * 10 + (v.ptr[2] - '0');
    int m = (v.ptr[4] - '0') * 10 + (v.ptr[5] - '0');
    return h <= 24 && m <= 60;
}

static bool is_yaml_timestamp(str s) {
    if (s.len < 5 || s.ptr[4] != '-') return false;
    unsigned year = 0;
    for (size_t i = 0; i < 4; i++) {
        if (!yaml_is_digit(s.ptr[i])) return false;
        year = year * 10 + (unsigned)(s.ptr[i] - '0');
    }
    size_t at = 5;
    unsigned month = 0;
    unsigned day = 0;
    if (!num(s, &at, &month) || !lit(s, &at, '-') || !num(s, &at, &day)) return false;
    if (month < 1 || month > 12 || day > 31) return false;
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    unsigned days = month == 2 ? (leap ? 29 : 28) : (month == 4 || month == 6 || month == 9 || month == 11) ? 30 : 31;
    if (day < 1 || day > days) return false;
    if (at == s.len) return true;
    char sep = s.ptr[at++];
    if (sep == 'T' || sep == 't') return clock(s, &at) && zone(str_slice(s, at, s.len - at));
    if (sep == ' ') return clock(s, &at) && at == s.len;
    return false;
}

// Whether a plain scalar under `children` decodes to a Go string.
static bool children_is_string(str text) {
    return !is_yaml_timestamp(text) && resolve(text).kind == resolved_str;
}

STATUS static enum status flatten(const struct doc *d, struct entries *list, int64_t depth, int64_t parent,
                                  str parent_path, struct fzt_items *items, struct error *err) {
    for (size_t i = 0; i < list->len; i++) {
        struct entry *e = &list->items[i];
        size_t my_idx = items->len;
        struct fzt_item *it = fzt_items_push(items);
        fzt_strings_push(&it->fields, fzt_str(&e->name));
        if (e->description.len > 0) fzt_strings_push(&it->fields, fzt_str(&e->description));
        if (parent_path.len > 0) {
            fzt_add(&it->path, parent_path);
            fzt_add(&it->path, STR(" › "));
        }
        fzt_add(&it->path, fzt_str(&e->name));
        if (e->url.len > 0) {
            fzt_item_set_action(it, STR("url"), fzt_str(&e->url));
        } else if (e->action.len > 0) {
            fzt_item_set_action(it, STR("command"), fzt_str(&e->action));
        }
        it->depth = depth;
        it->parent_idx = parent;
        it->has_children = e->has_children;
        it->hidden = e->hidden;
        it->quick = e->quick;
        it->input = e->input;
        e->input = (struct buf){0};
        it->has_tags = e->has_tags;
        it->tags = e->tags;
        e->tags = (struct fzt_strings){0};
        it->checklist = e->checklist;
        it->ticked = e->ticked;
        it->property_of = -1;
        if (parent >= 0) *FZT_PUSH(&items->items[parent].children) = my_idx;
        if (!e->has_children) continue;
        const struct node *kids = &d->nodes.items[e->children];
        // yaml.v3 decodes children into an interface{}: only a string goes the file route (refused
        // here, as menus given as text name no files); a number, bool or timestamp is a folder
        // with nothing in it.
        if (kids->kind == node_scalar && (!kids->plain || children_is_string(fzt_str(&kids->text)))) {
            struct buf q = {0};
            fzt_quote(&q, fzt_str(&e->name));
            error_set(err, "resolving children for %.*s: menus given as text can't name files", (int)q.len,
                      fzt_str(&q).ptr);
            fzt_text_drop(&q);
            return status_failed;
        }
        if (kids->kind != node_seq) continue;
        struct entries inline_kids = {0};
        struct error inner;
        enum status st = read_entries(d, e->children, true, &inline_kids, &inner);
        if (st != status_ok) {
            struct buf q = {0};
            fzt_quote(&q, fzt_str(&e->name));
            error_set(err, "parsing inline children for %.*s: %s", (int)q.len, fzt_str(&q).ptr, inner.text);
            fzt_text_drop(&q);
        } else {
            // The path is copied: items may move as the children are pushed.
            struct buf path = fzt_text(fzt_str(&items->items[my_idx].path));
            st = flatten(d, &inline_kids, depth + 1, (int64_t)my_idx, fzt_str(&path), items, err);
            fzt_text_drop(&path);
        }
        entries_drop(&inline_kids);
        if (st != status_ok) return st;
    }
    return status_ok;
}

enum status fzt_load_yaml(str content, struct fzt_items *out, struct error *err) {
    struct doc d = {0};
    enum status st = parse(content, &d, err);
    if (st == status_ok && d.has_root) {
        struct entries top = {0};
        struct error inner;
        st = read_entries(&d, d.root, false, &top, &inner);
        if (st != status_ok) {
            error_set(err, "parsing YAML: %s", inner.text);
        } else {
            st = flatten(&d, &top, 0, -1, STR(""), out, err);
        }
        entries_drop(&top);
    }
    doc_drop(&d);
    return st;
}
