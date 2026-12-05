//! A headless fzt: a tree view drawn into a [`MemScreen`], fed key presses,
//! clicks and resizes, answering with ANSI frames and data (Go: fzt's
//! render.Session, with fzt-terminal's tui.NewTreeSession and ProcessAction
//! over it). The browser build, the host session and the shared cases use it.

use crate::draw::draw_unified;
use crate::frame::{PromptState, UiState, VisibleRow, prompt_state, ui_state, visible_rows_data};
use crate::input::{ActionResult, Key, handle_unified_key};
use crate::keys::{click_unified_row_result, fit_rows};
use crate::palette::{handle_command_action, inject_command_folder};
use crate::provider::expand_to_path;
use crate::screen::MemScreen;
use crate::state::{Config, Item, State, new_state, rest_cursor, tree_visible_items};

/// A drawn frame: the screen as ANSI text, and where the cursor is (-1 when
/// hidden).
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct SessionFrame {
    pub ansi: String,
    pub cursor_x: isize,
    pub cursor_y: isize,
}

/// One open tree view.
#[derive(Clone, Debug)]
pub struct Session {
    state: State,
    cfg: Config,
    search_cols: Vec<isize>,
    screen: MemScreen,
    width: isize,
    height: isize,
}

/// Copies the app's identity and settings from its config onto the state, as
/// the Go renderer does before adding the palette (applyFrontendConfig).
pub fn apply_frontend_config(s: &mut State, cfg: &Config) {
    if !cfg.frontend_name.is_empty() {
        s.frontend_name = cfg.frontend_name.clone();
    }
    if !cfg.frontend_version.is_empty() {
        s.frontend_version = cfg.frontend_version.clone();
    }
    if !cfg.frontend_commands.is_empty() {
        s.frontend_commands = cfg.frontend_commands.clone();
    }
    s.hide_palette = cfg.hide_palette;
    if !cfg.env_tags.is_empty() {
        s.env_tags = cfg.env_tags.clone();
    }
    if cfg.provider.is_some() {
        s.provider = cfg.provider.clone();
    }
    if !cfg.config_dir.is_empty() {
        s.config_dir = cfg.config_dir.clone();
    }
    if cfg.initial_menu_version > 0 {
        s.menu_version = cfg.initial_menu_version;
    }
    if cfg.frontend.is_some() {
        s.frontend = cfg.frontend.clone();
    }
}

impl Session {
    /// A tree view over `items`, `w` by `h`, with the `:` palette added
    /// (naming `engine_version` as fzt's version) unless the config hides it.
    pub fn new(items: Vec<Item>, cfg: Config, w: isize, h: isize, engine_version: &str) -> Session {
        let (mut state, search_cols) = new_state(items, &cfg);
        if cfg.provider.is_some() {
            state.provider = cfg.provider.clone();
        }
        rest_cursor(&mut state, &cfg);
        state.top_mut().tree_offset = 0;
        // A start path opens before the palette is added, as Go's
        // render.NewTreeSession opens it before tui.NewTreeSession adds it.
        if !cfg.focused_dir.is_empty() && state.provider.is_some() {
            expand_to_path(&mut state, &cfg.focused_dir, &cfg, &search_cols);
        }
        apply_frontend_config(&mut state, &cfg);
        inject_command_folder(&mut state, engine_version);
        Session {
            state,
            cfg,
            search_cols,
            screen: MemScreen::new(w, h),
            width: w,
            height: h,
        }
    }

    pub fn state(&self) -> &State {
        &self.state
    }

    pub fn state_mut(&mut self) -> &mut State {
        &mut self.state
    }

    pub fn config(&self) -> &Config {
        &self.cfg
    }

    /// The last frame drawn, cell by cell.
    pub fn screen(&self) -> &MemScreen {
        &self.screen
    }

    /// Draws the view and answers its frame. With `fit_height` the frame is
    /// only the rows the view needs.
    pub fn render(&mut self) -> SessionFrame {
        let mut h = self.height;
        if self.cfg.fit_height {
            h = fit_rows(&mut self.state, &self.cfg, self.height);
        }
        // As the Go session: a size the screen was held to (under 1, over
        // 500 by 200) never matches, so such a screen is made again, its
        // cursor back at the top left.
        if self.screen.w != self.width || self.screen.h != h {
            self.screen = MemScreen::new(self.width, h);
        } else {
            self.screen.clear();
        }
        draw_unified(
            &mut self.screen,
            &mut self.state,
            &self.cfg,
            self.width,
            0,
            h,
        );
        SessionFrame {
            ansi: self.screen.to_ansi(),
            cursor_x: self.screen.cursor_x,
            cursor_y: self.screen.cursor_y,
        }
    }

    /// Changes the size and draws again.
    pub fn resize(&mut self, w: isize, h: isize) -> SessionFrame {
        self.width = w;
        self.height = h;
        self.screen = MemScreen::new(w, h);
        self.render()
    }

    /// Handles a key, then draws.
    pub fn handle_key(&mut self, key: Key, ch: char, shift: bool) -> (SessionFrame, ActionResult) {
        let res = handle_unified_key(
            &mut self.state,
            key,
            ch,
            shift,
            &self.cfg,
            &self.search_cols,
        );
        (self.render(), res)
    }

    /// Handles a click on frame row `row`, then draws.
    pub fn click_row(&mut self, row: isize) -> (SessionFrame, ActionResult) {
        let h = self.screen.h;
        let res = click_unified_row_result(&mut self.state, row, &self.cfg, h);
        (self.render(), res)
    }

    /// Sets the label on the border's top left.
    pub fn set_label(&mut self, label: &str) {
        self.cfg.label = label.to_string();
    }

    pub fn visible_rows(&self) -> Vec<VisibleRow> {
        visible_rows_data(&self.state)
    }

    pub fn prompt_state(&self) -> PromptState {
        prompt_state(&self.state)
    }

    pub fn ui_state(&self) -> UiState {
        ui_state(&self.state, &self.cfg)
    }

    /// The link of the row under the cursor, if it is one.
    pub fn selected_url(&self) -> String {
        let ctx = self.state.top();
        let visible = tree_visible_items(&self.state);
        if ctx.tree_cursor >= 0
            && let Some(row) = visible.get(ctx.tree_cursor as usize)
            && let Some(a) = &row.item(ctx).action
            && a.kind == "url"
        {
            return a.target.clone();
        }
        String::new()
    }
}

/// The link of the item a pick came from, if it is one (Go: ActionURL).
pub fn action_url(res: &ActionResult) -> String {
    match res.item.as_ref().and_then(|i| i.action.as_ref()) {
        Some(a) if a.kind == "url" => a.target.clone(),
        _ => String::new(),
    }
}

/// The row a pick came from: the cursor's, else the top match (Go:
/// findSelectedItem).
fn find_selected_item(s: &State) -> Item {
    let ctx = s.top();
    let visible = tree_visible_items(s);
    if ctx.tree_cursor >= 0
        && let Some(row) = visible.get(ctx.tree_cursor as usize)
    {
        return row.shown(ctx);
    }
    if let Some(m) = ctx.filtered.first() {
        return ctx.all_items[m.idx].clone();
    }
    Item::default()
}

/// The prompt mode an input leaf opens.
pub const INPUT_MODE: &str = "input";

/// Runs a pick's palette command, as the Go renderer does after each key
/// (Go: tui.ProcessAction): a `:` palette row runs here and answers "" (the
/// search cleared) or the app's action; with the states inspector on, a pick
/// is only noted; an input leaf opens the text box for its text. Any other
/// action comes back as it was.
pub fn process_action(s: &mut State, action: &str) -> String {
    let Some(rest) = action.strip_prefix("select:").filter(|r| !r.is_empty()) else {
        return action.to_string();
    };
    let item = find_selected_item(s);
    if item.palette {
        let cmd = handle_command_action(s, &item);
        if cmd.is_empty() {
            let ctx = s.top_mut();
            ctx.query.clear();
            ctx.cursor = 0;
            ctx.filtered.clear();
            ctx.search_active = false;
            ctx.query_expanded.clear();
            return String::new();
        }
        return cmd;
    }
    if s.states_banner_on {
        let item = find_selected_item(s);
        s.last_action_preview = match &item.action {
            Some(a) => format!("{}:{}", a.kind, a.target),
            None => format!("select {rest}"),
        };
        return String::new();
    }
    if let Some(a) = item.action.as_ref().filter(|a| a.kind == "input") {
        s.enter_prompt_mode(INPUT_MODE, rest, None, &a.target);
        return String::new();
    }
    if !item.input.is_empty() {
        s.enter_prompt_mode(INPUT_MODE, rest, None, &item.input);
        return String::new();
    }
    action.to_string()
}
