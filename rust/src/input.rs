//! Key handling in the tree view (Go: core/input.go).

use std::collections::HashMap;

use crate::checklist::{tick_key, with_ticks};
use crate::keys::{handle_key_popup, key_popup_open, open_key_popup, opens_key_popup, tab_step};
use crate::state::{
    Config, Item, State, TreeContext, TreeRow, filter_items, picks_folders, pop_scope, push_scope,
    rest_cursor, reveal_folder, sync_tree_cursor_to_top_match, tree_visible_items,
    update_query_expansion,
};
use crate::tags::{complete_tag_term, tag_search_active};

/// A key press, as the Go fzt reads tcell's.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Key {
    /// A typed character.
    Rune,
    Enter,
    Escape,
    Up,
    Down,
    Left,
    Right,
    Tab,
    Backtab,
    Backspace,
    Delete,
    Home,
    End,
    PgUp,
    PgDn,
    CtrlC,
    CtrlU,
    /// A key fzt doesn't bind (a function key, Insert, another Ctrl key):
    /// it does nothing, but counts as input, as in the Go fzt.
    Other,
}

/// What a key or click did: an action ("select:…", "cancel", "prompt:…")
/// and the item a select picked.
#[derive(Clone, Debug, Default)]
pub struct ActionResult {
    pub action: String,
    pub item: Option<Item>,
    /// Every ticked row, with a pick from a menu holding a checklist.
    pub items: Vec<Item>,
}

impl ActionResult {
    fn none() -> Self {
        Self::default()
    }

    fn action(a: &str) -> Self {
        ActionResult {
            action: a.to_string(),
            ..Default::default()
        }
    }
}

pub(crate) fn none() -> ActionResult {
    ActionResult::none()
}

pub(crate) fn select(item: Item, cfg: &Config) -> ActionResult {
    ActionResult {
        action: format!("select:{}", format_output(&item, cfg)),
        item: Some(item),
        items: Vec::new(),
    }
}

/// A row picked: its item as the row shows it.
fn select_row(ctx: &TreeContext, row: &TreeRow, cfg: &Config) -> ActionResult {
    select(row.shown(ctx), cfg)
}

/// A match picked: its item.
pub(crate) fn select_idx(ctx: &TreeContext, idx: usize, cfg: &Config) -> ActionResult {
    select(ctx.all_items[idx].clone(), cfg)
}

/// What a pick outputs: the item's fields, tab separated (or those
/// `accept_nth` names).
pub fn format_output(item: &Item, cfg: &Config) -> String {
    if !cfg.accept_nth.is_empty() {
        let parts: Vec<&str> = cfg
            .accept_nth
            .iter()
            .filter_map(|&c| {
                (c >= 1)
                    .then(|| item.fields.get((c - 1) as usize))
                    .flatten()
                    .map(String::as_str)
            })
            .collect();
        return parts.join("\t");
    }
    // With no columns chosen, the line the item came from, or what it stands
    // for (a file picker's full path).
    if !item.original.is_empty() {
        return item.original.clone();
    }
    item.fields.join("\t")
}

/// h j k l in normal mode: their arrow and the glyph flashed in the title.
pub(crate) fn normal_mode_nav_binding(ch: char) -> Option<(Key, &'static str)> {
    match ch {
        'h' => Some((Key::Left, "\u{2190}")),
        'j' => Some((Key::Down, "\u{2193}")),
        'k' => Some((Key::Up, "\u{2191}")),
        'l' => Some((Key::Right, "\u{2192}")),
        _ => None,
    }
}

/// Makes the query the name of the row under the cursor.
fn sync_query_to_cursor(ctx: &mut TreeContext, visible: &[TreeRow]) {
    if tag_search_active(ctx) {
        return;
    }
    if ctx.tree_cursor >= 0 && (ctx.tree_cursor as usize) < visible.len() {
        let item = visible[ctx.tree_cursor as usize].item(ctx);
        if !item.fields.is_empty() {
            ctx.query = item.fields[0].chars().collect();
            ctx.cursor = ctx.query.len() as isize;
            ctx.filtered.clear();
        }
    }
}

/// Handles a key in the tree view (Go: HandleUnifiedKeyResult).
pub fn handle_unified_key(
    s: &mut State,
    key: Key,
    ch: char,
    shift: bool,
    cfg: &Config,
    sc: &[isize],
) -> ActionResult {
    if s.frozen {
        return none();
    }
    s.input_arrived();
    if key == Key::CtrlC {
        return quit(s);
    }
    if key_popup_open(s) {
        let res = handle_key_popup(s, key, ch, shift, cfg, sc);
        return with_ticks(s, cfg, res);
    }
    if opens_key_popup(s, key, ch) {
        open_key_popup(s, cfg);
        return none();
    }
    let res = unified_key(s, key, ch, shift, cfg, sc);
    with_ticks(s, cfg, res)
}

fn quit(s: &mut State) -> ActionResult {
    // A rename in progress is put back first, as Escape would, so the
    // half-typed name is never what the app saves.
    if s.edit_mode == "rename" {
        crate::edit::handle_rename_key(s, Key::Escape, char::default());
    }
    s.cancelled = true;
    ActionResult::action("cancel")
}

/// Ctrl+U: empties the search box, in the folder you are in.
fn clear_query(s: &mut State, cfg: &Config, sc: &[isize]) {
    let in_folder;
    {
        let ctx = s.top_mut();
        if ctx.query.is_empty() {
            return;
        }
        ctx.query.clear();
        ctx.cursor = 0;
        ctx.nav_mode = false;
        ctx.query_expanded = HashMap::new();
        ctx.tree_cursor = -1;
        in_folder = ctx.scope.len() > 1;
        if !in_folder {
            ctx.search_active = false;
            ctx.filtered.clear();
        }
    }
    if in_folder {
        filter_items(s, cfg, sc);
    }
    cleared_cursor(s, cfg);
}

/// The tree and search handling for the fzt on top: the menu or the pop-up.
pub(crate) fn unified_key(
    s: &mut State,
    key: Key,
    ch: char,
    shift: bool,
    cfg: &Config,
    sc: &[isize],
) -> ActionResult {
    if key != Key::Tab && key != Key::Backtab {
        s.top_mut().tab_ranking = None;
    }
    if !s.prompt_mode.is_empty() {
        return handle_prompt_mode_key(s, key, ch);
    }
    // A rename or a property edit: every key goes to its text.
    if s.edit_mode == "rename" {
        crate::edit::handle_rename_key(s, key, ch);
        return none();
    }
    if key == Key::CtrlU {
        clear_query(s, cfg, sc);
        return none();
    }
    if tick_key(s, key) {
        return none();
    }

    if shift && key == Key::Enter {
        let visible = tree_visible_items(s);
        let ctx = s.top();
        if ctx.tree_cursor >= 0 && (ctx.tree_cursor as usize) < visible.len() {
            return select_row(ctx, &visible[ctx.tree_cursor as usize], cfg);
        }
        if let Some(m) = ctx.filtered.first() {
            return select_idx(ctx, m.idx, cfg);
        }
        return none();
    }

    if s.top().nav_mode && key == Key::Backspace {
        let visible = tree_visible_items(s);
        let has_query;
        {
            let ctx = s.top_mut();
            if ctx.tree_cursor >= 0 && (ctx.tree_cursor as usize) < visible.len() {
                let item = visible[ctx.tree_cursor as usize].item(ctx);
                if !item.fields.is_empty() {
                    let name: Vec<char> = item.fields[0].chars().collect();
                    if name.len() > 1 {
                        ctx.query = name[..name.len() - 1].to_vec();
                        ctx.cursor = ctx.query.len() as isize;
                    } else {
                        ctx.query.clear();
                        ctx.cursor = 0;
                    }
                }
            }
            ctx.nav_mode = false;
            has_query = !ctx.query.is_empty();
            if has_query {
                ctx.search_active = true;
            } else {
                ctx.search_active = false;
                ctx.filtered.clear();
                ctx.tree_cursor = -1;
                ctx.query_expanded = HashMap::new();
            }
        }
        if has_query {
            filter_items(s, cfg, sc);
            update_query_expansion(s);
            sync_tree_cursor_to_top_match(s);
        } else {
            cleared_cursor(s, cfg);
        }
        s.set_title("\u{232B}", 5);
        return none();
    }

    if !s.top().search_active {
        if key == Key::Rune {
            if ch == '`' {
                let visible = tree_visible_items(s);
                let ctx = s.top_mut();
                ctx.nav_mode = true;
                if ctx.tree_cursor < 0 && !visible.is_empty() {
                    ctx.tree_cursor = 0;
                }
                s.set_title("\u{F0A9}", 4);
                return none();
            }
            if ch == ' ' {
                let visible = tree_visible_items(s);
                let ctx = s.top();
                if ctx.tree_cursor >= 0 && (ctx.tree_cursor as usize) < visible.len() {
                    let row = visible[ctx.tree_cursor as usize];
                    if row.item(ctx).has_children {
                        push_scope(s, row.idx, cfg, sc);
                        return none();
                    }
                }
            }
            if s.top().nav_mode {
                if let Some((nav, arrow)) = normal_mode_nav_binding(ch) {
                    s.set_title(arrow, 4);
                    return handle_tree_key(s, nav, '\0', cfg, sc);
                }
                return none();
            }
            {
                let ctx = s.top_mut();
                ctx.search_active = true;
                ctx.nav_mode = false;
                ctx.query = vec![ch];
                ctx.cursor = 1;
            }
            filter_items(s, cfg, sc);
            update_query_expansion(s);
            sync_tree_cursor_to_top_match(s);
            return none();
        }
        return handle_tree_key(s, key, ch, cfg, sc);
    }
    handle_search_key(s, key, ch, cfg, sc)
}

/// A key while an app has taken over the text box (Go: HandlePromptModeKeyResult).
pub fn handle_prompt_mode_key(s: &mut State, key: Key, ch: char) -> ActionResult {
    match key {
        Key::Escape => {
            s.exit_prompt_mode();
            return none();
        }
        Key::Enter => {
            let text: String = s.prompt_query.iter().collect();
            let query = text.trim_matches(crate::gostr::is_space).to_string();
            let action = s.prompt_action.clone();
            s.exit_prompt_mode();
            if query.is_empty() || action.is_empty() {
                return none();
            }
            return ActionResult::action(&format!("prompt:{action}:{query}"));
        }
        Key::Backspace => {
            if s.prompt_selected > 0 {
                s.delete_prompt_selection();
            } else if s.prompt_cursor > 0 && !s.prompt_query.is_empty() {
                s.prompt_query.remove((s.prompt_cursor - 1) as usize);
                s.prompt_cursor -= 1;
            }
        }
        Key::CtrlU => {
            let end = (s.prompt_cursor.max(s.prompt_selected) as usize).min(s.prompt_query.len());
            s.prompt_query.drain(..end);
            s.prompt_selected = 0;
            s.prompt_cursor = 0;
        }
        Key::Delete => {
            if s.prompt_selected > 0 {
                s.delete_prompt_selection();
            } else if s.prompt_cursor >= 0 && (s.prompt_cursor as usize) < s.prompt_query.len() {
                s.prompt_query.remove(s.prompt_cursor as usize);
            }
        }
        Key::Left => {
            if s.prompt_selected > 0 {
                s.prompt_selected = 0;
                s.prompt_cursor = 0;
            } else if s.prompt_cursor > 0 {
                s.prompt_cursor -= 1;
            }
        }
        Key::Right => {
            if s.prompt_selected > 0 {
                s.prompt_selected = 0;
            } else if (s.prompt_cursor as usize) < s.prompt_query.len() {
                s.prompt_cursor += 1;
            }
        }
        Key::Home => {
            s.prompt_selected = 0;
            s.prompt_cursor = 0;
        }
        Key::End => {
            s.prompt_selected = 0;
            s.prompt_cursor = s.prompt_query.len() as isize;
        }
        Key::Rune => {
            if ch == '\0' {
                return none();
            }
            if s.prompt_selected > 0 {
                s.delete_prompt_selection();
            }
            if s.prompt_cursor < 0 || s.prompt_cursor as usize > s.prompt_query.len() {
                s.prompt_cursor = s.prompt_query.len() as isize;
            }
            s.prompt_query.insert(s.prompt_cursor as usize, ch);
            s.prompt_cursor += 1;
        }
        _ => {}
    }
    none()
}

/// Rests the cursor once the query is cleared at the top or in a scoped view.
fn cleared_cursor(s: &mut State, cfg: &Config) {
    if s.top().scope.len() <= 1 || s.scoped_view {
        rest_cursor(s, cfg);
    }
}

/// Enter on a folder row: go in, or pick it where Enter picks folders.
fn enter_row(s: &mut State, row: TreeRow, cfg: &Config, sc: &[isize]) -> ActionResult {
    let ctx = s.top();
    let item = row.item(ctx);
    if item.has_children && picks_folders(s, cfg) {
        return select_row(ctx, &row, cfg);
    }
    if item.has_children {
        if ctx.scope_parent() == row.idx as isize {
            if cfg.folders_only || item.action.as_ref().is_some_and(|a| a.kind == "url") {
                return select_row(ctx, &row, cfg);
            }
            return none();
        }
        push_scope(s, row.idx, cfg, sc);
        return none();
    }
    select_row(ctx, &row, cfg)
}

/// A key with no search active (Go: HandleTreeKeyResult).
pub(crate) fn handle_tree_key(
    s: &mut State,
    key: Key,
    _ch: char,
    cfg: &Config,
    sc: &[isize],
) -> ActionResult {
    let visible = tree_visible_items(s);
    let vis_len = visible.len() as isize;
    let scoped = s.scoped_view;
    match key {
        Key::Up => {
            let ctx = s.top_mut();
            ctx.nav_mode = true;
            if vis_len > 0 {
                if ctx.tree_cursor <= 0 {
                    ctx.tree_cursor = vis_len - 1;
                } else {
                    ctx.tree_cursor -= 1;
                }
            }
        }
        Key::Down | Key::Tab => {
            let ctx = s.top_mut();
            ctx.nav_mode = true;
            if vis_len > 0 {
                if ctx.tree_cursor < 0 {
                    ctx.tree_cursor = 0;
                } else {
                    ctx.tree_cursor += 1;
                    if ctx.tree_cursor >= vis_len {
                        ctx.tree_cursor = 0;
                    }
                }
            }
        }
        Key::Backtab => {
            let ctx = s.top_mut();
            ctx.nav_mode = true;
            if vis_len > 0 {
                ctx.tree_cursor -= 1;
                if ctx.tree_cursor < 0 {
                    ctx.tree_cursor = vis_len - 1;
                }
            }
        }
        Key::Enter => {
            let cur = s.top().tree_cursor;
            if cur >= 0 && cur < vis_len {
                return enter_row(s, visible[cur as usize], cfg, sc);
            }
        }
        Key::Right => {
            s.top_mut().nav_mode = true;
            let cur = s.top().tree_cursor;
            if cur >= 0 && cur < vis_len {
                let row = visible[cur as usize];
                if row.item(s.top()).has_children {
                    push_scope(s, row.idx, cfg, sc);
                }
            }
        }
        Key::Left => {
            if scoped {
                pop_scope(s, cfg, sc);
                return none();
            }
            let ctx = s.top_mut();
            ctx.nav_mode = true;
            left_on_row(ctx, &visible);
        }
        Key::Backspace => {
            if s.top().scope.len() > 1 {
                pop_scope(s, cfg, sc);
            } else if s.contexts.len() > 1 {
                s.pop_context();
            }
        }
        Key::Escape => {
            if s.top().scope.len() > 1 {
                pop_scope(s, cfg, sc);
            } else if s.contexts.len() > 1 {
                s.pop_context();
            } else {
                s.cancelled = true;
                return ActionResult::action("cancel");
            }
        }
        _ => {}
    }
    none()
}

/// Left on the cursor's row: close its open folder, else move to its
/// parent. Whether it did either.
fn left_on_row(ctx: &mut TreeContext, visible: &[TreeRow]) -> Option<bool> {
    let cur = ctx.tree_cursor;
    if cur < 0 || cur as usize >= visible.len() {
        return None;
    }
    let row = visible[cur as usize];
    let item = row.item(ctx);
    if item.has_children && ctx.expanded(row.idx) {
        ctx.tree_expanded.insert(row.idx, false);
        return Some(true);
    }
    let parent = item.parent_idx;
    if parent >= 0 {
        if let Some(vi) = visible.iter().position(|r| r.idx as isize == parent) {
            ctx.tree_cursor = vi as isize;
        }
        return Some(true);
    }
    Some(false)
}

/// A key while a search is active (Go: HandleSearchKeyResult).
pub(crate) fn handle_search_key(
    s: &mut State,
    key: Key,
    ch: char,
    cfg: &Config,
    sc: &[isize],
) -> ActionResult {
    match key {
        Key::Escape => {
            if !s.top().query.is_empty() && !s.top().nav_mode {
                let visible = tree_visible_items(s);
                let ctx = s.top_mut();
                ctx.nav_mode = true;
                if ctx.tree_cursor < 0 && !visible.is_empty() {
                    ctx.tree_cursor = 0;
                    sync_query_to_cursor(ctx, &visible);
                }
                s.set_title("\u{F0A9}", 4);
                return none();
            }
            if !s.top().query.is_empty() {
                let in_folder;
                {
                    let ctx = s.top_mut();
                    ctx.query.clear();
                    ctx.cursor = 0;
                    ctx.query_expanded = HashMap::new();
                    in_folder = ctx.scope.len() > 1;
                    if !in_folder {
                        ctx.search_active = false;
                        ctx.filtered.clear();
                    }
                }
                if in_folder {
                    filter_items(s, cfg, sc);
                }
                cleared_cursor(s, cfg);
                return none();
            }
            if s.top().scope.len() > 1 {
                pop_scope(s, cfg, sc);
                return none();
            }
            if s.contexts.len() > 1 {
                s.pop_context();
                return none();
            }
            s.cancelled = true;
            ActionResult::action("cancel")
        }
        Key::Up | Key::Down => {
            let visible = tree_visible_items(s);
            let ctx = s.top_mut();
            ctx.nav_mode = true;
            if !visible.is_empty() {
                let n = visible.len() as isize;
                if key == Key::Up {
                    if ctx.tree_cursor <= 0 {
                        ctx.tree_cursor = n - 1;
                    } else {
                        ctx.tree_cursor -= 1;
                    }
                } else if ctx.tree_cursor < 0 {
                    ctx.tree_cursor = 0;
                } else {
                    ctx.tree_cursor += 1;
                    if ctx.tree_cursor >= n {
                        ctx.tree_cursor = 0;
                    }
                }
                sync_query_to_cursor(ctx, &visible);
            }
            none()
        }
        Key::Tab => {
            if tag_search_active(s.top()) {
                if complete_tag_term(s.top_mut()) {
                    filter_items(s, cfg, sc);
                    sync_tree_cursor_to_top_match(s);
                }
                return none();
            }
            tab_step(s, cfg, sc, 1);
            none()
        }
        Key::Backtab => {
            if !tag_search_active(s.top()) {
                tab_step(s, cfg, sc, -1);
            }
            none()
        }
        Key::Enter => {
            let visible = tree_visible_items(s);
            let cur = s.top().tree_cursor;
            if cur >= 0 && (cur as usize) < visible.len() {
                return enter_row(s, visible[cur as usize], cfg, sc);
            }
            let ctx = s.top();
            if s.scoped_view && ctx.query.is_empty() {
                let scope = ctx.scope_parent();
                if cfg.folders_only && scope >= 0 {
                    return select_idx(ctx, scope as usize, cfg);
                }
                return none();
            }
            let Some(top) = ctx.filtered.first() else {
                return none();
            };
            let selected = &ctx.all_items[top.idx];
            if selected.has_children && picks_folders(s, cfg) {
                return select_idx(ctx, top.idx, cfg);
            }
            if selected.has_children {
                let idx = ctx.find_in_all(top);
                if idx >= 0 {
                    if ctx.scope_parent() == idx {
                        if cfg.folders_only
                            || selected.action.as_ref().is_some_and(|a| a.kind == "url")
                        {
                            return select_idx(ctx, top.idx, cfg);
                        }
                        return none();
                    }
                    push_scope(s, idx as usize, cfg, sc);
                }
                return none();
            }
            select_idx(ctx, top.idx, cfg)
        }
        Key::Backspace => {
            s.top_mut().nav_mode = false;
            if s.top().query.is_empty() && s.top().scope.len() > 1 {
                pop_scope(s, cfg, sc);
                return none();
            }
            if s.top().query.is_empty() && s.contexts.len() > 1 {
                s.pop_context();
                return none();
            }
            if !s.top().query.is_empty() {
                let (emptied, in_folder);
                {
                    let ctx = s.top_mut();
                    ctx.query.pop();
                    ctx.cursor = ctx.query.len() as isize;
                    emptied = ctx.query.is_empty();
                    in_folder = ctx.scope.len() > 1;
                    if emptied {
                        ctx.query_expanded = HashMap::new();
                        ctx.tree_cursor = -1;
                        if !in_folder {
                            ctx.search_active = false;
                            ctx.filtered.clear();
                        }
                    }
                }
                if emptied {
                    if in_folder {
                        filter_items(s, cfg, sc);
                    }
                    cleared_cursor(s, cfg);
                } else {
                    filter_items(s, cfg, sc);
                    update_query_expansion(s);
                    sync_tree_cursor_to_top_match(s);
                }
            }
            none()
        }
        Key::Left => {
            if s.scoped_view {
                pop_scope(s, cfg, sc);
                return none();
            }
            let visible = tree_visible_items(s);
            let ctx = s.top_mut();
            let nav = ctx.nav_mode;
            match left_on_row(ctx, &visible) {
                Some(true) => ctx.nav_mode = true,
                Some(false) if nav => ctx.nav_mode = false,
                _ => {}
            }
            none()
        }
        Key::Right => {
            s.top_mut().nav_mode = true;
            let visible = tree_visible_items(s);
            let cur = s.top().tree_cursor;
            if cur >= 0 && (cur as usize) < visible.len() {
                let row = visible[cur as usize];
                if row.item(s.top()).has_children {
                    if s.scoped_view {
                        push_scope(s, row.idx, cfg, sc);
                    } else if !s.top().expanded(row.idx) {
                        s.top_mut().tree_expanded.insert(row.idx, true);
                        reveal_folder(s, row.idx);
                    } else if ((cur + 1) as usize) < visible.len() {
                        s.top_mut().tree_cursor += 1;
                    }
                }
            }
            none()
        }
        Key::Rune => {
            if s.top().nav_mode {
                if let Some((nav, arrow)) = normal_mode_nav_binding(ch) {
                    s.set_title(arrow, 4);
                    return handle_search_key(s, nav, '\0', cfg, sc);
                }
                return none();
            }
            if ch == '`' {
                let visible = tree_visible_items(s);
                let ctx = s.top_mut();
                ctx.nav_mode = true;
                if ctx.tree_cursor < 0 && !visible.is_empty() {
                    ctx.tree_cursor = 0;
                    sync_query_to_cursor(ctx, &visible);
                }
                s.set_title("\u{F0A9}", 4);
                return none();
            }
            s.top_mut().nav_mode = false;
            if ch == ' ' && !tag_search_active(s.top()) {
                let visible = tree_visible_items(s);
                let ctx = s.top();
                let cur = ctx.tree_cursor;
                if cur >= 0 && (cur as usize) < visible.len() {
                    let row = visible[cur as usize];
                    if row.item(ctx).has_children {
                        push_scope(s, row.idx, cfg, sc);
                        return none();
                    }
                }
                if cur < 0
                    && let Some(top) = ctx.filtered.first()
                    && ctx.all_items[top.idx].has_children
                {
                    let idx = ctx.find_in_all(top);
                    if idx >= 0 {
                        push_scope(s, idx as usize, cfg, sc);
                        return none();
                    }
                }
            }
            {
                let ctx = s.top_mut();
                ctx.query.push(ch);
                ctx.cursor = ctx.query.len() as isize;
            }
            filter_items(s, cfg, sc);
            update_query_expansion(s);
            sync_tree_cursor_to_top_match(s);
            none()
        }
        _ => none(),
    }
}
