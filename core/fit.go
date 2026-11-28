package core

// FitRows is how many rows the tree view needs, at most h: the rows above
// the list (the border, the panel, the prompt bar, the headers), a row for
// each visible item and the border's bottom. With the `/` pop-up open it is
// also tall enough for the pop-up to sit under the row it acts on, as
// KeyPopupBox places it given the room. A renderer drawing with
// Config.FitHeight draws in this many rows, so a short list leaves none
// empty.
func FitRows(s *State, cfg Config, h int) int {
	bottom := 0
	if cfg.Border {
		bottom = 1
	}
	if !KeyPopupOpen(s) || len(s.Contexts) < 2 {
		return min(firstItemRow(s.TopCtx(), cfg)+len(TreeVisibleItems(s))+bottom, h)
	}
	top := len(s.Contexts) - 1
	popup := s.Contexts[top]
	s.Contexts = s.Contexts[:top]
	under := s.TopCtx()
	need := firstItemRow(under, cfg) + len(TreeVisibleItems(s)) + bottom
	s.Contexts = s.Contexts[:top+1]

	bh := len(popup.AllItems) + 5 // its border and prompt bar
	if popup.keyFlat {
		return min(max(need, bh), h)
	}
	first := firstItemRow(under, cfg)
	anchor := first - 1 // the prompt bar's bottom edge
	if under.TreeCursor >= 0 {
		anchor = first + under.TreeCursor - under.TreeOffset
	}
	return min(max(need, anchor+1+bh+bottom), h)
}
