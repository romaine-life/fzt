package core

// FillFolder gives the folder at path (ItemFullPath, in the menu's own tree)
// rows a provider loaded while no one had it open (SearchedProvider), in place
// of any it had, so a search from above it finds them. The search on screen
// runs again: in search mode the cursor follows the top match, as after a
// key; in normal mode it stays on its row.
//
// A folder the person is in, or whose row holds the normal-mode cursor, keeps
// its rows, since they are what is on screen, and so does a path the menu has
// no folder at: FillFolder returns false then.
func FillFolder(s *State, path string, rows []Item, cfg Config, searchCols []int) bool {
	ctx := &s.Contexts[0]
	idx := folderAt(ctx, path)
	if idx < 0 {
		return false
	}
	for _, level := range ctx.Scope {
		if level.ParentIdx >= 0 && isUnder(ctx.AllItems, level.ParentIdx, idx) {
			return false
		}
	}
	top := len(s.Contexts) == 1
	cursorIdx := -1
	if top && ctx.NavMode {
		if visible := TreeVisibleItems(s); ctx.TreeCursor >= 0 && ctx.TreeCursor < len(visible) {
			cursorIdx = visible[ctx.TreeCursor].ItemIdx
			if isUnder(ctx.AllItems, cursorIdx, idx) && cursorIdx != idx {
				return false
			}
		}
	}

	for _, c := range ctx.AllItems[idx].Children {
		dropTree(ctx, c)
	}
	ctx.AllItems[idx].Children = nil
	SpliceChildren(ctx, idx, rows)

	if !top || len(ctx.Query) == 0 {
		return true
	}
	FilterItems(s, cfg, searchCols)
	if cursorIdx < 0 {
		UpdateQueryExpansion(s)
		SyncTreeCursorToTopMatch(s)
		return true
	}
	for vi, row := range TreeVisibleItems(s) {
		if row.ItemIdx == cursorIdx {
			ctx.TreeCursor = vi
			break
		}
	}
	return true
}

// folderAt is the index of the row at path that holds rows, or -1.
func folderAt(ctx *TreeContext, path string) int {
	for i, item := range ctx.AllItems {
		if item.HasChildren && !item.Dropped && ItemFullPath(ctx, i) == path {
			return i
		}
	}
	return -1
}

// isUnder reports whether the row at idx is the row at ancestor or under it.
func isUnder(allItems []Item, idx, ancestor int) bool {
	for idx >= 0 && idx < len(allItems) {
		if idx == ancestor {
			return true
		}
		idx = allItems[idx].ParentIdx
	}
	return false
}
