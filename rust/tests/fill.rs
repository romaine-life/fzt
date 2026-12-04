//! The Go fzt's core/fill_test.go, carried over: rows a provider loads into a
//! folder no one has opened (the open windows), found by a search from the
//! top in the menu's order (FT-19).

use fzt::provider::{fill_folder, item_full_path};
use fzt::state::{
    Config, Item, State, filter_items, new_state, push_scope, sync_tree_cursor_to_top_match,
    tree_visible_items, update_query_expansion,
};
use fzt::yaml::load_yaml_from_str;

fn menu() -> (State, Config, Vec<isize>) {
    let mut items = load_yaml_from_str(
        "
- name: alt-tab
  description: Switch to an open window
- name: open
  description: Open a program
  children:
    - name: discord
      description: Discord
",
    )
    .unwrap();
    items[0].has_children = true;
    let cfg = Config {
        tiered: true,
        ..Default::default()
    };
    let (s, cols) = new_state(items, &cfg);
    (s, cfg, cols)
}

fn row(name: &str, desc: &str) -> Item {
    Item {
        fields: vec![name.into(), desc.into()],
        property_of: -1,
        ..Default::default()
    }
}

fn windows() -> Vec<Item> {
    vec![row("chrome", "Inbox"), row("discord", "Discord")]
}

fn type_query(s: &mut State, cfg: &Config, cols: &[isize], q: &str) {
    let ctx = s.top_mut();
    ctx.query = q.chars().collect();
    ctx.cursor = ctx.query.len() as isize;
    ctx.search_active = true;
    filter_items(s, cfg, cols);
    update_query_expansion(s);
    sync_tree_cursor_to_top_match(s);
}

fn top_path(s: &State) -> String {
    let ctx = s.top();
    assert!(!ctx.filtered.is_empty(), "nothing matched");
    item_full_path(ctx, ctx.filtered[0].idx as isize)
}

fn cursor_path(s: &State) -> String {
    let ctx = s.top();
    let visible = tree_visible_items(s);
    if ctx.tree_cursor < 0 || ctx.tree_cursor as usize >= visible.len() {
        return String::new();
    }
    item_full_path(ctx, visible[ctx.tree_cursor as usize].idx as isize)
}

fn is(path: &str, want: &str) -> bool {
    path == want || path == want.replace('/', "\\")
}

#[test]
fn filled_rows_win_ties_by_menu_order() {
    let (mut s, cfg, cols) = menu();
    assert!(fill_folder(&mut s, "alt-tab", windows(), &cfg, &cols));
    type_query(&mut s, &cfg, &cols, "discord");
    let f = &s.top().filtered;
    assert!(
        f.len() >= 2 && f[0].score == f[1].score,
        "the two discords don't tie"
    );
    let got = top_path(&s);
    assert!(
        is(&got, "alt-tab/discord"),
        "top match is {got:?}, want the window"
    );
}

#[test]
fn fill_runs_the_search_again() {
    let (mut s, cfg, cols) = menu();
    type_query(&mut s, &cfg, &cols, "discord");
    let before = top_path(&s);
    assert!(is(&before, "open/discord"), "before the fill: {before:?}");
    fill_folder(&mut s, "alt-tab", windows(), &cfg, &cols);
    let want = top_path(&s);
    assert!(is(&want, "alt-tab/discord"), "after the fill: {want:?}");
    assert_eq!(cursor_path(&s), want);
}

#[test]
fn fill_replaces_rows() {
    let (mut s, cfg, cols) = menu();
    fill_folder(&mut s, "alt-tab", windows(), &cfg, &cols);
    fill_folder(&mut s, "alt-tab", vec![row("slack", "")], &cfg, &cols);
    type_query(&mut s, &cfg, &cols, "chrome");
    assert!(
        s.top().filtered.is_empty(),
        "a closed window's row still matches"
    );
    type_query(&mut s, &cfg, &cols, "slack");
    let got = top_path(&s);
    assert!(is(&got, "alt-tab/slack"), "top match is {got:?}");
}

#[test]
fn fill_leaves_an_open_folder() {
    let (mut s, cfg, cols) = menu();
    fill_folder(&mut s, "alt-tab", windows(), &cfg, &cols);
    push_scope(&mut s, 0, &cfg, &cols);
    assert!(!fill_folder(&mut s, "alt-tab", vec![], &cfg, &cols));
    assert_eq!(s.top().all_items[0].children.len(), 2);
}

#[test]
fn fill_keeps_the_normal_mode_cursor() {
    let (mut s, cfg, cols) = menu();
    type_query(&mut s, &cfg, &cols, "o");
    s.top_mut().nav_mode = true;
    let before = cursor_path(&s);
    assert!(!before.is_empty(), "no cursor to keep");
    fill_folder(&mut s, "alt-tab", windows(), &cfg, &cols);
    assert_eq!(cursor_path(&s), before);
}

#[test]
fn fill_unknown_folder() {
    let (mut s, cfg, cols) = menu();
    let n = s.top().all_items.len();
    assert!(!fill_folder(&mut s, "nowhere", windows(), &cfg, &cols));
    assert_eq!(s.top().all_items.len(), n);
}
