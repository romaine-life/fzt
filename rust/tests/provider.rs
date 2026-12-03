//! The Go fzt's provider tests, carried over (core/provider_test.go,
//! core/expand_path_test.go, core/volatile_test.go,
//! core/enter_folder_test.go): the filesystem's folders, opening at a path,
//! volatile folders and entering a folder by name.

use std::collections::HashMap;
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering};

use fzt::input::{Key, handle_unified_key};
use fzt::keys::click_unified_row_result;
use fzt::provider::{
    DirProvider, Provider, TreeProvider, enter_folder, expand_to_path, item_full_path,
    list_drive_roots,
};
use fzt::state::{
    Config, Item, State, new_state, pop_scope, push_scope, rest_cursor, tree_visible_items,
};
use fzt::yaml::load_yaml_from_str;

/// A folder of its own under the system's temp folder, removed when dropped,
/// named by its long name (a runner's TEMP can be an 8.3 short name, which no
/// folder listing shows).
struct TempDir(PathBuf);

impl TempDir {
    fn new() -> TempDir {
        static N: AtomicUsize = AtomicUsize::new(0);
        let p = std::env::temp_dir().join(format!(
            "fzt-provider-{}-{}",
            std::process::id(),
            N.fetch_add(1, Ordering::SeqCst)
        ));
        std::fs::create_dir_all(&p).unwrap();
        let long = std::fs::canonicalize(&p).unwrap();
        let s = long.to_string_lossy();
        let s = s.strip_prefix(r"\\?\").unwrap_or(&s).to_string();
        TempDir(PathBuf::from(s))
    }

    fn path(&self) -> &Path {
        &self.0
    }

    fn join(&self, rel: &str) -> String {
        let mut p = self.0.clone();
        for part in rel.split('/') {
            p.push(part);
        }
        p.to_string_lossy().into_owned()
    }
}

impl Drop for TempDir {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

#[cfg(windows)]
fn symlink(target: &Path, link: &Path) -> std::io::Result<()> {
    if target.is_dir() {
        std::os::windows::fs::symlink_dir(target, link)
    } else {
        std::os::windows::fs::symlink_file(target, link)
    }
}

#[cfg(unix)]
fn symlink(target: &Path, link: &Path) -> std::io::Result<()> {
    std::os::unix::fs::symlink(target, link)
}

#[test]
fn dir_provider_follows_links() {
    let dir = TempDir::new();
    let d = dir.path();
    std::fs::create_dir(d.join("real")).unwrap();
    std::fs::write(d.join("file.txt"), b"").unwrap();
    if let Err(e) = symlink(&d.join("real"), &d.join("dirlink")) {
        eprintln!("symlinks unavailable here: {e}");
        return;
    }
    symlink(&d.join("file.txt"), &d.join("filelink")).unwrap();
    // A link to nothing: made as a file link, as Go's os.Symlink makes one
    // when its target isn't there.
    #[cfg(windows)]
    std::os::windows::fs::symlink_file(d.join("missing"), d.join("broken")).unwrap();
    #[cfg(unix)]
    symlink(&d.join("missing"), &d.join("broken")).unwrap();

    let got: HashMap<String, bool> = DirProvider::new()
        .load_children(&d.to_string_lossy())
        .into_iter()
        .map(|it| (it.fields[0].clone(), it.has_children))
        .collect();
    for (name, has_children) in [
        ("real", true),
        ("dirlink", true),
        ("file.txt", false),
        ("filelink", false),
        ("broken", false),
    ] {
        assert_eq!(got.get(name), Some(&has_children), "{name}");
    }
}

#[test]
fn dir_provider_lists_folders_then_files_and_leaves_out_git() {
    let dir = TempDir::new();
    for f in ["b", "a", ".git", "node_modules"] {
        std::fs::create_dir(dir.path().join(f)).unwrap();
    }
    for f in ["z.txt", "B.txt"] {
        std::fs::write(dir.path().join(f), b"").unwrap();
    }
    let rows = DirProvider::new().load_children(&dir.path().to_string_lossy());
    let got: Vec<Vec<String>> = rows.iter().map(|r| r.fields.clone()).collect();
    assert_eq!(
        got,
        vec![
            vec!["a".to_string()],
            vec!["b".to_string()],
            vec!["B.txt".to_string(), dir.join("B.txt")],
            vec!["z.txt".to_string(), dir.join("z.txt")],
        ]
    );
    assert!(
        DirProvider::new()
            .load_children(&dir.join("nothing-here"))
            .is_empty()
    );
}

/// A scoped folder picker over the real drive roots, as fzt-picker builds it.
fn start_state() -> (State, Vec<isize>, Config) {
    let cfg = Config {
        tiered: true,
        scoped_view: true,
        folders_only: true,
        provider: Some(Provider::new(DirProvider::new())),
        ..Default::default()
    };
    let (mut s, sc) = new_state(list_drive_roots(), &cfg);
    s.provider = cfg.provider.clone();
    s.top_mut().tree_cursor = -1;
    (s, sc, cfg)
}

fn temp_tree() -> TempDir {
    let dir = TempDir::new();
    std::fs::create_dir_all(dir.path().join("a").join("b")).unwrap();
    dir
}

fn scope_folder(s: &State) -> String {
    let ctx = s.top();
    item_full_path(ctx, ctx.scope.last().unwrap().parent_idx)
}

#[test]
fn expand_to_path_reaches_the_folder() {
    let dir = temp_tree();
    let (mut s, sc, cfg) = start_state();
    let target = dir.join("a/b");
    assert!(
        expand_to_path(&mut s, &target, &cfg, &sc),
        "reported unreached for a folder that exists"
    );
    assert_eq!(scope_folder(&s), target);
    assert_eq!(s.title_override, "");
}

#[test]
fn expand_to_path_says_when_a_folder_is_missing() {
    let dir = temp_tree();
    let (mut s, sc, cfg) = start_state();
    let target = dir.join("a/gone/deeper");
    assert!(
        !expand_to_path(&mut s, &target, &cfg, &sc),
        "reported reached for a folder that doesn't exist"
    );
    assert_eq!(
        scope_folder(&s),
        dir.join("a"),
        "opened somewhere other than the last folder found"
    );
    assert_eq!(
        (s.title_override.as_str(), s.title_style),
        (format!("no folder {target}").as_str(), 2)
    );
    handle_unified_key(&mut s, Key::Down, '\0', false, &cfg, &sc);
    assert_eq!(s.title_override, "", "title still says it after a key");
}

#[test]
fn notice_clears_on_click() {
    let (mut s, _, cfg) = start_state();
    s.set_notice("no folder X", 2);
    click_unified_row_result(&mut s, 0, &cfg, 20);
    assert_eq!(s.title_override, "");
}

/// A title set as a message (a command's result) stays through keys; only a
/// notice goes at the next one.
#[test]
fn title_message_outlives_a_key() {
    let (mut s, sc, cfg) = start_state();
    s.set_notice("no folder X", 2);
    s.set_title("ran it", 1);
    handle_unified_key(&mut s, Key::Down, '\0', false, &cfg, &sc);
    assert_eq!(s.title_override, "ran it");
}

/// Stands in for fzt-automate's open-windows folder: each load returns
/// whatever windows are open now.
struct WindowsProvider {
    open: Mutex<Vec<String>>,
    loads: AtomicUsize,
    volatile: bool,
}

impl TreeProvider for WindowsProvider {
    fn load_children(&self, _: &str) -> Vec<Item> {
        self.loads.fetch_add(1, Ordering::SeqCst);
        self.open
            .lock()
            .unwrap()
            .iter()
            .map(|w| Item {
                fields: vec![w.clone()],
                property_of: -1,
                ..Default::default()
            })
            .collect()
    }

    fn volatile(&self, _: &str) -> bool {
        self.volatile
    }
}

fn new_windows_state(p: &std::sync::Arc<WindowsProvider>) -> (State, Config, Vec<isize>) {
    let items = vec![Item {
        fields: vec!["windows".into()],
        has_children: true,
        parent_idx: -1,
        property_of: -1,
        ..Default::default()
    }];
    let cfg = Config {
        tiered: true,
        ..Default::default()
    };
    let (mut s, sc) = new_state(items, &cfg);
    s.provider = Some(Provider(p.clone()));
    s.top_mut().tree_cursor = -1;
    (s, cfg, sc)
}

fn enter_windows(s: &mut State, cfg: &Config, sc: &[isize]) -> Vec<String> {
    push_scope(s, 0, cfg, sc);
    let names = tree_visible_items(s)
        .iter()
        .map(|r| r.item(s.top()))
        .filter(|it| it.depth == 1)
        .map(|it| it.fields[0].clone())
        .collect();
    pop_scope(s, cfg, sc);
    names
}

#[test]
fn volatile_folder_reloads_on_every_entry() {
    let p = std::sync::Arc::new(WindowsProvider {
        open: Mutex::new(vec!["Chrome".into(), "Discord".into()]),
        loads: AtomicUsize::new(0),
        volatile: true,
    });
    let (mut s, cfg, sc) = new_windows_state(&p);
    assert_eq!(enter_windows(&mut s, &cfg, &sc).len(), 2);
    *p.open.lock().unwrap() = vec!["Chrome".into(), "Steam".into()];
    let got = enter_windows(&mut s, &cfg, &sc);
    assert_eq!(p.loads.load(Ordering::SeqCst), 2);
    assert_eq!(got, vec!["Chrome".to_string(), "Steam".to_string()]);
    // A closed window's old row is gone from search too.
    for ch in "discord".chars() {
        handle_unified_key(&mut s, Key::Rune, ch, false, &cfg, &sc);
    }
    let ctx = s.top();
    assert!(
        !ctx.filtered
            .iter()
            .any(|m| ctx.all_items[m.idx].fields[0] == "Discord"),
        "search still finds a row from an earlier load"
    );
}

#[test]
fn plain_provider_loads_once() {
    let p = std::sync::Arc::new(WindowsProvider {
        open: Mutex::new(vec!["Chrome".into()]),
        loads: AtomicUsize::new(0),
        volatile: false,
    });
    let (mut s, cfg, sc) = new_windows_state(&p);
    enter_windows(&mut s, &cfg, &sc);
    enter_windows(&mut s, &cfg, &sc);
    assert_eq!(
        p.loads.load(Ordering::SeqCst),
        1,
        "a provider that isn't volatile loaded again"
    );
}

fn scoped_state(folders_only: bool) -> (State, Vec<isize>, Config) {
    let items = load_yaml_from_str(
        "
- name: repos
  children:
    - name: fzt
      children:
        - name: core
          children:
            - name: deep
    - name: fzt-picker
      children:
        - name: windows
- name: games
  children:
    - name: spire
",
    )
    .unwrap();
    let cfg = Config {
        tiered: true,
        scoped_view: true,
        folders_only,
        ..Default::default()
    };
    let (mut s, sc) = new_state(items, &cfg);
    rest_cursor(&mut s, &cfg);
    (s, sc, cfg)
}

#[test]
fn enter_folder_opens_inside_and_backs_out_to_root() {
    for scoped in [false, true] {
        let (mut s, sc, mut cfg) = scoped_state(false);
        s.scoped_view = scoped;
        cfg.scoped_view = scoped;
        assert!(
            enter_folder(&mut s, &["repos".into(), "fzt".into()], &cfg, &sc),
            "scoped={scoped}"
        );
        assert_eq!(s.top().scope.len(), 3, "scoped={scoped}");
        for ch in "games".chars() {
            handle_unified_key(&mut s, Key::Rune, ch, false, &cfg, &sc);
        }
        let ctx = s.top();
        assert!(
            !ctx.filtered
                .iter()
                .any(|m| ctx.all_items[m.idx].fields[0] == "games"),
            "scoped={scoped}: search inside repos/fzt reached the root's games"
        );
        // Escape unwinds one layer per press (the query, then each folder),
        // so the root comes before the menu would close.
        for _ in 0..6 {
            if s.top().scope.len() <= 1 {
                break;
            }
            handle_unified_key(&mut s, Key::Escape, '\0', false, &cfg, &sc);
        }
        assert!(
            s.top().scope.len() == 1 && !s.cancelled,
            "scoped={scoped}: not back at the root, still open"
        );
        handle_unified_key(&mut s, Key::Escape, '\0', false, &cfg, &sc);
        assert!(
            s.cancelled,
            "scoped={scoped}: Escape at the root didn't close the menu"
        );
    }
}

#[test]
fn enter_folder_missing_leaves_the_root() {
    for path in [
        &["tmux"][..],
        &["repos", "nope"][..],
        &["repos", "fzt", "core", "deep"][..],
    ] {
        let (mut s, sc, cfg) = scoped_state(false);
        let path: Vec<String> = path.iter().map(|p| p.to_string()).collect();
        assert!(
            !enter_folder(&mut s, &path, &cfg, &sc),
            "{path:?} reported found"
        );
        assert_eq!(s.top().scope.len(), 1, "{path:?}");
    }
}

/// With FZT_DIRS_FILE naming a listing the Go fzt wrote (its DirProvider
/// over real folders, and the drive roots, as rows of `dir`/`file` and the
/// fields), lists the same folders here and fails on any difference: how
/// the two were compared side by side on a real disk.
#[test]
fn real_folders_named_by_fzt_dirs_file() {
    let Ok(path) = std::env::var("FZT_DIRS_FILE") else {
        return;
    };
    #[derive(serde::Deserialize)]
    struct Listing {
        dir: String,
        rows: Option<Vec<Vec<String>>>,
    }
    let text = std::fs::read_to_string(&path).unwrap();
    let listings: Vec<Listing> = serde_json::from_str(&text).unwrap();
    let p = DirProvider::new();
    let (mut rows, mut differ) = (0, Vec::new());
    for l in &listings {
        let got: Vec<Vec<String>> = if l.dir == "<roots>" {
            list_drive_roots().into_iter().map(|it| it.fields).collect()
        } else {
            p.load_children(&l.dir)
                .into_iter()
                .map(|it| {
                    let mut row = vec![if it.has_children { "dir" } else { "file" }.to_string()];
                    row.extend(it.fields);
                    row
                })
                .collect()
        };
        let want = l.rows.clone().unwrap_or_default();
        rows += want.len();
        if got != want {
            differ.push(format!("{}: Rust {got:?}\n  Go {want:?}", l.dir));
        }
    }
    eprintln!("{} folders, {rows} rows compared", listings.len());
    assert!(differ.is_empty(), "{}", differ.join("\n"));
}

/// A pick returns what the item stands for when it says, with no columns
/// chosen (Go: FormatOutput), so a file picker answers a full path.
#[test]
fn a_pick_returns_the_items_original() {
    let item = Item {
        fields: vec!["notes.txt".into(), "described".into()],
        original: r"C:\Users\nelson\notes.txt".into(),
        ..Default::default()
    };
    let cfg = Config::default();
    assert_eq!(
        fzt::input::format_output(&item, &cfg),
        r"C:\Users\nelson\notes.txt"
    );
    let plain = Item {
        original: String::new(),
        ..item.clone()
    };
    assert_eq!(
        fzt::input::format_output(&plain, &cfg),
        "notes.txt\tdescribed"
    );
    let cols = Config {
        accept_nth: vec![1],
        ..Default::default()
    };
    assert_eq!(fzt::input::format_output(&item, &cols), "notes.txt");
}
