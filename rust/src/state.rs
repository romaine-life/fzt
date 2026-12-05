//! Items, the tree state and its operations (Go: core/model.go,
//! core/config.go, core/tree.go).

use std::collections::HashMap;

use crate::keys::KeyAction;
use crate::provider::{Provider, load_on_entry};
use crate::scorer::{self, TieredScore};
use crate::tags::{self, TagTerm};

/// What happens when an item is picked.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ItemAction {
    /// "url", "command", "function", or "key" for a `/` pop-up row.
    pub kind: String,
    pub target: String,
}

/// One menu row. Index 0 of `fields` is its name, 1 its description.
#[derive(Clone, Debug, Default)]
pub struct Item {
    pub fields: Vec<String>,
    pub depth: isize,
    pub children: Vec<usize>,
    /// The parent's index in `all_items`, -1 at the top.
    pub parent_idx: isize,
    /// A folder: Enter goes in.
    pub has_children: bool,
    /// Its path from the root, `a › b`.
    pub path: String,
    /// Left out of the tree view; still searched.
    pub hidden: bool,
    /// Out of the tree; kept so indices stay valid.
    pub dropped: bool,
    pub quick: bool,
    pub input: String,
    pub action: Option<ItemAction>,
    pub display_condition: String,
    pub property_of: isize,
    /// Its tags; None where the Go fzt's is nil.
    pub tags: Option<Vec<String>>,
    pub tag_default: bool,
    pub checklist: bool,
    pub ticked: bool,
    pub injected: bool,
    /// A `/` pop-up row's keys, drawn as keycaps.
    pub keys: Option<Vec<String>>,
    /// One of the `:` palette's own rows.
    pub palette: bool,
    /// A leaf drawn with the folder icon (a directory in a flat list).
    pub is_dir: bool,
    /// What the item stands for beyond its name, such as a file's full path
    /// (fzt-picker's provider sets it).
    pub original: String,
    /// One of the item editor's property rows (inspect), never saved: the
    /// property it shows is `property_key` of the item at `property_of`.
    pub is_property: bool,
    pub property_key: String,
    /// Each field in its own colours, from ANSI codes in the input
    /// ([`parse_lines`] with `ansi`); empty where the input gave none.
    pub styled_fields: Vec<Vec<crate::ansi::StyledRune>>,
}

impl Item {
    pub fn name(&self) -> &str {
        self.fields.first().map_or("", String::as_str)
    }

    /// Whether the item carries `tag` (its name aside).
    pub fn has_tag(&self, tag: &str) -> bool {
        self.tags.iter().flatten().any(|t| t == tag)
    }
}

/// A search result or a listed row: an `all_items` index and how it scored.
#[derive(Clone, Debug, Default)]
pub struct Match {
    pub idx: usize,
    pub score: TieredScore,
    pub match_indices: Vec<Vec<usize>>,
}

impl Match {
    pub fn plain(idx: usize) -> Self {
        Match {
            idx,
            ..Default::default()
        }
    }
}

/// Which fzt a context is: the menu, or the `/` pop-up over it.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum ContextKind {
    #[default]
    Normal,
    Command,
    Keys,
}

/// What entering a folder saved, to restore on leaving it.
#[derive(Clone, Debug, Default)]
pub struct ScopeLevel {
    pub parent_idx: isize,
    pub query: Vec<char>,
    pub cursor: isize,
    pub index: isize,
    pub offset: isize,
    pub was_expanded: bool,
}

/// One fzt in the context stack: its rows, query and cursor.
#[derive(Clone, Debug, Default)]
pub struct TreeContext {
    pub all_items: Vec<Item>,
    pub items: Vec<usize>,
    pub filtered: Vec<Match>,
    pub query: Vec<char>,
    pub cursor: isize,
    pub tag_terms: Vec<TagTerm>,
    pub index: isize,
    pub offset: isize,
    pub tree_expanded: HashMap<usize, bool>,
    pub tree_cursor: isize,
    pub tree_offset: isize,
    pub tree_reveal: bool,
    pub tree_reveal_row: isize,
    pub search_active: bool,
    pub nav_mode: bool,
    pub query_expanded: HashMap<usize, bool>,
    pub scope: Vec<ScopeLevel>,
    pub kind: ContextKind,
    pub prompt_icon: Option<char>,
    pub(crate) tab_ranking: Option<Vec<Match>>,
    pub(crate) tab_at: isize,
    pub(crate) key_actions: Vec<KeyAction>,
    pub(crate) key_for: String,
    /// The column headers (Config::header_lines leading items), drawn over
    /// the rows and never searched.
    pub headers: Vec<Item>,
}

impl TreeContext {
    pub fn query_string(&self) -> String {
        self.query.iter().collect()
    }

    pub fn expanded(&self, idx: usize) -> bool {
        self.tree_expanded.get(&idx).copied().unwrap_or(false)
    }

    fn query_expanded_at(&self, idx: usize) -> bool {
        self.query_expanded.get(&idx).copied().unwrap_or(false)
    }

    /// The scope the context is in: its folder's index, -1 at the top.
    pub fn scope_parent(&self) -> isize {
        self.scope.last().map_or(-1, |l| l.parent_idx)
    }

    /// The `all_items` index of a listed row (Go: FindInAll), -1 for one
    /// that isn't there.
    pub fn find_in_all(&self, m: &Match) -> isize {
        if m.idx < self.all_items.len() {
            m.idx as isize
        } else {
            -1
        }
    }
}

/// A `:` palette command an app registers.
#[derive(Clone, Debug, Default)]
pub struct CommandItem {
    pub name: String,
    pub description: String,
    pub action: String,
    pub children: Vec<CommandItem>,
}

/// The engine's options (Go: core.Config), those this fzt reads.
#[derive(Clone, Debug, Default)]
pub struct Config {
    pub border: bool,
    pub nth: Vec<isize>,
    pub accept_nth: Vec<isize>,
    pub tiered: bool,
    pub depth_penalty: isize,
    pub search_cols: Vec<isize>,
    pub title: String,
    pub title_pos: String,
    pub label: String,
    pub search_depth: isize,
    pub hide_prompt_bar: bool,
    pub show_panel: bool,
    pub folders_only: bool,
    pub scoped_view: bool,
    pub tag_mode: bool,
    /// How many leading items are column headers, not rows.
    pub header_lines: usize,
    /// Drawn with no `:` palette (Go: Config.HidePalette, which the renderer
    /// copies to the state).
    pub hide_palette: bool,
    /// The app's name, version and commands in the `:` palette.
    pub frontend_name: String,
    pub frontend_version: String,
    pub frontend_commands: Vec<CommandItem>,
    /// What the app runs on ("terminal", "browser", "host"): palette rows
    /// that name another are left out.
    pub env_tags: Vec<String>,
    /// The tree view is drawn only as tall as it needs (FitRows), for a host
    /// placing the box by its bottom row.
    pub fit_height: bool,
    /// Loads a folder's rows when it is entered (the file picker's
    /// [`crate::provider::DirProvider`]).
    pub provider: Option<Provider>,
    /// A path the menu opens at through the provider (the start folder of a
    /// file picker).
    pub focused_dir: String,
    /// The folder the menu opens inside, by name from the root (`["tmux"]`),
    /// as if the user had entered it; backing out reaches the root.
    pub start_folder: Vec<String>,
    /// The folder holding the menu's cache and sync state; with it the menu
    /// runs the background check for a newer menu (Go: Config.ConfigDir).
    pub config_dir: String,
    /// The menu's version as the app last synced it (Go:
    /// Config.InitialMenuVersion).
    pub initial_menu_version: i64,
    /// The app's palette commands and menu check (Go: fzt-frontend).
    pub frontend: Option<Frontend>,
}

/// The context stack and what applies across it.
#[derive(Clone, Debug, Default)]
pub struct State {
    pub contexts: Vec<TreeContext>,
    pub cancelled: bool,
    pub version_registry: Vec<String>,
    pub title_override: String,
    pub title_style: i32,
    pub frontend_commands: Vec<CommandItem>,
    pub frontend_name: String,
    pub frontend_version: String,
    pub hide_palette: bool,
    pub scoped_view: bool,
    pub tag_mode: bool,
    pub identity_label: String,
    pub sync_timer_shown: bool,
    pub edit_mode: String,
    pub dirty: bool,
    pub env_tags: Vec<String>,
    pub frozen: bool,
    pub states_banner_on: bool,
    pub last_action_preview: String,
    pub title_until_key: bool,
    pub prompt_mode: String,
    pub prompt_action: String,
    pub prompt_icon: Option<char>,
    pub prompt_placeholder: String,
    pub prompt_query: Vec<char>,
    pub prompt_cursor: isize,
    pub prompt_selected: isize,
    /// Until when (unix milliseconds) the title flashes, after it was set again
    /// to what it already said.
    pub pulse_until: i64,
    /// An icon at the border's top right: a newer menu on the server, or `!`
    /// when the check failed.
    pub sync_icon: String,
    /// When the next sync check is due (unix seconds), for the title's countdown.
    pub sync_next_check: i64,
    /// The latest command result a long-lived app shows above the search box.
    pub panel: Panel,
    /// Rows (by path) whose last run printed more than the panel holds.
    pub overruns: HashMap<String, bool>,
    /// Loads folders as they are entered (Go: State.Provider).
    pub provider: Option<Provider>,
    /// The item editor (Go: EditBuffer, EditTargetIdx, EditOrigName): the
    /// text being typed in rename mode, the row it renames and its old text.
    pub edit_buffer: Vec<char>,
    pub edit_target_idx: isize,
    pub edit_orig_name: String,
    /// The row the item editor is inspecting (Go: InspectTargetIdx, -1 for
    /// none) and its temporary property rows.
    pub inspect_target: Option<usize>,
    pub inspect_item_idxs: Vec<usize>,
    /// The folder holding the menu's cache and sync state (Go: ConfigDir).
    pub config_dir: String,
    /// The menu's version as last synced or saved, for a save's conflict
    /// check (Go: MenuVersion).
    pub menu_version: i64,
    /// The app's own handling of fzt's palette commands and the background
    /// menu check (Go: what fzt-frontend does).
    pub frontend: Option<Frontend>,
}

/// What an app adds to fzt: its own handling of the `:` palette's commands
/// (Go: fzt-frontend's HandleCommandAction does sync, save, validate and
/// unload) and the background check for a newer menu (Go:
/// frontend.CheckMenuStale). The Rust fzt can't depend on the frontend, so
/// the frontend hands itself in through [`Config::frontend`].
pub trait FrontendHooks: Send + Sync {
    /// Runs the palette command `action` (its row is `item`) when the app
    /// handles it: Some(what the palette answers), else None and fzt's own
    /// handling runs.
    fn command_action(&self, s: &mut State, action: &str, item: &Item) -> Option<String>;
    /// Whether the menu service has a newer menu than the cache in
    /// `config_dir`; an error's text is shown in the title.
    fn check_menu_stale(&self, _config_dir: &str) -> Result<bool, String> {
        Ok(false)
    }
}

/// An app's [`FrontendHooks`], shared by the config and the state.
#[derive(Clone)]
pub struct Frontend(pub std::sync::Arc<dyn FrontendHooks>);

impl Frontend {
    pub fn new(f: impl FrontendHooks + 'static) -> Frontend {
        Frontend(std::sync::Arc::new(f))
    }
}

impl std::fmt::Debug for Frontend {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("Frontend")
    }
}

/// How long a title flash lasts.
pub const PULSE_DURATION_MS: i64 = 350;

/// How many lines of a result the command panel holds, and its height with
/// its border.
pub const PANEL_LINES: usize = 3;
pub const PANEL_ROWS: isize = PANEL_LINES as isize + 2;

/// Panel styles, as the title's colours.
pub const PANEL_RUNNING: i32 = 3;
pub const PANEL_OK: i32 = 1;
pub const PANEL_FAILED: i32 = 2;

/// The latest command result (Go: core.Panel).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Panel {
    pub lines: Vec<String>,
    pub style: i32,
    /// The command printed more than PANEL_LINES lines.
    pub clipped: bool,
}

/// Now, in unix milliseconds. A bare WebAssembly build has no clock of its
/// own, so the page gives it one: the module imports `env.fzt_now_ms`
/// (fzt-browser's loader passes `Date.now`).
pub fn now_millis() -> i64 {
    #[cfg(all(target_arch = "wasm32", target_os = "unknown"))]
    {
        #[link(wasm_import_module = "env")]
        unsafe extern "C" {
            fn fzt_now_ms() -> f64;
        }
        unsafe { fzt_now_ms() as i64 }
    }
    #[cfg(not(all(target_arch = "wasm32", target_os = "unknown")))]
    {
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0, |d| d.as_millis() as i64)
    }
}

impl State {
    pub fn top(&self) -> &TreeContext {
        self.contexts.last().expect("a context")
    }

    pub fn top_mut(&mut self) -> &mut TreeContext {
        self.contexts.last_mut().expect("a context")
    }

    /// A title message. Set again to what it already says, the title flashes.
    pub fn set_title(&mut self, msg: &str, style: i32) {
        if self.title_override == msg && self.title_style == style {
            self.pulse_until = now_millis() + PULSE_DURATION_MS;
        }
        self.title_override = msg.to_string();
        self.title_style = style;
        self.sync_timer_shown = false;
        self.title_until_key = false;
    }

    pub fn clear_title(&mut self) {
        self.title_override.clear();
        self.title_style = 0;
        self.sync_timer_shown = false;
        self.title_until_key = false;
    }

    /// Whether the title is in its flash.
    pub fn is_pulsing(&self) -> bool {
        now_millis() < self.pulse_until
    }

    /// A title message until the next key or click.
    pub fn set_notice(&mut self, msg: &str, style: i32) {
        self.set_title(msg, style);
        self.title_until_key = true;
    }

    /// Fills the open text box with text to edit, its first `selected`
    /// characters selected and the cursor after them.
    pub fn set_prompt_text(&mut self, text: &str, selected: isize) {
        self.prompt_query = text.chars().collect();
        self.prompt_selected = selected.clamp(0, self.prompt_query.len() as isize);
        self.prompt_cursor = self.prompt_selected;
    }

    /// Shows a command's result, its first PANEL_LINES non-empty lines.
    pub fn set_panel(&mut self, text: &str, style: i32) {
        let mut lines: Vec<String> = text
            .lines()
            .map(|l| {
                l.trim_end_matches([' ', char::from(9), char::from(13)])
                    .to_string()
            })
            .filter(|l| !l.is_empty())
            .collect();
        let clipped = lines.len() > PANEL_LINES;
        lines.truncate(PANEL_LINES);
        self.panel = Panel {
            lines,
            style,
            clipped,
        };
    }

    /// A line saying what the state is, for the states inspector's title.
    pub fn describe(&self) -> String {
        let ctx = self.top();
        let mut parts = vec![format!(
            "ctx={}",
            if ctx.kind == ContextKind::Command {
                "palette"
            } else {
                "normal"
            }
        )];
        if !ctx.scope.is_empty() {
            parts.push(format!("scope={}", ctx.scope.len()));
        }
        let mode = if ctx.search_active {
            "search"
        } else if ctx.nav_mode {
            "nav"
        } else {
            "tree"
        };
        parts.push(format!("mode={mode}"));
        if !ctx.query.is_empty() {
            parts.push(format!("query=\"{}\"", ctx.query_string()));
        }
        if !self.edit_mode.is_empty() {
            parts.push(format!("edit={}", self.edit_mode));
        }
        if let Some(t) = self.inspect_target {
            parts.push(format!("inspect={t}"));
        }
        if self.dirty {
            parts.push("dirty".into());
        }
        if !self.last_action_preview.is_empty() {
            parts.push(format!("last={}", self.last_action_preview));
        }
        parts.join(" ")
    }

    pub(crate) fn input_arrived(&mut self) {
        if self.title_until_key {
            self.clear_title();
        }
    }

    /// Takes over the text box for free text, for the entry just picked.
    pub fn enter_prompt_mode(
        &mut self,
        mode: &str,
        action: &str,
        icon: Option<char>,
        placeholder: &str,
    ) {
        self.prompt_mode = mode.to_string();
        self.prompt_action = action.to_string();
        self.prompt_icon = icon;
        self.prompt_placeholder = placeholder.to_string();
        self.prompt_query.clear();
        self.prompt_cursor = 0;
        self.prompt_selected = 0;
    }

    pub fn exit_prompt_mode(&mut self) {
        self.enter_prompt_mode("", "", None, "");
    }

    pub(crate) fn delete_prompt_selection(&mut self) {
        let sel = self.prompt_selected as usize;
        self.prompt_query.drain(..sel.min(self.prompt_query.len()));
        self.prompt_selected = 0;
        self.prompt_cursor = 0;
    }

    pub fn push_context(&mut self, ctx: TreeContext) {
        self.contexts.push(ctx);
    }

    /// Pops the top context, keeping at least one.
    pub fn pop_context(&mut self) {
        if self.contexts.len() > 1 {
            self.contexts.pop();
        }
    }
}

/// A visible row: an `all_items` index, and whether it is listed flat (a
/// tag search's result, drawn at depth 0).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct TreeRow {
    pub idx: usize,
    pub flat: bool,
}

impl TreeRow {
    pub fn item<'a>(&self, ctx: &'a TreeContext) -> &'a Item {
        &ctx.all_items[self.idx]
    }

    /// The item as the row shows it (depth 0 when flat).
    pub fn shown(&self, ctx: &TreeContext) -> Item {
        let mut item = ctx.all_items[self.idx].clone();
        if self.flat {
            item.depth = 0;
        }
        item
    }
}

/// The initial state for `items`, and the resolved search columns.
pub fn new_state(mut items: Vec<Item>, cfg: &Config) -> (State, Vec<isize>) {
    let mut headers = Vec::new();
    if cfg.header_lines > 0 && cfg.header_lines <= items.len() {
        let data = items.split_off(cfg.header_lines);
        headers = std::mem::replace(&mut items, data);
    }
    let root = if cfg.tiered {
        root_items_of(&items)
    } else {
        descendants_of(&items, -1)
    };
    let ctx = TreeContext {
        all_items: items,
        items: root,
        index: -1,
        scope: vec![ScopeLevel {
            parent_idx: -1,
            ..Default::default()
        }],
        kind: ContextKind::Normal,
        headers,
        ..Default::default()
    };
    let mut s = State {
        contexts: vec![ctx],
        scoped_view: cfg.scoped_view,
        tag_mode: cfg.tag_mode,
        ..Default::default()
    };
    let search_cols = if cfg.search_cols.is_empty() {
        cfg.nth.clone()
    } else {
        cfg.search_cols.clone()
    };
    filter_items(&mut s, cfg, &search_cols);
    let ctx = s.top_mut();
    ctx.index = if ctx.filtered.is_empty() { -1 } else { 0 };
    (s, search_cols)
}

/// Puts the tree cursor where a view with nothing typed rests: on the first
/// row, except in a scoped folder picker or a view with no rows.
pub fn rest_cursor(s: &mut State, cfg: &Config) {
    let has_rows = !tree_visible_items(s).is_empty();
    let picks = picks_folders(s, cfg);
    let ctx = s.top_mut();
    ctx.tree_cursor = -1;
    if !picks && has_rows {
        ctx.tree_cursor = 0;
    }
}

pub fn picks_folders(s: &State, cfg: &Config) -> bool {
    s.scoped_view && cfg.folders_only
}

pub fn root_items_of(items: &[Item]) -> Vec<usize> {
    (0..items.len()).filter(|&i| items[i].depth == 0).collect()
}

/// Everything under `parent` (everything, for -1), in the menu's order
/// (Go: DescendantsOf).
pub fn descendants_of(all: &[Item], parent: isize) -> Vec<usize> {
    descendants_of_depth(all, parent, -1)
}

/// What is under `parent`, at most `max_depth` levels down (no limit when
/// negative), in the menu's order: a row, then what is under it. From the
/// root that is each top-level row as stored, then its folder's rows, so a
/// folder a provider filled after the menu opened, whose rows are stored
/// last, is still searched in its place and a tie goes to the row higher in
/// the menu (Go: DescendantsOfDepth, FT-19).
pub fn descendants_of_depth(all: &[Item], parent: isize, max_depth: isize) -> Vec<usize> {
    fn collect(all: &[Item], idx: usize, depth: isize, max: isize, out: &mut Vec<usize>) {
        for &c in &all[idx].children {
            if c < all.len() {
                out.push(c);
                if max < 0 || depth < max {
                    collect(all, c, depth + 1, max, out);
                }
            }
        }
    }
    let mut out = Vec::new();
    if parent >= 0 {
        collect(all, parent as usize, 1, max_depth, &mut out);
        return out;
    }
    for (i, item) in all.iter().enumerate() {
        // A top-level row is the first level, what is under it the second.
        if item.depth != 0 || max_depth == 0 {
            continue;
        }
        out.push(i);
        if !(0..=1).contains(&max_depth) {
            collect(all, i, 2, max_depth, &mut out);
        }
    }
    out
}

pub fn children_of(all: &[Item], parent: usize) -> Vec<usize> {
    all[parent]
        .children
        .iter()
        .copied()
        .filter(|&c| c < all.len())
        .collect()
}

/// The rows the tree view shows now.
pub fn tree_visible_items(s: &State) -> Vec<TreeRow> {
    visible_rows(s.top(), s.scoped_view)
}

/// A context's visible rows, `scoped_view` as the state that holds it has it.
pub fn visible_rows(ctx: &TreeContext, scoped_view: bool) -> Vec<TreeRow> {
    if tags::tag_search_active(ctx) {
        return tags::tag_result_rows(ctx);
    }
    if scoped_view {
        return scoped_visible_items(ctx);
    }
    let mut start: isize = -1;
    for level in ctx.scope.iter().skip(1) {
        if level.parent_idx >= 0
            && (level.parent_idx as usize) < ctx.all_items.len()
            && ctx.all_items[level.parent_idx as usize].hidden
        {
            start = level.parent_idx;
            break;
        }
    }
    let mut rows = Vec::new();
    build_visible_tree(ctx, start, &mut rows);
    rows
}

fn top_level(ctx: &TreeContext) -> Vec<usize> {
    (0..ctx.all_items.len())
        .filter(|&i| ctx.all_items[i].depth == 0)
        .collect()
}

fn scoped_visible_items(ctx: &TreeContext) -> Vec<TreeRow> {
    let parent = ctx.scope_parent();
    let children = if parent < 0 {
        top_level(ctx)
    } else {
        ctx.all_items[parent as usize].children.clone()
    };
    children
        .into_iter()
        .filter(|&i| i < ctx.all_items.len() && !ctx.all_items[i].hidden)
        .map(|idx| TreeRow { idx, flat: false })
        .collect()
}

fn build_visible_tree(ctx: &TreeContext, parent: isize, rows: &mut Vec<TreeRow>) {
    let children = if parent < 0 {
        top_level(ctx)
    } else {
        ctx.all_items[parent as usize].children.clone()
    };
    for idx in children {
        if idx >= ctx.all_items.len() {
            continue;
        }
        let item = &ctx.all_items[idx];
        if item.hidden {
            let in_scope = ctx.scope.iter().any(|l| l.parent_idx == idx as isize);
            let expanded = ctx.expanded(idx) || ctx.query_expanded_at(idx) || in_scope;
            if item.has_children && expanded {
                build_visible_tree(ctx, idx as isize, rows);
            }
            continue;
        }
        rows.push(TreeRow { idx, flat: false });
        if item.has_children && (ctx.expanded(idx) || ctx.query_expanded_at(idx)) {
            build_visible_tree(ctx, idx as isize, rows);
        }
    }
}

/// Opens the folders above the top match, so it shows.
pub fn update_query_expansion(s: &mut State) {
    let tag = tags::tag_search_active(s.top());
    let ctx = s.top_mut();
    ctx.query_expanded = HashMap::new();
    if ctx.filtered.is_empty() || tag {
        return;
    }
    let mut idx = ctx.find_in_all(&ctx.filtered[0]);
    if idx < 0 {
        return;
    }
    loop {
        let parent = ctx.all_items[idx as usize].parent_idx;
        if parent < 0 {
            break;
        }
        ctx.query_expanded.insert(parent as usize, true);
        idx = parent;
    }
}

/// Moves the tree cursor to the top match, or to nothing when there is
/// none or it isn't shown.
pub fn sync_tree_cursor_to_top_match(s: &mut State) {
    let scoped = s.scoped_view;
    if s.top().filtered.is_empty() {
        s.top_mut().tree_cursor = -1;
        return;
    }
    let top = s.top().find_in_all(&s.top().filtered[0]);
    if top < 0 {
        return;
    }
    let visible = tree_visible_items(s);
    let ctx = s.top_mut();
    for (vi, row) in visible.iter().enumerate() {
        if row.idx as isize == top {
            ctx.tree_cursor = vi as isize;
            ctx.tree_reveal = !scoped;
            ctx.tree_reveal_row = vi as isize;
            return;
        }
    }
    ctx.tree_cursor = -1;
}

/// Enters a folder: open in the tree with the cursor on its first entry (in
/// a scoped view, its children replace the view).
pub fn push_scope(s: &mut State, idx: usize, cfg: &Config, search_cols: &[isize]) {
    let scoped = s.scoped_view;
    {
        let ctx = s.top_mut();
        let (q, c, tc, to) = (
            ctx.query.clone(),
            ctx.cursor,
            ctx.tree_cursor,
            ctx.tree_offset,
        );
        let cur = ctx.scope.last_mut().expect("a scope");
        cur.query = q;
        cur.cursor = c;
        cur.index = tc;
        cur.offset = to;
    }
    load_on_entry(s, idx);
    {
        let ctx = s.top_mut();
        let was = ctx.expanded(idx);
        ctx.scope.push(ScopeLevel {
            parent_idx: idx as isize,
            was_expanded: was,
            ..Default::default()
        });
        ctx.items = children_of(&ctx.all_items, idx);
        ctx.tree_expanded.insert(idx, true);
        ctx.search_active = true;
        ctx.query.clear();
        ctx.cursor = 0;
        ctx.query_expanded = HashMap::new();
        if scoped {
            reset_scoped_cursor(ctx);
        }
    }
    filter_items(s, cfg, search_cols);
    if scoped {
        rest_cursor(s, cfg);
    } else {
        reveal_folder(s, idx);
        let visible = tree_visible_items(s);
        let ctx = s.top_mut();
        let next = ctx.tree_cursor + 1;
        if ctx.tree_cursor >= 0
            && (next as usize) < visible.len()
            && visible[next as usize].item(ctx).parent_idx == idx as isize
        {
            ctx.tree_cursor = next;
        }
    }
}

/// Puts the cursor on a folder just opened in place, and asks the renderer
/// to place it.
pub fn reveal_folder(s: &mut State, idx: usize) {
    let visible = tree_visible_items(s);
    let ctx = s.top_mut();
    if let Some(vi) = visible.iter().position(|r| r.idx == idx) {
        ctx.tree_cursor = vi as isize;
        ctx.tree_reveal = true;
        ctx.tree_reveal_row = vi as isize;
    }
}

fn reset_scoped_cursor(ctx: &mut TreeContext) {
    ctx.tree_cursor = -1;
    ctx.tree_offset = 0;
    ctx.nav_mode = false;
}

/// Leaves the folder the context is in.
pub fn pop_scope(s: &mut State, cfg: &Config, search_cols: &[isize]) {
    let scoped = s.scoped_view;
    let clear;
    {
        let ctx = s.top_mut();
        if ctx.scope.len() <= 1 {
            return;
        }
        let popped = ctx.scope.pop().expect("a scope");
        let prev = ctx.scope.last().expect("a scope").clone();
        if !popped.was_expanded && popped.parent_idx >= 0 {
            ctx.tree_expanded.remove(&(popped.parent_idx as usize));
        }
        ctx.items = if prev.parent_idx < 0 {
            root_items_of(&ctx.all_items)
        } else {
            children_of(&ctx.all_items, prev.parent_idx as usize)
        };
        ctx.query = prev.query;
        ctx.cursor = prev.cursor;
        ctx.tree_cursor = prev.index;
        ctx.tree_offset = prev.offset;
        if scoped {
            ctx.query.clear();
            ctx.cursor = 0;
            reset_scoped_cursor(ctx);
        }
        clear = ctx.scope.len() <= 1 && ctx.query.is_empty();
        if clear {
            ctx.search_active = false;
            ctx.filtered.clear();
            ctx.query_expanded = HashMap::new();
        }
    }
    if clear {
        rest_cursor(s, cfg);
    } else {
        filter_items(s, cfg, search_cols);
        update_query_expansion(s);
        if scoped {
            rest_cursor(s, cfg);
        }
    }
}

/// The names of an item's ancestors, nearest first.
pub fn ancestor_names(all: &[Item], item: &Item) -> Vec<String> {
    let mut names = Vec::new();
    let mut idx = item.parent_idx;
    let mut seen = std::collections::HashSet::new();
    while idx >= 0 && (idx as usize) < all.len() && seen.insert(idx) {
        let parent = &all[idx as usize];
        if let Some(n) = parent.fields.first() {
            names.push(n.clone());
        }
        idx = parent.parent_idx;
    }
    names
}

fn has_hidden_ancestor(all: &[Item], item: &Item, scope: &[ScopeLevel]) -> bool {
    let mut idx = item.parent_idx;
    while idx >= 0 && (idx as usize) < all.len() {
        if all[idx as usize].hidden {
            return !scope.iter().any(|l| l.parent_idx == idx);
        }
        idx = all[idx as usize].parent_idx;
    }
    false
}

pub(crate) fn is_searchable(ctx: &TreeContext, idx: usize) -> bool {
    let item = &ctx.all_items[idx];
    !item.dropped && !has_hidden_ancestor(&ctx.all_items, item, &ctx.scope)
}

/// Applies the query to the context's rows.
pub fn filter_items(s: &mut State, cfg: &Config, search_cols: &[isize]) {
    let tag_on = tags::tag_search_on(s);
    let scoped = s.scoped_view;
    let ctx = s.top_mut();
    ctx.tag_terms.clear();
    let query = ctx.query_string();
    if query.is_empty() {
        ctx.filtered = ctx.items.iter().map(|&i| Match::plain(i)).collect();
        return;
    }
    let pool: Vec<usize> = if cfg.tiered {
        let parent = ctx.scope_parent();
        if scoped {
            descendants_of_depth(&ctx.all_items, parent, 1)
        } else if cfg.search_depth > 0 {
            descendants_of_depth(&ctx.all_items, parent, cfg.search_depth)
        } else {
            descendants_of(&ctx.all_items, parent)
        }
    } else {
        ctx.items.clone()
    };
    if tag_on {
        let searchable: Vec<usize> = pool
            .iter()
            .copied()
            .filter(|&i| is_searchable(ctx, i))
            .collect();
        if tags::filter_by_tags(ctx, &searchable, &query) {
            return;
        }
    }
    let mut matched = Vec::new();
    for &idx in &pool {
        if !is_searchable(ctx, idx) {
            continue;
        }
        let item = &ctx.all_items[idx];
        let ancestors = ancestor_names(&ctx.all_items, item);
        if let Some((mut ts, indices)) =
            scorer::score_item(&item.fields, &query, search_cols, &ancestors)
        {
            if cfg.tiered {
                let mut relative = item.depth;
                if ctx.scope.len() > 1 {
                    let scope_depth = ctx.all_items[ctx.scope_parent() as usize].depth + 1;
                    relative = item.depth - scope_depth;
                }
                ts.name -= (relative * cfg.depth_penalty) as i64;
            }
            matched.push(Match {
                idx,
                score: ts,
                match_indices: indices,
            });
        }
    }
    let all = &ctx.all_items;
    // Equal scores go to the shallower item, then keep list order.
    matched.sort_by(|a, b| {
        b.score
            .cmp(&a.score)
            .then(all[a.idx].depth.cmp(&all[b.idx].depth))
    });
    ctx.filtered = matched;
}
