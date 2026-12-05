//! The `:` palette (Go: fzt-frontend's command.go and tagmode.go): the
//! folder of the app's own commands and fzt's, and what fzt's do.

use crate::state::{Item, ItemAction, State, root_items_of};

const UNBUILT: &str = "ERROR: use go run ./build";

fn cmd_action(target: &str) -> Option<ItemAction> {
    (!target.is_empty()).then(|| ItemAction {
        kind: "command".into(),
        target: target.into(),
    })
}

fn tag_mode_desc(on: bool) -> &'static str {
    if on {
        "Search by tag: on"
    } else {
        "Search by tag: off"
    }
}

/// fzt's own commands, after `version`: (name, description, action).
fn core_commands(tag_mode: bool) -> Vec<(String, String, String)> {
    vec![
        (
            "updatetimer".into(),
            "Show time to next sync check".into(),
            "updatetimer".into(),
        ),
        (
            "validate".into(),
            "Validate auth token".into(),
            "validate".into(),
        ),
        ("tags".into(), tag_mode_desc(tag_mode).into(), "tags".into()),
    ]
}

fn row(name: &str, desc: &str, depth: isize, parent: usize, action: &str) -> Item {
    Item {
        fields: vec![name.to_string(), desc.to_string()],
        depth,
        parent_idx: parent as isize,
        action: cmd_action(action),
        property_of: -1,
        ..Default::default()
    }
}

/// Adds the `:` folder to the menu: the app's commands first (with its
/// version and `whoami`), fzt's own in a `:` folder inside it. Without an
/// app name, fzt's own are the first level.
pub fn inject_command_folder(s: &mut State, core_version: &str) {
    strip_client_palette(s);
    let core_ver = if core_version.is_empty() || core_version == "dev" {
        UNBUILT
    } else {
        core_version
    };
    s.version_registry.clear();
    let has_frontend = !s.frontend_name.is_empty();
    if has_frontend {
        let fe = if s.frontend_version.is_empty() || s.frontend_version == "UNSET" {
            UNBUILT.to_string()
        } else {
            s.frontend_version.clone()
        };
        s.version_registry.push(format!("{} {fe}", s.frontend_name));
    }
    s.version_registry.push(format!("fzt {core_ver}"));

    let base = s.top().all_items.len();
    let mut items = if has_frontend {
        two_level_tree(s, base)
    } else {
        core_level_tree(s, base)
    };
    if s.hide_palette {
        return;
    }
    for it in &mut items {
        it.injected = true;
        it.palette = true;
    }
    let ctx = s.top_mut();
    ctx.all_items.extend(items);
    ctx.items = root_items_of(&ctx.all_items);
}

/// Drops a top-level hidden `:` folder a menu carried in, renumbering the rest.
fn strip_client_palette(s: &mut State) {
    let ctx = s.top_mut();
    let mut removed = std::collections::HashSet::new();
    fn collect(all: &[Item], idx: usize, out: &mut std::collections::HashSet<usize>) {
        out.insert(idx);
        for &c in &all[idx].children {
            collect(all, c, out);
        }
    }
    for (i, item) in ctx.all_items.iter().enumerate() {
        if item.depth == 0 && item.hidden && item.name() == ":" && !item.fields.is_empty() {
            collect(&ctx.all_items, i, &mut removed);
        }
    }
    if removed.is_empty() {
        return;
    }
    let mut old_to_new = vec![-1isize; ctx.all_items.len()];
    let mut kept = Vec::new();
    for (i, item) in ctx.all_items.iter().enumerate() {
        if !removed.contains(&i) {
            old_to_new[i] = kept.len() as isize;
            kept.push(item.clone());
        }
    }
    for item in &mut kept {
        if item.parent_idx >= 0 {
            item.parent_idx = old_to_new[item.parent_idx as usize];
        }
        item.children = item
            .children
            .iter()
            .filter_map(|&c| {
                let n = old_to_new[c];
                (n >= 0).then_some(n as usize)
            })
            .collect();
    }
    ctx.items = root_items_of(&kept);
    ctx.all_items = kept;
}

fn core_level_tree(s: &State, ctl: usize) -> Vec<Item> {
    let mut idx = ctl + 1;
    let mut children = vec![idx];
    idx += 1;
    let version = s.version_registry.first().cloned().unwrap_or_default();
    let mut items = vec![row("version", &version, 1, ctl, "version")];
    for (name, desc, action) in core_commands(s.tag_mode) {
        children.push(idx);
        idx += 1;
        items.push(row(&name, &desc, 1, ctl, &action));
    }
    let folder = Item {
        fields: vec![":".into(), "commands".into()],
        has_children: true,
        parent_idx: -1,
        children,
        property_of: -1,
        ..Default::default()
    };
    let mut out = vec![folder];
    out.extend(items);
    out
}

fn two_level_tree(s: &State, ctl: usize) -> Vec<Item> {
    let mut idx = ctl + 1;
    let mut ctl_children = vec![idx, idx + 1];
    idx += 2;
    for cmd in &s.frontend_commands {
        ctl_children.push(idx);
        idx += 1 + cmd.children.len();
    }
    let core_folder = idx;
    ctl_children.push(core_folder);
    idx += 1;
    let mut core_children = vec![idx];
    idx += 1;
    let cmds = core_commands(s.tag_mode);
    for _ in &cmds {
        core_children.push(idx);
        idx += 1;
    }

    let mut items = vec![Item {
        fields: vec![":".into(), "commands".into()],
        has_children: true,
        parent_idx: -1,
        children: ctl_children,
        property_of: -1,
        ..Default::default()
    }];
    let fe_version = s.version_registry.first().cloned().unwrap_or_default();
    items.push(row("version", &fe_version, 1, ctl, "version"));
    items.push(row(
        "whoami",
        "Emit loaded identity as status",
        1,
        ctl,
        "whoami",
    ));
    for cmd in &s.frontend_commands {
        let cmd_idx = ctl + items.len();
        let mut item = row(&cmd.name, &cmd.description, 1, ctl, &cmd.action);
        item.has_children = !cmd.children.is_empty();
        item.children = (0..cmd.children.len()).map(|i| cmd_idx + 1 + i).collect();
        items.push(item);
        for child in &cmd.children {
            items.push(row(
                &child.name,
                &child.description,
                2,
                cmd_idx,
                &child.action,
            ));
        }
    }
    items.push(Item {
        fields: vec![":".into(), "fzt core".into()],
        depth: 1,
        has_children: true,
        parent_idx: ctl as isize,
        children: core_children,
        property_of: -1,
        ..Default::default()
    });
    let core_version = s.version_registry.get(1).cloned().unwrap_or_default();
    items.push(row("version", &core_version, 2, core_folder, "version"));
    for (name, desc, action) in cmds {
        items.push(row(&name, &desc, 2, core_folder, &action));
    }
    items
}

/// Runs one of the palette's rows: fzt's own commands act here and answer
/// "" (or "unloaded", "update"); the app's answer their action.
pub fn handle_command_action(s: &mut State, item: &Item) -> String {
    if item.fields.is_empty() {
        return String::new();
    }
    let mut action = item
        .action
        .as_ref()
        .map(|a| a.target.clone())
        .unwrap_or_default();
    if action.is_empty() {
        action = item.fields[0].clone();
    }
    // The app's own handling first (Go: fzt-frontend's sync, save, validate
    // and unload).
    if let Some(f) = s.frontend.clone()
        && let Some(out) = f.0.command_action(s, &action, item)
    {
        return out;
    }
    match action.as_str() {
        "version" => {
            if item.fields.len() >= 2 && !item.fields[1].is_empty() {
                s.set_title(&item.fields[1], 1);
            }
            return String::new();
        }
        "whoami" => {
            let label = if s.identity_label.is_empty() {
                "(not signed in)".to_string()
            } else {
                s.identity_label.clone()
            };
            s.set_title(&label, 1);
            return String::new();
        }
        "updatetimer" => {
            if s.sync_timer_shown {
                s.clear_title();
            } else {
                s.sync_timer_shown = true;
            }
            return String::new();
        }
        "toggle-states" => {
            s.states_banner_on = !s.states_banner_on;
            if s.states_banner_on {
                s.set_title("states inspector on — actions suppressed", 1);
            } else {
                s.last_action_preview.clear();
                s.set_title("states inspector off", 0);
            }
            return String::new();
        }
        "validate" => {
            // The Go fzt reads this machine's sign-in here; it shows only in
            // the title, which a frame doesn't carry.
            s.set_title("validate: no sign-in in this fzt", 2);
            return String::new();
        }
        "tags" => {
            toggle_tag_mode(s);
            return String::new();
        }
        "unload" => return "unloaded".into(),
        "sync" | "save" => {
            s.set_title("no config directory set", 2);
            return String::new();
        }
        "add-after" | "add-folder" | "rename" | "delete" | "inspect" => {
            let (mode, title) = match action.as_str() {
                "add-after" => ("add-after", "add after: navigate, Shift+Enter to place"),
                "add-folder" => ("add-folder", "add folder: navigate, Shift+Enter to place"),
                "rename" => ("inspect", "edit: navigate to item, Shift+Enter"),
                "delete" => ("delete", "delete: navigate to item, Shift+Enter"),
                _ => ("inspect", "inspect: navigate to item, Shift+Enter"),
            };
            s.edit_mode = mode.into();
            s.set_title(title, 0);
            return String::new();
        }
        "update" => return "update".into(),
        _ => {}
    }
    for cmd in &s.frontend_commands {
        if cmd.name == action || cmd.action == action {
            return cmd.action.clone();
        }
        for child in &cmd.children {
            if child.name == action || child.action == action {
                return child.action.clone();
            }
        }
    }
    String::new()
}

/// Flips tag search for this menu and the palette row that shows it.
pub fn toggle_tag_mode(s: &mut State) {
    s.tag_mode = !s.tag_mode;
    let desc = tag_mode_desc(s.tag_mode);
    for ctx in &mut s.contexts {
        for item in &mut ctx.all_items {
            if item.action.as_ref().is_some_and(|a| a.target == "tags") && item.fields.len() > 1 {
                item.fields[1] = desc.to_string();
            }
        }
    }
    s.set_title(desc, 1);
}
