// fzt, the home PCs' fuzzy menu: tiered fuzzy search over a tree, folders, tag search,
// checklists, the `/` key pop-up and the `:` palette, an engine that takes key presses and
// answers with what to draw.
//
// Every text fzt owns is a struct buf from the heap (alloc_heap); a zeroed one is empty and takes
// the heap on its first write through fzt's text calls. A list is items, len and cap, grown by
// FZT_PUSH and given back by FZT_LIST_DROP (its items' own memory first, by their drop call).
#ifndef FZT_H
#define FZT_H

#include <base.h>
#include <platform/thread.h>
#include <tui_event.h>

#include <stdint.h>

// --- Lists ----------------------------------------------------------------------------------------

struct fzt_strings {
    struct buf *items;
    size_t len;
    size_t cap;
};

struct fzt_indexes {
    size_t *items;
    size_t len;
    size_t cap;
};

struct fzt_ints {
    int64_t *items;
    size_t len;
    size_t cap;
};

// Text as characters (the Rust's Vec<char>): the query and the prompt's text.
struct fzt_runes {
    uint32_t *items;
    size_t len;
    size_t cap;
};

// One zeroed item more at the end of list, and a pointer to it.
#define FZT_PUSH(list)                                                                                             \
    ((typeof((list)->items))fzt_list_grow_((void *)&(list)->items, &(list)->len, &(list)->cap,                     \
                                           sizeof *(list)->items, alignof(typeof(*(list)->items))))
void *fzt_list_grow_(void *items, size_t *len, size_t *cap, size_t size, size_t align);
// Gives back a list's array (not what its items hold) and leaves it empty.
#define FZT_LIST_DROP(list)                                                                                        \
    do {                                                                                                           \
        if ((list)->items != nullptr) ALLOC_DROP(alloc_heap(), (list)->items, (list)->cap);                        \
        (list)->items = nullptr;                                                                                   \
        (list)->len = 0;                                                                                           \
        (list)->cap = 0;                                                                                           \
    } while (0)
// Room for need items in all.
#define FZT_RESERVE(list, need)                                                                                    \
    fzt_list_reserve_((void *)&(list)->items, (list)->len, &(list)->cap, (need), sizeof *(list)->items,           \
                      alignof(typeof(*(list)->items)))
void fzt_list_reserve_(void *items, size_t len, size_t *cap, size_t need, size_t size, size_t align);

// --- Text -----------------------------------------------------------------------------------------

// Empties b and writes s into it.
void fzt_set(struct buf *b, str s);
// Appends s.
void fzt_add(struct buf *b, str s);
void fzt_add_byte(struct buf *b, char c);
void fzt_add_rune(struct buf *b, uint32_t r);
[[gnu::format(printf, 2, 3)]] void fzt_addf(struct buf *b, const char *format, ...);
void fzt_text_drop(struct buf *b);
// A new buf holding s.
struct buf fzt_text(str s);
str fzt_str(const struct buf *b);

void fzt_strings_push(struct fzt_strings *list, str s);
void fzt_strings_drop(struct fzt_strings *list);
void fzt_strings_copy(struct fzt_strings *to, const struct fzt_strings *from);
bool fzt_strings_has(const struct fzt_strings *list, str s);
// The strings joined by sep, appended to out.
void fzt_strings_join(struct buf *out, const struct fzt_strings *list, str sep);

void fzt_runes_set(struct fzt_runes *r, str s);
void fzt_runes_text(const struct fzt_runes *r, struct buf *out);
void fzt_runes_insert(struct fzt_runes *r, size_t at, uint32_t c);
void fzt_runes_remove(struct fzt_runes *r, size_t at, size_t count);
void fzt_runes_copy(struct fzt_runes *to, const struct fzt_runes *from);

// ix/base's utf8_next and utf8_count, under these names for the repos that call them: the next
// character of s at *at, moving past it (an invalid byte is U+FFFD, one byte long).
uint32_t fzt_utf8_next(str s, size_t *at);
// How many characters s holds.
size_t fzt_rune_count(str s);
// Go's unicode.IsSpace: ix/base's utf8_is_space, under the name other repos call.
bool fzt_is_space(uint32_t r);
// Go's strings.Fields: s's words between runs of space.
void fzt_fields(str s, struct fzt_strings *out);
// Go's strings.EqualFold, on bytes, through uniseg's case one character at a time.
bool fzt_equal_fold(str s, str t);
// Go's strconv.Quote, appended to out: ix/gotext's gotext_quote, under the name other repos call.
void fzt_quote(struct buf *out, str s);
// s with Go's space trimmed from both ends: ix/base's utf8_trim_space.
str fzt_trim_space(str s);
// s's bytes from..to, as text: a cut character becomes U+FFFD (Go's JSON of a cut string).
void fzt_byte_slice(struct buf *out, str s, size_t from, size_t to);

// --- Cells ----------------------------------------------------------------------------------------

// The columns s takes in a terminal (uniseg's string width).
size_t fzt_width(str s);

// --- Colours and styles (tcell's numbering) -------------------------------------------------------

typedef uint64_t fzt_color;
#define FZT_COLOR_VALID ((uint64_t)1 << 32U)
#define FZT_COLOR_IS_RGB ((uint64_t)1 << 33U)
#define FZT_COLOR_DEFAULT ((fzt_color)0)
#define FZT_PALETTE(n) ((fzt_color)(FZT_COLOR_VALID + (uint64_t)(n)))
#define FZT_RGB(r, g, b)                                                                                           \
    ((fzt_color)(FZT_COLOR_VALID | FZT_COLOR_IS_RGB | ((uint64_t)(r) << 16U) | ((uint64_t)(g) << 8U) | (uint64_t)(b)))
// tcell.PaletteColor(i) for any int, as an escape may name one past 255.
fzt_color fzt_palette_index(int64_t i);
bool fzt_color_is_rgb(fzt_color c);
// The palette index of a palette colour; false for the default or an RGB colour.
bool fzt_color_index(fzt_color c, uint8_t *index);

enum : uint16_t {
    FZT_BOLD = 1,
    FZT_BLINK = 2,
    FZT_REVERSE = 4,
    FZT_UNDERLINE = 8,
    FZT_DIM = 16,
    FZT_ITALIC = 32,
    FZT_STRIKETHROUGH = 64,
};

struct fzt_style {
    fzt_color fg;
    fzt_color bg;
    uint16_t attrs;
};

bool fzt_style_eq(struct fzt_style a, struct fzt_style b);
struct fzt_style fzt_fg(fzt_color c);

// tcell's named colours fzt draws with.
#define FZT_BLACK FZT_PALETTE(0)
#define FZT_MAROON FZT_PALETTE(1)
#define FZT_GREEN FZT_PALETTE(2)
#define FZT_OLIVE FZT_PALETTE(3)
#define FZT_NAVY FZT_PALETTE(4)
#define FZT_PURPLE FZT_PALETTE(5)
#define FZT_TEAL FZT_PALETTE(6)
#define FZT_SILVER FZT_PALETTE(7)
#define FZT_GRAY FZT_PALETTE(8)
#define FZT_RED FZT_PALETTE(9)
#define FZT_LIME FZT_PALETTE(10)
#define FZT_YELLOW FZT_PALETTE(11)
#define FZT_BLUE FZT_PALETTE(12)
#define FZT_FUCHSIA FZT_PALETTE(13)
#define FZT_AQUA FZT_PALETTE(14)
#define FZT_WHITE FZT_PALETTE(15)
#define FZT_DARK_BLUE FZT_RGB(0x00, 0x00, 0x8b)
#define FZT_DARK_CYAN FZT_RGB(0x00, 0x8b, 0x8b)
#define FZT_DARK_GRAY FZT_RGB(0xa9, 0xa9, 0xa9)
#define FZT_LIGHT_GRAY FZT_RGB(0xd3, 0xd3, 0xd3)

// The roles every fzt renderer draws with.
#define FZT_SELECTION_BG FZT_DARK_BLUE
#define FZT_HIGHLIGHT_FG FZT_GREEN
#define FZT_FOLDER_ICON_FG FZT_YELLOW
#define FZT_FOLDER_NAME_FG FZT_DARK_CYAN
#define FZT_FILE_ICON_FG FZT_WHITE
#define FZT_BORDER_FG FZT_DARK_GRAY
#define FZT_HINT_FG FZT_DARK_GRAY
#define FZT_PROMPT_ACTIVE_FG FZT_YELLOW
#define FZT_QUERY_FG FZT_WHITE
#define FZT_GHOST_FG FZT_DARK_GRAY
#define FZT_HEADER_FG FZT_DARK_CYAN
#define FZT_NAV_MODE_FG FZT_DARK_CYAN
#define FZT_SEARCH_MODE_FG FZT_YELLOW
#define FZT_TITLE_FG FZT_DARK_CYAN
// The search box's background: palette 236, #303030.
#define FZT_PROMPT_SURFACE_BG FZT_PALETTE(236)
#define FZT_SEPARATOR_FG FZT_DARK_GRAY
#define FZT_BREADCRUMB_FG FZT_DARK_CYAN
#define FZT_VERSION_FG FZT_DARK_GRAY
#define FZT_LABEL_FG FZT_DARK_GRAY
#define FZT_PATH_FG FZT_DARK_GRAY
#define FZT_TITLE_SUCCESS_FG FZT_GREEN
#define FZT_TITLE_ERROR_FG FZT_RED
// "Registered but no action": distinct from success.
#define FZT_TITLE_NEUTRAL_FG FZT_LIGHT_GRAY
#define FZT_SYNC_ICON_FG FZT_YELLOW
#define FZT_SYNC_FAILED_FG FZT_RED
#define FZT_TICKED_FG FZT_GREEN
#define FZT_UNTICKED_FG FZT_DARK_GRAY
// The menu under the `/` pop-up, faded so the pop-up reads as on top.
#define FZT_UNDER_POPUP_FG FZT_RGB(0x58, 0x5b, 0x70)
#define FZT_PANEL_HINT_FG FZT_RGB(0x55, 0x55, 0x55)
// A key in the `/` pop-up: light text on the search box's grey.
#define FZT_KEYCAP_STYLE ((struct fzt_style){.fg = FZT_LIGHT_GRAY, .bg = FZT_PROMPT_SURFACE_BG})
// A checklist's boxes, Nerd Font icons two cells wide.
#define FZT_TICKED_ICON 0xF0132U
#define FZT_UNTICKED_ICON 0xF0131U

// The font a renderer painting pixels uses (fzt-picker's file dialog), and its size in points.
#define FZT_DEFAULT_FONT_NAME "CaskaydiaMono NF"
#define FZT_DEFAULT_FONT_SIZE 12U

struct fzt_rgb {
    uint8_t r, g, b;
};
#define FZT_BASE_BG_RGB ((struct fzt_rgb){0x1e, 0x1e, 0x2e})
#define FZT_TEXT_FG_RGB ((struct fzt_rgb){0xcd, 0xd6, 0xf4})
// A colour as a pixel renderer paints it: the named colours as Catppuccin Mocha, the 256-colour
// palette as xterm's, an RGB colour as itself, the default as the default foreground.
struct fzt_rgb fzt_color_to_rgb(fzt_color c);

// --- ANSI in the input ----------------------------------------------------------------------------

struct fzt_styled_rune {
    uint32_t ch;
    struct fzt_style style;
};

struct fzt_styled {
    struct fzt_styled_rune *items;
    size_t len;
    size_t cap;
};

struct fzt_styled_fields {
    struct fzt_styled *items;
    size_t len;
    size_t cap;
};

// The text with its escape sequences taken out (CSI, OSC and character-set choices), appended to
// out.
void fzt_strip_ansi(struct buf *out, str s);
// The text as styled characters: SGR escapes set the style of what follows; others are skipped.
void fzt_parse_ansi(struct fzt_styled *out, str s);

// --- Items ----------------------------------------------------------------------------------------

// One menu row. fields[0] is its name, fields[1] its description.
struct fzt_item {
    int64_t depth;
    // The parent's index in all_items, -1 at the top.
    int64_t parent_idx;
    // One of the item editor's property rows (is_property): property_key of the item at property_of.
    int64_t property_of;
    struct fzt_strings fields;
    struct fzt_indexes children;
    // Its tags; has_tags false where the Go fzt's is nil.
    struct fzt_strings tags;
    // A `/` pop-up row's keys, drawn as keycaps (has_keys).
    struct fzt_strings keys;
    // Each field in its own colours, from ANSI in the input; empty where none.
    struct fzt_styled_fields styled_fields;
    // Its path from the root, `a › b`.
    struct buf path;
    struct buf input;
    // What picking it does (has_action): kind "url", "command", "function", or "key" for a `/`
    // pop-up row.
    struct buf action_kind;
    struct buf action_target;
    struct buf display_condition;
    // What it stands for beyond its name, such as a file's full path.
    struct buf original;
    struct buf property_key;
    // A folder: Enter goes in.
    bool has_children;
    // Left out of the tree view; still searched.
    bool hidden;
    // Out of the tree; kept so indices stay valid.
    bool dropped;
    bool quick;
    bool has_action;
    bool has_tags;
    bool tag_default;
    bool checklist;
    bool ticked;
    bool injected;
    bool has_keys;
    // One of the `:` palette's own rows.
    bool palette;
    // A leaf drawn with the folder icon.
    bool is_dir;
    bool is_property;
};

struct fzt_items {
    struct fzt_item *items;
    size_t len;
    size_t cap;
};

str fzt_item_name(const struct fzt_item *it);
bool fzt_item_has_tag(const struct fzt_item *it, str tag);
bool fzt_item_action_is(const struct fzt_item *it, str kind);
void fzt_item_set_action(struct fzt_item *it, str kind, str target);
void fzt_item_copy(struct fzt_item *to, const struct fzt_item *from);
void fzt_item_drop(struct fzt_item *it);
void fzt_items_drop(struct fzt_items *list);
struct fzt_item *fzt_items_push(struct fzt_items *list);
// A palette's command, pushed onto items: its name and what it does as its two fields, picked as a
// "command" action naming action. ozzy-mari-extravaganza and guitar-tabs each carried a copy (ix/checks'
// twice rule).
void fzt_items_push_command(struct fzt_items *items, str name, str about, str action);

// --- Scoring --------------------------------------------------------------------------------------

// What was typed against a row's name: neither all of it nor its beginning, its beginning, or all of it.
enum fzt_typed : uint8_t { fzt_typed_neither, fzt_typed_start, fzt_typed_name };

// A match's score on each tier, compared name first, then description, then ancestor. A name typed in full comes before
// all that, then one that begins with what was typed.
struct fzt_score {
    enum fzt_typed typed;
    int64_t name;
    int64_t desc;
    int64_t ancestor;
    // A word of the search stands in the name, letter after letter.
    bool whole;
};

int fzt_score_compare(struct fzt_score a, struct fzt_score b);

struct fzt_index_lists {
    struct fzt_indexes *items;
    size_t len;
    size_t cap;
};

void fzt_index_lists_drop(struct fzt_index_lists *l);

// Scores query against text left to right: +1 a match, +2 following the last, +3 at the start or
// after a word boundary; a hyphen matches a space. found is false unless all of query matched.
struct fzt_fuzzy {
    bool found;
    int64_t score;
    struct fzt_indexes indices; // character positions in text
};
struct fzt_fuzzy fzt_fuzzy_match(str text, str query);
void fzt_fuzzy_drop(struct fzt_fuzzy *f);

// Scores an item's fields for query, each term at its best tier. found is false when any term
// matched nowhere. indices holds the matched character positions per field.
bool fzt_score_item(const struct fzt_strings *fields, str query, const struct fzt_ints *search_cols,
                    const struct fzt_strings *ancestor_names, struct fzt_score *score,
                    struct fzt_index_lists *indices);

// --- Lines in ---------------------------------------------------------------------------------------

// Items from lines of text split on delimiter (every character with an empty one). Tiered, the
// first field is the depth and is taken off; with ansi each field keeps its colours.
void fzt_parse_lines(const struct fzt_strings *lines, str delimiter, bool tiered, bool ansi, struct fzt_items *out);

// --- The state --------------------------------------------------------------------------------------

// A search result or a listed row: an all_items index and how it scored.
struct fzt_match {
    size_t idx;
    struct fzt_score score;
    struct fzt_index_lists match_indices;
};

struct fzt_matches {
    struct fzt_match *items;
    size_t len;
    size_t cap;
};

void fzt_matches_clear(struct fzt_matches *m);
void fzt_matches_drop(struct fzt_matches *m);
void fzt_matches_copy(struct fzt_matches *to, const struct fzt_matches *from);

// Which fzt a context is: the menu, the `:` palette, or the `/` pop-up over it.
enum fzt_context_kind : uint8_t {
    fzt_context_normal,
    fzt_context_command,
    fzt_context_keys,
};

// What entering a folder saved, to restore on leaving it.
struct fzt_scope_level {
    int64_t parent_idx;
    struct fzt_runes query;
    int64_t cursor;
    int64_t index;
    int64_t offset;
    // The folders that entering this one opened, closed again on leaving it: itself, and those above it
    // that only a search showed.
    struct fzt_indexes opened;
};

struct fzt_scopes {
    struct fzt_scope_level *items;
    size_t len;
    size_t cap;
};

// Item indexes to true or false (the Rust's HashMap<usize, bool>): a missing index reads false,
// but is told apart from one set false (fzt_flags_empty).
struct fzt_flags {
    uint8_t *on; // 0 missing, 1 false, 2 true
    size_t len;
};

bool fzt_flag(const struct fzt_flags *f, size_t idx);
void fzt_flag_set(struct fzt_flags *f, size_t idx, bool on);
void fzt_flag_remove(struct fzt_flags *f, size_t idx);
// Whether no index is set, true or false.
bool fzt_flags_empty(const struct fzt_flags *f);
void fzt_flags_clear(struct fzt_flags *f);
void fzt_flags_drop(struct fzt_flags *f);

// A tag search's term and what it resolved to: tag "" for not found; tags every tag it matched.
struct fzt_tag_term {
    struct buf term;
    struct buf tag;
    struct fzt_strings tags;
};

struct fzt_tag_terms {
    struct fzt_tag_term *items;
    size_t len;
    size_t cap;
};

void fzt_tag_terms_clear(struct fzt_tag_terms *t);

enum fzt_key : uint8_t {
    fzt_key_rune, // a typed character
    fzt_key_enter,
    fzt_key_escape,
    fzt_key_up,
    fzt_key_down,
    fzt_key_left,
    fzt_key_right,
    fzt_key_tab,
    fzt_key_backtab,
    fzt_key_backspace,
    fzt_key_delete,
    fzt_key_home,
    fzt_key_end,
    fzt_key_pgup,
    fzt_key_pgdn,
    fzt_key_ctrl_c,
    fzt_key_ctrl_u,
    // A key fzt doesn't bind: it does nothing, but counts as input.
    fzt_key_other,
};

// A key press: which key, the character for fzt_key_rune, and Shift.
struct fzt_key_press {
    const char *label; // the keycap
    uint32_t ch;
    enum fzt_key key;
    bool shift;
};

struct fzt_key_presses {
    struct fzt_key_press *items;
    size_t len;
    size_t cap;
};

struct fzt_state;
struct fzt_config;

// What a key or click did: an action ("select:…", "cancel", "prompt:…"), the item a select
// picked, and every ticked row with a pick from a menu holding a checklist.
struct fzt_result {
    struct buf action;
    bool has_item;
    struct fzt_item item;
    struct fzt_items items;
};

void fzt_result_drop(struct fzt_result *r);

// A `/` pop-up row: what the keys do (verb), what that is now (desc), and the keys.
struct fzt_key_action {
    struct buf verb;
    struct buf desc;
    bool has_keys;
    struct fzt_strings keys;
    struct fzt_key_presses press;
    // A row with no key of its own runs this.
    struct fzt_result (*run)(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc);
};

struct fzt_key_actions {
    struct fzt_key_action *items;
    size_t len;
    size_t cap;
};

void fzt_key_actions_drop(struct fzt_key_actions *a);

// One fzt in the context stack: its rows, query and cursor.
struct fzt_context {
    struct fzt_items all_items;
    struct fzt_indexes items;
    struct fzt_matches filtered;
    struct fzt_runes query;
    int64_t cursor;
    struct fzt_tag_terms tag_terms;
    int64_t index;
    int64_t offset;
    struct fzt_flags tree_expanded;
    int64_t tree_cursor;
    int64_t tree_offset;
    bool tree_reveal;
    int64_t tree_reveal_row;
    bool search_active;
    bool nav_mode;
    struct fzt_flags query_expanded;
    struct fzt_scopes scope;
    enum fzt_context_kind kind;
    bool has_prompt_icon;
    uint32_t prompt_icon;
    bool has_tab_ranking;
    struct fzt_matches tab_ranking;
    int64_t tab_at;
    struct fzt_key_actions key_actions;
    struct buf key_for;
    // The column headers, drawn over the rows and never searched.
    struct fzt_items headers;
};

struct fzt_contexts {
    struct fzt_context *items;
    size_t len;
    size_t cap;
};

void fzt_context_drop(struct fzt_context *ctx);
void fzt_query_text(const struct fzt_context *ctx, struct buf *out);
bool fzt_expanded(const struct fzt_context *ctx, size_t idx);
// The folder the context is in, -1 at the top.
int64_t fzt_scope_parent(const struct fzt_context *ctx);
// The all_items index of a listed row, -1 for one that isn't there.
int64_t fzt_find_in_all(const struct fzt_context *ctx, const struct fzt_match *m);

// A `:` palette command an app registers.
struct fzt_command_item {
    struct buf name;
    struct buf description;
    struct buf action;
    struct fzt_command_items {
        struct fzt_command_item *items;
        size_t len;
        size_t cap;
    } children;
};

void fzt_command_items_drop(struct fzt_command_items *c);
void fzt_command_items_copy(struct fzt_command_items *to, const struct fzt_command_items *from);

// Loads a folder's rows when it is entered.
struct fzt_provider {
    void *self;
    // The rows of the folder at parent_path, appended to out with fields and has_children set;
    // the caller sets depth and parent.
    void (*load_children)(void *self, str parent_path, struct fzt_items *out);
    // Whether the folder goes stale (the open windows) and is read again on every entry; may be
    // null for never.
    bool (*is_volatile)(void *self, str parent_path);
    // The folders, by path, a search from above them finds before anyone opens them, appended to
    // out; may be null for none.
    void (*searched_folders)(void *self, struct fzt_strings *out);
};

// What an app adds: its own handling of the `:` palette's commands and the background check for
// a newer menu.
struct fzt_frontend {
    void *self;
    // Runs the palette command action (its row is item) when the app handles it: true with what
    // the palette answers in answer, else false and fzt's own handling runs.
    bool (*command_action)(void *self, struct fzt_state *s, str action, const struct fzt_item *item,
                           struct buf *answer);
    // Whether the menu service has a newer menu than the cache in config_dir; may be null for
    // never. An error's text goes in err.
    enum status (*check_menu_stale)(void *self, str config_dir, bool *stale, struct error *err);
};

// The engine's options.
struct fzt_config {
    bool border;
    struct fzt_ints nth;
    struct fzt_ints accept_nth;
    bool tiered;
    int64_t depth_penalty;
    struct fzt_ints search_cols;
    struct buf title;
    struct buf title_pos;
    struct buf label;
    int64_t search_depth;
    bool hide_prompt_bar;
    bool show_panel;
    bool folders_only;
    bool scoped_view;
    bool tag_mode;
    // How many leading items are column headers, not rows.
    size_t header_lines;
    bool hide_palette;
    struct buf frontend_name;
    struct buf frontend_version;
    struct fzt_command_items frontend_commands;
    // What the app runs on ("terminal", "browser", "host").
    struct fzt_strings env_tags;
    // The tree view drawn only as tall as it needs.
    bool fit_height;
    // Not owned: the provider and frontend outlive the config and every state made from it.
    const struct fzt_provider *provider;
    // A path the menu opens at through the provider.
    struct buf focused_dir;
    // The folder the menu opens inside, by name from the root.
    struct fzt_strings start_folder;
    struct buf config_dir;
    int64_t initial_menu_version;
    const struct fzt_frontend *frontend;
};

void fzt_config_drop(struct fzt_config *cfg);

// How long a title flash lasts.
#define FZT_PULSE_DURATION_MS 350
// How many lines of a result the command panel holds, and its height with its border.
#define FZT_PANEL_LINES 3U
#define FZT_PANEL_ROWS ((int64_t)FZT_PANEL_LINES + 2)
// Panel styles, as the title's colours.
#define FZT_PANEL_RUNNING 3
#define FZT_PANEL_OK 1
#define FZT_PANEL_FAILED 2

struct fzt_panel {
    struct fzt_strings lines;
    int32_t style;
    // The command printed more than FZT_PANEL_LINES lines.
    bool clipped;
};

// The context stack and what applies across it.
struct fzt_state {
    int64_t prompt_cursor;
    int64_t prompt_selected;
    // Until when (unix milliseconds) the title flashes.
    int64_t pulse_until;
    // When the next sync check is due (unix seconds).
    int64_t sync_next_check;
    const struct fzt_provider *provider;
    // The row the item editor renames (its text being typed is edit_buffer, its old text
    // edit_orig_name).
    int64_t edit_target_idx;
    // The row the item editor is inspecting (has_inspect_target) and its temporary property rows
    // (inspect_item_idxs).
    size_t inspect_target;
    int64_t menu_version;
    const struct fzt_frontend *frontend;
    struct fzt_contexts contexts;
    struct fzt_strings version_registry;
    struct fzt_command_items frontend_commands;
    struct fzt_strings env_tags;
    struct fzt_runes prompt_query;
    // Rows (by path) whose last run printed more than the panel holds.
    struct fzt_strings overruns;
    struct fzt_runes edit_buffer;
    struct fzt_indexes inspect_item_idxs;
    struct buf title_override;
    struct buf frontend_name;
    struct buf frontend_version;
    struct buf identity_label;
    struct buf edit_mode;
    struct buf last_action_preview;
    struct buf prompt_mode;
    struct buf prompt_action;
    struct buf prompt_placeholder;
    // An icon at the border's top right: a newer menu on the server, or `!`.
    struct buf sync_icon;
    struct fzt_panel panel;
    struct buf edit_orig_name;
    struct buf config_dir;
    int32_t title_style;
    uint32_t prompt_icon;
    bool cancelled;
    bool hide_palette;
    bool scoped_view;
    bool tag_mode;
    bool sync_timer_shown;
    bool dirty;
    bool frozen;
    // The row he was on went by itself: the next Enter was for it, and takes nothing.
    bool row_gone;
    bool states_banner_on;
    bool title_until_key;
    bool has_prompt_icon;
    bool has_inspect_target;
    // Folders a search looks in are being read still.
    bool loading;
};

void fzt_state_drop(struct fzt_state *s);
struct fzt_context *fzt_top(struct fzt_state *s);
const struct fzt_context *fzt_top_c(const struct fzt_state *s);
// Now, in unix milliseconds.
int64_t fzt_now_ms(void);
// A title message; set again to what it already says, the title flashes.
void fzt_set_title(struct fzt_state *s, str msg, int32_t style);
void fzt_clear_title(struct fzt_state *s);
bool fzt_is_pulsing(const struct fzt_state *s);
// A title message until the next key or click.
void fzt_set_notice(struct fzt_state *s, str msg, int32_t style);
// Fills the open text box with text, its first selected characters selected.
void fzt_set_prompt_text(struct fzt_state *s, str text, int64_t selected);
// Shows a command's result, its first FZT_PANEL_LINES non-empty lines.
void fzt_set_panel(struct fzt_state *s, str text, int32_t style);
// A line saying what the state is, for the states inspector's title, appended to out.
void fzt_describe(const struct fzt_state *s, struct buf *out);
void fzt_input_arrived(struct fzt_state *s);
void fzt_enter_prompt_mode(struct fzt_state *s, str mode, str action, bool has_icon, uint32_t icon, str placeholder);
void fzt_exit_prompt_mode(struct fzt_state *s);
void fzt_delete_prompt_selection(struct fzt_state *s);
// Takes ctx (it is left empty).
void fzt_push_context(struct fzt_state *s, struct fzt_context *ctx);
// Pops the top context, keeping at least one.
void fzt_pop_context(struct fzt_state *s);

// A visible row: an all_items index, and whether it is listed flat (a tag search's result, drawn
// at depth 0).
struct fzt_row {
    size_t idx;
    bool flat;
};

struct fzt_rows {
    struct fzt_row *items;
    size_t len;
    size_t cap;
};

const struct fzt_item *fzt_row_item(const struct fzt_context *ctx, struct fzt_row row);
// The depth the row shows its item at (0 when flat).
int64_t fzt_row_depth(const struct fzt_context *ctx, struct fzt_row row);

// The state for items (taken), and the resolved search columns in search_cols.
void fzt_state_new(struct fzt_state *s, struct fzt_items *items, const struct fzt_config *cfg,
                   struct fzt_ints *search_cols);
// Puts the cursor where it rests with nothing typed: on the first row, and in a folder on its first
// entry (on the folder itself where it has none).
void fzt_rest_cursor(struct fzt_state *s, const struct fzt_config *cfg);
bool fzt_picks_folders(const struct fzt_state *s, const struct fzt_config *cfg);
void fzt_root_items_of(const struct fzt_items *items, struct fzt_indexes *out);
// Everything under parent (everything for -1), in the menu's order.
void fzt_descendants_of(const struct fzt_items *all, int64_t parent, struct fzt_indexes *out);
// What is under parent, at most max_depth levels down (no limit when negative).
void fzt_descendants_of_depth(const struct fzt_items *all, int64_t parent, int64_t max_depth,
                              struct fzt_indexes *out);
void fzt_children_of(const struct fzt_items *all, size_t parent, struct fzt_indexes *out);
// The rows the tree view shows now, in out (cleared first).
void fzt_tree_visible_items(const struct fzt_state *s, struct fzt_rows *out);
void fzt_visible_rows(const struct fzt_context *ctx, bool scoped_view, struct fzt_rows *out);
void fzt_update_query_expansion(struct fzt_state *s);
void fzt_sync_tree_cursor_to_top_match(struct fzt_state *s);
void fzt_push_scope(struct fzt_state *s, size_t idx, const struct fzt_config *cfg, const struct fzt_ints *sc);
void fzt_reveal_folder(struct fzt_state *s, size_t idx);
void fzt_pop_scope(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc);
// The names of an item's ancestors, nearest first.
void fzt_ancestor_names(const struct fzt_items *all, const struct fzt_item *item, struct fzt_strings *out);
bool fzt_is_searchable(const struct fzt_context *ctx, size_t idx);
// Applies the query to the top context's rows.
void fzt_filter_items(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc);

// --- Tags -------------------------------------------------------------------------------------------

bool fzt_tag_search_active(const struct fzt_context *ctx);
bool fzt_tag_search_on(const struct fzt_state *s);
bool fzt_filter_by_tags(struct fzt_context *ctx, const struct fzt_indexes *pool, str query);
void fzt_tag_result_rows(const struct fzt_context *ctx, struct fzt_rows *out);
// The query with its last term completed to its tag, appended to out; false when it can't be.
bool fzt_completed_tag_query(const struct fzt_context *ctx, struct buf *out);
bool fzt_complete_tag_term(struct fzt_context *ctx);
// What Tab would add to the last term, appended to out.
void fzt_tag_ghost(const struct fzt_context *ctx, struct buf *out);

// --- Checklists -------------------------------------------------------------------------------------

// Whether item is one of a checklist's rows in ctx.
bool fzt_is_check_row(const struct fzt_context *ctx, const struct fzt_item *it);
// Whether the primary menu holds a checklist.
bool fzt_has_checklist(const struct fzt_state *s);
// Ticks or unticks the top context's row idx, when it is a checkbox.
void fzt_toggle_tick(struct fzt_state *s, int64_t idx);
// The primary menu's ticked rows, in list order, appended as copies.
void fzt_ticked(const struct fzt_state *s, struct fzt_items *out);
// Enter on a checkbox: tick it and move on. False for any other key or row.
bool fzt_tick_key(struct fzt_state *s, enum fzt_key key);
// The `/` pop-up's row for Enter on a checkbox at cur (may be null): its verb and description.
bool fzt_tick_effect(const struct fzt_state *s, const struct fzt_key_press *p, const struct fzt_row *cur,
                     struct buf *verb, struct buf *desc);
// Adds the menu's ticked rows to a pick.
void fzt_with_ticks(const struct fzt_state *s, const struct fzt_config *cfg, struct fzt_result *res);

// --- Menus in YAML ----------------------------------------------------------------------------------

// Reads a menu in fzt's YAML tree format into items (appended).
STATUS enum status fzt_load_yaml(str content, struct fzt_items *out, struct error *err);

// --- Providers --------------------------------------------------------------------------------------

// The filesystem's folders: folders then files, each by name; a file's second field is its full
// path. A link counts as what it leads to.
struct fzt_dir_provider {
    struct fzt_provider provider;
    // Names never listed.
    struct fzt_strings exclude_dirs;
};

// A DirProvider leaving out .git, node_modules, $Recycle.Bin and System Volume Information.
void fzt_dir_provider_init(struct fzt_dir_provider *p);
void fzt_dir_provider_drop(struct fzt_dir_provider *p);
// The filesystem's roots as top rows: each drive that answers on Windows, / elsewhere.
void fzt_list_drive_roots(struct fzt_items *out);
// An item's path: its ancestors' names and its own, joined as Go's filepath.Join joins them.
void fzt_item_full_path(const struct fzt_context *ctx, int64_t idx, struct buf *out);
// Adds loaded rows (taken) as the children of parent.
void fzt_splice_children(struct fzt_context *ctx, size_t parent, struct fzt_items *rows);
// The row the cursor is on, by what it is, across a change of the rows that isn't his (on: there is one).
struct fzt_spot {
    struct buf path, target;
    bool on;
};
void fzt_spot_take(const struct fzt_state *s, struct fzt_spot *spot);
// Puts the cursor back on it and drops it; when it is there no more, the next Enter takes nothing (row_gone).
void fzt_spot_back(struct fzt_state *s, struct fzt_spot *spot);
// Gives the folder at path rows (taken) a provider loaded while no one had it open.
bool fzt_fill_folder(struct fzt_state *s, str path, struct fzt_items *rows, const struct fzt_config *cfg,
                     const struct fzt_ints *sc);
void fzt_load_on_entry(struct fzt_state *s, size_t idx);
// Opens a folder of the tree without going in (a click, Right in a search).
void fzt_open_folder(struct fzt_state *s, size_t idx);
// A path's parts, its root first, for Windows or Unix paths.
void fzt_split_path_os(str p, bool windows, struct fzt_strings *out);
void fzt_split_path(str p, struct fzt_strings *out);
bool fzt_expand_to_path(struct fzt_state *s, str target, const struct fzt_config *cfg, const struct fzt_ints *sc);
bool fzt_enter_folder(struct fzt_state *s, const struct fzt_strings *path, const struct fzt_config *cfg,
                      const struct fzt_ints *sc);
void fzt_enter_configured_folder(struct fzt_state *s, const struct fzt_config *cfg, const struct fzt_ints *sc);

// Whether fzt runs on Windows (its paths take Windows' rules).
bool fzt_is_windows(void);
// Go's path/filepath on one system's rules.
void fzt_path_clean(struct buf *out, str path, bool windows);
void fzt_path_join(struct buf *out, const struct fzt_strings *parts, bool windows);
// Go's filepath.Split: the folder (with its separator) and the file.
void fzt_path_split(str path, bool windows, str *dir, str *file);

// --- Keys -------------------------------------------------------------------------------------------

// What a pick outputs: the item's fields, tab separated (or those accept_nth names), appended.
void fzt_format_output(const struct fzt_item *item, const struct fzt_config *cfg, struct buf *out);
struct fzt_result fzt_select(const struct fzt_item *item, const struct fzt_config *cfg);
struct fzt_result fzt_select_idx(const struct fzt_context *ctx, size_t idx, const struct fzt_config *cfg);
struct fzt_result fzt_none(void);
struct fzt_result fzt_action(str action);
// A key in the tree view.
struct fzt_result fzt_handle_unified_key(struct fzt_state *s, enum fzt_key key, uint32_t ch, bool shift,
                                         const struct fzt_config *cfg, const struct fzt_ints *sc);
struct fzt_result fzt_unified_key(struct fzt_state *s, enum fzt_key key, uint32_t ch, bool shift,
                                  const struct fzt_config *cfg, const struct fzt_ints *sc);
// A key while an app has taken over the text box.
struct fzt_result fzt_handle_prompt_mode_key(struct fzt_state *s, enum fzt_key key, uint32_t ch);
struct fzt_result fzt_handle_tree_key(struct fzt_state *s, enum fzt_key key, uint32_t ch,
                                      const struct fzt_config *cfg, const struct fzt_ints *sc);
struct fzt_result fzt_handle_search_key(struct fzt_state *s, enum fzt_key key, uint32_t ch,
                                        const struct fzt_config *cfg, const struct fzt_ints *sc);
// h j k l in normal mode: their arrow and the glyph flashed in the title.
bool fzt_normal_mode_nav_binding(uint32_t ch, enum fzt_key *key, str *glyph);

// --- The `/` pop-up ---------------------------------------------------------------------------------

// What can be done now, one row per verb with every key that does it.
void fzt_key_actions(const struct fzt_state *s, const struct fzt_config *cfg, struct fzt_key_actions *out);
bool fzt_key_popup_open(const struct fzt_state *s);
// Puts the `/` pop-up on top of the fzt you were in.
void fzt_open_key_popup(struct fzt_state *s, const struct fzt_config *cfg);
// What the pop-up acts on: the match or row underneath, else its folder.
str fzt_key_popup_for(const struct fzt_state *s);
// Picks the pop-up's vi-th visible row, as a click on it does.
struct fzt_result fzt_click_key_popup_row(struct fzt_state *s, int64_t vi, const struct fzt_config *cfg);
int64_t fzt_key_popup_height(const struct fzt_state *s, int64_t h);
// Shift+Backspace: every pushed context closed, every folder left, the search cleared.
void fzt_go_home(struct fzt_state *s, const struct fzt_config *cfg);
// The frame row of the first tree row.
int64_t fzt_first_item_row(const struct fzt_context *ctx, const struct fzt_config *cfg);
// Where the `/` pop-up is drawn in a frame w wide and h tall; all 0 when closed.
struct fzt_box {
    int64_t x;
    int64_t y;
    int64_t w;
    int64_t h;
};
struct fzt_box fzt_key_popup_box(const struct fzt_state *s, const struct fzt_config *cfg, int64_t w, int64_t h);
// How many rows the tree view needs, at most h.
int64_t fzt_fit_rows(struct fzt_state *s, const struct fzt_config *cfg, int64_t h);
// A click on frame row row of the tree view, h rows tall.
struct fzt_result fzt_click_unified_row_result(struct fzt_state *s, int64_t row, const struct fzt_config *cfg,
                                               int64_t h);

// --- The item editor -------------------------------------------------------------------------------

// Adds new_item (taken) as the sibling after the row at cursor_idx: its index, or -1.
int64_t fzt_add_item_after(struct fzt_context *ctx, int64_t cursor_idx, struct fzt_item *new_item);
// Adds new_item (taken) as the first child of the row at parent_idx: its index, or -1.
int64_t fzt_add_child_to(struct fzt_context *ctx, int64_t parent_idx, struct fzt_item *new_item);
// Hides a row and everything under it and takes it out of its parent.
void fzt_delete_item(struct fzt_context *ctx, int64_t idx);
// Whether a row can be deleted: not while you are inside it.
bool fzt_can_delete(const struct fzt_state *s, int64_t idx);
// The menu as the menu service stores it, as JSON appended to out, leaving out property rows and
// the `:` palette's.
void fzt_serialize_tree(const struct fzt_context *ctx, struct buf *out);
// A `quick` property typed into the editor; false when it is neither true nor false.
bool fzt_parse_quick(str v, bool *quick);
str fzt_format_quick(bool quick);
// Tags typed as one string, separated by spaces or commas, repeats dropped (appended to out).
void fzt_parse_tags(str s, struct fzt_strings *out);
void fzt_format_tags(const struct fzt_strings *tags, struct buf *out);
// Shift+Enter in one of the editor's modes, on the row under the cursor.
void fzt_handle_shift_enter(struct fzt_state *s);
// Takes the inspected row's property rows out of the tree.
void fzt_cleanup_inspect(struct fzt_state *s);

// --- The `:` palette ------------------------------------------------------------------------------

// Adds the `:` folder to the menu: the app's commands first (with its version and `whoami`), fzt's
// own in a `:` folder inside it. Without an app name, fzt's own are the first level. A top-level
// hidden `:` folder the menu carried in goes first.
void fzt_inject_command_folder(struct fzt_state *s, str core_version);
// Runs one of the palette's rows: fzt's own commands act here and answer "" (or "unloaded",
// "update"); the app's answer their action. The answer is set in answer. item is not one of s's
// own rows (a copy), as running it can change them.
void fzt_handle_command_action(struct fzt_state *s, const struct fzt_item *item, struct buf *answer);
// Flips tag search for this menu and the palette row that shows it.
void fzt_toggle_tag_mode(struct fzt_state *s);

// --- The cell screen ------------------------------------------------------------------------------

// What fzt draws on: a terminal screen or a struct fzt_mem_screen.
struct fzt_canvas {
    void *self;
    // Puts a grapheme cluster in a cell.
    void (*set_content)(void *self, int64_t x, int64_t y, str cluster, struct fzt_style style);
    void (*size)(void *self, int64_t *w, int64_t *h);
    void (*show_cursor)(void *self, int64_t x, int64_t y);
    void (*hide_cursor)(void *self);
};

// One cell: a whole grapheme cluster, as a tcell cell holds. A wide cluster takes its cell and the
// next, whose text is empty.
struct fzt_cell {
    struct buf text;
    struct fzt_style style;
};

// A screen in memory (render.MemScreen): h rows of w cells.
struct fzt_mem_screen {
    int64_t w;
    int64_t h;
    struct fzt_cell *cells;
    int64_t cursor_x;
    int64_t cursor_y;
};

// A blank screen, its size held to 1 to 500 wide and 1 to 200 tall.
void fzt_mem_screen_init(struct fzt_mem_screen *m, int64_t w, int64_t h);
void fzt_mem_screen_drop(struct fzt_mem_screen *m);
// The screen as a canvas; it draws into m.
struct fzt_canvas fzt_mem_screen_canvas(struct fzt_mem_screen *m);
void fzt_mem_screen_set_content(struct fzt_mem_screen *m, int64_t x, int64_t y, str cluster,
                                struct fzt_style style);
// Cell (x, y): its cluster and style, and the columns it takes (returned); the right half of a
// wide cluster takes 0 (MemScreen.Cell).
size_t fzt_mem_screen_cell(const struct fzt_mem_screen *m, int64_t x, int64_t y, str *text,
                           struct fzt_style *style);
// Resets every cell to a space, leaving the cursor where it was.
void fzt_mem_screen_clear(struct fzt_mem_screen *m);
// The text, each line's trailing spaces trimmed, appended to out.
void fzt_mem_screen_snapshot(const struct fzt_mem_screen *m, struct buf *out);
// The text with style marks: `[H]` before a highlighted cell (green and bold), `[S]` a selected
// one (the selection's background), `[*]` both.
void fzt_mem_screen_styled_snapshot(const struct fzt_mem_screen *m, struct buf *out);
// The screen as ANSI text: a line per row, each with SGR codes where its style changes and a
// reset at its end (MemScreen.ToANSI).
void fzt_mem_screen_to_ansi(const struct fzt_mem_screen *m, struct buf *out);

// --- The frame as data ----------------------------------------------------------------------------

// One row to draw.
struct fzt_visible_row {
    struct buf name;
    struct buf description;
    int64_t depth;
    bool is_folder;
    bool is_selected;
    bool is_top_match;
    // Its tags; has_tags false where the Go fzt's is nil.
    bool has_tags;
    struct fzt_strings tags;
    // The row's tags the current tag search resolved to (nil when none).
    struct fzt_strings matched_tags;
    // A `/` pop-up row's keys, drawn as keycaps.
    bool has_keys;
    struct fzt_strings keys;
    // A checklist's row: Enter ticks it.
    bool checkbox;
    bool ticked;
};

struct fzt_visible_rows {
    struct fzt_visible_row *items;
    size_t len;
    size_t cap;
};

// The search box.
struct fzt_prompt_state {
    // "search" or "nav", or the app's prompt mode.
    struct buf mode;
    struct buf icon;
    // The folders the search is in, outermost first (nil when none).
    struct fzt_strings scope_path;
    struct buf query;
    int64_t cursor;
    // What Tab would complete the query with.
    struct buf ghost;
    // Shown while nothing is typed.
    struct buf hint;
    bool has_tag_terms;
    struct fzt_tag_terms tag_terms;
    // The `/` pop-up is open: the rows are its actions.
    bool key_popup;
    struct buf key_popup_for;
};

// The chrome.
struct fzt_ui_state {
    struct buf title;
    struct buf title_pos;
    struct buf label;
    bool border;
    int64_t tree_offset;
    int64_t total_visible;
};

// Lays the view out for a frame h tall: what drawing it does to the state. The `/` pop-up is
// drawn over the menu, each scrolled in its box.
void fzt_layout(struct fzt_state *s, const struct fzt_config *cfg, int64_t h);
// Every visible row, as data, appended to out.
void fzt_visible_rows_data(const struct fzt_state *s, struct fzt_visible_rows *out);
void fzt_visible_rows_drop(struct fzt_visible_rows *rows);
void fzt_prompt_state(const struct fzt_state *s, struct fzt_prompt_state *out);
void fzt_prompt_state_drop(struct fzt_prompt_state *p);
void fzt_ui_state(const struct fzt_state *s, const struct fzt_config *cfg, struct fzt_ui_state *out);
void fzt_ui_state_drop(struct fzt_ui_state *u);

// --- The renderer ---------------------------------------------------------------------------------

// The sync icon drawn red: the background check couldn't sign in or reach the menu.
#define FZT_SYNC_FAILED_ICON "!"

// The style of the character at index i of a text being drawn.
typedef struct fzt_style (*fzt_style_at)(const void *data, size_t i);

// Draws text from column x one grapheme cluster per cell, each as wide as a terminal shows it,
// while it fits in max_w columns, each cluster in style(data, the index of its first character).
// Returns the columns drawn.
int64_t fzt_draw_clusters(struct fzt_canvas *c, int64_t x, int64_t y, str text, int64_t max_w, fzt_style_at style,
                          const void *data);
// Draws text in one style, while it fits in max_w columns; returns the columns drawn.
int64_t fzt_draw_text(struct fzt_canvas *c, int64_t x, int64_t y, str text, struct fzt_style style, int64_t max_w);
// Draws the tree view, or with the `/` pop-up open, the view faded under the pop-up (Go:
// drawUnified), w wide and h tall from row start_y. Drawing scrolls the state.
void fzt_draw_unified(struct fzt_canvas *c, struct fzt_state *s, const struct fzt_config *cfg, int64_t w,
                      int64_t start_y, int64_t h);
// Draws the tree view: the border, the panel, the search box, the headers and the rows (Go:
// drawTree).
void fzt_draw_tree(struct fzt_canvas *c, struct fzt_state *s, const struct fzt_config *cfg, int64_t w,
                   int64_t start_y, int64_t h);
// Draws the border's top edge with its title, sync icon and label (Go: drawBorderTopWithTitle).
// Title styles: 0 the title's cyan, 1 green, 2 red, 3 neutral, 4 the nav mode's colour, 5 the
// search mode's. A pulse draws the title reversed.
void fzt_draw_border_top_with_title(struct fzt_canvas *c, int64_t w, int64_t y, str title, str pos,
                                    int32_t title_style, bool pulse, str sync_icon, str label);

// --- The headless session -------------------------------------------------------------------------

// A drawn frame: the screen as ANSI text, and where the cursor is (-1 when hidden).
struct fzt_session_frame {
    struct buf ansi;
    int64_t cursor_x;
    int64_t cursor_y;
};

void fzt_session_frame_drop(struct fzt_session_frame *f);

// One open tree view, drawn into screen.
struct fzt_session {
    struct fzt_state state;
    struct fzt_config cfg;
    struct fzt_ints search_cols;
    struct fzt_mem_screen screen;
    int64_t width;
    int64_t height;
};

// The prompt mode an input leaf opens.
#define FZT_INPUT_MODE "input"

// Copies the app's identity and settings from its config onto the state, as the Go renderer does
// before adding the palette (applyFrontendConfig).
void fzt_apply_frontend_config(struct fzt_state *s, const struct fzt_config *cfg);
// A tree view over items (taken), with cfg (taken), w by h, with the `:` palette added (naming
// engine_version as fzt's version) unless the config hides it.
void fzt_session_init(struct fzt_session *v, struct fzt_items *items, struct fzt_config *cfg, int64_t w, int64_t h,
                      str engine_version);
void fzt_session_drop(struct fzt_session *v);
// Draws the view and answers its frame in f. With fit_height the frame is only the rows the view
// needs.
void fzt_session_render(struct fzt_session *v, struct fzt_session_frame *f);
// Changes the size and draws again.
void fzt_session_resize(struct fzt_session *v, int64_t w, int64_t h, struct fzt_session_frame *f);
// Handles a key, then draws.
struct fzt_result fzt_session_handle_key(struct fzt_session *v, enum fzt_key key, uint32_t ch, bool shift,
                                         struct fzt_session_frame *f);
// Handles a click on frame row row, then draws.
struct fzt_result fzt_session_click_row(struct fzt_session *v, int64_t row, struct fzt_session_frame *f);
// Sets the label on the border's top left.
void fzt_session_set_label(struct fzt_session *v, str label);
// The link of the row under the cursor, if it is one, set in out.
void fzt_session_selected_url(const struct fzt_session *v, struct buf *out);
// The link of the item a pick came from, if it is one, set in out (Go: ActionURL).
void fzt_action_url(const struct fzt_result *res, struct buf *out);
// Runs a pick's palette command, as the Go renderer does after each key (Go: tui.ProcessAction): a
// `:` palette row runs here and answers "" (the search cleared) or the app's action; with the
// states inspector on, a pick is only noted; an input leaf opens the text box for its text. Any
// other action comes back as it was. The answer is set in out.
void fzt_process_action(struct fzt_state *s, str action, struct buf *out);

// --- The host session -----------------------------------------------------------------------------
//
// A menu session for an app that draws the menu itself: the app sends key presses and gets back
// what to draw as data, and what was picked.

// An app command in the `:` palette: picking it answers a `command` pick with its action.
struct fzt_host_command {
    struct buf name;
    struct buf description;
    struct buf action;
};

// A session's options.
struct fzt_host_options {
    struct buf title;
    uint16_t width;
    uint16_t height;
    // The app's name in the `:` palette, and its version, shown beside its name by the palette's
    // version row.
    struct buf frontend;
    struct buf version;
    // The app's own commands, listed first in the `:` palette.
    struct fzt_host_commands {
        struct fzt_host_command *items;
        size_t len;
        size_t cap;
    } commands;
    // Drawn in a border, with the title on it.
    bool border;
    // Where the title sits on the border: "left" (the default), "center" or "right".
    struct buf title_pos;
    // Shown on the border's top left.
    struct buf label;
    // Column headers over the rows: the name column's, then the description's.
    struct fzt_strings header;
    // No `:` palette.
    bool hide_palette;
    // No search box: the app draws the query in its own.
    bool hide_prompt_bar;
    // Drawn only as tall as the view needs.
    bool fit_height;
    // One folder at a time, as a file picker shows them.
    bool scoped_view;
    // Enter picks a folder rather than entering it.
    bool folders_only;
    // The path a menu with a provider opens at.
    struct buf focused_dir;
};

void fzt_host_options_drop(struct fzt_host_options *o);

// One key press: a named key ("enter", "esc", "up", "down", "left", "right", "tab", "backtab",
// "backspace", "delete", "home", "end", "pgup", "pgdn"), or "char" with the typed character.
struct fzt_key_event {
    struct buf key;
    struct buf ch;
    bool shift;
};

// Switches the text box to free text for the entry just picked; Enter then answers a `prompt`
// pick with action and the text.
struct fzt_host_prompt {
    struct buf mode;
    struct buf action;
    struct buf icon;
    struct buf placeholder;
};

// What was picked: `select` (an entry, action its action), `prompt` (action the prompt's, text
// what was typed), `command` (an app command from the `:` palette) or `cancel`.
struct fzt_pick {
    struct buf kind;
    struct buf action;
    struct buf text;
    struct buf name;
};

void fzt_pick_drop(struct fzt_pick *p);

// What to draw, and the pick once there is one. Every fzt_host_* call that answers a frame first
// gives back what f held, so f starts zeroed ({0}) and is then handed in again from call to call;
// fzt_host_frame_drop gives back the last.
struct fzt_host_frame {
    struct fzt_visible_rows rows;
    struct fzt_prompt_state prompt;
    struct fzt_ui_state ui;
    bool has_result;
    struct fzt_pick result;
};

void fzt_host_frame_drop(struct fzt_host_frame *f);
// The frame as the JSON fzt.dll answered with, appended to out.
void fzt_host_frame_json(const struct fzt_host_frame *f, struct buf *out);

// One open menu.
struct fzt_host {
    struct fzt_session view;
};

// Opens a menu in fzt's YAML tree format, naming engine_version as fzt's version (the caller's
// build stamp), and the frame to draw first in f. A menu it can't read is an error.
STATUS enum status fzt_host_open(struct fzt_host *h, str menu, const struct fzt_host_options *opts,
                                 str engine_version, struct fzt_host_frame *f, struct error *err);
// Opens a session over items (taken), with provider (may be null) loading folders as they are
// entered (Go: the host's openItems).
void fzt_host_open_items(struct fzt_host *h, struct fzt_items *items, const struct fzt_host_options *opts,
                         const struct fzt_provider *provider, str engine_version);
void fzt_host_drop(struct fzt_host *h);
// What to draw now. Every call that answers a frame replaces what f held.
void fzt_host_frame(struct fzt_host *h, struct fzt_host_frame *f);
// Lays the menu out again for a new size.
void fzt_host_resize(struct fzt_host *h, uint16_t width, uint16_t height, struct fzt_host_frame *f);
// Handles a key press; a key it doesn't know is an error.
STATUS enum status fzt_host_key(struct fzt_host *h, const struct fzt_key_event *ev, struct fzt_host_frame *f,
                                struct error *err);
// Handles a click on row row of the drawn frame.
void fzt_host_click(struct fzt_host *h, int64_t row, struct fzt_host_frame *f);
// Switches the text box to free text, for the entry just picked.
void fzt_host_prompt(struct fzt_host *h, const struct fzt_host_prompt *p, struct fzt_host_frame *f);
// Draws the menu as a terminal shows it, with the title's flash left out.
void fzt_host_screen(struct fzt_host *h, struct fzt_session_frame *f);

// --- Full screen in a terminal --------------------------------------------------------------------
//
// The menu drawn full screen, on this process's own terminal (opened by name, never through
// standard input and output, so a caller that captures the output gets only the pick) or on a
// served one: bytes out, keys handed in.

// How the menu ended, or a pick an app running a loop is handed (Go: tui.Pick).
struct fzt_terminal_pick {
    // "select" (a menu item), "input" (an input leaf and its typed text), "command" (an app action,
    // such as "synced") or "cancel".
    struct buf kind;
    // The picked item itself, for "select" and "input".
    bool has_item;
    struct fzt_item item;
    // What was typed into an input leaf or a fzt_live_ask box.
    struct buf text;
    // The pick as text: the item's accept_nth fields (then a tab and the text, for an input leaf),
    // or the command's action; "" on cancel. In a menu holding a checklist, each ticked row's
    // follows, a line each.
    struct buf output;
    // The ticked rows of a menu holding a checklist, with a pick.
    struct fzt_items items;
};

void fzt_terminal_pick_drop(struct fzt_terminal_pick *p);

// Changes a running loop's menu from any thread. Each call is queued to the menu's thread, applied
// in order, and followed by a redraw; a call after the menu ended is dropped.
struct fzt_live {
    struct platform_queue *queue;
};

// A function the menu's thread runs against its state: run, then drop (also when it never runs);
// either may be null.
struct fzt_live_call {
    void (*run)(void *ctx, struct fzt_state *s);
    void (*drop)(void *ctx);
    void *ctx;
};

// A function the menu's thread runs on an event, until another replaces it; drop when replaced or
// the menu ends. A null run is none.
struct fzt_live_hook {
    void (*run)(void *ctx);
    void (*drop)(void *ctx);
    void *ctx;
};

// Another handle to the same menu, for another thread; each is dropped with fzt_live_drop.
void fzt_live_clone(const struct fzt_live *live, struct fzt_live *out);
void fzt_live_drop(struct fzt_live *live);
// Runs call against the menu's state, then redraws.
void fzt_live_update(const struct fzt_live *live, struct fzt_live_call call);
// Replaces the menu's items (taken), as a fresh start would, keeping the panel and what is typed in the search.
void fzt_live_reload(const struct fzt_live *live, struct fzt_items *items);
// Replaces the menu with other items under another config (both taken), keeping the panel: one
// screen for a command's steps. Such a menu is one step of something: Escape clears what was
// typed, then sends a "cancel" pick from any folder, and the title stays the app's.
// A config's provider and frontend are used until the loop returns, the replaced one's too: a load
// started for it may still be running.
void fzt_live_show(const struct fzt_live *live, struct fzt_items *items, struct fzt_config *cfg);
// Takes over the text box for one answer, filled with text, its first selected characters
// selected. The answer comes as an "input" pick; Escape sends "cancel"; Enter on an empty box keeps
// asking.
void fzt_live_ask(const struct fzt_live *live, str hint, str text, int64_t selected);
// Ends the menu: the loop returns once calls queued before it apply.
void fzt_live_close(const struct fzt_live *live);
// What Escape and Ctrl+C do while the menu is frozen: how an app lets the user give up waiting on
// a command.
void fzt_live_on_abort(const struct fzt_live *live, struct fzt_live_hook hook);
// What runs on the menu's thread before it acts on a key or a click; keys dropped while frozen
// don't count.
void fzt_live_on_input(const struct fzt_live *live, struct fzt_live_hook hook);

// An app that keeps the menu open: setup runs once before the first frame; on_pick gets every pick
// with the menu still drawn (the pick is dropped after it returns: move out what you keep), and
// the menu then returns to rest. Escape at the top hands it a cancel; it ends the menu with
// fzt_live_close.
struct fzt_terminal_app {
    void *self;
    void (*setup)(void *self, struct fzt_live *live);
    void (*on_pick)(void *self, struct fzt_terminal_pick *pick, struct fzt_live *live);
};

// Opens the menu full screen over items with cfg (both taken), naming engine_version as fzt's
// version, and sets how it ended in out.
STATUS enum status fzt_terminal_run(struct fzt_items *items, struct fzt_config *cfg, str engine_version,
                                    struct fzt_terminal_pick *out, struct error *err);
// Opens the menu full screen for an app that stays open.
STATUS enum status fzt_terminal_run_loop(struct fzt_items *items, struct fzt_config *cfg, str engine_version,
                                         const struct fzt_terminal_app *app, struct error *err);

// Where a served terminal's frames go: as the bytes a terminal reads (write), or as cells (draw).
struct fzt_served_output {
    void *self;
    // The menu's terminal output, its modes included; null when draw is set.
    enum status (*write)(void *self, str bytes, struct error *err);
    // When set, each frame is handed over as cells and no bytes are written (a resident drawing
    // the world's popups, which cross as cells; ix/language's resident.proto): frame is the whole
    // screen, its cursor at cursor_x, cursor_y (negative when hidden); shown is what the last call
    // handed, the same size, or null when every row is to be drawn (the first frame, or a new size).
    enum status (*draw)(void *self, const struct fzt_mem_screen *frame, const struct fzt_mem_screen *shown,
                        struct error *err);
};

// A terminal that isn't this process's own (Go: tui.RunOn's screen over a tcell.Tty): what the
// menu draws is written to out as a terminal reads it, and what the terminal sends is handed in
// through its struct fzt_served_input. fzt-automate's resident draws the world's menus on one.
struct fzt_served {
    struct platform_queue *queue;
    int64_t cols, rows;
    struct fzt_served_output out;
};

// What a served terminal sends the menu, from any thread.
struct fzt_served_input {
    struct platform_queue *queue;
};

// A served terminal cols by rows drawing into out, and the input that feeds it.
void fzt_served_open(struct fzt_served *screen, struct fzt_served_input *input, int64_t cols, int64_t rows,
                     struct fzt_served_output out);
// Gives back a served terminal that was never run (a run takes it).
void fzt_served_drop(struct fzt_served *screen);
void fzt_served_input_clone(const struct fzt_served_input *input, struct fzt_served_input *out);
void fzt_served_input_drop(struct fzt_served_input *input);
// Bytes the terminal sent: keys, clicks and pastes, as a terminal sends them.
void fzt_served_input(const struct fzt_served_input *input, str bytes);
// A key, a click or a paste already typed (event taken), as the parser of fzt_served_input makes
// them: for a screen whose input crosses typed rather than as a terminal's bytes.
void fzt_served_event(const struct fzt_served_input *input, struct tui_event *event);
// The terminal is now cols by rows.
void fzt_served_resize(const struct fzt_served_input *input, int64_t cols, int64_t rows);
// The terminal has gone (its popup closed): the menu ends as cancelled.
void fzt_served_hang_up(const struct fzt_served_input *input);
// fzt_terminal_run and fzt_terminal_run_loop on a served terminal (taken) (Go: tui.RunOn,
// tui.RunLoopOn).
STATUS enum status fzt_terminal_run_on(struct fzt_served *screen, struct fzt_items *items, struct fzt_config *cfg,
                                       str engine_version, struct fzt_terminal_pick *out, struct error *err);
STATUS enum status fzt_terminal_run_loop_on(struct fzt_served *screen, struct fzt_items *items,
                                            struct fzt_config *cfg, str engine_version,
                                            const struct fzt_terminal_app *app, struct error *err);

// ---- a wait the person can leave

// Work whose answer may be slow, as another PC's is.
struct fzt_wait {
    void *self;
    void (*run)(void *self);
    // Only when it was left: called on the work's thread once run has returned, as self is the
    // work's own from then on. Nobody else has self.
    void (*drop)(void *self);
};

// Runs w on a thread of its own and waits for it. One that takes longer than a glance has a screen
// that says title, and there Escape leaves at once: *left is true, and the work goes on unwatched.
// Otherwise it has run, and self is the caller's as before. Without a terminal to show a screen on,
// it is waited for to its end.
void fzt_terminal_wait(str title, str engine_version, const struct fzt_wait *w, bool *left);
// The same on a served terminal (taken).
void fzt_terminal_wait_on(struct fzt_served *screen, str title, str engine_version, const struct fzt_wait *w,
                          bool *left);

#endif
