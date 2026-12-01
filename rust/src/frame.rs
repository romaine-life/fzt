//! What to draw, as data (Go: render/session.go's structured data API), and
//! the scrolling the Go fzt's terminal renderer does as it draws
//! (fzt-terminal's tui/tree.go and tui/popup.go).

use serde::{Deserialize, Deserializer, Serialize, Serializer};

use crate::checklist::is_check_row;
use crate::gostr;
use crate::keys::{key_popup_for, key_popup_height, key_popup_open};
use crate::state::{Config, State, TreeContext, tree_visible_items, visible_rows};
use crate::tags::{TagTerm, tag_ghost, tag_search_active};

/// Writes an empty list as `null`, where the Go fzt's is nil.
pub fn nil_if_empty<T: Serialize, S: Serializer>(v: &[T], s: S) -> Result<S::Ok, S::Error> {
    if v.is_empty() {
        s.serialize_none()
    } else {
        v.serialize(s)
    }
}

/// Reads `null` as an empty list.
pub fn empty_if_nil<'de, T: Deserialize<'de>, D: Deserializer<'de>>(
    d: D,
) -> Result<Vec<T>, D::Error> {
    Ok(Option::<Vec<T>>::deserialize(d)?.unwrap_or_default())
}

/// One row to draw.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct VisibleRow {
    pub name: String,
    pub description: String,
    pub depth: i64,
    pub is_folder: bool,
    pub is_selected: bool,
    pub is_top_match: bool,
    /// Which characters of the name the search matched.
    pub name_match_indices: Option<Vec<usize>>,
    pub desc_match_indices: Option<Vec<usize>>,
    pub tags: Option<Vec<String>>,
    /// The row's tags the current tag search resolved to.
    pub matched_tags: Option<Vec<String>>,
    /// A `/` pop-up row's keys, drawn as keycaps.
    pub keys: Option<Vec<String>>,
    /// A checklist's row: Enter ticks it.
    pub checkbox: bool,
    pub ticked: bool,
}

/// The search box.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PromptState {
    /// "search" or "nav", or the app's prompt mode.
    pub mode: String,
    pub icon: String,
    /// The folders the search is in, outermost first.
    pub scope_path: Option<Vec<String>>,
    pub query: String,
    pub cursor: i64,
    /// What Tab would complete the query with.
    pub ghost: String,
    /// Shown while nothing is typed.
    pub hint: String,
    pub tag_terms: Option<Vec<TagTerm>>,
    /// The `/` pop-up is open: the rows are its actions.
    pub key_popup: bool,
    pub key_popup_for: String,
}

/// The chrome.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct UiState {
    pub title: String,
    pub title_pos: String,
    pub label: String,
    pub border: bool,
    pub tree_offset: i64,
    pub total_visible: i64,
}

/// How many rows fit for the tree in a view `h` tall, with `cfg`'s chrome.
fn tree_space(cfg: &Config, h: isize, headers: bool) -> isize {
    let border = isize::from(cfg.border);
    let mut y = border;
    if cfg.show_panel {
        y += PANEL_ROWS;
    }
    if !cfg.hide_prompt_bar {
        y += 3;
    }
    if headers {
        y += 2;
    }
    h - y - border
}

/// fzt-automate's command panel's height (Go: core.PanelRows).
const PANEL_ROWS: isize = 5;

/// A row a search or an opened folder picked sits this many rows down.
const REVEAL_MARGIN: isize = 2;

/// Scrolls a context the way drawing it does.
fn scroll(ctx: &mut TreeContext, visible: usize, space: isize) {
    let visible = visible as isize;
    if ctx.tree_reveal && ctx.tree_cursor >= 0 {
        ctx.tree_offset = 0;
        if visible > space {
            ctx.tree_offset = (ctx.tree_reveal_row - REVEAL_MARGIN).max(0);
        }
    }
    ctx.tree_reveal = false;
    if ctx.tree_cursor >= 0 {
        if ctx.tree_cursor < ctx.tree_offset {
            ctx.tree_offset = ctx.tree_cursor;
        }
        if ctx.tree_cursor >= ctx.tree_offset + space {
            ctx.tree_offset = ctx.tree_cursor - space + 1;
        }
    }
    if ctx.tree_offset < 0 || visible <= space {
        ctx.tree_offset = 0;
    }
}

/// Lays the view out for a frame `h` tall: what drawing it does to the
/// state. The `/` pop-up is drawn over the menu, each scrolled in its box.
pub fn layout(s: &mut State, cfg: &Config, h: isize) {
    if key_popup_open(s) {
        let popup = s.contexts.pop().expect("the pop-up");
        layout(s, cfg, h);
        s.contexts.push(popup);
        let bh = key_popup_height(s, h);
        let boxed = Config {
            border: true,
            tiered: cfg.tiered,
            ..Default::default()
        };
        let space = tree_space(&boxed, bh, false);
        let ctx = s.top_mut();
        let visible = visible_rows(ctx, false).len();
        scroll(ctx, visible, space);
        return;
    }
    let visible = tree_visible_items(s).len();
    let space = tree_space(cfg, h, false);
    scroll(s.top_mut(), visible, space);
}

/// Every visible row, as data.
pub fn visible_rows_data(s: &State) -> Vec<VisibleRow> {
    let ctx = s.top();
    let visible = tree_visible_items(s);
    let top_match = ctx.filtered.first().map_or(-1, |m| ctx.find_in_all(m));
    visible
        .iter()
        .enumerate()
        .map(|(i, row)| {
            let item = &ctx.all_items[row.idx];
            let check = is_check_row(ctx, item);
            let mut matched_tags = Vec::new();
            if tag_search_active(ctx) {
                for t in &ctx.tag_terms {
                    for tag in &t.tags {
                        if item.has_tag(tag) {
                            matched_tags.push(tag.clone());
                        }
                    }
                }
            }
            VisibleRow {
                name: item.fields.first().cloned().unwrap_or_default(),
                description: item.fields.get(1).cloned().unwrap_or_default(),
                depth: if row.flat { 0 } else { item.depth as i64 },
                is_folder: item.has_children,
                is_selected: i as isize == ctx.tree_cursor,
                is_top_match: row.idx as isize == top_match && top_match >= 0,
                // The Go fzt reads these from the menu's own rows, which a
                // search never marks.
                name_match_indices: None,
                desc_match_indices: None,
                tags: item.tags.clone(),
                matched_tags: (!matched_tags.is_empty()).then_some(matched_tags),
                keys: item.keys.clone(),
                checkbox: check,
                ticked: item.ticked && check,
            }
        })
        .collect()
}

/// The search box, as data.
pub fn prompt_state(s: &State) -> PromptState {
    if !s.prompt_mode.is_empty() {
        let hint = if s.prompt_placeholder.is_empty() {
            "search...".to_string()
        } else {
            s.prompt_placeholder.clone()
        };
        return PromptState {
            mode: s.prompt_mode.clone(),
            icon: s.prompt_icon.map(String::from).unwrap_or_default(),
            query: s.prompt_query.iter().collect(),
            cursor: s.prompt_cursor as i64,
            hint,
            ..Default::default()
        };
    }
    let ctx = s.top();
    let mode = if ctx.nav_mode { "nav" } else { "search" };
    let scope_path: Vec<String> = ctx
        .scope
        .iter()
        .skip(1)
        .filter(|l| l.parent_idx >= 0 && (l.parent_idx as usize) < ctx.all_items.len())
        .map(|l| ctx.all_items[l.parent_idx as usize].fields[0].clone())
        .collect();
    let query = ctx.query_string();
    let mut ghost = String::new();
    let mut tag_terms = None;
    if tag_search_active(ctx) {
        tag_terms = Some(ctx.tag_terms.clone());
        ghost = tag_ghost(ctx);
    } else if !ctx.query.is_empty()
        && let Some(m) = ctx.filtered.first()
        && let Some(name) = ctx.all_items[m.idx].fields.first()
    {
        let name: Vec<char> = name.chars().collect();
        let qn = ctx.query.len();
        if name.len() > qn {
            let head: String = name[..qn].iter().collect();
            if gostr::equal_fold(head.as_bytes(), query.as_bytes()) {
                ghost = name[qn..].iter().collect();
            }
        }
    }
    let hint = if !ctx.query.is_empty() {
        String::new()
    } else if ctx.search_active || ctx.scope.len() > 1 {
        "search\u{2026}".into()
    } else {
        "type to search\u{2026}".into()
    };
    PromptState {
        mode: mode.into(),
        icon: String::new(),
        scope_path: (!scope_path.is_empty()).then_some(scope_path),
        query,
        cursor: ctx.cursor as i64,
        ghost,
        hint,
        tag_terms,
        key_popup: key_popup_open(s),
        key_popup_for: key_popup_for(s),
    }
}

/// The chrome, as data.
pub fn ui_state(s: &State, cfg: &Config) -> UiState {
    UiState {
        title: cfg.title.clone(),
        title_pos: cfg.title_pos.clone(),
        label: cfg.label.clone(),
        border: cfg.border,
        tree_offset: s.top().tree_offset as i64,
        total_visible: tree_visible_items(s).len() as i64,
    }
}
