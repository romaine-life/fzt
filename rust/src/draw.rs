//! The renderer: fzt's tree view drawn onto a [`Canvas`] (Go: fzt-terminal's
//! tui/tree.go, tui/popup.go, tui/cells.go and the border drawing in
//! tui/tui.go). One style for every list, the menu's: a border with its title,
//! the search box, column headers, the rows with their icons and columns, a
//! scrollbar, and the `/` pop-up drawn over it all.
//!
//! Drawing also scrolls: it keeps the cursor's row on screen and places a row
//! a search or an opened folder picked two rows down, as the Go renderer does
//! while it draws. The shared cases hold every frame it draws to the Go one's.
//!
//! The item editor draws here too: a rename's text in the search box, a gear
//! on the inspected row's property rows and in the box while inspecting; and
//! a field keeps its own colours where ANSI input gave some.

use crate::checklist::{has_checklist, is_check_row, ticked};
use crate::gostr;
use crate::keys::{key_popup_box, key_popup_for, key_popup_open};
use crate::screen::{Canvas, MemScreen};
use crate::state::{
    Config, Item, PANEL_FAILED, PANEL_LINES, PANEL_OK, PANEL_ROWS, Panel, State, TreeContext,
    TreeRow, now_millis, tree_visible_items,
};
use crate::style::*;
use crate::tags::{TagTerm, tag_ghost, tag_search_active, tag_search_on};
use crate::uniseg;

/// How many rows show above a row placed by a reveal.
const REVEAL_MARGIN: isize = 2;

/// The gap after a row's name before its description (Go: ColGap, 2 in
/// every context).
const COL_GAP: isize = 2;

/// The sync icon drawn red: the background check couldn't sign in or reach
/// the menu.
pub const SYNC_FAILED_ICON: &str = "!";

fn width(s: &str) -> isize {
    uniseg::width(s) as isize
}

/// Draws `text` from column x one grapheme cluster per cell, each as wide as
/// a terminal shows it, while it fits in `max_w` columns. `style` gets the
/// index of the cluster's first character. Returns the columns drawn.
pub fn draw_clusters(
    c: &mut dyn Canvas,
    x: isize,
    y: isize,
    text: &str,
    max_w: isize,
    style: &dyn Fn(usize) -> Style,
) -> isize {
    let (mut col, mut i) = (0, 0);
    for (cluster, w) in uniseg::clusters(text) {
        let w = (w as isize).max(1);
        if col + w > max_w {
            break;
        }
        c.set_content(x + col, y, cluster, style(i));
        col += w;
        i += cluster.chars().count();
    }
    col
}

/// Draws `text` in one style, while it fits in `max_w` columns.
pub fn draw_text(c: &mut dyn Canvas, x: isize, y: isize, text: &str, style: Style, max_w: isize) {
    draw_clusters(c, x, y, text, max_w, &|_| style);
}

fn set(c: &mut dyn Canvas, x: isize, y: isize, ch: char, style: Style) {
    let mut buf = [0u8; 4];
    c.set_content(x, y, ch.encode_utf8(&mut buf), style);
}

/// The first character of `query` to draw so the cursor (a character index)
/// stays inside a box `w` columns wide, on a cluster boundary.
fn query_start(query: &[char], cursor: usize, w: isize) -> usize {
    let text: String = query.iter().collect();
    let mut start = 0;
    let mut clusters = uniseg::clusters(&text);
    while start < cursor {
        let ahead: String = query[start..cursor].iter().collect();
        if width(&ahead) < w {
            break;
        }
        match clusters.next() {
            Some((cluster, _)) => start += cluster.chars().count(),
            None => break,
        }
    }
    start
}

/// Draws the tree view, or with the `/` pop-up open, the view faded under
/// the pop-up (Go: drawUnified).
pub fn draw_unified(
    c: &mut dyn Canvas,
    s: &mut State,
    cfg: &Config,
    w: isize,
    start_y: isize,
    h: isize,
) {
    if key_popup_open(s) {
        draw_key_popup(c, s, cfg, w, start_y, h);
        return;
    }
    draw_tree(c, s, cfg, w, start_y, h);
}

/// The border's title: the states inspector, a title message, the sync
/// countdown, or the configured title, and its style.
fn border_title(s: &State, cfg: &Config) -> (String, i32) {
    if s.states_banner_on {
        return (s.describe(), 0);
    }
    if !s.title_override.is_empty() {
        return (s.title_override.clone(), s.title_style);
    }
    if s.sync_timer_shown && s.sync_next_check > 0 {
        let remaining = (s.sync_next_check - now_millis() / 1000).max(0);
        return (
            format!(
                "next sync check: {}m {:02}s",
                remaining / 60,
                remaining % 60
            ),
            0,
        );
    }
    (cfg.title.clone(), 0)
}

/// Draws the tree view: the border, the panel, the search box, the headers
/// and the rows (Go: drawTree).
pub fn draw_tree(
    c: &mut dyn Canvas,
    s: &mut State,
    cfg: &Config,
    w: isize,
    start_y: isize,
    h: isize,
) {
    let mut border_offset = 0;
    let mut y = start_y;

    if cfg.border {
        let (title, title_style) = border_title(s, cfg);
        let icon = if s.dirty {
            "\u{25cf}".to_string()
        } else {
            s.sync_icon.clone()
        };
        draw_border_top_with_title(
            c,
            w,
            y,
            &title,
            &cfg.title_pos,
            title_style,
            s.is_pulsing(),
            &icon,
            &cfg.label,
        );
        y += 1;
        border_offset = 1;
    }

    if cfg.show_panel {
        draw_panel(c, &s.panel, border_offset, y, w);
        y += PANEL_ROWS;
    }

    let visible = tree_visible_items(s);
    let effective_name_col = desc_column(s.top(), cfg);

    if !cfg.hide_prompt_bar {
        y = draw_prompt_bar(c, s, cfg, w, y, border_offset);
    }

    let ctx = s.top_mut();
    let has_query = !ctx.query.is_empty();

    if let Some(hdr) = ctx.headers.first() {
        let hdr_style = fg(HEADER_FG).bold();
        let mut x = border_offset + 5;
        for (fi, field) in hdr.fields.iter().enumerate() {
            let col_w = if fi > 0 { 0 } else { effective_name_col };
            let text = if fi == 1 && tag_search_active(ctx) {
                "tags"
            } else {
                field.as_str()
            };
            draw_text(c, x, y, text, hdr_style, w - x - border_offset);
            x += col_w;
        }
        y += 1;
        for x in border_offset + 1..w - border_offset {
            set(c, x, y, '\u{2500}', fg(SEPARATOR_FG));
        }
        y += 1;
    }

    let tree_space = h - (y - start_y) - border_offset;
    let top_match = if has_query {
        ctx.filtered.first().map_or(-1, |m| ctx.find_in_all(m))
    } else {
        -1
    };

    let total = visible.len() as isize;
    if ctx.tree_reveal && ctx.tree_cursor >= 0 {
        ctx.tree_offset = 0;
        if total > tree_space {
            ctx.tree_offset = (ctx.tree_reveal_row - REVEAL_MARGIN).max(0);
        }
    }
    ctx.tree_reveal = false;
    if ctx.tree_cursor >= 0 {
        if ctx.tree_cursor < ctx.tree_offset {
            ctx.tree_offset = ctx.tree_cursor;
        }
        if ctx.tree_cursor >= ctx.tree_offset + tree_space {
            ctx.tree_offset = ctx.tree_cursor - tree_space + 1;
        }
    }
    if ctx.tree_offset < 0 || total <= tree_space {
        ctx.tree_offset = 0;
    }

    let scrolls = total > tree_space;
    let row_w = if scrolls && !cfg.border { w - 1 } else { w };

    let ctx = s.top();
    for i in 0..tree_space.max(0) {
        let vi = ctx.tree_offset + i;
        if vi >= total {
            break;
        }
        let row = visible[vi as usize];
        let is_selected = vi == ctx.tree_cursor;
        let is_top_match = has_query && row.idx as isize == top_match && !is_selected;
        draw_tree_row(
            c,
            &row,
            is_selected,
            is_top_match,
            ctx,
            cfg,
            border_offset,
            y + i,
            row_w,
            effective_name_col,
        );
        let path = &row.item(ctx).path;
        if s.overruns.get(path).copied().unwrap_or(false) {
            set(
                c,
                row_w - border_offset - 2,
                y + i,
                '!',
                fg(TITLE_ERROR_FG).bold(),
            );
        }
    }

    if cfg.border {
        draw_border_bottom(c, w, start_y + h - 1);
        draw_border_sides(c, w, start_y, start_y + h - 1);
    }
    if scrolls {
        draw_scroll_thumb(c, w - 1, y, tree_space, total, ctx.tree_offset);
    }
}

/// Draws the search box at row y and returns the row after it.
fn draw_prompt_bar(
    c: &mut dyn Canvas,
    s: &State,
    cfg: &Config,
    w: isize,
    mut y: isize,
    border_offset: isize,
) -> isize {
    let ctx = s.top();
    let prompt_bg = PROMPT_SURFACE_BG;
    let border_style = fg(BORDER_FG);
    let (prompt_icon, prompt_icon_style) = if !s.prompt_mode.is_empty() {
        (
            s.prompt_icon.unwrap_or('\u{F002}'),
            fg(SEARCH_MODE_FG).bold().bg(prompt_bg),
        )
    } else if s.inspect_target.is_some() {
        // A gear while the item editor inspects a row.
        ('\u{2699}', fg(HINT_FG).bg(prompt_bg))
    } else if ctx.nav_mode {
        ('\u{F0A9}', fg(NAV_MODE_FG).bg(prompt_bg))
    } else {
        let icon = if tag_search_on(s) {
            '\u{F02B}'
        } else {
            '\u{F002}'
        };
        (icon, fg(SEARCH_MODE_FG).bold().bg(prompt_bg))
    };
    let prompt_len = 2;

    set(c, border_offset, y, '\u{250c}', border_style);
    for x in border_offset + 1..w - border_offset - 1 {
        set(c, x, y, '\u{2500}', border_style);
    }
    set(c, w - border_offset - 1, y, '\u{2510}', border_style);
    y += 1;

    set(c, border_offset, y, '\u{2502}', border_style);
    for x in border_offset + 1..w - border_offset - 1 {
        set(c, x, y, ' ', bg(prompt_bg));
    }
    set(c, w - border_offset - 1, y, '\u{2502}', border_style);

    let px = border_offset + 1;
    let pw = w - border_offset * 2 - 2;
    set(c, px, y, prompt_icon, prompt_icon_style);
    set(c, px + 1, y, ' ', bg(prompt_bg));
    let tx = px + prompt_len;

    let mut scope_len = 0;
    if s.contexts.len() > 1
        && let Some(icon) = ctx.prompt_icon
    {
        set(c, tx + scope_len, y, icon, fg(PATH_FG).bg(prompt_bg));
        scope_len += 1;
        set(c, tx + scope_len, y, ' ', bg(prompt_bg));
        scope_len += 1;
    }

    let locked = fg(PATH_FG).bg(prompt_bg);
    if cfg.scoped_view && ctx.scope.len() > 1 {
        let path = scoped_path(ctx, (pw - prompt_len - scope_len) / 2);
        draw_text(
            c,
            tx + scope_len,
            y,
            &path,
            locked,
            pw - prompt_len - scope_len,
        );
        scope_len += width(&path) + 1;
    } else if ctx.scope.len() > 1 {
        for level in &ctx.scope[1..] {
            if level.parent_idx >= 0 && (level.parent_idx as usize) < ctx.all_items.len() {
                let name = ctx.all_items[level.parent_idx as usize].name();
                draw_text(
                    c,
                    tx + scope_len,
                    y,
                    name,
                    locked,
                    pw - prompt_len - scope_len,
                );
                scope_len += width(name);
                set(c, tx + scope_len, y, ' ', locked);
                scope_len += 1;
            }
        }
    }

    let qx = tx + scope_len;
    let content_x = qx;
    let content_w = pw - prompt_len - scope_len;
    let hint_style = fg(HINT_FG).italic().bg(prompt_bg);

    if !s.prompt_mode.is_empty() {
        let query_style = fg(QUERY_FG).bg(prompt_bg);
        let cursor = (s.prompt_cursor.max(0) as usize).min(s.prompt_query.len());
        let offset = query_start(&s.prompt_query, cursor, content_w);
        if !s.prompt_query.is_empty() {
            let text: String = s.prompt_query[offset..].iter().collect();
            let selected = s.prompt_selected;
            draw_clusters(c, content_x, y, &text, content_w, &|i| {
                if (offset + i) as isize >= selected {
                    query_style
                } else {
                    query_style.reverse()
                }
            });
        } else {
            let hint = if s.prompt_placeholder.is_empty() {
                "search\u{2026}"
            } else {
                s.prompt_placeholder.as_str()
            };
            draw_text(c, content_x, y, hint, hint_style, content_w);
        }
        let before: String = s.prompt_query[offset..cursor].iter().collect();
        c.show_cursor(content_x + width(&before), y);
    } else if s.edit_mode == "rename" {
        // A rename or a property edit types its text here.
        let text: String = s.edit_buffer.iter().collect();
        draw_text(
            c,
            content_x,
            y,
            &text,
            fg(QUERY_FG).bg(prompt_bg),
            content_w,
        );
        c.show_cursor(content_x + width(&text), y);
    } else if !ctx.query.is_empty() {
        let query_style = fg(QUERY_FG).bg(prompt_bg);
        let query = ctx.query_string();
        draw_text(c, content_x, y, &query, query_style, content_w);
        let cursor = (ctx.cursor.max(0) as usize).min(ctx.query.len());
        let before: String = ctx.query[..cursor].iter().collect();
        c.show_cursor(content_x + width(&before), y);
        if tag_search_active(ctx) {
            draw_tag_prompt(c, ctx, content_x, y, content_w, prompt_bg);
        } else if cursor == ctx.query.len()
            && let Some(m) = ctx.filtered.first()
            && let Some(name) = ctx.all_items[m.idx].fields.first()
        {
            let name: Vec<char> = name.chars().collect();
            let qn = ctx.query.len();
            if name.len() > qn {
                let head: String = name[..qn].iter().collect();
                if gostr::equal_fold(head.as_bytes(), query.as_bytes()) {
                    let ghost: String = name[qn..].iter().collect();
                    let qw = width(&query);
                    draw_text(
                        c,
                        content_x + qw,
                        y,
                        &ghost,
                        fg(GHOST_FG).bg(prompt_bg),
                        content_w - qw,
                    );
                }
            }
        }
    } else if ctx.search_active || ctx.scope.len() > 1 {
        let hint =
            if cfg.scoped_view && cfg.folders_only && ctx.scope.len() > 1 && ctx.tree_cursor < 0 {
                "Enter picks this folder, Right opens one, or type to search\u{2026}"
            } else {
                "search\u{2026}"
            };
        draw_text(c, qx, y, hint, hint_style, pw - prompt_len - scope_len);
        c.show_cursor(qx, y);
    } else {
        draw_text(
            c,
            qx,
            y,
            "type to search\u{2026}",
            hint_style,
            pw - prompt_len - scope_len,
        );
        c.show_cursor(qx, y);
    }
    if has_checklist(s) {
        draw_tick_count(c, s, w - border_offset - 2, y, prompt_bg);
    }
    y += 1;

    set(c, border_offset, y, '\u{2514}', border_style);
    for x in border_offset + 1..w - border_offset - 1 {
        set(c, x, y, '\u{2500}', border_style);
    }
    set(c, w - border_offset - 1, y, '\u{2518}', border_style);
    y + 1
}

/// Shows where a list longer than its rows is scrolled to: a thumb on the
/// right border (or the last column), its height the share on screen and its
/// place the share scrolled past.
fn draw_scroll_thumb(
    c: &mut dyn Canvas,
    x: isize,
    top: isize,
    space: isize,
    total: isize,
    offset: isize,
) {
    if space <= 0 || total <= space {
        return;
    }
    let thumb = ((space * space + total / 2) / total)
        .max(1)
        .min((space - 1).max(1));
    let max_offset = total - space;
    let offset = offset.clamp(0, max_offset);
    let start = (offset * (space - thumb) + max_offset / 2) / max_offset;
    for i in start..start + thumb {
        set(c, x, top + i, '█', fg(BORDER_FG));
    }
}

/// A row's indentation: none in the scoped view, which lists one folder.
fn row_indent(item: &Item, cfg: &Config) -> isize {
    if cfg.scoped_view { 0 } else { item.depth * 2 }
}

/// Where the description column starts, fitting the entries of the folder
/// you are in (the top level until one is entered), so it moves only as
/// folders are entered or left (FT-14).
fn desc_column(ctx: &TreeContext, cfg: &Config) -> isize {
    let mut col = 12;
    let mut fit = |item: &Item| {
        if item.hidden {
            return;
        }
        col = col.max(row_indent(item, cfg) + width(item.name()) + COL_GAP);
    };
    let folder = ctx.scope_parent();
    if folder >= 0 && (folder as usize) < ctx.all_items.len() {
        for &idx in &ctx.all_items[folder as usize].children {
            if idx < ctx.all_items.len() {
                fit(&ctx.all_items[idx]);
            }
        }
        return col;
    }
    for item in &ctx.all_items {
        if item.parent_idx < 0 {
            fit(item);
        }
    }
    col
}

/// Draws one row: its selection mark, indent, icon, name, and description
/// or tags or keycaps (Go: drawTreeRow).
#[allow(clippy::too_many_arguments)]
fn draw_tree_row(
    c: &mut dyn Canvas,
    row: &TreeRow,
    is_selected: bool,
    is_top_match: bool,
    ctx: &TreeContext,
    cfg: &Config,
    border_offset: isize,
    y: isize,
    w: isize,
    effective_name_col: isize,
) {
    let item = row.shown(ctx);
    let has_bg = is_selected || is_top_match;
    let plain = if has_bg {
        bg(SELECTION_BG)
    } else {
        Style::DEFAULT
    };
    if has_bg {
        for x in border_offset..w - border_offset {
            set(c, x, y, ' ', bg(SELECTION_BG));
        }
    }

    let mut x = border_offset;
    if is_selected {
        draw_text(
            c,
            x,
            y,
            "\u{f054} ",
            fg(FOLDER_ICON_FG).bold().bg(SELECTION_BG),
            2,
        );
    } else {
        draw_text(c, x, y, "  ", plain, 2);
    }
    x += 2;

    let indent = row_indent(&item, cfg);
    for i in 0..indent {
        set(c, x + i, y, ' ', plain);
    }
    x += indent;

    let check = is_check_row(ctx, &item);
    let (icon, mut icon_style) = if item.is_property {
        ('\u{2699}', fg(HINT_FG))
    } else if check && item.ticked {
        (TICKED_ICON, fg(TICKED_FG).bold())
    } else if check {
        (UNTICKED_ICON, fg(UNTICKED_FG))
    } else if item.has_children || item.is_dir {
        ('\u{F024B}', fg(FOLDER_ICON_FG).bold())
    } else {
        ('\u{F15B}', fg(FILE_ICON_FG))
    };
    if has_bg {
        icon_style = icon_style.bg(SELECTION_BG);
    }
    set(c, x, y, icon, icon_style);
    x += 2;
    set(c, x, y, ' ', plain);
    x += 1;

    let mut name = item.name().to_string();
    let mut name_style = if item.has_children {
        fg(FOLDER_NAME_FG).bold()
    } else if is_selected {
        fg(QUERY_FG)
    } else {
        Style::DEFAULT
    };
    if has_bg {
        name_style = name_style.bg(SELECTION_BG);
    }
    let mut name_width = effective_name_col - indent;
    if width(&name) + COL_GAP > name_width && outside_entered_folder(ctx, &item) {
        name = cut_name(&name, name_width - COL_GAP);
    } else if name_width < width(&name) + 1 {
        name_width = width(&name) + 1;
    }
    draw_row_text(
        c,
        x,
        y,
        &name,
        item.styled_fields.first(),
        name_style,
        name_width,
    );
    x += name_width;

    if tag_search_active(ctx) {
        let remaining = w - x - border_offset;
        if remaining > 0 {
            draw_tags(c, x, y, &item, &ctx.tag_terms, has_bg, remaining);
        }
    } else if let Some(desc) = item.fields.get(1) {
        let mut remaining = w - x - border_offset;
        if let Some(keys) = item.keys.as_ref().filter(|k| !k.is_empty()) {
            remaining = draw_keycaps(c, keys, w - border_offset, y) - x - 2;
        }
        if remaining > 0 {
            draw_row_text(c, x, y, desc, item.styled_fields.get(1), plain, remaining);
        }
    }
}

/// Draws a row's field over the row's style, in the field's own colours
/// where its input gave some (Go: drawRowText with styledField): a styled
/// character's foreground replaces the row's, its attributes add to the
/// row's, and the row's background stays.
fn draw_row_text(
    c: &mut dyn Canvas,
    x: isize,
    y: isize,
    text: &str,
    styled: Option<&Vec<crate::ansi::StyledRune>>,
    base: Style,
    max_w: isize,
) {
    let styled: &[crate::ansi::StyledRune] = styled.map_or(&[], |v| v.as_slice());
    draw_clusters(c, x, y, text, max_w, &|i| {
        let mut style = base;
        if let Some(r) = styled.get(i) {
            if !r.style.fg.is_default() {
                style.fg = r.style.fg;
            }
            style.attrs |= r.style.attrs;
        }
        style
    });
}

/// Whether a row sits outside the folder you entered: a row of a level above
/// it, or the folder's own row. Before a folder is entered nothing is.
fn outside_entered_folder(ctx: &TreeContext, item: &Item) -> bool {
    let folder = ctx.scope_parent();
    if folder < 0 {
        return false;
    }
    let mut p = item.parent_idx;
    while p >= 0 && (p as usize) < ctx.all_items.len() {
        if p == folder {
            return false;
        }
        p = ctx.all_items[p as usize].parent_idx;
    }
    true
}

/// `name` cut on a cluster boundary to fit `w` cells, its last an ellipsis.
fn cut_name(name: &str, w: isize) -> String {
    if w <= 1 {
        return "…".into();
    }
    let mut out = String::new();
    let mut used = 0;
    for (cluster, cw) in uniseg::clusters(name) {
        let cw = (cw as isize).max(1);
        if used + cw > w - 1 {
            break;
        }
        out.push_str(cluster);
        used += cw;
    }
    out + "…"
}

/// Draws keys right-aligned to end before column `right`, each a cap of its
/// own, and returns the column the first cap starts at.
fn draw_keycaps(c: &mut dyn Canvas, keys: &[String], right: isize, y: isize) -> isize {
    let total: isize = keys.iter().map(|k| width(k) + 3).sum();
    let mut x = right - total;
    let start = x;
    for k in keys {
        let cap = format!(" {k} ");
        draw_text(c, x, y, &cap, KEYCAP_STYLE, width(&cap));
        x += width(&cap) + 1;
    }
    start
}

/// The folder you are in as a full path with a trailing separator, cut from
/// the left to fit `max_w`.
fn scoped_path(ctx: &TreeContext, max_w: isize) -> String {
    let mut path = crate::provider::item_full_path(ctx, ctx.scope_parent());
    if !path.ends_with(gopath::SEPARATOR) {
        path.push(gopath::SEPARATOR);
    }
    let chars: Vec<char> = path.chars().collect();
    if max_w > 1 && chars.len() as isize > max_w {
        let keep = (max_w - 1) as usize;
        let mut out = String::from("…");
        out.extend(&chars[chars.len() - keep..]);
        return out;
    }
    path
}

/// Draws the latest command result as a box of PANEL_ROWS rows at y.
fn draw_panel(c: &mut dyn Canvas, p: &Panel, border_offset: isize, y: isize, w: isize) {
    let color = match p.style {
        PANEL_OK => TITLE_SUCCESS_FG,
        PANEL_FAILED => TITLE_ERROR_FG,
        _ => TITLE_NEUTRAL_FG,
    };
    let style = fg(color);
    let edge = if p.lines.is_empty() {
        fg(BORDER_FG)
    } else {
        style
    };
    let (left, right) = (border_offset, w - border_offset - 1);
    let bottom = y + PANEL_ROWS - 1;
    set(c, left, y, '┌', edge);
    set(c, right, y, '┐', edge);
    set(c, left, bottom, '└', edge);
    set(c, right, bottom, '┘', edge);
    for x in left + 1..right {
        set(c, x, y, '─', edge);
        set(c, x, bottom, '─', edge);
    }
    for row in y + 1..bottom {
        set(c, left, row, '│', edge);
        set(c, right, row, '│', edge);
    }
    draw_text(
        c,
        left + 2,
        y,
        " command output ",
        fg(BORDER_FG),
        right - left - 3,
    );
    let x = left + 2;
    let width = right - x - 1;
    if p.lines.is_empty() {
        draw_text(
            c,
            x,
            y + 1,
            "nothing run yet",
            fg(PANEL_HINT_FG).italic(),
            width,
        );
        return;
    }
    for (i, line) in p.lines.iter().take(PANEL_LINES).enumerate() {
        let mut line: Vec<char> = line.chars().collect();
        if p.clipped && i == PANEL_LINES - 1 {
            if line.len() as isize > width - 2 {
                line.truncate((width - 2).max(0) as usize);
            }
            line.extend([' ', '…']);
        }
        let text: String = line.into_iter().collect();
        draw_clusters(c, x, y + 1 + i as isize, &text, width, &|_| style);
    }
}

/// Follows a tag search's query with the rest of the tag its last term
/// resolved to and, past that, the terms that matched no tag.
fn draw_tag_prompt(
    c: &mut dyn Canvas,
    ctx: &TreeContext,
    x: isize,
    y: isize,
    w: isize,
    bgc: Color,
) {
    let mut used = width(&ctx.query_string());
    if ctx.cursor as usize == ctx.query.len() {
        let ghost = tag_ghost(ctx);
        if !ghost.is_empty() {
            draw_text(c, x + used, y, &ghost, fg(GHOST_FG).bg(bgc), w - used);
            used += width(&ghost);
        }
    }
    let missing: Vec<&str> = ctx
        .tag_terms
        .iter()
        .filter(|t| t.tag.is_empty())
        .map(|t| t.term.as_str())
        .collect();
    if !missing.is_empty() && w - used > 2 {
        let note = format!("  no tag: {}", missing.join(", "));
        draw_text(c, x + used, y, &note, fg(TITLE_ERROR_FG).bg(bgc), w - used);
    }
}

/// Draws an item's tags in the description column, every tag a search word
/// matched highlighted.
fn draw_tags(
    c: &mut dyn Canvas,
    mut x: isize,
    y: isize,
    item: &Item,
    terms: &[TagTerm],
    has_bg: bool,
    max_w: isize,
) {
    let matched = |tag: &str| terms.iter().any(|t| t.tags.iter().any(|m| m == tag));
    let end = x + max_w;
    for (i, tag) in item.tags.iter().flatten().enumerate() {
        let mut style = if matched(tag) {
            fg(HIGHLIGHT_FG).bold()
        } else {
            fg(GHOST_FG)
        };
        if has_bg {
            style = style.bg(SELECTION_BG);
        }
        if i > 0 {
            x += 1;
        }
        if x >= end {
            return;
        }
        draw_text(c, x, y, tag, style, end - x);
        x += width(tag);
    }
}

/// Puts a checklist's ticked count at the search box's right end.
fn draw_tick_count(c: &mut dyn Canvas, s: &State, right: isize, y: isize, bgc: Color) {
    let label = format!("{} ticked", ticked(s).len());
    let x = right - width(&label) - 2;
    set(c, x, y, TICKED_ICON, fg(TICKED_FG).bg(bgc));
    set(c, x + 1, y, ' ', bg(bgc));
    draw_text(c, x + 2, y, &label, fg(HINT_FG).bg(bgc), width(&label));
}

/// Draws the border's top edge with its title, sync icon and label (Go:
/// drawBorderTopWithTitle). Title styles: 0 the title's cyan, 1 green, 2
/// red, 3 neutral, 4 the nav mode's colour, 5 the search mode's. A pulse
/// draws the title reversed.
#[allow(clippy::too_many_arguments)]
pub fn draw_border_top_with_title(
    c: &mut dyn Canvas,
    w: isize,
    y: isize,
    title: &str,
    pos: &str,
    title_style: i32,
    pulse: bool,
    sync_icon: &str,
    label: &str,
) {
    let border_style = fg(BORDER_FG);
    set(c, 0, y, '\u{250c}', border_style);
    for x in 1..w - 1 {
        set(c, x, y, '\u{2500}', border_style);
    }
    set(c, w - 1, y, '\u{2510}', border_style);

    if !title.is_empty() {
        let max_title = w - 6;
        if max_title < 1 {
            return;
        }
        let cells = title_cells(title, max_title);
        let title_w: isize = cells.iter().map(|(_, n)| n).sum();
        let start_x = match pos {
            "center" => (w - title_w - 2) / 2,
            "right" => w - title_w - 3,
            _ => 2,
        }
        .max(2);
        let color = match title_style {
            1 => TITLE_SUCCESS_FG,
            2 => TITLE_ERROR_FG,
            3 => TITLE_NEUTRAL_FG,
            4 => NAV_MODE_FG,
            5 => SEARCH_MODE_FG,
            _ => TITLE_FG,
        };
        let mut t_style = fg(color).bold();
        if pulse {
            t_style = t_style.reverse();
        }
        set(c, start_x, y, ' ', border_style);
        let mut x = start_x + 1;
        for (cluster, n) in &cells {
            c.set_content(x, y, cluster, t_style);
            if *n == 2 && width(cluster) < 2 {
                set(c, x + 1, y, ' ', t_style);
            }
            x += n;
        }
        set(c, x, y, ' ', border_style);
    }

    if !sync_icon.is_empty() {
        let icon: Vec<char> = sync_icon.chars().collect();
        let i_start = w - icon.len() as isize - 3;
        if i_start > 2 {
            let i_style = if sync_icon == SYNC_FAILED_ICON {
                fg(SYNC_FAILED_FG)
            } else {
                fg(SYNC_ICON_FG)
            };
            set(c, i_start, y, ' ', border_style);
            for (i, r) in icon.iter().enumerate() {
                set(c, i_start + 1 + i as isize, y, *r, i_style);
            }
            set(c, i_start + 1 + icon.len() as isize, y, ' ', border_style);
        }
    }

    if !label.is_empty() {
        let l_start = 2;
        set(c, l_start, y, ' ', border_style);
        let lw = draw_text_w(c, l_start + 1, y, label, fg(LABEL_FG), (w - 6).max(0));
        set(c, l_start + 1 + lw, y, ' ', border_style);
    }
}

fn draw_text_w(
    c: &mut dyn Canvas,
    x: isize,
    y: isize,
    text: &str,
    style: Style,
    max_w: isize,
) -> isize {
    draw_clusters(c, x, y, text, max_w, &|_| style)
}

/// A border title's clusters that fit in `max_w` cells, each with the cells
/// it takes: a Nerd Font icon (a private-use character) takes two, its glyph
/// and a space, as in the rows.
fn title_cells(title: &str, max_w: isize) -> Vec<(String, isize)> {
    let mut out = Vec::new();
    let mut used = 0;
    for (cluster, w) in uniseg::clusters(title) {
        let mut cells = (w as isize).max(1);
        let mut chars = cluster.chars();
        if let (Some(r), None) = (chars.next(), chars.next())
            && is_private_use(r)
        {
            cells = 2;
        }
        if used + cells > max_w {
            break;
        }
        out.push((cluster.to_string(), cells));
        used += cells;
    }
    out
}

fn is_private_use(r: char) -> bool {
    matches!(r as u32, 0xE000..=0xF8FF) || r as u32 >= 0xF0000
}

fn draw_border_bottom(c: &mut dyn Canvas, w: isize, y: isize) {
    let style = fg(BORDER_FG);
    set(c, 0, y, '\u{2514}', style);
    for x in 1..w - 1 {
        set(c, x, y, '\u{2500}', style);
    }
    set(c, w - 1, y, '\u{2518}', style);
}

fn draw_border_sides(c: &mut dyn Canvas, w: isize, top_y: isize, bottom_y: isize) {
    let style = fg(BORDER_FG);
    for y in top_y + 1..bottom_y {
        set(c, 0, y, '\u{2502}', style);
        set(c, w - 1, y, '\u{2502}', style);
    }
}

/// Draws the `/` pop-up: the fzt underneath faded, then the pop-up as an fzt
/// of its own in the box [`key_popup_box`] places it in (Go: drawKeyPopup).
fn draw_key_popup(
    c: &mut dyn Canvas,
    s: &mut State,
    cfg: &Config,
    w: isize,
    start_y: isize,
    h: isize,
) {
    let popup = s.contexts.pop().expect("the pop-up");
    let mut mem = MemScreen::new(w, start_y + h);
    draw_unified(&mut mem, s, cfg, w, start_y, h);
    s.contexts.push(popup);

    for y in start_y..start_y + h {
        for x in 0..w {
            let (text, style, cw) = mem.cell(x, y);
            if cw == 0 {
                continue;
            }
            c.set_content(x, y, text, fg(UNDER_POPUP_FG).bg(style.bg));
        }
    }

    let (bx, by, bw, bh) = key_popup_box(s, cfg, w, h);
    let mut boxed = Inset {
        c,
        x: bx,
        y: start_y + by,
        w: bw,
        h: bh,
    };
    for yy in 0..bh {
        for xx in 0..bw {
            boxed.set_content(xx, yy, " ", Style::DEFAULT);
        }
    }
    let name = key_popup_for(s);
    let title = if name.is_empty() {
        "/  what you can do here".to_string()
    } else {
        format!("/  what you can do with {name}")
    };
    boxed.hide_cursor();
    let popup = s.contexts.pop().expect("the pop-up");
    let mut view = State {
        contexts: vec![popup],
        ..Default::default()
    };
    let view_cfg = Config {
        border: true,
        tiered: cfg.tiered,
        title,
        ..Default::default()
    };
    draw_tree(&mut boxed, &mut view, &view_cfg, bw, 0, bh);
    s.contexts.push(view.contexts.pop().expect("the pop-up"));
}

/// A canvas over a rectangle of another, so a whole fzt frame can be drawn
/// inside it.
struct Inset<'a> {
    c: &'a mut dyn Canvas,
    x: isize,
    y: isize,
    w: isize,
    h: isize,
}

impl Canvas for Inset<'_> {
    fn set_content(&mut self, x: isize, y: isize, cluster: &str, style: Style) {
        if x >= 0 && y >= 0 && x < self.w && y < self.h {
            self.c.set_content(self.x + x, self.y + y, cluster, style);
        }
    }

    fn size(&self) -> (isize, isize) {
        (self.w, self.h)
    }

    fn show_cursor(&mut self, x: isize, y: isize) {
        self.c.show_cursor(self.x + x, self.y + y);
    }

    fn hide_cursor(&mut self) {
        self.c.hide_cursor();
    }
}
