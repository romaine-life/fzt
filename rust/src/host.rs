//! A menu session for an app that draws the menu itself (Go: fzt-terminal's
//! host package, which fzt.dll exposes): the app sends key presses and gets
//! back what to draw as data, and what was picked.

use serde::{Deserialize, Serialize};

use crate::frame::{
    PromptState, UiState, VisibleRow, layout, prompt_state, ui_state, visible_rows_data,
};
use crate::input::{Key, handle_unified_key};
use crate::palette::{handle_command_action, inject_command_folder};
use crate::state::{CommandItem, Config, State, new_state, rest_cursor};
use crate::yaml::load_yaml_from_str;

/// The fzt version the `:` palette's `version` row names: the release tag
/// this crate was built from, or "dev".
pub const ENGINE_VERSION: &str = env!("FZT_ENGINE_VERSION");

/// A session's options.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Options {
    pub title: String,
    pub width: u16,
    pub height: u16,
    /// The app's name in the `:` palette.
    pub frontend: String,
    /// The app's version, shown beside its name by the palette's version row.
    pub version: String,
    /// The app's own commands, listed first in the `:` palette.
    #[serde(deserialize_with = "crate::frame::empty_if_nil")]
    pub commands: Vec<Command>,
}

/// An app command in the `:` palette: picking it answers a `command` pick
/// with its action.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Command {
    pub name: String,
    pub description: String,
    pub action: String,
}

/// One key press: a named key ("enter", "esc", "up", "down", "left",
/// "right", "tab", "backtab", "backspace", "delete", "home", "end", "pgup",
/// "pgdn"), or "char" with the typed character.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct KeyEvent {
    pub key: String,
    pub char: String,
    pub shift: bool,
}

impl KeyEvent {
    /// A named key.
    pub fn named(key: &str) -> Self {
        KeyEvent {
            key: key.into(),
            ..Default::default()
        }
    }

    /// A typed character.
    pub fn char(c: char) -> Self {
        KeyEvent {
            key: "char".into(),
            char: c.to_string(),
            shift: false,
        }
    }
}

/// Switches the text box to free text for the entry just picked; Enter then
/// answers a `prompt` pick with `action` and the text.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Prompt {
    pub mode: String,
    pub action: String,
    pub icon: String,
    pub placeholder: String,
}

/// What was picked: `select` (an entry, `action` its action), `prompt`
/// (`action` the prompt's, `text` what was typed), `command` (an app
/// command from the `:` palette) or `cancel`.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Pick {
    pub kind: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub action: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub text: String,
    #[serde(skip_serializing_if = "String::is_empty")]
    pub name: String,
}

/// What to draw, and the pick once there is one.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct Frame {
    pub rows: Vec<VisibleRow>,
    pub prompt: PromptState,
    pub ui: UiState,
    #[serde(skip_serializing_if = "Option::is_none", default)]
    pub result: Option<Pick>,
}

/// A request fzt refused: a menu it can't read, a key it doesn't know.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Error(pub String);

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(&self.0)
    }
}

impl std::error::Error for Error {}

/// One open menu.
#[derive(Clone, Debug)]
pub struct Session {
    state: State,
    cfg: Config,
    search_cols: Vec<isize>,
    height: isize,
}

impl Session {
    /// Opens a menu in fzt's YAML tree format, and the frame to draw first.
    pub fn open(menu: &str, opts: &Options) -> Result<(Self, Frame), Error> {
        Self::open_versioned(menu, opts, ENGINE_VERSION)
    }

    /// Opens a menu naming `engine_version` as fzt's version: the shared
    /// cases open every menu with the same one, whatever built them.
    #[doc(hidden)]
    pub fn open_versioned(
        menu: &str,
        opts: &Options,
        engine_version: &str,
    ) -> Result<(Self, Frame), Error> {
        let items = load_yaml_from_str(menu).map_err(|e| Error(format!("loading menu: {e}")))?;
        let cfg = Config {
            tiered: true,
            depth_penalty: 5,
            title: opts.title.clone(),
            ..Default::default()
        };
        let (mut state, search_cols) = new_state(items, &cfg);
        rest_cursor(&mut state, &cfg);
        state.top_mut().tree_offset = 0;
        if !opts.frontend.is_empty() {
            state.frontend_name = opts.frontend.clone();
        }
        if !opts.version.is_empty() {
            state.frontend_version = opts.version.clone();
        }
        state.frontend_commands = opts
            .commands
            .iter()
            .map(|c| CommandItem {
                name: c.name.clone(),
                description: c.description.clone(),
                action: c.action.clone(),
                children: Vec::new(),
            })
            .collect();
        state.env_tags = vec!["host".into()];
        inject_command_folder(&mut state, engine_version);
        let mut session = Session {
            state,
            cfg,
            search_cols,
            height: opts.height as isize,
        };
        let frame = session.frame();
        Ok((session, frame))
    }

    /// What to draw now.
    pub fn frame(&mut self) -> Frame {
        self.render();
        self.build(None)
    }

    /// Lays the menu out again for a new size.
    pub fn resize(&mut self, _width: u16, height: u16) -> Frame {
        self.height = height as isize;
        self.render();
        self.build(None)
    }

    /// Handles a key press.
    pub fn key(&mut self, ev: &KeyEvent) -> Result<Frame, Error> {
        let (key, ch) = engine_key(ev)?;
        let res = handle_unified_key(
            &mut self.state,
            key,
            ch,
            ev.shift,
            &self.cfg,
            &self.search_cols,
        );
        self.render();
        let pick = self.pick(res);
        Ok(self.build(pick))
    }

    /// Switches the text box to free text, for the entry just picked.
    pub fn prompt(&mut self, p: &Prompt) -> Frame {
        let icon = p.icon.chars().next();
        self.state
            .enter_prompt_mode(&p.mode, &p.action, icon, &p.placeholder);
        self.render();
        self.build(None)
    }

    fn render(&mut self) {
        layout(&mut self.state, &self.cfg, self.height);
    }

    fn build(&self, result: Option<Pick>) -> Frame {
        Frame {
            rows: visible_rows_data(&self.state),
            prompt: prompt_state(&self.state),
            ui: ui_state(&self.state, &self.cfg),
            result,
        }
    }

    fn pick(&mut self, r: crate::input::ActionResult) -> Option<Pick> {
        let a = &r.action;
        if a.is_empty() {
            return None;
        }
        if a == "cancel" {
            return Some(Pick {
                kind: "cancel".into(),
                ..Default::default()
            });
        }
        if let Some(rest) = a.strip_prefix("prompt:") {
            let (action, text) = rest.split_once(':').unwrap_or((rest, ""));
            return Some(Pick {
                kind: "prompt".into(),
                action: action.into(),
                text: text.into(),
                name: String::new(),
            });
        }
        if a.starts_with("select:")
            && let Some(item) = &r.item
        {
            let name = item.fields.first().cloned().unwrap_or_default();
            if item.palette {
                let action = handle_command_action(&mut self.state, item);
                if action.is_empty() {
                    return None;
                }
                return Some(Pick {
                    kind: "command".into(),
                    action,
                    name,
                    text: String::new(),
                });
            }
            let action = item
                .action
                .as_ref()
                .map(|a| a.target.clone())
                .unwrap_or_default();
            return Some(Pick {
                kind: "select".into(),
                action,
                name,
                text: String::new(),
            });
        }
        Some(Pick {
            kind: "command".into(),
            action: a.clone(),
            ..Default::default()
        })
    }
}

fn engine_key(ev: &KeyEvent) -> Result<(Key, char), Error> {
    if ev.key == "char" {
        let mut chars = ev.char.chars();
        return match (chars.next(), chars.next()) {
            (Some(c), None) => Ok((Key::Rune, c)),
            _ => Err(Error(format!(
                "char key needs one character, got {:?}",
                ev.char
            ))),
        };
    }
    let key = match ev.key.as_str() {
        "enter" => Key::Enter,
        "esc" => Key::Escape,
        "up" => Key::Up,
        "down" => Key::Down,
        "left" => Key::Left,
        "right" => Key::Right,
        "tab" => Key::Tab,
        "backtab" => Key::Backtab,
        "backspace" => Key::Backspace,
        "delete" => Key::Delete,
        "home" => Key::Home,
        "end" => Key::End,
        "pgup" => Key::PgUp,
        "pgdn" => Key::PgDn,
        other => return Err(Error(format!("unknown key {other:?}"))),
    };
    Ok((key, '\0'))
}
