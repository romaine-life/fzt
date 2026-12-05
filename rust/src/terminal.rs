//! fzt full screen in a terminal (Go: fzt-terminal's tui.Run, tui.RunLoop
//! and tui.Live, with their event loop sessionLoop): the menu drawn on the
//! terminal, keys, clicks, the wheel and pastes taken, until a pick ends it.
//! [`run`] returns the pick; [`run_loop`] hands every pick to the app with
//! the menu still on screen, and the app changes the menu through [`Live`]
//! from any thread.
//!
//! [`run_on`] and [`run_loop_on`] draw on a [`Served`] terminal instead of
//! this process's own (Go: tui.RunOn, tui.RunLoopOn): bytes out, keys handed
//! in. The loop also runs the item editor's Shift+Enter, Escape and
//! Shift+Backspace, and the background check for a newer menu.
//!
//! Only with the `terminal` feature.

use std::collections::HashSet;
use std::io::{self, Write};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Receiver, RecvTimeoutError, Sender};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

use crossterm::style::{
    Attribute, Color as TColor, Print, ResetColor, SetAttribute, SetBackgroundColor,
    SetForegroundColor,
};
use crossterm::{cursor, queue, terminal};

use crate::vt::{Input, MOD_SHIFT, TKey, TermEvent};

use crate::draw::draw_unified;
use crate::edit::{cleanup_inspect, handle_shift_enter};
use crate::input::{ActionResult, Key, handle_unified_key};
use crate::keys::{click_unified_row_result, go_home, key_popup_open};
use crate::palette::inject_command_folder;
use crate::provider::{enter_configured_folder, fill_folder};
use crate::screen::{Canvas, MemScreen};
use crate::session::{INPUT_MODE, apply_frontend_config, process_action};
use crate::state::{Config, Item, State, new_state, rest_cursor};
use crate::style::{Color, Style};

/// How the menu ended, or a pick a [`run_loop`] app is handed (Go: tui.Pick).
#[derive(Clone, Debug, Default)]
pub struct Pick {
    /// "select" (a menu item), "input" (an input leaf and its typed text),
    /// "command" (an app action, such as "synced") or "cancel".
    pub kind: String,
    /// The picked item itself, for "select" and "input".
    pub item: Option<Item>,
    /// What was typed into an input leaf or a [`Live::ask`] box.
    pub text: String,
    /// The pick as text: the item's `accept_nth` fields (then a tab and the
    /// text, for an input leaf), or the command's action; "" on cancel. In a
    /// menu holding a checklist, each ticked row's follows, a line each.
    pub output: String,
    /// The ticked rows of a menu holding a checklist, with a pick.
    pub items: Vec<Item>,
}

/// The prompt action of a [`Live::ask`] question.
const ASK_ACTION: &str = "ask";

/// A change to a [`run_loop`] menu, queued to its thread.
enum LiveEvent {
    Update(Box<dyn FnOnce(&mut State) + Send>),
    Reload(Vec<Item>),
    Show(Vec<Item>, Box<Config>),
    Ask(String, String, isize),
    Abort(Option<Box<dyn FnMut() + Send>>),
    Input(Option<Box<dyn FnMut() + Send>>),
    Close,
}

enum Ev {
    /// What the terminal sent: UTF-8 bytes (Unix), or a Windows console's UTF-16.
    #[cfg_attr(windows, allow(dead_code))]
    Utf8(Vec<u8>),
    #[cfg_attr(not(windows), allow(dead_code))]
    Utf16(Vec<u16>),
    /// The console says its size changed (Windows; elsewhere each paint
    /// reads the size).
    #[cfg_attr(not(windows), allow(dead_code))]
    Resize,
    Tick,
    Live(LiveEvent),
    /// A searched folder's rows, loaded in the background as a search
    /// started (FT-19).
    Fill(String, Vec<Item>),
    /// The background check for a newer menu answered.
    Synced(Result<bool, String>),
    /// A served terminal has gone.
    HungUp,
}

/// Changes a [`run_loop`] menu from any thread. Each call is queued to the
/// menu's thread, applied in order, and followed by a redraw.
#[derive(Clone)]
pub struct Live {
    tx: Sender<Ev>,
}

impl Live {
    fn post(&self, e: LiveEvent) {
        let _ = self.tx.send(Ev::Live(e));
    }

    /// Runs `f` against the menu's state, then redraws.
    pub fn update(&self, f: impl FnOnce(&mut State) + Send + 'static) {
        self.post(LiveEvent::Update(Box::new(f)));
    }

    /// Replaces the menu's items, as a fresh start would, keeping the panel.
    pub fn reload(&self, items: Vec<Item>) {
        self.post(LiveEvent::Reload(items));
    }

    /// Replaces the menu with another list under another config, keeping the
    /// panel: one screen for a command's steps. Such a menu is one step of
    /// something: Escape clears what was typed, then sends a "cancel" pick
    /// from any folder, and the title stays the app's.
    pub fn show(&self, items: Vec<Item>, cfg: Config) {
        self.post(LiveEvent::Show(items, Box::new(cfg)));
    }

    /// Takes over the text box for one answer, filled with `text`, its first
    /// `selected` characters selected. The answer comes as an "input" pick;
    /// Escape sends "cancel"; Enter on an empty box keeps asking.
    pub fn ask(&self, hint: &str, text: &str, selected: isize) {
        self.post(LiveEvent::Ask(hint.into(), text.into(), selected));
    }

    /// Ends the menu: [`run_loop`] returns once calls queued before it apply.
    pub fn close(&self) {
        self.post(LiveEvent::Close);
    }

    /// What Escape and Ctrl+C do while the menu is frozen (None: nothing):
    /// how an app lets the user give up waiting on a command.
    pub fn on_abort(&self, f: Option<Box<dyn FnMut() + Send>>) {
        self.post(LiveEvent::Abort(f));
    }

    /// What runs on the menu's thread before it acts on a key or a click
    /// (None: nothing); keys dropped while frozen don't count.
    pub fn on_input(&self, f: Option<Box<dyn FnMut() + Send>>) {
        self.post(LiveEvent::Input(f));
    }
}

/// Opens the menu full screen and returns how it ended.
pub fn run(items: Vec<Item>, cfg: Config, engine_version: &str) -> io::Result<Pick> {
    let (tx, rx) = mpsc::channel();
    let _screen = TermScreen::start(tx.clone())?;
    let mut out = tty::Out::open()?;
    let mut ended = Pick::default();
    session_loop(
        &rx,
        &tx,
        &mut out,
        &terminal_size,
        items,
        cfg,
        engine_version,
        None,
        &mut |p| {
            ended = p;
            true
        },
    )?;
    Ok(ended)
}

/// The terminal's size, as each paint reads it.
fn terminal_size() -> io::Result<(isize, isize)> {
    let (w, h) = terminal::size()?;
    Ok((w as isize, h as isize))
}

/// A terminal that isn't this process's own (Go: tui.RunOn's screen over a
/// tcell.Tty): what the menu draws is written to `out` as a terminal reads
/// it, and what the terminal sends is handed in through the [`ServedInput`]
/// that [`served`] gives with it. fzt-automate's resident draws the world's
/// menus on one, the sessions role showing them in its popups.
pub struct Served {
    tx: Sender<Ev>,
    rx: Receiver<Ev>,
    out: Box<dyn Write + Send>,
    size: Arc<Mutex<(isize, isize)>>,
}

/// What a [`Served`] terminal sends the menu, from any thread.
#[derive(Clone)]
pub struct ServedInput {
    tx: Sender<Ev>,
    size: Arc<Mutex<(isize, isize)>>,
}

impl ServedInput {
    /// Bytes the terminal sent: keys, clicks and pastes, as a terminal sends
    /// them (xterm's sequences, Escape as the kitty protocol's `CSI 27 u`).
    pub fn input(&self, bytes: &[u8]) {
        let _ = self.tx.send(Ev::Utf8(bytes.to_vec()));
    }

    /// The terminal is now `cols` by `rows`.
    pub fn resize(&self, cols: isize, rows: isize) {
        *self.size.lock().unwrap() = (cols, rows);
        let _ = self.tx.send(Ev::Resize);
    }

    /// The terminal has gone (its popup closed): the menu ends as cancelled.
    pub fn hang_up(&self) {
        let _ = self.tx.send(Ev::HungUp);
    }
}

/// A [`Served`] terminal `cols` by `rows` that draws into `out`, and the
/// handle that feeds it.
pub fn served(cols: isize, rows: isize, out: Box<dyn Write + Send>) -> (Served, ServedInput) {
    let (tx, rx) = mpsc::channel();
    let size = Arc::new(Mutex::new((cols, rows)));
    let input = ServedInput {
        tx: tx.clone(),
        size: size.clone(),
    };
    (Served { tx, rx, out, size }, input)
}

impl Served {
    /// Asks the terminal for what tcell asks it for as a screen starts, and
    /// gives back what puts it back when the menu ends.
    fn start(&mut self) -> io::Result<String> {
        let (on, off) = served_modes();
        self.out.write_all(on.as_bytes())?;
        self.out.flush()?;
        Ok(off)
    }

    fn finish(&mut self, off: &str) {
        let _ = self.out.write_all(off.as_bytes());
        let _ = self.out.flush();
    }
}

/// [`run`] on a [`Served`] terminal (Go: tui.RunOn).
pub fn run_on(
    mut screen: Served,
    items: Vec<Item>,
    cfg: Config,
    engine_version: &str,
) -> io::Result<Pick> {
    let off = screen.start()?;
    let size = screen.size.clone();
    let mut ended = Pick::default();
    let r = session_loop(
        &screen.rx,
        &screen.tx,
        &mut screen.out,
        &|| Ok(*size.lock().unwrap()),
        items,
        cfg,
        engine_version,
        None,
        &mut |p| {
            ended = p;
            true
        },
    );
    screen.finish(&off);
    r.map(|_| ended)
}

/// [`run_loop`] on a [`Served`] terminal (Go: tui.RunLoopOn).
pub fn run_loop_on(
    mut screen: Served,
    items: Vec<Item>,
    cfg: Config,
    engine_version: &str,
    setup: impl FnOnce(&Live),
    mut on_pick: impl FnMut(Pick, &Live),
) -> io::Result<()> {
    let off = screen.start()?;
    let size = screen.size.clone();
    let live = Live {
        tx: screen.tx.clone(),
    };
    setup(&live);
    let r = session_loop(
        &screen.rx,
        &screen.tx,
        &mut screen.out,
        &|| Ok(*size.lock().unwrap()),
        items,
        cfg,
        engine_version,
        Some(&live),
        &mut |p| {
            on_pick(p, &live);
            false
        },
    );
    screen.finish(&off);
    r
}

/// What a served terminal is asked for: tcell's start for a terminal named
/// xterm (the alternate screen, keypad, no automatic margin, button mouse
/// reports in SGR form, bracketed paste, the keyboard protocols), and what
/// puts it back.
fn served_modes() -> (String, String) {
    let on = "\x1b[?1049h\x1b[?1h\x1b=\x1b[?25l\x1b[?7l\x1b[H\x1b[2J\x1b[?1000h\x1b[?1006h\x1b[?2004h\x1b[>4;2m\x1b[>1u\x1b[?9001h";
    let off = "\x1b[?9001l\x1b[<u\x1b[>4;0m\x1b[?2004l\x1b[?1000l\x1b[?1006l\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1l\x1b>\x1b[?1049l";
    (on.into(), off.into())
}

/// Opens the menu full screen for an app that stays open: every pick goes to
/// `on_pick` with the menu still drawn, and the menu then returns to rest.
/// Escape at the top hands it a cancel; the app ends the menu with
/// [`Live::close`]. `setup` runs once before the first frame.
pub fn run_loop(
    items: Vec<Item>,
    cfg: Config,
    engine_version: &str,
    setup: impl FnOnce(&Live),
    mut on_pick: impl FnMut(Pick, &Live),
) -> io::Result<()> {
    let (tx, rx) = mpsc::channel();
    let _screen = TermScreen::start(tx.clone())?;
    let mut out = tty::Out::open()?;
    let live = Live { tx: tx.clone() };
    setup(&live);
    session_loop(
        &rx,
        &tx,
        &mut out,
        &terminal_size,
        items,
        cfg,
        engine_version,
        Some(&live),
        &mut |p| {
            on_pick(p, &live);
            false
        },
    )
}

/// The menu's state from items (Go: newLoopState).
fn new_loop_state(items: Vec<Item>, cfg: &Config, engine_version: &str) -> (State, Vec<isize>) {
    let (mut s, sc) = new_state(items, cfg);
    apply_frontend_config(&mut s, cfg);
    inject_command_folder(&mut s, engine_version);
    rest_cursor(&mut s, cfg);
    (s, sc)
}

/// How often the menu is checked against the menu service (Go: syncInterval).
const SYNC_INTERVAL: i64 = 20 * 60;
/// A newer menu waits; the check failed (drawn red).
const SYNC_ICON: &str = "\u{27F3}";
const SYNC_FAILED_ICON: &str = "!";

fn unix_now() -> i64 {
    crate::state::now_millis() / 1000
}

/// The background check for a newer menu (Go: initSyncCheck): with a config
/// folder and an app that can check, the next check's time comes from
/// `.last-sync-check`, and a check that is due runs on a thread of its own,
/// its answer posted back to the menu.
fn init_sync_check(s: &mut State, cfg: &Config, tx: &Sender<Ev>) {
    if cfg.config_dir.is_empty() {
        return;
    }
    let Some(frontend) = cfg.frontend.clone() else {
        return;
    };
    let file = std::path::Path::new(&cfg.config_dir).join(".last-sync-check");
    let last: i64 = std::fs::read_to_string(&file)
        .ok()
        .and_then(|t| t.trim().parse().ok())
        .unwrap_or(0);
    s.sync_next_check = last + SYNC_INTERVAL;
    if unix_now() >= s.sync_next_check {
        let (dir, tx) = (cfg.config_dir.clone(), tx.clone());
        thread::spawn(move || {
            let _ = tx.send(Ev::Synced(frontend.0.check_menu_stale(&dir)));
        });
    }
}

/// The check's answer on the menu (Go: initSyncCheck's goroutine): a newer
/// menu shows its icon and the check is recorded; a failure shows its reason
/// in the title and the red icon, and isn't recorded, so the next menu
/// checks again.
fn apply_sync_check(s: &mut State, cfg: &Config, r: Result<bool, String>) {
    match r {
        Err(e) => {
            s.sync_icon = SYNC_FAILED_ICON.into();
            s.set_title(&format!("{} · {e}", cache_age(&cfg.config_dir)), 2);
        }
        Ok(stale) => {
            if stale {
                s.sync_icon = SYNC_ICON.into();
            }
            let now = unix_now();
            let _ = std::fs::write(
                std::path::Path::new(&cfg.config_dir).join(".last-sync-check"),
                now.to_string(),
            );
            s.sync_next_check = now + SYNC_INTERVAL;
        }
    }
}

/// How old the menu on screen is: "menu 7h old" (Go: cacheAge).
fn cache_age(config_dir: &str) -> String {
    let modified = std::fs::metadata(std::path::Path::new(config_dir).join("menu-cache.yaml"))
        .and_then(|m| m.modified());
    let Ok(modified) = modified else {
        return "no menu synced yet".into();
    };
    let secs = std::time::SystemTime::now()
        .duration_since(modified)
        .map_or(0, |d| d.as_secs()) as i64;
    let age = if secs < 3600 {
        format!("{}m", secs / 60)
    } else if secs < 48 * 3600 {
        format!("{}h", secs / 3600)
    } else {
        format!("{} days", secs / 3600 / 24)
    };
    format!("menu {age} old")
}

/// The next moment the menu's look changes with no event: a title flash
/// ending, or the sync countdown's next second (Go: nextRedraw).
fn next_redraw(s: &State) -> Option<std::time::Instant> {
    let now_ms = crate::state::now_millis();
    let mut next: Option<i64> = None;
    if s.pulse_until > now_ms {
        next = Some(s.pulse_until);
    }
    if s.sync_timer_shown && s.sync_next_check > now_ms / 1000 {
        let second = (now_ms / 1000 + 1) * 1000;
        next = Some(next.map_or(second, |n| n.min(second)));
    }
    next.map(|at| std::time::Instant::now() + Duration::from_millis((at - now_ms).max(0) as u64))
}

/// Puts the top of the menu back at rest.
fn clear_search(s: &mut State, cfg: &Config) {
    let ctx = s.top_mut();
    ctx.query.clear();
    ctx.cursor = 0;
    ctx.filtered.clear();
    ctx.search_active = false;
    ctx.nav_mode = false;
    ctx.query_expanded.clear();
    rest_cursor(s, cfg);
}

/// The selection waiting on an input leaf's text, or "".
fn pending_input(s: &State) -> String {
    if s.prompt_mode == INPUT_MODE {
        s.prompt_action.clone()
    } else {
        String::new()
    }
}

/// An input leaf's prompt result as its pick: the selection, a tab, the text.
fn input_pick(pending: &str, item: &Option<Item>, action: &str) -> Option<Pick> {
    if pending.is_empty() {
        return None;
    }
    let text = action.strip_prefix(&format!("prompt:{pending}:"))?;
    Some(Pick {
        kind: "input".into(),
        item: item.clone(),
        text: text.into(),
        output: format!("{pending}\t{text}"),
        items: Vec::new(),
    })
}

/// The pick an action ends the menu with, if it ends it.
fn ending_pick(action: &str, r: &ActionResult) -> Option<Pick> {
    if action.is_empty() {
        return None;
    }
    if action == "cancel" || action == "abort" {
        return Some(Pick {
            kind: "cancel".into(),
            ..Default::default()
        });
    }
    if let Some(out) = action.strip_prefix("select:") {
        return Some(Pick {
            kind: "select".into(),
            item: r.item.clone(),
            output: out.into(),
            items: r.items.clone(),
            ..Default::default()
        });
    }
    Some(Pick {
        kind: "command".into(),
        output: action.into(),
        ..Default::default()
    })
}

/// A key as the engine takes it: the key, its character and Shift. Ctrl and
/// a letter is tcell's KeyCtrl… code, so Ctrl+H is Backspace, Ctrl+I Tab and
/// Ctrl+M Enter, as in the Go fzt.
fn engine_key(key: TKey, ch: char, mods: u8) -> (Key, char, bool) {
    let shift = mods & MOD_SHIFT != 0;
    let k = match key {
        TKey::Rune => return (Key::Rune, ch, shift),
        TKey::Enter => Key::Enter,
        TKey::Escape => Key::Escape,
        TKey::Tab => Key::Tab,
        TKey::Backtab => Key::Backtab,
        TKey::Backspace => Key::Backspace,
        TKey::Delete => Key::Delete,
        TKey::Up => Key::Up,
        TKey::Down => Key::Down,
        TKey::Left => Key::Left,
        TKey::Right => Key::Right,
        TKey::Home => Key::Home,
        TKey::End => Key::End,
        TKey::PgUp => Key::PgUp,
        TKey::PgDn => Key::PgDn,
        TKey::Ctrl => match ch.to_ascii_lowercase() {
            'c' => Key::CtrlC,
            'u' => Key::CtrlU,
            'h' => Key::Backspace,
            'i' => Key::Tab,
            'm' => Key::Enter,
            _ => Key::Other,
        },
        TKey::Other => Key::Other,
    };
    (k, '\0', shift)
}

/// Loads the provider's searched folders on their own threads, each posting
/// its rows back as an [`Ev::Fill`]; a folder still loading isn't asked
/// again (Go: loadSearched).
fn load_searched(s: &State, tx: &Sender<Ev>, loading: &Arc<Mutex<HashSet<String>>>) {
    let Some(p) = s.provider.clone() else { return };
    for path in p.searched_folders() {
        if !loading.lock().unwrap().insert(path.clone()) {
            continue;
        }
        let (p, tx, loading) = (p.clone(), tx.clone(), loading.clone());
        thread::spawn(move || {
            let rows = p.load_children(&path);
            loading.lock().unwrap().remove(&path);
            let _ = tx.send(Ev::Fill(path, rows));
        });
    }
}

/// Draws the menu and handles input until `on_pick` answers true (Go:
/// sessionLoop). `live` is None for a one-shot [`run`]. The provider's
/// searched folders load each time a search starts at the top, so what it
/// finds there is never older than the search (FT-19).
#[allow(clippy::too_many_arguments)]
fn session_loop(
    rx: &Receiver<Ev>,
    tx: &Sender<Ev>,
    out: &mut dyn Write,
    size: &dyn Fn() -> io::Result<(isize, isize)>,
    items: Vec<Item>,
    mut cfg: Config,
    engine_version: &str,
    live: Option<&Live>,
    on_pick: &mut dyn FnMut(Pick) -> bool,
) -> io::Result<()> {
    let (mut s, mut sc) = new_loop_state(items, &cfg, engine_version);
    enter_configured_folder(&mut s, &cfg, &sc);
    init_sync_check(&mut s, &cfg, tx);
    let mut screen = Painter::default();
    let mut input_item: Option<Item> = None;
    let mut asking: Option<(String, String, isize)> = None;
    let mut stepped = false;
    let mut abort: Option<Box<dyn FnMut() + Send>> = None;
    let mut input: Option<Box<dyn FnMut() + Send>> = None;

    // A loop app is handed the cancel too, with the search cleared, and ends
    // the menu itself; each pick leaves the menu at rest.
    let mut end = |s: &mut State, cfg: &Config, p: Pick| -> bool {
        if live.is_some() && p.kind != "command" {
            clear_search(s, cfg);
        }
        on_pick(p)
    };

    let mut parser = Input::default();
    let mut queued: std::collections::VecDeque<TermEvent> = std::collections::VecDeque::new();
    // When a lone Escape becomes the Escape key, if nothing follows it.
    let mut esc_deadline: Option<std::time::Instant> = None;
    let loading: Arc<Mutex<HashSet<String>>> = Arc::default();
    let mut was_searching = false;

    loop {
        let searching = s.contexts.len() == 1 && !s.top().query.is_empty();
        if searching && !was_searching {
            load_searched(&s, tx, &loading);
        }
        was_searching = searching;
        // The menu is drawn before each event, as the Go loop draws before
        // each poll: drawing scrolls, and the next key or click reads that.
        screen.paint(&mut &mut *out, size()?, &mut s, &cfg)?;
        let (w, h) = screen.size();
        parser.set_size(w, h);
        let tev = match queued.pop_front() {
            Some(e) => e,
            None => {
                // What changes with time and no event (a title's flash ending,
                // the sync countdown's next second) wakes the loop at that
                // moment, never on a heartbeat (Go: armRedraw).
                let redraw = next_redraw(&s);
                let ev = match (esc_deadline, redraw) {
                    (None, None) => match rx.recv() {
                        Ok(ev) => ev,
                        Err(_) => return Ok(()),
                    },
                    (esc, redraw) => {
                        let at = match (esc, redraw) {
                            (Some(a), Some(b)) => a.min(b),
                            (a, b) => a.or(b).unwrap(),
                        };
                        let wait = at.saturating_duration_since(std::time::Instant::now());
                        match rx.recv_timeout(wait) {
                            Ok(ev) => ev,
                            Err(RecvTimeoutError::Timeout) => {
                                if esc_deadline.is_some_and(|e| e <= std::time::Instant::now()) {
                                    esc_deadline = None;
                                    queued.extend(parser.esc_timeout());
                                }
                                continue;
                            }
                            Err(RecvTimeoutError::Disconnected) => return Ok(()),
                        }
                    }
                };
                match ev {
                    Ev::Tick => {}
                    Ev::Synced(r) => apply_sync_check(&mut s, &cfg, r),
                    Ev::HungUp => {
                        // Nobody can see or answer the menu any more.
                        end(
                            &mut s,
                            &cfg,
                            Pick {
                                kind: "cancel".into(),
                                ..Default::default()
                            },
                        );
                        return Ok(());
                    }
                    Ev::Fill(path, rows) => {
                        fill_folder(&mut s, &path, rows, &cfg, &sc);
                    }
                    Ev::Resize => screen.invalidate(),
                    Ev::Utf8(b) => queued.extend(parser.scan_utf8(&b)),
                    Ev::Utf16(u) => queued.extend(parser.scan_utf16(&u)),
                    Ev::Live(e) => match e {
                        LiveEvent::Update(f) => f(&mut s),
                        LiveEvent::Reload(items) => {
                            let (panel, overruns) = (s.panel.clone(), s.overruns.clone());
                            (s, sc) = new_loop_state(items, &cfg, engine_version);
                            (s.panel, s.overruns) = (panel, overruns);
                            input_item = None;
                            asking = None;
                        }
                        LiveEvent::Show(items, new_cfg) => {
                            let (panel, overruns) = (s.panel.clone(), s.overruns.clone());
                            cfg = *new_cfg;
                            stepped = true;
                            (s, sc) = new_loop_state(items, &cfg, engine_version);
                            (s.panel, s.overruns) = (panel, overruns);
                            input_item = None;
                            asking = None;
                            enter_configured_folder(&mut s, &cfg, &sc);
                        }
                        LiveEvent::Ask(hint, text, selected) => {
                            s.enter_prompt_mode(INPUT_MODE, ASK_ACTION, None, &hint);
                            s.set_prompt_text(&text, selected);
                            asking = Some((hint, text, selected));
                        }
                        LiveEvent::Abort(f) => abort = f,
                        LiveEvent::Input(f) => input = f,
                        LiveEvent::Close => return Ok(()),
                    },
                }
                esc_deadline = match (parser.escape_pending(), esc_deadline) {
                    (false, _) => None,
                    (true, Some(at)) => Some(at),
                    (true, None) => Some(std::time::Instant::now() + Duration::from_millis(50)),
                };
                continue;
            }
        };
        match tev {
            TermEvent::Key { key, ch, mods } => {
                let (key, ch, shift) = engine_key(key, ch, mods);
                if s.frozen {
                    if (key == Key::Escape || key == Key::CtrlC)
                        && live.is_some()
                        && let Some(f) = abort.as_mut()
                    {
                        f();
                    }
                    continue;
                }
                if let Some(f) = input.as_mut() {
                    f();
                }
                // Shift+Enter acts in the item editor's modes; Shift+Backspace
                // goes home; Escape closes an inspection or leaves an edit
                // mode the palette started (Go: handleShortcut).
                if key == Key::Enter
                    && shift
                    && (!s.edit_mode.is_empty() || s.inspect_target.is_some())
                {
                    handle_shift_enter(&mut s);
                    continue;
                }
                if key == Key::Backspace && shift {
                    if s.inspect_target.is_some() {
                        cleanup_inspect(&mut s);
                    }
                    go_home(&mut s, &cfg);
                    continue;
                }
                if key == Key::Escape && s.inspect_target.is_some() {
                    cleanup_inspect(&mut s);
                    s.clear_title();
                    continue;
                }
                if key == Key::Escape && !s.edit_mode.is_empty() && s.edit_mode != "rename" {
                    s.edit_mode.clear();
                    s.clear_title();
                    continue;
                }
                if stepped && key == Key::Escape && s.prompt_mode.is_empty() && !key_popup_open(&s)
                {
                    if !s.top().query.is_empty() {
                        clear_search(&mut s, &cfg);
                    } else if end(
                        &mut s,
                        &cfg,
                        Pick {
                            kind: "cancel".into(),
                            ..Default::default()
                        },
                    ) {
                        return Ok(());
                    }
                    continue;
                }
                let was_renaming = s.edit_mode == "rename";
                let pending = pending_input(&s);
                let r = handle_unified_key(&mut s, key, ch, shift, &cfg, &sc);
                if stepped {
                    s.clear_title();
                }
                if let Some(p) = input_pick(&pending, &input_item, &r.action) {
                    asking = None;
                    if end(&mut s, &cfg, p) {
                        return Ok(());
                    }
                    continue;
                }
                if let Some((hint, _, _)) = &asking
                    && s.prompt_mode.is_empty()
                {
                    if key == Key::Escape {
                        asking = None;
                        if end(
                            &mut s,
                            &cfg,
                            Pick {
                                kind: "cancel".into(),
                                ..Default::default()
                            },
                        ) {
                            return Ok(());
                        }
                        continue;
                    }
                    let hint = hint.clone();
                    s.enter_prompt_mode(INPUT_MODE, ASK_ACTION, None, &hint);
                    continue;
                }
                // A confirmed property edit closes the inspection.
                if was_renaming && s.edit_mode.is_empty() && s.inspect_target.is_some() {
                    cleanup_inspect(&mut s);
                }
                let action = process_action(&mut s, &r.action);
                if pending.is_empty() && !pending_input(&s).is_empty() {
                    input_item = r.item.clone();
                }
                if let Some(p) = ending_pick(&action, &r)
                    && end(&mut s, &cfg, p)
                {
                    return Ok(());
                }
            }
            TermEvent::Mouse { y, button, .. } => {
                if !s.edit_mode.is_empty() || s.frozen {
                    continue;
                }
                // The left button, or the wheel up or down.
                if matches!(button, 1 | 4 | 5)
                    && let Some(f) = input.as_mut()
                {
                    f();
                }
                let r = match button {
                    1 => click_unified_row_result(&mut s, y, &cfg, h),
                    4 => handle_unified_key(&mut s, Key::Up, '\0', false, &cfg, &sc),
                    5 => handle_unified_key(&mut s, Key::Down, '\0', false, &cfg, &sc),
                    _ => ActionResult::default(),
                };
                let pending = pending_input(&s);
                let action = process_action(&mut s, &r.action);
                if pending.is_empty() && !pending_input(&s).is_empty() {
                    input_item = r.item.clone();
                }
                if let Some(p) = ending_pick(&action, &r)
                    && end(&mut s, &cfg, p)
                {
                    return Ok(());
                }
            }
            // A paste's keys arrive as keys, between these, as tcell gives
            // them; focus changes mean nothing to the menu.
            TermEvent::Paste(_) | TermEvent::Focus(_) => {}
        }
    }
}

/// What a terminal is asked for while the menu is up, as tcell asks it: the
/// alternate screen, application keypad, no automatic margin, button-press
/// mouse reports in SGR form, bracketed paste, and the three keyboard
/// protocols that report modifiers (only win32-input-mode in a Windows
/// console with no TERM, as tcell does); and what puts it back.
fn modes() -> (String, String) {
    let keys = if cfg!(windows) && std::env::var_os("TERM").is_none_or(|t| t.is_empty()) {
        ("\x1b[?9001h", "\x1b[?9001l")
    } else {
        (
            "\x1b[>4;2m\x1b[>1u\x1b[?9001h",
            "\x1b[?9001l\x1b[<u\x1b[>4;0m",
        )
    };
    let on = format!(
        "\x1b[?1049h\x1b[?1h\x1b=\x1b[?25l\x1b[?7l\x1b[H\x1b[2J\x1b[?1000h\x1b[?1006h\x1b[?2004h{}",
        keys.0
    );
    let off = format!(
        "{}\x1b[?2004l\x1b[?1000l\x1b[?1006l\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1l\x1b>\x1b[?1049l",
        keys.1
    );
    (on, off)
}

/// The terminal taken over for the menu: raw input read as a terminal sends
/// it, the modes above, and the threads that read it and tick. Dropping it
/// gives the terminal back and stops the reader.
struct TermScreen {
    stop: Arc<AtomicBool>,
    reader: Option<tty::Reader>,
    off: String,
}

impl TermScreen {
    fn start(tx: Sender<Ev>) -> io::Result<TermScreen> {
        terminal::enable_raw_mode()?;
        let saved = match tty::Modes::set() {
            Ok(m) => m,
            Err(e) => {
                let _ = terminal::disable_raw_mode();
                return Err(e);
            }
        };
        let (on, off) = modes();
        if let Err(e) = tty::Out::open()
            .and_then(|mut out| out.write_all(on.as_bytes()).and_then(|_| out.flush()))
        {
            saved.restore();
            let _ = terminal::disable_raw_mode();
            return Err(e);
        }
        let stop = Arc::new(AtomicBool::new(false));
        let reader = tty::Reader::start(tx.clone(), saved)?;
        // A heartbeat, fast enough for a title's flash to end on time; the
        // paint is diffed, so an idle redraw writes nothing.
        let ticking = stop.clone();
        thread::spawn(move || {
            while !ticking.load(Ordering::Relaxed) && tx.send(Ev::Tick).is_ok() {
                thread::sleep(Duration::from_millis(200));
            }
        });
        Ok(TermScreen {
            stop,
            reader: Some(reader),
            off,
        })
    }
}

impl Drop for TermScreen {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Ok(mut out) = tty::Out::open() {
            let _ = out.write_all(self.off.as_bytes());
            let _ = out.flush();
        }
        if let Some(r) = self.reader.take() {
            r.stop();
        }
        let _ = terminal::disable_raw_mode();
    }
}

/// The terminal, opened by name as tcell opens it (CONIN$ and CONOUT$ on
/// Windows, /dev/tty on Unix), never through standard input and output: a
/// caller that captures the program's output (`$path = fzt-picker-frontend`)
/// gets only what the program prints, the pick, and the menu still draws.
/// Reading it as it sends: on Windows, the console in virtual terminal input
/// mode, every key record's character (tcell's winTty); on Unix, its bytes.
#[cfg(windows)]
mod tty {
    use std::fs::File;
    use std::io::{self, Write};
    use std::os::windows::io::AsRawHandle;
    use std::sync::mpsc::Sender;
    use std::thread::{self, JoinHandle};

    use windows_sys::Win32::Foundation::{HANDLE, WAIT_OBJECT_0};
    use windows_sys::Win32::System::Console::{
        ENABLE_EXTENDED_FLAGS, ENABLE_PROCESSED_OUTPUT, ENABLE_VIRTUAL_TERMINAL_INPUT,
        ENABLE_VIRTUAL_TERMINAL_PROCESSING, ENABLE_WINDOW_INPUT, GetConsoleMode, INPUT_RECORD,
        KEY_EVENT, ReadConsoleInputW, SetConsoleMode, WINDOW_BUFFER_SIZE_EVENT, WriteConsoleW,
    };
    use windows_sys::Win32::System::Threading::{
        CreateEventW, INFINITE, SetEvent, WaitForMultipleObjects,
    };

    use super::Ev;

    /// DISABLE_NEWLINE_AUTO_RETURN, as tcell sets it.
    const NO_AUTO_NL: u32 = 0x0008;

    /// The console's input or screen buffer, opened by name.
    fn console(name: &str) -> io::Result<File> {
        std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(name)
    }

    /// The console's screen, written as UTF-16 so every character draws
    /// whatever the console's code page; a write is held until the flush
    /// that ends a frame.
    pub struct Out {
        file: File,
        pending: Vec<u8>,
    }

    impl Out {
        pub fn open() -> io::Result<Out> {
            Ok(Out {
                file: console("CONOUT$")?,
                pending: Vec::new(),
            })
        }
    }

    impl Write for Out {
        fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
            self.pending.extend_from_slice(buf);
            Ok(buf.len())
        }

        fn flush(&mut self) -> io::Result<()> {
            let all: Vec<u16> = take_whole(&mut self.pending).encode_utf16().collect();
            let mut units = &all[..];
            while !units.is_empty() {
                let mut n = units.len().min(8192);
                if n < units.len() && (0xD800..0xDC00).contains(&units[n - 1]) {
                    n -= 1;
                }
                let mut written = 0u32;
                let ok = unsafe {
                    WriteConsoleW(
                        self.file.as_raw_handle() as HANDLE,
                        units.as_ptr().cast(),
                        n as u32,
                        &mut written,
                        std::ptr::null(),
                    )
                };
                if ok == 0 {
                    return Err(io::Error::last_os_error());
                }
                if written == 0 {
                    return Err(io::Error::from(io::ErrorKind::WriteZero));
                }
                units = &units[written as usize..];
            }
            Ok(())
        }
    }

    /// The whole characters written so far, taken out of `pending`; a
    /// character split across writes stays for its rest, and bytes that
    /// are no character draw as U+FFFD.
    pub(super) fn take_whole(pending: &mut Vec<u8>) -> String {
        let whole = match std::str::from_utf8(pending) {
            Ok(s) => s.len(),
            Err(e) if e.error_len().is_none() => e.valid_up_to(),
            Err(_) => pending.len(),
        };
        let text = String::from_utf8_lossy(&pending[..whole]).into_owned();
        pending.drain(..whole);
        text
    }

    /// The console's modes before the menu, to put back, with its handles
    /// held open while the menu is up.
    pub struct Modes {
        _files: (File, File),
        input: HANDLE,
        output: HANDLE,
        in_mode: u32,
        out_mode: u32,
    }

    impl Modes {
        /// Puts the console in tcell's modes: virtual terminal input with
        /// resize events, and virtual terminal output.
        pub fn set() -> io::Result<Modes> {
            let (conin, conout) = (console("CONIN$")?, console("CONOUT$")?);
            unsafe {
                let input = conin.as_raw_handle() as HANDLE;
                let output = conout.as_raw_handle() as HANDLE;
                let (mut in_mode, mut out_mode) = (0, 0);
                if GetConsoleMode(input, &mut in_mode) == 0
                    || GetConsoleMode(output, &mut out_mode) == 0
                {
                    return Err(io::Error::last_os_error());
                }
                SetConsoleMode(
                    input,
                    ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS,
                );
                SetConsoleMode(
                    output,
                    ENABLE_VIRTUAL_TERMINAL_PROCESSING | NO_AUTO_NL | ENABLE_PROCESSED_OUTPUT,
                );
                Ok(Modes {
                    _files: (conin, conout),
                    input,
                    output,
                    in_mode,
                    out_mode,
                })
            }
        }

        pub fn restore(&self) {
            unsafe {
                SetConsoleMode(self.input, self.in_mode);
                SetConsoleMode(self.output, self.out_mode);
            }
        }
    }

    // The handles are the process's console handles, usable from any thread.
    unsafe impl Send for Modes {}

    pub struct Reader {
        cancel: HANDLE,
        thread: JoinHandle<()>,
        modes: Modes,
    }

    // As for Modes: an event handle and the console's.
    unsafe impl Send for Reader {}

    struct Handles(HANDLE, HANDLE);
    unsafe impl Send for Handles {}

    impl Reader {
        pub fn start(tx: Sender<Ev>, modes: Modes) -> io::Result<Reader> {
            let cancel = unsafe { CreateEventW(std::ptr::null(), 1, 0, std::ptr::null()) };
            if cancel.is_null() {
                return Err(io::Error::last_os_error());
            }
            let handles = Handles(cancel, modes.input);
            let thread = thread::spawn(move || {
                let handles = handles;
                let waits = [handles.0, handles.1];
                let mut recs: Vec<INPUT_RECORD> = Vec::with_capacity(128);
                loop {
                    let rv = unsafe { WaitForMultipleObjects(2, waits.as_ptr(), 0, INFINITE) };
                    if rv != WAIT_OBJECT_0 + 1 {
                        return;
                    }
                    let mut n = 0u32;
                    recs.clear();
                    let ok =
                        unsafe { ReadConsoleInputW(handles.1, recs.as_mut_ptr(), 128, &mut n) };
                    if ok == 0 {
                        return;
                    }
                    unsafe { recs.set_len(n as usize) };
                    let mut units = Vec::new();
                    for r in &recs {
                        match r.EventType as u32 {
                            KEY_EVENT => units.push(unsafe { r.Event.KeyEvent.uChar.UnicodeChar }),
                            WINDOW_BUFFER_SIZE_EVENT => {
                                if !units.is_empty()
                                    && tx.send(Ev::Utf16(std::mem::take(&mut units))).is_err()
                                {
                                    return;
                                }
                                if tx.send(Ev::Resize).is_err() {
                                    return;
                                }
                            }
                            _ => {}
                        }
                    }
                    if !units.is_empty() && tx.send(Ev::Utf16(units)).is_err() {
                        return;
                    }
                }
            });
            Ok(Reader {
                cancel,
                thread,
                modes,
            })
        }

        /// Stops reading and puts the console's modes back.
        pub fn stop(self) {
            unsafe { SetEvent(self.cancel) };
            let _ = self.thread.join();
            self.modes.restore();
            unsafe { windows_sys::Win32::Foundation::CloseHandle(self.cancel) };
        }
    }
}

#[cfg(not(windows))]
mod tty {
    use std::fs::File;
    use std::io::{self, Read};
    use std::os::fd::AsRawFd;
    use std::sync::Arc;
    use std::sync::atomic::{AtomicBool, Ordering};
    use std::sync::mpsc::Sender;
    use std::thread::{self, JoinHandle};

    use super::Ev;

    fn open_tty() -> io::Result<File> {
        std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open("/dev/tty")
    }

    /// The terminal's screen.
    pub struct Out;

    impl Out {
        pub fn open() -> io::Result<File> {
            open_tty()
        }
    }

    /// Nothing to set beyond raw mode.
    pub struct Modes;

    impl Modes {
        pub fn set() -> io::Result<Modes> {
            Ok(Modes)
        }

        pub fn restore(&self) {}
    }

    pub struct Reader {
        stop: Arc<AtomicBool>,
        thread: JoinHandle<()>,
    }

    impl Reader {
        pub fn start(tx: Sender<Ev>, _modes: Modes) -> io::Result<Reader> {
            let stop = Arc::new(AtomicBool::new(false));
            let stopping = stop.clone();
            let mut terminal = open_tty()?;
            let thread = thread::spawn(move || {
                let fd = terminal.as_raw_fd();
                let mut buf = [0u8; 4096];
                while !stopping.load(Ordering::Relaxed) {
                    // Wait at most 100 ms, to notice the menu ending.
                    let mut pfd = libc::pollfd {
                        fd,
                        events: libc::POLLIN,
                        revents: 0,
                    };
                    let ready = unsafe { libc::poll(&mut pfd, 1, 100) };
                    if ready <= 0 {
                        continue;
                    }
                    match terminal.read(&mut buf) {
                        Ok(0) | Err(_) => return,
                        Ok(n) => {
                            if tx.send(Ev::Utf8(buf[..n].to_vec())).is_err() {
                                return;
                            }
                        }
                    }
                }
            });
            Ok(Reader { stop, thread })
        }

        pub fn stop(self) {
            self.stop.store(true, Ordering::Relaxed);
            let _ = self.thread.join();
        }
    }
}

/// Draws frames on the terminal, writing only the cells that changed.
#[derive(Default)]
struct Painter {
    frame: Option<MemScreen>,
    shown: Option<MemScreen>,
}

impl Painter {
    fn size(&self) -> (isize, isize) {
        self.frame.as_ref().map_or((0, 0), |f| (f.w, f.h))
    }

    /// Draw everything again on the next paint.
    fn invalidate(&mut self) {
        self.shown = None;
    }

    fn paint<W: Write>(
        &mut self,
        out: &mut W,
        (w, h): (isize, isize),
        s: &mut State,
        cfg: &Config,
    ) -> io::Result<()> {
        let mut frame = match self.frame.take() {
            Some(mut f) if f.w == w && f.h == h => {
                f.clear();
                f
            }
            old => {
                // A new size keeps the cursor where it was, as a terminal's.
                let mut f = MemScreen::new(w, h);
                if let Some(o) = old {
                    f.show_cursor(o.cursor_x, o.cursor_y);
                }
                self.shown = None;
                f
            }
        };
        draw_unified(&mut frame, s, cfg, w, 0, h);

        queue!(out, cursor::Hide)?;
        if self.shown.is_none() {
            queue!(
                out,
                ResetColor,
                SetAttribute(Attribute::Reset),
                terminal::Clear(terminal::ClearType::All)
            )?;
        }
        let mut last: Option<Style> = None;
        for y in 0..frame.h {
            for x in 0..frame.w {
                let cell = &frame.cells[y as usize][x as usize];
                if cell.text.is_empty() {
                    continue;
                }
                if let Some(old) = &self.shown {
                    let was = &old.cells[y as usize][x as usize];
                    let next_same = x + 1 >= frame.w
                        || frame.cells[y as usize][x as usize + 1]
                            == old.cells[y as usize][x as usize + 1];
                    if was == cell && next_same {
                        continue;
                    }
                }
                queue!(out, cursor::MoveTo(x as u16, y as u16))?;
                if last != Some(cell.style) {
                    set_style(out, cell.style)?;
                    last = Some(cell.style);
                }
                queue!(out, Print(&cell.text))?;
            }
        }
        queue!(out, SetAttribute(Attribute::Reset), ResetColor)?;
        if frame.cursor_x >= 0
            && frame.cursor_y >= 0
            && frame.cursor_x < frame.w
            && frame.cursor_y < frame.h
        {
            queue!(
                out,
                cursor::MoveTo(frame.cursor_x as u16, frame.cursor_y as u16),
                cursor::Show
            )?;
        }
        out.flush()?;
        self.shown = Some(frame.clone());
        self.frame = Some(frame);
        Ok(())
    }
}

fn term_color(c: Color) -> TColor {
    if let Some((r, g, b)) = c.components() {
        return TColor::Rgb { r, g, b };
    }
    match c.index() {
        Some(n) => TColor::AnsiValue(n),
        None => TColor::Reset,
    }
}

/// Sets a colour as tcell sets it: the first sixteen of the palette by their
/// classic codes (30 to 37 and 90 to 97, 40 to 47 and 100 to 107), which a
/// terminal keeps apart from the same entries named by number; the rest by
/// number, RGB as RGB.
fn set_color(out: &mut impl Write, c: Color, fg: bool) -> io::Result<()> {
    if let Some(n) = c.index().filter(|&n| n < 16) {
        let code = match (fg, n < 8) {
            (true, true) => 30 + n as u32,
            (true, false) => 90 + n as u32 - 8,
            (false, true) => 40 + n as u32,
            (false, false) => 100 + n as u32 - 8,
        };
        return queue!(out, Print(format!("\x1b[{code}m")));
    }
    if fg {
        queue!(out, SetForegroundColor(term_color(c)))
    } else {
        queue!(out, SetBackgroundColor(term_color(c)))
    }
}

fn set_style(out: &mut impl Write, st: Style) -> io::Result<()> {
    use crate::style::{BLINK, BOLD, DIM, ITALIC, REVERSE, STRIKETHROUGH, UNDERLINE};
    queue!(out, SetAttribute(Attribute::Reset))?;
    set_color(out, st.fg, true)?;
    set_color(out, st.bg, false)?;
    for (bit, attr) in [
        (BOLD, Attribute::Bold),
        (DIM, Attribute::Dim),
        (ITALIC, Attribute::Italic),
        (UNDERLINE, Attribute::Underlined),
        (REVERSE, Attribute::Reverse),
        (STRIKETHROUGH, Attribute::CrossedOut),
        (BLINK, Attribute::SlowBlink),
    ] {
        if st.attrs & bit != 0 {
            queue!(out, SetAttribute(attr))?;
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(windows)]
    #[test]
    fn the_console_gets_whole_characters() {
        let icon = "\u{F024B}".as_bytes();
        let mut pending = b"ab".to_vec();
        pending.extend_from_slice(&icon[..2]);
        assert_eq!(tty::take_whole(&mut pending), "ab");
        assert_eq!(pending, &icon[..2]);
        pending.extend_from_slice(&icon[2..]);
        pending.extend_from_slice("\u{2500}x".as_bytes());
        assert_eq!(tty::take_whole(&mut pending), "\u{F024B}\u{2500}x");
        assert!(pending.is_empty());
        pending.extend_from_slice(b"a\xffb");
        assert_eq!(tty::take_whole(&mut pending), "a\u{FFFD}b");
        assert!(pending.is_empty());
    }

    #[test]
    fn keys_reach_the_engine_as_tcell_hands_them_over() {
        use crate::vt::{MOD_ALT, MOD_CTRL};
        assert_eq!(engine_key(TKey::Rune, 'a', 0), (Key::Rune, 'a', false));
        assert_eq!(
            engine_key(TKey::Rune, 'x', MOD_ALT),
            (Key::Rune, 'x', false)
        );
        assert_eq!(
            engine_key(TKey::Ctrl, 'c', MOD_CTRL),
            (Key::CtrlC, '\0', false)
        );
        assert_eq!(
            engine_key(TKey::Ctrl, 'u', MOD_CTRL),
            (Key::CtrlU, '\0', false)
        );
        assert_eq!(
            engine_key(TKey::Ctrl, 'h', MOD_CTRL),
            (Key::Backspace, '\0', false)
        );
        assert_eq!(
            engine_key(TKey::Ctrl, 'm', MOD_CTRL),
            (Key::Enter, '\0', false)
        );
        assert_eq!(
            engine_key(TKey::Ctrl, 'w', MOD_CTRL),
            (Key::Other, '\0', false)
        );
        assert_eq!(
            engine_key(TKey::Enter, '\0', MOD_SHIFT),
            (Key::Enter, '\0', true)
        );
        assert_eq!(
            engine_key(TKey::Backspace, '\0', MOD_SHIFT),
            (Key::Backspace, '\0', true)
        );
        assert_eq!(engine_key(TKey::Other, '\0', 0), (Key::Other, '\0', false));
        let (on, off) = modes();
        assert!(on.contains("\x1b[?9001h") && off.contains("\x1b[?9001l"));
        assert!(on.contains("\x1b[?1000h\x1b[?1006h") && on.contains("\x1b[?2004h"));
    }

    #[test]
    fn picks_end_the_menu_as_the_go_one_ends() {
        let r = ActionResult::default();
        assert!(ending_pick("", &r).is_none());
        assert_eq!(ending_pick("cancel", &r).unwrap().kind, "cancel");
        assert_eq!(ending_pick("abort", &r).unwrap().kind, "cancel");
        let p = ending_pick("select:😀 grinning face", &r).unwrap();
        assert_eq!(
            (p.kind.as_str(), p.output.as_str()),
            ("select", "😀 grinning face")
        );
        let p = ending_pick("synced", &r).unwrap();
        assert_eq!((p.kind.as_str(), p.output.as_str()), ("command", "synced"));
        let p = input_pick("run", &None, "prompt:run:hello").unwrap();
        assert_eq!(
            (p.kind.as_str(), p.text.as_str(), p.output.as_str()),
            ("input", "hello", "run\thello")
        );
        assert!(input_pick("run", &None, "prompt:other:x").is_none());
        assert!(input_pick("", &None, "prompt:run:x").is_none());
    }
}
