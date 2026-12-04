package core

import "testing"

// fillMenu is the at menu's shape: a folder of open windows, filled only by
// its provider, above a folder that opens programs.
func fillMenu(t *testing.T) (*State, Config, []int) {
	t.Helper()
	items, err := LoadYAMLFromString(`
- name: alt-tab
  description: Switch to an open window
- name: open
  description: Open a program
  children:
    - name: discord
      description: Discord
`)
	if err != nil {
		t.Fatalf("LoadYAMLFromString: %v", err)
	}
	items[0].HasChildren = true
	cfg := Config{Tiered: true}
	s, searchCols := NewState(items, cfg)
	s.TopCtx().TreeExpanded = map[int]bool{}
	s.TopCtx().QueryExpanded = map[int]bool{}
	return s, cfg, searchCols
}

func fillWindowRows() []Item {
	return []Item{
		{Fields: []string{"chrome", "Inbox"}, PropertyOf: -1},
		{Fields: []string{"discord", "Discord"}, PropertyOf: -1},
	}
}

func fillQuery(s *State, cfg Config, searchCols []int, q string) {
	ctx := s.TopCtx()
	ctx.Query = []rune(q)
	ctx.Cursor = len(ctx.Query)
	ctx.SearchActive = true
	FilterItems(s, cfg, searchCols)
	UpdateQueryExpansion(s)
	SyncTreeCursorToTopMatch(s)
}

func fillTopPath(t *testing.T, s *State) string {
	t.Helper()
	ctx := s.TopCtx()
	if len(ctx.Filtered) == 0 {
		t.Fatal("nothing matched")
	}
	return ItemFullPath(ctx, ctx.Filtered[0].Index)
}

func fillCursorPath(s *State) string {
	ctx := s.TopCtx()
	visible := TreeVisibleItems(s)
	if ctx.TreeCursor < 0 || ctx.TreeCursor >= len(visible) {
		return ""
	}
	return ItemFullPath(ctx, visible[ctx.TreeCursor].ItemIdx)
}

// Rows a folder gets after the menu opens are stored after every other row,
// yet a tie between them and a row lower in the menu goes to them: ties keep
// the menu's order, not the order rows were stored (FT-19).
func TestFilledRowsWinTiesByMenuOrder(t *testing.T) {
	s, cfg, searchCols := fillMenu(t)
	if !FillFolder(s, "alt-tab", fillWindowRows(), cfg, searchCols) {
		t.Fatal("FillFolder refused a folder no one is in")
	}
	fillQuery(s, cfg, searchCols, "discord")
	ctx := s.TopCtx()
	if len(ctx.Filtered) < 2 || ctx.Filtered[0].Score != ctx.Filtered[1].Score {
		t.Fatalf("the two discords don't tie, so this tests nothing: %+v", ctx.Filtered)
	}
	if got := fillTopPath(t, s); got != "alt-tab/discord" && got != `alt-tab\discord` {
		t.Fatalf("top match is %q, want the window under alt-tab", got)
	}
}

// Rows that arrive while a search is on screen join it at once: the search
// runs again and the cursor moves to the new top match.
func TestFillRunsTheSearchAgain(t *testing.T) {
	s, cfg, searchCols := fillMenu(t)
	fillQuery(s, cfg, searchCols, "discord")
	if got := fillTopPath(t, s); got != "open/discord" && got != `open\discord` {
		t.Fatalf("before the fill the top match is %q, want open's discord", got)
	}
	FillFolder(s, "alt-tab", fillWindowRows(), cfg, searchCols)
	want := fillTopPath(t, s)
	if want != "alt-tab/discord" && want != `alt-tab\discord` {
		t.Fatalf("after the fill the top match is %q, want the window", want)
	}
	if got := fillCursorPath(s); got != want {
		t.Fatalf("cursor on %q, want the top match %q", got, want)
	}
}

// A second fill replaces the first one's rows: a window that closed is no
// longer found.
func TestFillReplacesRows(t *testing.T) {
	s, cfg, searchCols := fillMenu(t)
	FillFolder(s, "alt-tab", fillWindowRows(), cfg, searchCols)
	FillFolder(s, "alt-tab", []Item{{Fields: []string{"slack", ""}, PropertyOf: -1}}, cfg, searchCols)
	fillQuery(s, cfg, searchCols, "chrome")
	if n := len(s.TopCtx().Filtered); n != 0 {
		t.Fatalf("a closed window's row still matches (%d rows)", n)
	}
	fillQuery(s, cfg, searchCols, "slack")
	if got := fillTopPath(t, s); got != "alt-tab/slack" && got != `alt-tab\slack` {
		t.Fatalf("top match is %q, want the new row", got)
	}
}

// A folder the person is in keeps the rows on screen.
func TestFillLeavesAnOpenFolder(t *testing.T) {
	s, cfg, searchCols := fillMenu(t)
	FillFolder(s, "alt-tab", fillWindowRows(), cfg, searchCols)
	PushScope(s, 0, cfg, searchCols)
	if FillFolder(s, "alt-tab", nil, cfg, searchCols) {
		t.Fatal("FillFolder replaced the rows of the folder the person is in")
	}
	if n := len(s.TopCtx().AllItems[0].Children); n != 2 {
		t.Fatalf("the open folder has %d rows, want its 2", n)
	}
}

// In normal mode the cursor stays on the row it was on.
func TestFillKeepsTheNormalModeCursor(t *testing.T) {
	s, cfg, searchCols := fillMenu(t)
	fillQuery(s, cfg, searchCols, "o")
	ctx := s.TopCtx()
	ctx.NavMode = true
	before := fillCursorPath(s)
	if before == "" {
		t.Fatal("no cursor to keep")
	}
	FillFolder(s, "alt-tab", fillWindowRows(), cfg, searchCols)
	if got := fillCursorPath(s); got != before {
		t.Fatalf("cursor moved from %q to %q", before, got)
	}
}

// A path the menu has no folder at changes nothing.
func TestFillUnknownFolder(t *testing.T) {
	s, cfg, searchCols := fillMenu(t)
	n := len(s.TopCtx().AllItems)
	if FillFolder(s, "nowhere", fillWindowRows(), cfg, searchCols) || len(s.TopCtx().AllItems) != n {
		t.Fatal("FillFolder filled a folder that isn't there")
	}
}
