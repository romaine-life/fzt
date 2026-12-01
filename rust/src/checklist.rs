//! Checklist folders (Go: core/checklist.go): Enter on one of their rows
//! ticks it, and a pick elsewhere carries every ticked row.

use crate::input::{ActionResult, Key, format_output};
use crate::keys::KeyPress;
use crate::state::{Config, Item, State, TreeContext, TreeRow, tree_visible_items};

/// Whether `item` is one of a checklist's rows in `ctx`.
pub fn is_check_row(ctx: &TreeContext, item: &Item) -> bool {
    let p = item.parent_idx;
    !item.has_children
        && p >= 0
        && (p as usize) < ctx.all_items.len()
        && ctx.all_items[p as usize].checklist
}

/// Whether the primary menu holds a checklist.
pub fn has_checklist(s: &State) -> bool {
    s.contexts[0]
        .all_items
        .iter()
        .any(|it| it.checklist && !it.dropped)
}

/// Ticks or unticks the top context's row `idx`, when it is a checkbox.
pub fn toggle_tick(s: &mut State, idx: isize) {
    let ctx = s.top_mut();
    if idx < 0
        || idx as usize >= ctx.all_items.len()
        || !is_check_row(ctx, &ctx.all_items[idx as usize])
    {
        return;
    }
    let item = &mut ctx.all_items[idx as usize];
    item.ticked = !item.ticked;
}

/// The primary menu's ticked rows, in list order.
pub fn ticked(s: &State) -> Vec<Item> {
    let ctx = &s.contexts[0];
    ctx.all_items
        .iter()
        .filter(|it| it.ticked && !it.dropped && is_check_row(ctx, it))
        .cloned()
        .collect()
}

/// Enter on a checkbox: tick it and move on. False for any other key or row.
pub(crate) fn tick_key(s: &mut State, key: Key) -> bool {
    if key != Key::Enter {
        return false;
    }
    let visible = tree_visible_items(s);
    let cur = s.top().tree_cursor;
    if cur < 0
        || cur as usize >= visible.len()
        || !is_check_row(s.top(), visible[cur as usize].item(s.top()))
    {
        return false;
    }
    let idx = visible[cur as usize].idx;
    toggle_tick(s, idx as isize);
    if !step_to_next_match(s, idx) {
        let ctx = s.top_mut();
        if ((ctx.tree_cursor + 1) as usize) < visible.len() {
            ctx.tree_cursor += 1;
        }
    }
    true
}

/// The `/` pop-up's row for Enter on a checkbox.
pub(crate) fn tick_effect(
    s: &State,
    p: &KeyPress,
    cur: Option<&TreeRow>,
) -> Option<(String, String)> {
    let cur = cur?;
    let item = cur.item(s.top());
    if p.key != Key::Enter || !is_check_row(s.top(), item) {
        return None;
    }
    Some(if item.ticked {
        ("untick".into(), format!("Untick {}", item.name()))
    } else {
        ("tick".into(), format!("Tick {}", item.name()))
    })
}

/// Moves the cursor from match `from` to the next leaf in the ranking,
/// opening its folders; false when no search ranks from.
fn step_to_next_match(s: &mut State, from: usize) -> bool {
    {
        let ctx = s.top();
        if !ctx.search_active || ctx.filtered.is_empty() {
            return false;
        }
    }
    let at = {
        let ctx = s.top();
        ctx.filtered
            .iter()
            .position(|m| ctx.find_in_all(m) == from as isize)
    };
    let Some(at) = at else { return false };
    let rest: Vec<_> = s.top().filtered[at + 1..].to_vec();
    for m in rest {
        let idx = {
            let ctx = s.top();
            if ctx.all_items[m.idx].has_children {
                continue;
            }
            ctx.find_in_all(&m)
        };
        if idx < 0 {
            continue;
        }
        {
            let ctx = s.top_mut();
            let mut p = ctx.all_items[idx as usize].parent_idx;
            while p >= 0 {
                ctx.query_expanded.insert(p as usize, true);
                p = ctx.all_items[p as usize].parent_idx;
            }
        }
        let visible = tree_visible_items(s);
        if let Some(vi) = visible.iter().position(|r| r.idx as isize == idx) {
            s.top_mut().tree_cursor = vi as isize;
            return true;
        }
    }
    true
}

/// Adds the menu's ticked rows to a pick.
pub(crate) fn with_ticks(s: &State, cfg: &Config, mut res: ActionResult) -> ActionResult {
    if !res.action.starts_with("select:") || !has_checklist(s) {
        return res;
    }
    res.items = ticked(s);
    for it in &res.items {
        res.action.push('\n');
        res.action.push_str(&format_output(it, cfg));
    }
    res
}
