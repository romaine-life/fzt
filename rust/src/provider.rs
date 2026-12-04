//! Folders loaded when they are entered, from the filesystem or anywhere
//! else (Go: core/provider.go, core/drives_*.go, core/expand_path.go and
//! the provider half of core/tree.go): the [`TreeProvider`] a state holds,
//! the [`DirProvider`] over the filesystem, the drive roots, an item's full
//! path, and opening a menu at a path ([`expand_to_path`]) or a folder by
//! name ([`enter_folder`]).

use std::collections::HashSet;
use std::fmt;
use std::sync::Arc;

use crate::gostr::equal_fold;
use crate::state::{
    Config, Item, State, TreeContext, filter_items, push_scope, root_items_of,
    sync_tree_cursor_to_top_match, tree_visible_items, update_query_expansion,
};

/// Loads a folder's children on demand (Go: core.TreeProvider and
/// core.VolatileProvider).
pub trait TreeProvider: Send + Sync {
    /// The rows of the folder at `parent_path` (its names from the root,
    /// joined as [`item_full_path`] joins them), with `fields` and
    /// `has_children` set; the caller sets depth and parent.
    fn load_children(&self, parent_path: &str) -> Vec<Item>;

    /// Whether the folder describes live state that goes stale (the open
    /// windows): such a folder is read again every time it is entered.
    fn volatile(&self, _parent_path: &str) -> bool {
        false
    }

    /// The folders, by path, a search from above them finds before anyone
    /// opens them: the open windows, so typing a program's name at the top of
    /// a menu finds its window. A menu loads them in the background as a
    /// search starts and hands the rows to [`fill_folder`], so they are never
    /// older than the search (Go: core.SearchedProvider, FT-19).
    fn searched_folders(&self) -> Vec<String> {
        Vec::new()
    }
}

/// A provider as a state or config holds it.
#[derive(Clone)]
pub struct Provider(pub Arc<dyn TreeProvider>);

impl Provider {
    pub fn new(p: impl TreeProvider + 'static) -> Provider {
        Provider(Arc::new(p))
    }
}

impl fmt::Debug for Provider {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("Provider")
    }
}

impl std::ops::Deref for Provider {
    type Target = dyn TreeProvider;
    fn deref(&self) -> &Self::Target {
        &*self.0
    }
}

/// The filesystem's folders (Go: core.DirProvider).
#[derive(Clone, Debug)]
pub struct DirProvider {
    /// Names never listed (".git", "node_modules").
    pub exclude_dirs: HashSet<String>,
}

impl Default for DirProvider {
    fn default() -> Self {
        DirProvider::new()
    }
}

impl DirProvider {
    /// A DirProvider leaving out what no one picks: `.git`, `node_modules`,
    /// the Recycle Bin and System Volume Information (Go: NewDirProvider).
    pub fn new() -> DirProvider {
        DirProvider {
            exclude_dirs: [
                ".git",
                "node_modules",
                "$Recycle.Bin",
                "System Volume Information",
            ]
            .into_iter()
            .map(String::from)
            .collect(),
        }
    }
}

impl TreeProvider for DirProvider {
    /// The folder's entries, folders then files, each by name; a file's
    /// second field is its full path. A link or junction counts as what it
    /// leads to, so a folder reached through one can be entered. An
    /// unreadable folder has no entries.
    fn load_children(&self, parent_path: &str) -> Vec<Item> {
        let Ok(entries) = std::fs::read_dir(parent_path) else {
            return Vec::new();
        };
        let (mut dirs, mut files) = (Vec::new(), Vec::new());
        for entry in entries {
            // Go's os.ReadDir stops at the first entry it can't read and
            // returns what it read before it.
            let Ok(entry) = entry else { break };
            let name = entry.file_name().to_string_lossy().into_owned();
            if self.exclude_dirs.contains(&name) {
                continue;
            }
            let full = gopath::join(&[parent_path, &name]);
            let mut is_dir = false;
            if let Ok(ft) = entry.file_type() {
                is_dir = ft.is_dir();
                // Go stats a link, a junction or any other irregular entry
                // (Type() & (ModeSymlink|ModeIrregular)).
                if !is_dir
                    && !ft.is_file()
                    && let Ok(m) = std::fs::metadata(&full)
                {
                    is_dir = m.is_dir();
                }
            }
            let mut item = Item {
                fields: vec![name],
                has_children: is_dir,
                parent_idx: -1,
                ..Default::default()
            };
            if is_dir {
                dirs.push(item);
            } else {
                item.fields.push(full);
                files.push(item);
            }
        }
        dirs.sort_by(|a, b| a.fields[0].cmp(&b.fields[0]));
        files.sort_by(|a, b| a.fields[0].cmp(&b.fields[0]));
        dirs.extend(files);
        dirs
    }
}

/// The filesystem's roots as top rows: each drive letter that answers
/// (`C:`, `D:`) on Windows, `/` elsewhere (Go: ListDriveRoots).
pub fn list_drive_roots() -> Vec<Item> {
    let root = |name: String| Item {
        fields: vec![name],
        has_children: true,
        parent_idx: -1,
        ..Default::default()
    };
    if cfg!(windows) {
        ('A'..='Z')
            .filter(|d| std::fs::metadata(format!("{d}:\\")).is_ok())
            .map(|d| root(format!("{d}:")))
            .collect()
    } else {
        vec![root("/".into())]
    }
}

/// An item's path: its ancestors' names and its own, joined as Go's
/// filepath.Join joins them, a bare drive (`D:`) gaining its separator (Go:
/// ItemFullPath). "" for no item.
pub fn item_full_path(ctx: &TreeContext, idx: isize) -> String {
    let mut parts: Vec<String> = Vec::new();
    let mut i = idx;
    while i >= 0 && (i as usize) < ctx.all_items.len() {
        let item = &ctx.all_items[i as usize];
        if let Some(n) = item.fields.first() {
            parts.push(n.clone());
        }
        i = item.parent_idx;
    }
    if parts.is_empty() {
        return String::new();
    }
    parts.reverse();
    if parts[0].len() == 2 && parts[0].as_bytes()[1] == b':' {
        parts[0].push(gopath::SEPARATOR);
    }
    let refs: Vec<&str> = parts.iter().map(String::as_str).collect();
    gopath::join(&refs)
}

/// Adds loaded rows as the children of `parent` (Go: SpliceChildren).
pub fn splice_children(ctx: &mut TreeContext, parent: usize, mut new_items: Vec<Item>) {
    let depth = ctx.all_items[parent].depth;
    let base = ctx.all_items.len();
    for (i, it) in new_items.iter_mut().enumerate() {
        it.parent_idx = parent as isize;
        it.depth = depth + 1;
        ctx.all_items[parent].children.push(base + i);
    }
    ctx.all_items.extend(new_items);
}

/// Takes a row and everything under it out of the tree (Go: dropTree).
fn drop_tree(ctx: &mut TreeContext, idx: usize) {
    ctx.all_items[idx].dropped = true;
    let children = ctx.all_items[idx].children.clone();
    for c in children {
        drop_tree(ctx, c);
    }
}

/// Gives the folder at `path` (as [`item_full_path`] builds it, in the
/// menu's own tree) rows a provider loaded while no one had it open
/// ([`TreeProvider::searched_folders`]), in place of any it had, so a search
/// from above it finds them. The search on screen runs again: in search mode
/// the cursor follows the top match, as after a key; in normal mode it stays
/// on its row.
///
/// A folder the person is in, or whose row holds the normal-mode cursor,
/// keeps its rows, since they are what is on screen, and so does a path the
/// menu has no folder at: false then (Go: FillFolder).
pub fn fill_folder(
    s: &mut State,
    path: &str,
    rows: Vec<Item>,
    cfg: &Config,
    search_cols: &[isize],
) -> bool {
    let Some(idx) = folder_at(&s.contexts[0], path) else {
        return false;
    };
    let ctx = &s.contexts[0];
    if ctx
        .scope
        .iter()
        .any(|l| l.parent_idx >= 0 && is_under(&ctx.all_items, l.parent_idx, idx))
    {
        return false;
    }
    let top = s.contexts.len() == 1;
    let mut cursor: Option<usize> = None;
    if top && s.contexts[0].nav_mode {
        let visible = tree_visible_items(s);
        let tc = s.contexts[0].tree_cursor;
        if tc >= 0 && (tc as usize) < visible.len() {
            let c = visible[tc as usize].idx;
            if c != idx && is_under(&s.contexts[0].all_items, c as isize, idx) {
                return false;
            }
            cursor = Some(c);
        }
    }

    let ctx = &mut s.contexts[0];
    let children = std::mem::take(&mut ctx.all_items[idx].children);
    for c in children {
        drop_tree(ctx, c);
    }
    splice_children(ctx, idx, rows);

    if !top || ctx.query.is_empty() {
        return true;
    }
    filter_items(s, cfg, search_cols);
    let Some(c) = cursor else {
        update_query_expansion(s);
        sync_tree_cursor_to_top_match(s);
        return true;
    };
    if let Some(vi) = tree_visible_items(s).iter().position(|r| r.idx == c) {
        s.contexts[0].tree_cursor = vi as isize;
    }
    true
}

/// The row at `path` that holds rows (Go: folderAt).
fn folder_at(ctx: &TreeContext, path: &str) -> Option<usize> {
    (0..ctx.all_items.len()).find(|&i| {
        let item = &ctx.all_items[i];
        item.has_children && !item.dropped && item_full_path(ctx, i as isize) == path
    })
}

/// Whether the row at `idx` is the row at `ancestor` or under it (Go: isUnder).
fn is_under(all: &[Item], mut idx: isize, ancestor: usize) -> bool {
    while idx >= 0 && (idx as usize) < all.len() {
        if idx as usize == ancestor {
            return true;
        }
        idx = all[idx as usize].parent_idx;
    }
    false
}

/// What entering a folder loads first (Go: PushScope's provider half): a
/// volatile folder drops what it showed last time, and a folder with no
/// rows yet asks the provider for them.
pub(crate) fn load_on_entry(s: &mut State, idx: usize) {
    let Some(p) = s.provider.clone() else { return };
    let ctx = s.top_mut();
    if p.volatile(&item_full_path(ctx, idx as isize)) {
        let children = std::mem::take(&mut ctx.all_items[idx].children);
        for c in children {
            drop_tree(ctx, c);
        }
    }
    if ctx.all_items[idx].children.is_empty() {
        let rows = p.load_children(&item_full_path(ctx, idx as isize));
        splice_children(ctx, idx, rows);
    }
}

/// A path's parts, its root first: `D:\repos\x` is `D:`, `repos`, `x`;
/// `/home/u` is `/`, `home`, `u` (Go: splitPath). [`split_path_os`] is the
/// same for either system.
pub fn split_path(p: &str) -> Vec<String> {
    split_path_os(p, cfg!(windows))
}

#[doc(hidden)]
pub fn split_path_os(p: &str, windows: bool) -> Vec<String> {
    let sep = if windows { '\\' } else { '/' };
    let mut parts: Vec<String> = Vec::new();
    let mut p = p.to_string();
    loop {
        let (dir, file) = if windows {
            gopath::windows::split(&p)
        } else {
            gopath::unix::split(&p)
        };
        let (dir, file) = (dir.to_string(), file.to_string());
        if !file.is_empty() {
            parts.insert(0, file);
        }
        if dir == p {
            let d = dir.trim_end_matches(sep);
            if !d.is_empty() {
                parts.insert(0, d.to_string());
            } else if !windows {
                parts.insert(0, "/".into());
            }
            break;
        }
        p = dir.trim_end_matches(sep).to_string();
    }
    parts
}

/// The child of `parent` (-1: a top row) named `name`, any case (Go:
/// findChild).
fn find_child(all: &[Item], parent: isize, name: &str) -> isize {
    if parent < 0 {
        return all
            .iter()
            .position(|it| {
                it.depth == 0
                    && !it.fields.is_empty()
                    && equal_fold(it.fields[0].as_bytes(), name.as_bytes())
            })
            .map_or(-1, |i| i as isize);
    }
    for &c in &all[parent as usize].children {
        if c < all.len()
            && !all[c].fields.is_empty()
            && equal_fold(all[c].fields[0].as_bytes(), name.as_bytes())
        {
            return c as isize;
        }
    }
    -1
}

/// Opens the menu along a filesystem path, loading each folder on the way,
/// so it starts inside the target (Go: ExpandToPath). In a scoped view each
/// folder is entered; otherwise each is opened in place. When a folder on
/// the way isn't there, it stops at the last one found, says `no folder
/// <path>` in the title until the next key or click, and answers false.
pub fn expand_to_path(s: &mut State, target: &str, cfg: &Config, search_cols: &[isize]) -> bool {
    let target = gopath::clean(target);
    let segments = split_path(&target);
    if segments.is_empty() {
        return true;
    }
    let unreached = |s: &mut State| {
        s.set_notice(&format!("no folder {target}"), 2);
        false
    };
    if s.scoped_view {
        let mut parent = -1;
        for seg in &segments {
            let child = find_child(&s.top().all_items, parent, seg);
            if child < 0 {
                return unreached(s);
            }
            push_scope(s, child as usize, cfg, search_cols);
            parent = child;
        }
        return true;
    }
    let mut parent = -1;
    for seg in &segments {
        let child = find_child(&s.top().all_items, parent, seg);
        if child < 0 {
            let ctx = s.top_mut();
            ctx.items = root_items_of(&ctx.all_items);
            return unreached(s);
        }
        let child = child as usize;
        if s.top().all_items[child].children.is_empty()
            && let Some(p) = s.provider.clone()
        {
            let ctx = s.top_mut();
            let rows = p.load_children(&item_full_path(ctx, child as isize));
            splice_children(ctx, child, rows);
        }
        s.top_mut().tree_expanded.insert(child, true);
        parent = child as isize;
    }
    let ctx = s.top_mut();
    ctx.items = root_items_of(&ctx.all_items);
    true
}

/// Enters the folder at `path` (names from the root, any case) one level
/// at a time, as the user would. False, with the menu left at the root,
/// when the whole path isn't there (Go: EnterFolder).
pub fn enter_folder(s: &mut State, path: &[String], cfg: &Config, search_cols: &[isize]) -> bool {
    let mut idxs = Vec::new();
    let mut parent = -1;
    for name in path {
        let all = &s.top().all_items;
        let child = find_child(all, parent, name);
        if child < 0 || !all[child as usize].has_children {
            return false;
        }
        idxs.push(child as usize);
        parent = child;
    }
    for &i in &idxs {
        push_scope(s, i, cfg, search_cols);
    }
    !idxs.is_empty()
}

/// Opens a new menu where its config says it starts: inside `focused_dir`
/// through the provider, then inside `start_folder`, saying in the title
/// when that isn't there (Go: fzt-terminal's enterConfiguredFolder).
pub fn enter_configured_folder(s: &mut State, cfg: &Config, search_cols: &[isize]) {
    if !cfg.focused_dir.is_empty() && s.provider.is_some() {
        expand_to_path(s, &cfg.focused_dir, cfg, search_cols);
    }
    if cfg.start_folder.is_empty() {
        return;
    }
    if !enter_folder(s, &cfg.start_folder, cfg, search_cols) {
        s.set_title(
            &format!("no folder {} in this menu", cfg.start_folder.join("/")),
            2,
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn split_path_both() {
        for (p, want) in [
            (
                "D:\\repos\\my-homepage",
                &["D:", "repos", "my-homepage"][..],
            ),
            ("D:\\", &["D:"][..]),
            ("D:", &["D:"][..]),
            ("repos\\x", &["repos", "x"][..]),
            ("\\\\host\\share\\a", &["\\\\host\\share", "a"][..]),
        ] {
            assert_eq!(split_path_os(p, true), want, "{p}");
        }
        for (p, want) in [
            ("/home/user", &["/", "home", "user"][..]),
            ("/", &["/"][..]),
            ("a/b", &["/", "a", "b"][..]),
        ] {
            assert_eq!(split_path_os(p, false), want, "{p}");
        }
    }
}
