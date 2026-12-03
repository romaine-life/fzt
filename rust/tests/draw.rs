//! What the renderer draws, where the shared cases can't hold it: the
//! title's flash, which lasts a set time after a key and so is left out of
//! their screens.

use fzt::screen::Canvas;
use fzt::session::Session as View;
use fzt::state::{Config, Item};
use fzt::style::REVERSE;

const MENU: &str =
    "- {name: radio, children: [{name: ambient, action: a}]}\n- {name: search, action: s}\n";

#[test]
fn a_title_set_again_flashes_reversed_then_stops() {
    let items: Vec<Item> = fzt::yaml::load_yaml_from_str(MENU).unwrap();
    let cfg = Config {
        border: true,
        title: "spt".into(),
        tiered: true,
        hide_palette: true,
        ..Default::default()
    };
    let mut v = View::new(items, cfg, 40, 10, "v0");
    v.state_mut().set_title("hello", 1);
    v.render();
    let reversed = |v: &View| (0..40).any(|x| v.screen().cell(x, 0).1.attrs & REVERSE != 0);
    assert!(!reversed(&v), "a new title doesn't flash");
    v.state_mut().set_title("hello", 1);
    assert!(v.state().is_pulsing());
    v.render();
    assert!(reversed(&v), "the same title again flashes");
    v.state_mut().pulse_until = 0;
    v.render();
    assert!(!reversed(&v), "the flash ends");
    let mut m = fzt::screen::MemScreen::new(3, 1);
    m.hide_cursor();
    assert_eq!((m.cursor_x, m.cursor_y), (-1, -1));
}
