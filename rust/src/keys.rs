//! The `/` pop-up (Go: core/keys.go): what each key does at that moment,
//! listed by verb, and Tab's stepping through the ranking.

use std::collections::HashMap;

use crate::checklist::tick_effect;
use crate::gostr;
use crate::input::{
    ActionResult, Key, handle_unified_key, none, normal_mode_nav_binding, select, unified_key,
};
use crate::state::{
    Config, ContextKind, Item, ItemAction, Match, ScopeLevel, State, TreeContext, TreeRow,
    filter_items, picks_folders, push_scope, rest_cursor, root_items_of,
    sync_tree_cursor_to_top_match, tree_visible_items, update_query_expansion,
};
use crate::tags::{completed_tag_query, tag_search_active};

/// A key the pop-up asks about.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct KeyPress {
    pub key: Key,
    pub ch: char,
    pub shift: bool,
    /// Its keycap; empty when another key's cap stands for it.
    pub label: &'static str,
}

const fn press(key: Key, ch: char, shift: bool, label: &'static str) -> KeyPress {
    KeyPress {
        key,
        ch,
        shift,
        label,
    }
}

/// The keys the pop-up asks about, in the order their caps appear in a row.
const KEY_PRESSES: &[KeyPress] = &[
    press(Key::Enter, '\0', false, "Enter"),
    press(Key::Enter, '\0', true, "Shift+Enter"),
    press(Key::Tab, '\0', false, "Tab"),
    press(Key::Backtab, '\0', false, "Shift+Tab"),
    press(Key::Up, '\0', false, "↑"),
    press(Key::Down, '\0', false, "↓"),
    press(Key::Left, '\0', false, "←"),
    press(Key::Right, '\0', false, "→"),
    press(Key::Rune, 'k', false, "k"),
    press(Key::Rune, 'j', false, "j"),
    press(Key::Rune, 'h', false, "h"),
    press(Key::Rune, 'l', false, "l"),
    press(Key::Rune, ' ', false, "Space"),
    press(Key::Rune, 'a', false, "a-z"),
    press(Key::Backspace, '\0', false, "Backspace"),
    press(Key::Delete, '\0', false, "Delete"),
    press(Key::Home, '\0', false, "Home"),
    press(Key::End, '\0', false, "End"),
    press(Key::Rune, '`', false, "`"),
    press(Key::Escape, '\0', false, "Esc"),
    press(Key::CtrlU, '\0', false, "Ctrl+U"),
    press(Key::CtrlC, '\0', false, "Ctrl+C"),
    press(Key::Backspace, '\0', true, "Shift+Backspace"),
];

const VERB_ORDER: &[&str] = &[
    "tick",
    "untick",
    "run",
    "pick",
    "open folder",
    "open link",
    "complete",
    "complete tag",
    "next match",
    "previous match",
    "walk rows",
    "expand folder",
    "close folder",
    "go into folder",
    "go to parent",
    "type",
    "search",
    "type again",
    "delete character",
    "delete forward",
    "delete to start",
    "move text cursor",
    "switch to normal mode",
    "clear search",
    "leave folder",
    "go to top",
    "close menu",
];

const NORMAL_MODE_DESC: &str = "Stop typing; arrows and h j k l move the cursor";

type Run = fn(&mut State, &Config, &[isize]) -> ActionResult;

/// A row of the pop-up: a verb, what it does now, and the keys that do it.
#[derive(Clone, Debug)]
pub struct KeyAction {
    pub verb: String,
    pub desc: String,
    pub keys: Option<Vec<String>>,
    pub(crate) press: Vec<KeyPress>,
    pub(crate) run: Option<Run>,
}

type Effect = Option<(String, String)>;

fn effect(verb: &str, desc: impl Into<String>) -> Effect {
    Some((verb.to_string(), desc.into()))
}

/// What can be done now, one row per verb with every key that does it.
pub fn key_actions(s: &State, cfg: &Config) -> Vec<KeyAction> {
    let mut rows: Vec<KeyAction> = Vec::new();
    for p in KEY_PRESSES {
        let mut p = *p;
        let Some((verb, desc)) = unified_effect(s, cfg, &p) else {
            continue;
        };
        let typing = verb == "type" || desc == "Start a search by typing";
        if (p.ch == ' ' && typing)
            || (p.ch != 'a' && p.key == Key::Rune && "hjkl".contains(p.ch) && typing)
        {
            p.label = "";
        }
        if let Some(row) = rows.iter_mut().find(|r| r.verb == verb && r.desc == desc) {
            row.press.push(p);
            if !p.label.is_empty() {
                let keys = row.keys.get_or_insert_with(Vec::new);
                if !keys.iter().any(|k| k == p.label) {
                    keys.push(p.label.to_string());
                }
            }
            continue;
        }
        let keys = (!p.label.is_empty()).then(|| vec![p.label.to_string()]);
        rows.push(KeyAction {
            verb,
            desc,
            keys,
            press: vec![p],
            run: None,
        });
    }
    if s.top().nav_mode
        && !rows
            .iter()
            .any(|r| r.verb == "search" && r.desc == "Go back to typing")
    {
        rows.push(KeyAction {
            verb: "search".into(),
            desc: "Go back to typing".into(),
            keys: None,
            press: Vec::new(),
            run: Some(resume_typing),
        });
    }
    let rank = |v: &str| {
        VERB_ORDER
            .iter()
            .position(|o| *o == v)
            .unwrap_or(VERB_ORDER.len())
    };
    // Insertion sort, stable, as the Go fzt sorts them.
    for i in 1..rows.len() {
        let mut j = i;
        while j > 0 && rank(&rows[j].verb) < rank(&rows[j - 1].verb) {
            rows.swap(j, j - 1);
            j -= 1;
        }
    }
    rows
}

fn resume_typing(s: &mut State, _cfg: &Config, _sc: &[isize]) -> ActionResult {
    let ctx = s.top_mut();
    ctx.nav_mode = false;
    ctx.search_active = true;
    s.set_title("\u{F002}", 5);
    none()
}

fn item_name(it: &Item) -> &str {
    it.name()
}

fn select_effect(it: &Item) -> Effect {
    if it.has_children {
        return effect("pick", format!("Pick the {} folder itself", item_name(it)));
    }
    effect("run", format!("Run {}", item_name(it)))
}

fn enter_effect(s: &State, cfg: &Config, it: &Item, idx: isize) -> Effect {
    let ctx = s.top();
    if it.has_children && picks_folders(s, cfg) {
        return effect("pick", format!("Pick {}", item_name(it)));
    }
    if it.has_children {
        if ctx.scope_parent() == idx {
            if cfg.folders_only {
                return effect("pick", format!("Pick {}", item_name(it)));
            }
            if it.action.as_ref().is_some_and(|a| a.kind == "url") {
                return effect("open link", format!("Open {}'s link", item_name(it)));
            }
            return None;
        }
        return effect("open folder", format!("Open {}", item_name(it)));
    }
    effect("run", format!("Run {}", item_name(it)))
}

fn folder_name(ctx: &TreeContext) -> String {
    let p = ctx.scope_parent();
    if p < 0 || p as usize >= ctx.all_items.len() {
        return String::new();
    }
    ctx.all_items[p as usize].name().to_string()
}

fn leave_effect(ctx: &TreeContext) -> Effect {
    effect("leave folder", format!("Leave {}", folder_name(ctx)))
}

fn at_home(s: &State) -> bool {
    let ctx = s.top();
    s.contexts.len() == 1
        && ctx.scope.len() <= 1
        && ctx.query.is_empty()
        && ctx.tree_cursor <= 0
        && !ctx.search_active
        && !ctx.nav_mode
        && ctx.tree_expanded.is_empty()
}

fn walk_changes(ctx: &TreeContext, visible: &[TreeRow], delta: isize, sync: bool) -> bool {
    if visible.is_empty() {
        return false;
    }
    let n = visible.len() as isize;
    let mut next = ctx.tree_cursor;
    if delta > 0 && next < 0 {
        next = 0;
    } else if delta > 0 {
        next = (next + 1) % n;
    } else if next <= 0 {
        next = n - 1;
    } else {
        next -= 1;
    }
    if !ctx.nav_mode || next != ctx.tree_cursor {
        return true;
    }
    sync && !tag_search_active(ctx) && ctx.query_string() != visible[next as usize].item(ctx).name()
}

fn unified_effect(s: &State, cfg: &Config, p: &KeyPress) -> Effect {
    let ctx = s.top();
    let visible = tree_visible_items(s);
    let cur = (ctx.tree_cursor >= 0 && (ctx.tree_cursor as usize) < visible.len())
        .then(|| visible[ctx.tree_cursor as usize]);
    let in_folder = ctx.scope.len() > 1;
    let backspace = p.key == Key::Backspace;

    if p.key == Key::CtrlC {
        return effect("close menu", "Close the menu");
    }
    if p.key == Key::CtrlU {
        if !ctx.query.is_empty() {
            return effect("clear search", "Clear the search");
        }
        return None;
    }
    if let Some(e) = tick_effect(s, p, cur.as_ref()) {
        return Some(e);
    }
    if backspace && p.shift {
        if at_home(s) {
            return None;
        }
        return effect("go to top", "Leave every folder and clear the search");
    }
    if p.shift && p.key == Key::Enter {
        if let Some(c) = cur {
            return select_effect(c.item(ctx));
        }
        if let Some(m) = ctx.filtered.first() {
            return select_effect(&ctx.all_items[m.idx]);
        }
        return None;
    }
    if ctx.nav_mode && backspace {
        if let Some(c) = cur {
            let item = c.item(ctx);
            if !item.fields.is_empty() {
                let name: Vec<char> = item.fields[0].chars().collect();
                if name.len() > 1 {
                    let from: String = name[..name.len() - 1].iter().collect();
                    return effect("type again", format!("Go back to typing, from {from}"));
                }
            }
        }
        return effect("search", "Go back to typing");
    }
    if !ctx.search_active {
        if p.key == Key::Rune {
            if p.ch == '`' {
                if !ctx.nav_mode || (ctx.tree_cursor < 0 && !visible.is_empty()) {
                    return effect("switch to normal mode", NORMAL_MODE_DESC);
                }
                return None;
            }
            if p.ch == ' '
                && let Some(c) = cur
                && c.item(ctx).has_children
            {
                return effect("open folder", format!("Open {}", c.item(ctx).name()));
            }
            if ctx.nav_mode {
                if let Some((nav, _)) = normal_mode_nav_binding(p.ch) {
                    return tree_effect(s, cfg, nav, &visible, cur.as_ref());
                }
                return None;
            }
            return effect("search", "Start a search by typing");
        }
        return tree_effect(s, cfg, p.key, &visible, cur.as_ref());
    }
    search_effect(s, cfg, p, &visible, cur.as_ref(), in_folder)
}

fn tree_effect(
    s: &State,
    cfg: &Config,
    key: Key,
    visible: &[TreeRow],
    cur: Option<&TreeRow>,
) -> Effect {
    let ctx = s.top();
    match key {
        Key::Up | Key::Backtab => {
            if walk_changes(ctx, visible, -1, false) {
                return effect("walk rows", "Move the cursor through the list");
            }
        }
        Key::Down | Key::Tab => {
            if walk_changes(ctx, visible, 1, false) {
                return effect("walk rows", "Move the cursor through the list");
            }
        }
        Key::Enter => {
            if let Some(c) = cur {
                return enter_effect(s, cfg, c.item(ctx), c.idx as isize);
            }
        }
        Key::Right => {
            if let Some(c) = cur
                && c.item(ctx).has_children
            {
                return effect("open folder", format!("Open {}", c.item(ctx).name()));
            }
            if !ctx.nav_mode {
                return effect("switch to normal mode", NORMAL_MODE_DESC);
            }
        }
        Key::Left => {
            if s.scoped_view {
                if ctx.scope.len() > 1 {
                    return leave_effect(ctx);
                }
                return None;
            }
            if let Some(e) = parent_effect(ctx, visible, cur) {
                return Some(e);
            }
            if !ctx.nav_mode {
                return effect("switch to normal mode", NORMAL_MODE_DESC);
            }
        }
        Key::Backspace => {
            if ctx.scope.len() > 1 {
                return leave_effect(ctx);
            }
        }
        Key::Escape => {
            if ctx.scope.len() > 1 {
                return leave_effect(ctx);
            }
            return effect("close menu", "Close the menu");
        }
        _ => {}
    }
    None
}

fn parent_effect(ctx: &TreeContext, visible: &[TreeRow], cur: Option<&TreeRow>) -> Effect {
    let c = cur?;
    let item = c.item(ctx);
    if item.has_children && ctx.expanded(c.idx) {
        return effect("close folder", format!("Close {}", item.name()));
    }
    let p = item.parent_idx;
    if p >= 0 && visible.iter().any(|v| v.idx as isize == p) {
        return effect(
            "go to parent",
            format!("Move the cursor up to {}", ctx.all_items[p as usize].name()),
        );
    }
    None
}

fn search_effect(
    s: &State,
    cfg: &Config,
    p: &KeyPress,
    visible: &[TreeRow],
    cur: Option<&TreeRow>,
    in_folder: bool,
) -> Effect {
    let ctx = s.top();
    match p.key {
        Key::Escape => {
            if !ctx.query.is_empty() && !ctx.nav_mode {
                return effect("switch to normal mode", NORMAL_MODE_DESC);
            }
            if !ctx.query.is_empty() {
                return effect("clear search", "Clear the search");
            }
            if in_folder {
                return leave_effect(ctx);
            }
            return effect("close menu", "Close the menu");
        }
        Key::Up => {
            if walk_changes(ctx, visible, -1, true) {
                return effect(
                    "walk rows",
                    "Move the cursor through the list; the search follows it",
                );
            }
        }
        Key::Down => {
            if walk_changes(ctx, visible, 1, true) {
                return effect(
                    "walk rows",
                    "Move the cursor through the list; the search follows it",
                );
            }
        }
        Key::Tab => {
            if tag_search_active(ctx) {
                if completed_tag_query(ctx).is_some() {
                    return effect("complete tag", "Complete the tag");
                }
                return None;
            }
            if let Some((target, step)) = tab_target(s, 1) {
                let item = &ctx.all_items[target.idx];
                if item.has_children && picks_folders(s, cfg) {
                    return effect("open folder", format!("Open {}", item.name()));
                }
                if step {
                    return effect("next match", format!("Step to {}", item.name()));
                }
                return effect("complete", format!("Complete to {}", item.name()));
            }
        }
        Key::Backtab => {
            if tag_search_active(ctx) {
                return None;
            }
            if let Some((target, _)) = tab_target(s, -1) {
                return effect(
                    "previous match",
                    format!("Step back to {}", ctx.all_items[target.idx].name()),
                );
            }
        }
        Key::Enter => {
            if let Some(c) = cur {
                return enter_effect(s, cfg, c.item(ctx), c.idx as isize);
            }
            if s.scoped_view && ctx.query.is_empty() {
                let scope = ctx.scope_parent();
                if cfg.folders_only && scope >= 0 {
                    return effect(
                        "pick",
                        format!("Pick {}", ctx.all_items[scope as usize].name()),
                    );
                }
                return None;
            }
            if let Some(top) = ctx.filtered.first() {
                return enter_effect(s, cfg, &ctx.all_items[top.idx], ctx.find_in_all(top));
            }
        }
        Key::Backspace => {
            if ctx.query.is_empty() && in_folder {
                return leave_effect(ctx);
            }
            if !ctx.query.is_empty() {
                return effect("delete character", "Delete the last character");
            }
        }
        Key::Left => {
            if s.scoped_view {
                if in_folder {
                    return leave_effect(ctx);
                }
                return None;
            }
            if let Some(e) = parent_effect(ctx, visible, cur) {
                return Some(e);
            }
            if cur.is_some() && ctx.nav_mode {
                return effect("search", "Go back to typing");
            }
        }
        Key::Right => {
            if let Some(c) = cur {
                let item = c.item(ctx);
                if item.has_children {
                    if s.scoped_view {
                        return effect("open folder", format!("Open {}", item.name()));
                    } else if !ctx.expanded(c.idx) {
                        return effect("expand folder", format!("Show what's in {}", item.name()));
                    } else if ((ctx.tree_cursor + 1) as usize) < visible.len() {
                        return effect(
                            "go into folder",
                            format!("Move the cursor into {}", item.name()),
                        );
                    }
                }
            }
            if !ctx.nav_mode {
                return effect("switch to normal mode", NORMAL_MODE_DESC);
            }
        }
        Key::Rune => {
            if ctx.nav_mode {
                if let Some((nav, _)) = normal_mode_nav_binding(p.ch) {
                    let np = KeyPress {
                        key: nav,
                        ch: '\0',
                        shift: false,
                        label: "",
                    };
                    return search_effect(s, cfg, &np, visible, cur, in_folder);
                }
                return None;
            }
            if p.ch == '`' {
                return effect("switch to normal mode", NORMAL_MODE_DESC);
            }
            if p.ch == ' ' && !tag_search_active(ctx) {
                if let Some(c) = cur
                    && c.item(ctx).has_children
                {
                    return effect("open folder", format!("Open {}", c.item(ctx).name()));
                }
                if cur.is_none()
                    && let Some(top) = ctx.filtered.first()
                    && ctx.all_items[top.idx].has_children
                {
                    return effect(
                        "open folder",
                        format!("Open {}", ctx.all_items[top.idx].name()),
                    );
                }
            }
            return effect("type", "Keep typing to narrow the search");
        }
        _ => {}
    }
    None
}

/// The match Tab (1) or Shift+Tab (-1) goes to, and whether it steps from a
/// locked-in match rather than completing the query.
fn tab_target(s: &State, dir: isize) -> Option<(Match, bool)> {
    let ctx = s.top();
    let (ranking, at) = match &ctx.tab_ranking {
        Some(r) => (r.clone(), ctx.tab_at),
        None => {
            let r = ctx.filtered.clone();
            let at = if r.first().is_some_and(|m| locked_in(ctx, m)) {
                0
            } else {
                -1
            };
            (r, at)
        }
    };
    if ranking.is_empty() {
        return None;
    }
    if at < 0 {
        if dir > 0 {
            return Some((ranking[0].clone(), false));
        }
        return None;
    }
    if ranking.len() < 2 {
        return None;
    }
    let n = ranking.len() as isize;
    Some((ranking[((at + dir + n) % n) as usize].clone(), true))
}

/// Whether the query is the match's name, any case.
fn locked_in(ctx: &TreeContext, m: &Match) -> bool {
    gostr::equal_fold(
        ctx.query_string().as_bytes(),
        ctx.all_items[m.idx].name().as_bytes(),
    )
}

/// Completes the query to a match, or steps through the ranking from the
/// query as typed: Tab forward, Shift+Tab back.
pub(crate) fn tab_step(s: &mut State, cfg: &Config, sc: &[isize], dir: isize) {
    {
        let ctx = s.top_mut();
        if ctx.tab_ranking.is_none() {
            let locked = ctx.filtered.first().is_some_and(|m| locked_in(ctx, m));
            if dir < 0 && !locked {
                return;
            }
            ctx.tab_ranking = (!ctx.filtered.is_empty()).then(|| ctx.filtered.clone());
            ctx.tab_at = if locked { 0 } else { -1 };
        }
    }
    let ranking = s.top().tab_ranking.clone().unwrap_or_default();
    let n = ranking.len() as isize;
    if n == 0 {
        return;
    }
    let tab_at = s.top().tab_at;
    let mut next = tab_at + dir;
    if tab_at < 0 {
        next = 0;
    } else if n < 2 {
        return;
    }
    next = (next + n) % n;
    let target = ranking[next as usize].clone();
    if dir > 0 && s.top().all_items[target.idx].has_children && picks_folders(s, cfg) {
        s.top_mut().tab_ranking = None;
        let idx = s.top().find_in_all(&target);
        if idx >= 0 {
            push_scope(s, idx as usize, cfg, sc);
        }
        return;
    }
    {
        let ctx = s.top_mut();
        ctx.query = ctx.all_items[target.idx].name().chars().collect();
        ctx.cursor = ctx.query.len() as isize;
    }
    filter_items(s, cfg, sc);
    {
        let ctx = s.top_mut();
        if let Some(i) = ctx.filtered.iter().position(|m| m.idx == target.idx) {
            let it = ctx.filtered.remove(i);
            ctx.filtered.insert(0, it);
        }
    }
    update_query_expansion(s);
    sync_tree_cursor_to_top_match(s);
    let ctx = s.top_mut();
    ctx.tab_ranking = Some(ranking);
    ctx.tab_at = next;
}

/// Whether the `/` pop-up is on top.
pub fn key_popup_open(s: &State) -> bool {
    s.top().kind == ContextKind::Keys
}

pub(crate) fn opens_key_popup(s: &State, key: Key, ch: char) -> bool {
    key == Key::Rune && ch == '/' && s.prompt_mode.is_empty() && s.edit_mode != "rename"
}

/// Puts the `/` pop-up on top of the fzt you were in.
pub fn open_key_popup(s: &mut State, cfg: &Config) {
    let actions = key_actions(s, cfg);
    let items: Vec<Item> = actions
        .iter()
        .enumerate()
        .map(|(i, a)| Item {
            fields: vec![a.verb.clone(), a.desc.clone()],
            keys: a.keys.clone(),
            parent_idx: -1,
            action: Some(ItemAction {
                kind: "key".into(),
                target: i.to_string(),
            }),
            ..Default::default()
        })
        .collect();
    let title = key_popup_title(s);
    let root = root_items_of(&items);
    s.push_context(TreeContext {
        all_items: items,
        items: root,
        index: -1,
        tree_cursor: 0,
        tree_expanded: HashMap::new(),
        query_expanded: HashMap::new(),
        scope: vec![ScopeLevel {
            parent_idx: -1,
            ..Default::default()
        }],
        kind: ContextKind::Keys,
        prompt_icon: Some('/'),
        key_actions: actions,
        key_for: title,
        ..Default::default()
    });
}

/// What the pop-up acts on: the match or row underneath, else its folder.
pub fn key_popup_for(s: &State) -> String {
    s.top().key_for.clone()
}

fn key_popup_title(s: &State) -> String {
    let ctx = s.top();
    let visible = tree_visible_items(s);
    if ctx.tree_cursor >= 0 && (ctx.tree_cursor as usize) < visible.len() {
        return visible[ctx.tree_cursor as usize]
            .item(ctx)
            .name()
            .to_string();
    }
    if ctx.search_active
        && let Some(m) = ctx.filtered.first()
    {
        return ctx.all_items[m.idx].name().to_string();
    }
    if ctx.scope.len() > 1 {
        return folder_name(ctx);
    }
    String::new()
}

/// A key while the pop-up is on top: `/` closes it, and picking a row closes
/// it and does that row's action in the fzt underneath.
pub(crate) fn handle_key_popup(
    s: &mut State,
    key: Key,
    ch: char,
    shift: bool,
    cfg: &Config,
    sc: &[isize],
) -> ActionResult {
    if key == Key::Rune && ch == '/' {
        s.pop_context();
        return none();
    }
    let res = unified_key(s, key, ch, shift, cfg, sc);
    finish_key_popup(s, cfg, sc, res)
}

fn finish_key_popup(s: &mut State, cfg: &Config, sc: &[isize], res: ActionResult) -> ActionResult {
    let Some(item) = &res.item else { return res };
    let Some(action) = item.action.as_ref().filter(|a| a.kind == "key") else {
        return res;
    };
    let ctx = s.top();
    let Ok(i) = action.target.parse::<usize>() else {
        return none();
    };
    if i >= ctx.key_actions.len() {
        return none();
    }
    let a = ctx.key_actions[i].clone();
    s.pop_context();
    run_key_action(s, &a, cfg, sc)
}

/// Picks the pop-up's `vi`-th visible row, as a click on it does.
pub fn click_key_popup_row(s: &mut State, vi: isize, cfg: &Config) -> ActionResult {
    if !key_popup_open(s) {
        return none();
    }
    let visible = tree_visible_items(s);
    if vi < 0 || vi as usize >= visible.len() {
        return none();
    }
    let sc = if cfg.search_cols.is_empty() {
        cfg.nth.clone()
    } else {
        cfg.search_cols.clone()
    };
    let res = select(visible[vi as usize].shown(s.top()), cfg);
    finish_key_popup(s, cfg, &sc, res)
}

/// The pop-up's height in a frame `h` tall (Go: KeyPopupBox's).
pub(crate) fn key_popup_height(s: &State, h: isize) -> isize {
    (s.top().all_items.len() as isize + 5).min(h)
}

/// Does a pop-up row in the fzt on top: presses its first key, or runs what
/// a row with no key of its own does.
fn run_key_action(s: &mut State, a: &KeyAction, cfg: &Config, sc: &[isize]) -> ActionResult {
    if let Some(run) = a.run {
        return run(s, cfg, sc);
    }
    let Some(p) = a.press.first() else {
        return none();
    };
    if p.key == Key::Backspace && p.shift {
        go_home(s, cfg);
        return none();
    }
    handle_unified_key(s, p.key, p.ch, p.shift, cfg, sc)
}

/// Shift+Backspace: every pushed context closed, every folder left, the
/// search cleared.
pub fn go_home(s: &mut State, cfg: &Config) {
    while s.contexts.len() > 1 {
        s.pop_context();
    }
    {
        let ctx = s.top_mut();
        ctx.scope = vec![ScopeLevel {
            parent_idx: -1,
            ..Default::default()
        }];
        if cfg.tiered {
            ctx.items = root_items_of(&ctx.all_items);
        }
        ctx.query.clear();
        ctx.cursor = 0;
        ctx.tree_cursor = -1;
        ctx.tree_offset = 0;
        ctx.search_active = false;
        ctx.nav_mode = false;
        ctx.filtered.clear();
        ctx.tab_ranking = None;
        ctx.query_expanded = HashMap::new();
        ctx.tree_expanded = HashMap::new();
    }
    rest_cursor(s, cfg);
    if s.edit_mode.is_empty() {
        s.set_title("⌂", 1);
    }
}

fn search_cols(cfg: &Config) -> Vec<isize> {
    if cfg.search_cols.is_empty() {
        cfg.nth.clone()
    } else {
        cfg.search_cols.clone()
    }
}

/// The frame row of the first tree row: after the border, the search box,
/// the command panel and the headers (Go: firstItemRow).
pub fn first_item_row(ctx: &TreeContext, cfg: &Config) -> isize {
    let border = isize::from(cfg.border);
    let mut first = if cfg.hide_prompt_bar {
        border
    } else {
        border + 3
    };
    if cfg.show_panel {
        first += crate::state::PANEL_ROWS;
    }
    if !ctx.headers.is_empty() {
        first += 2;
    }
    first
}

/// Where the `/` pop-up is drawn in a frame `w` wide and `h` tall: its own
/// bordered fzt below the row it acts on, or above it when there's no room
/// below (Go: KeyPopupBox). Renderers draw it there and clicks map through
/// it, so the two can't disagree. (x, y, width, height), all 0 when closed.
pub fn key_popup_box(s: &State, cfg: &Config, w: isize, h: isize) -> (isize, isize, isize, isize) {
    if !key_popup_open(s) || s.contexts.len() < 2 {
        return (0, 0, 0, 0);
    }
    let popup = s.top();
    let mut bw = (w - 6).min(100);
    if bw < 30 {
        bw = w;
    }
    let x = (w - bw) / 2;
    let bh = (popup.all_items.len() as isize + 5).min(h);
    let under = &s.contexts[s.contexts.len() - 2];
    let first = first_item_row(under, cfg);
    let bottom = if cfg.border { h - 1 } else { h };
    let anchor = if under.tree_cursor >= 0 {
        first + under.tree_cursor - under.tree_offset
    } else {
        first - 1
    };
    let y = if anchor + 1 + bh <= bottom {
        anchor + 1
    } else if anchor - bh >= first {
        anchor - bh
    } else {
        (bottom - bh).max(0)
    };
    (x, y, bw, bh)
}

/// How many rows the tree view needs, at most `h`: the rows above the list,
/// a row per visible item and the border's bottom, and with the `/` pop-up
/// open room for it under its row (Go: FitRows).
pub fn fit_rows(s: &mut State, cfg: &Config, h: isize) -> isize {
    let bottom = isize::from(cfg.border);
    if !key_popup_open(s) || s.contexts.len() < 2 {
        let need = first_item_row(s.top(), cfg) + tree_visible_items(s).len() as isize + bottom;
        return need.min(h);
    }
    let popup = s.contexts.pop().expect("the pop-up");
    let under = s.top();
    let first = first_item_row(under, cfg);
    let need = first + tree_visible_items(s).len() as isize + bottom;
    let anchor = if under.tree_cursor >= 0 {
        first + under.tree_cursor - under.tree_offset
    } else {
        first - 1
    };
    let bh = popup.all_items.len() as isize + 5;
    s.contexts.push(popup);
    need.max(anchor + 1 + bh + bottom).min(h)
}

/// A click while the pop-up is drawn in its box: on one of its rows it picks
/// that row, outside it closes the pop-up.
fn click_key_popup(s: &mut State, row: isize, cfg: &Config, h: isize) -> ActionResult {
    let (_, y, _, bh) = key_popup_box(s, cfg, 0, h);
    if row < y || row >= y + bh {
        s.pop_context();
        return none();
    }
    if row < y + 4 {
        return none();
    }
    let vi = row - (y + 4) + s.top().tree_offset;
    click_key_popup_row(s, vi, cfg)
}

/// A click on frame row `row` of the tree view, `h` rows tall (Go:
/// ClickUnifiedRowResult): picks a leaf, opens or closes a folder (enters it
/// in a scoped view), ticks a checkbox, and in the `/` pop-up picks its row.
pub fn click_unified_row_result(s: &mut State, row: isize, cfg: &Config, h: isize) -> ActionResult {
    if key_popup_open(s) && !cfg.hide_prompt_bar {
        let res = click_key_popup(s, row, cfg, h);
        return crate::checklist::with_ticks(s, cfg, res);
    }
    let res = click_unified_row(s, row, cfg);
    if key_popup_open(s) {
        let sc = search_cols(cfg);
        let res = finish_key_popup(s, cfg, &sc, res);
        return crate::checklist::with_ticks(s, cfg, res);
    }
    crate::checklist::with_ticks(s, cfg, res)
}

fn click_unified_row(s: &mut State, row: isize, cfg: &Config) -> ActionResult {
    if !s.prompt_mode.is_empty() || s.frozen {
        return none();
    }
    s.input_arrived();
    let visible = tree_visible_items(s);
    let item_row = row - first_item_row(s.top(), cfg);
    if item_row < 0 {
        return none();
    }
    let vi = s.top().tree_offset + item_row;
    if vi < 0 || vi as usize >= visible.len() {
        return none();
    }
    s.top_mut().tree_cursor = vi;
    let tr = visible[vi as usize];
    let item = tr.shown(s.top());
    if item.has_children && s.scoped_view {
        let sc = search_cols(cfg);
        push_scope(s, tr.idx, cfg, &sc);
        return none();
    }
    if item.has_children {
        let ctx = s.top_mut();
        let open = !ctx.expanded(tr.idx);
        ctx.tree_expanded.insert(tr.idx, open);
        if open {
            crate::state::reveal_folder(s, tr.idx);
        }
        return none();
    }
    if crate::checklist::is_check_row(s.top(), &item) {
        crate::checklist::toggle_tick(s, tr.idx as isize);
        return none();
    }
    select(item, cfg)
}
