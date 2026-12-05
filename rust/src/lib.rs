//! fzt, the home PCs' fuzzy menu, in Rust: the engine (tiered fuzzy search
//! over a tree, folders, tag search, checklists, the `/` key pop-up), the
//! `:` palette, a [`host::Session`] that takes key presses and answers with
//! what to draw, as data, and the renderer: the tree view drawn onto a cell
//! screen ([`draw`], [`screen`]), a headless [`session::Session`] answering
//! ANSI frames, and with the `terminal` feature, fzt full screen in a
//! terminal (`terminal`).
//!
//! It is the Go fzt (`forgejo.romaine.life/ordos/fzt`, with fzt-terminal's
//! host session and renderer and fzt-frontend's palette) written again, for
//! the Rust apps to build in. The two are kept identical by the shared cases
//! in `testdata/host`, frames and screens recorded from the Go side and
//! replayed here (`tests/host_cases.rs`): a change to either is a change to
//! both.
//!
//! ```
//! use fzt::host::{KeyEvent, Options, Session};
//!
//! let menu = "- {name: reply, action: reply}\n- {name: forward, action: forward}\n";
//! let (mut session, _) = Session::open(menu, &Options { title: "mail".into(), height: 10, ..Default::default() }).unwrap();
//! for c in "forw".chars() {
//!     session.key(&KeyEvent::char(c)).unwrap();
//! }
//! let pick = session.key(&KeyEvent::named("enter")).unwrap().result.unwrap();
//! assert_eq!((pick.kind.as_str(), pick.action.as_str()), ("select", "forward"));
//! ```

pub mod ansi;
pub mod checklist;
pub mod column;
pub mod draw;
pub mod edit;
pub mod frame;
pub mod gostr;
pub mod host;
pub mod input;
pub mod keys;
pub mod palette;
pub mod provider;
pub mod scorer;
pub mod screen;
pub mod session;
pub mod state;
pub mod style;
pub mod tags;
#[cfg(feature = "terminal")]
pub mod terminal;
pub mod uniseg;
pub mod vt;
pub mod yaml;

pub use frame::{PromptState, UiState, VisibleRow};
pub use host::{Command, Error, Frame, KeyEvent, Options, Pick, Prompt, Session};
pub use session::SessionFrame;
