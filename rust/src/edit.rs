//! The item editor (Go: core/tree.go's AddItemAfter, AddChildTo, DeleteItem,
//! CanDelete and SerializeTree, core/input.go's handleRenameKey, and
//! fzt-terminal's handleShiftEnter and cleanupInspect in tui/tui.go): the
//! `:` palette's edit commands put the menu in a mode, Shift+Enter acts on
//! the row under the cursor, and a rename or a property edit types into the
//! search box until Enter or Escape. [`serialize_tree`] is the menu as the
//! menu service stores it, for the palette's save.

use serde::Serialize;

use crate::input::Key;
use crate::state::{Item, ItemAction, State, TreeContext, tree_visible_items};

/// Appends `new_item` as the sibling after the row at `cursor_idx` and
/// returns its index, or -1 when there is no such row.
pub fn add_item_after(ctx: &mut TreeContext, cursor_idx: isize, mut new_item: Item) -> isize {
    if cursor_idx < 0 || cursor_idx as usize >= ctx.all_items.len() {
        return -1;
    }
    let cursor = &ctx.all_items[cursor_idx as usize];
    let parent = cursor.parent_idx;
    new_item.parent_idx = parent;
    new_item.depth = cursor.depth;
    let new_idx = ctx.all_items.len();
    ctx.all_items.push(new_item);
    if parent >= 0 {
        let children = &mut ctx.all_items[parent as usize].children;
        let at = children
            .iter()
            .position(|&c| c == cursor_idx as usize)
            .map_or(children.len(), |i| i + 1);
        children.insert(at, new_idx);
    }
    new_idx as isize
}

/// Appends `new_item` as the first child of the row at `parent_idx` and
/// returns its index, or -1 when there is no such row.
pub fn add_child_to(ctx: &mut TreeContext, parent_idx: isize, mut new_item: Item) -> isize {
    if parent_idx < 0 || parent_idx as usize >= ctx.all_items.len() {
        return -1;
    }
    let p = parent_idx as usize;
    new_item.parent_idx = parent_idx;
    new_item.depth = ctx.all_items[p].depth + 1;
    let new_idx = ctx.all_items.len();
    ctx.all_items.push(new_item);
    ctx.all_items[p].children.insert(0, new_idx);
    ctx.all_items[p].has_children = true;
    new_idx as isize
}

/// Hides a row and everything under it and takes it out of its parent.
pub fn delete_item(ctx: &mut TreeContext, idx: isize) {
    if idx < 0 || idx as usize >= ctx.all_items.len() {
        return;
    }
    fn hide(all: &mut [Item], i: usize) {
        all[i].hidden = true;
        for c in all[i].children.clone() {
            hide(all, c);
        }
    }
    hide(&mut ctx.all_items, idx as usize);
    let parent = ctx.all_items[idx as usize].parent_idx;
    if parent >= 0 {
        let p = &mut ctx.all_items[parent as usize];
        if let Some(i) = p.children.iter().position(|&c| c == idx as usize) {
            p.children.remove(i);
        }
        if p.children.is_empty() {
            p.has_children = false;
        }
    }
}

/// Whether a row can be deleted: not while you are inside it.
pub fn can_delete(s: &State, idx: isize) -> bool {
    !s.top().scope.iter().any(|l| l.parent_idx == idx)
}

/// A menu row as the menu service stores it (Go: SerializeTree's map, whose
/// keys encoding/json writes in this order).
#[derive(Clone, Debug, Default, PartialEq, Serialize)]
pub struct MenuEntry {
    #[serde(skip_serializing_if = "Option::is_none")]
    pub action: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub children: Option<Vec<MenuEntry>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub description: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub hidden: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub input: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub quick: Option<bool>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub tags: Option<Vec<String>>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub url: Option<String>,
}

/// The menu as nested entries, leaving out property rows and injected rows
/// (the `:` palette), so a save never writes them back.
pub fn serialize_tree(ctx: &TreeContext) -> Vec<MenuEntry> {
    fn entry(ctx: &TreeContext, idx: usize) -> Option<MenuEntry> {
        let item = &ctx.all_items[idx];
        if item.is_property || item.injected {
            return None;
        }
        let mut m = MenuEntry {
            name: item.fields.first().cloned(),
            description: item.fields.get(1).filter(|d| !d.is_empty()).cloned(),
            hidden: item.hidden.then_some(true),
            quick: item.quick.then_some(true),
            input: (!item.input.is_empty()).then(|| item.input.clone()),
            tags: item.tags.clone().filter(|t| !t.is_empty()),
            ..Default::default()
        };
        if let Some(a) = &item.action {
            if a.kind == "url" {
                m.url = Some(a.target.clone());
            } else if !a.target.is_empty() {
                m.action = Some(a.target.clone());
            }
        }
        let children: Vec<MenuEntry> = item
            .children
            .iter()
            .filter_map(|&c| entry(ctx, c))
            .collect();
        if !children.is_empty() {
            m.children = Some(children);
        }
        Some(m)
    }
    ctx.all_items
        .iter()
        .enumerate()
        .filter(|(_, it)| it.depth == 0 && !it.is_property && !it.injected)
        .filter_map(|(i, _)| entry(ctx, i))
        .collect()
}

/// Reads a `quick` property typed into the editor (Go: ParseQuick).
pub fn parse_quick(v: &str) -> Option<bool> {
    match v.trim().to_lowercase().as_str() {
        "true" | "yes" | "1" => Some(true),
        "false" | "no" | "0" | "" => Some(false),
        _ => None,
    }
}

/// How the editor shows a `quick` property (Go: FormatQuick).
pub fn format_quick(q: bool) -> &'static str {
    if q { "true" } else { "false" }
}

/// Tags typed or stored as one string, separated by spaces or commas,
/// repeats dropped (Go: ParseTags).
pub fn parse_tags(s: &str) -> Vec<String> {
    let mut tags: Vec<String> = Vec::new();
    for t in s.split(|c: char| c == ',' || c.is_whitespace()) {
        if !t.is_empty() && !tags.iter().any(|x| x == t) {
            tags.push(t.to_string());
        }
    }
    tags
}

/// How the editor shows tags: space separated (Go: FormatTags).
pub fn format_tags(tags: &[String]) -> String {
    tags.join(" ")
}

/// A key while renaming a row or editing a property (Go: handleRenameKey):
/// Enter writes the text back, Escape puts the old text back, the rest edit
/// the text.
pub fn handle_rename_key(s: &mut State, key: Key, ch: char) -> String {
    match key {
        Key::Enter => {
            let target = s.edit_target_idx;
            let mut new_val: String = s.edit_buffer.iter().collect();
            let mut dirty = false;
            let mut refused = false;
            {
                let ctx = s.top_mut();
                if target >= 0 && (target as usize) < ctx.all_items.len() {
                    let t = target as usize;
                    let (is_prop, of, key) = {
                        let it = &ctx.all_items[t];
                        (it.is_property, it.property_of, it.property_key.clone())
                    };
                    if is_prop && of >= 0 && (of as usize) < ctx.all_items.len() {
                        let parent = &mut ctx.all_items[of as usize];
                        match key.as_str() {
                            "name" => {
                                if let Some(f) = parent.fields.first_mut() {
                                    *f = new_val.clone();
                                }
                            }
                            "description" => {
                                while parent.fields.len() < 2 {
                                    parent.fields.push(String::new());
                                }
                                parent.fields[1] = new_val.clone();
                            }
                            "url" => {
                                parent.action = Some(ItemAction {
                                    kind: "url".into(),
                                    target: new_val.clone(),
                                })
                            }
                            "action" => match parent.action.as_mut() {
                                Some(a) => a.target = new_val.clone(),
                                None => {
                                    parent.action = Some(ItemAction {
                                        kind: "command".into(),
                                        target: new_val.clone(),
                                    })
                                }
                            },
                            "quick" => match parse_quick(&new_val) {
                                Some(q) => {
                                    parent.quick = q;
                                    new_val = format_quick(q).into();
                                }
                                None => refused = true,
                            },
                            "input" => parent.input = new_val.clone(),
                            "tags" => {
                                let tags = parse_tags(&new_val);
                                new_val = format_tags(&tags);
                                parent.tags = Some(tags);
                            }
                            _ => {}
                        }
                        if !refused {
                            let it = &mut ctx.all_items[t];
                            while it.fields.len() < 2 {
                                it.fields.push(String::new());
                            }
                            it.fields[1] = new_val;
                            dirty = true;
                        }
                    } else if !new_val.is_empty() {
                        ctx.all_items[t].fields[0] = new_val;
                        dirty = true;
                    }
                }
            }
            if refused {
                s.set_title("quick is true or false", 2);
                return String::new();
            }
            if dirty {
                s.dirty = true;
            }
            s.edit_mode.clear();
            s.edit_buffer.clear();
            s.clear_title();
        }
        Key::Escape => {
            let target = s.edit_target_idx;
            let orig = s.edit_orig_name.clone();
            let ctx = s.top_mut();
            if target >= 0 && (target as usize) < ctx.all_items.len() {
                let it = &mut ctx.all_items[target as usize];
                if it.is_property {
                    while it.fields.len() < 2 {
                        it.fields.push(String::new());
                    }
                    it.fields[1] = orig;
                } else if !orig.is_empty() {
                    it.fields[0] = orig;
                }
            }
            s.edit_mode.clear();
            s.edit_buffer.clear();
            s.clear_title();
        }
        Key::Backspace => {
            s.edit_buffer.pop();
        }
        Key::CtrlU => s.edit_buffer.clear(),
        Key::Rune => s.edit_buffer.push(ch),
        _ => {}
    }
    String::new()
}

/// Starts a rename of the row at `idx`, its text `text`.
fn start_rename(s: &mut State, idx: isize, text: &str, title: &str) {
    s.edit_mode = "rename".into();
    s.edit_target_idx = idx;
    s.edit_orig_name = text.into();
    s.edit_buffer = text.chars().collect();
    s.set_title(title, 0);
}

/// Shift+Enter in one of the editor's modes, on the row under the cursor
/// (Go: handleShiftEnter): a property row is edited; otherwise the mode's
/// action (add after, add a folder, delete, inspect) is done there.
pub fn handle_shift_enter(s: &mut State) -> String {
    let visible = tree_visible_items(s);
    let cursor = s.top().tree_cursor;
    if cursor < 0 || cursor as usize >= visible.len() {
        return String::new();
    }
    let row_idx = visible[cursor as usize].idx as isize;
    let item = s.top().all_items[row_idx as usize].clone();

    if item.is_property && item.property_of >= 0 {
        let val = item.fields.get(1).cloned().unwrap_or_default();
        start_rename(
            s,
            row_idx,
            &val,
            &format!("edit {}, Enter to confirm", item.property_key),
        );
        return String::new();
    }

    match s.edit_mode.as_str() {
        "add-after" => {
            let new = Item {
                fields: vec!["new-item".into()],
                ..Default::default()
            };
            let idx = add_item_after(s.top_mut(), row_idx, new);
            if idx >= 0 {
                start_rename(s, idx, "new-item", "type name, Enter to confirm");
            }
        }
        "add-folder" => {
            let folder = Item {
                fields: vec!["new-folder".into()],
                has_children: true,
                ..Default::default()
            };
            let idx = add_item_after(s.top_mut(), row_idx, folder);
            if idx >= 0 {
                let child = Item {
                    fields: vec!["new-item".into()],
                    ..Default::default()
                };
                add_child_to(s.top_mut(), idx, child);
                start_rename(s, idx, "new-folder", "type folder name, Enter to confirm");
            }
        }
        "delete" => {
            if !can_delete(s, row_idx) {
                s.set_title("cannot delete: item is in active scope", 2);
                return String::new();
            }
            let name = item.name().to_string();
            delete_item(s.top_mut(), row_idx);
            s.dirty = true;
            s.edit_mode.clear();
            s.set_title(&format!("deleted: {name}"), 1);
        }
        "inspect" => {
            cleanup_inspect(s);
            s.inspect_target = Some(row_idx as usize);
            let name = item.name().to_string();
            let desc = item.fields.get(1).cloned().unwrap_or_default();
            let mut props: Vec<(&str, String)> = vec![("name", name.clone())];
            if !desc.is_empty() {
                props.push(("description", desc));
            }
            if let Some(a) = &item.action {
                if a.kind == "url" {
                    props.push(("url", a.target.clone()));
                } else if !a.target.is_empty() {
                    props.push(("action", a.target.clone()));
                    props.push(("quick", format_quick(item.quick).into()));
                    props.push(("input", item.input.clone()));
                }
            }
            props.push((
                "tags",
                format_tags(item.tags.as_deref().unwrap_or_default()),
            ));
            let ctx = s.top_mut();
            let mut idxs = Vec::new();
            for (key, val) in props {
                idxs.push(ctx.all_items.len());
                ctx.all_items.push(Item {
                    fields: vec![key.into(), val],
                    depth: item.depth + 1,
                    parent_idx: row_idx,
                    is_property: true,
                    property_of: row_idx,
                    property_key: key.into(),
                    ..Default::default()
                });
            }
            let target = &mut ctx.all_items[row_idx as usize];
            let mut children = idxs.clone();
            children.extend(target.children.iter().copied());
            target.children = children;
            target.has_children = true;
            ctx.tree_expanded.insert(row_idx as usize, true);
            s.inspect_item_idxs = idxs;
            s.edit_mode.clear();
            s.set_title(&format!("inspecting: {name}"), 0);
        }
        _ => {}
    }
    String::new()
}

/// Takes the inspected row's property rows out of the tree (Go:
/// cleanupInspect).
pub fn cleanup_inspect(s: &mut State) {
    let Some(target) = s.inspect_target else {
        return;
    };
    if s.inspect_item_idxs.is_empty() {
        return;
    }
    let props = std::mem::take(&mut s.inspect_item_idxs);
    let ctx = s.top_mut();
    if target < ctx.all_items.len() {
        let parent = &mut ctx.all_items[target];
        parent.children.retain(|c| !props.contains(c));
        if parent.children.is_empty() {
            parent.has_children = false;
        }
    }
    for &i in &props {
        if i < ctx.all_items.len() {
            ctx.all_items[i].hidden = true;
        }
    }
    s.inspect_target = None;
}
