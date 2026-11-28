package core

import (
	"testing"

	"github.com/gdamore/tcell/v2"
)

// A short menu's tree view needs its border, prompt bar, a row per item and
// the border's bottom, and never more than the host's height.
func TestFitRowsIsTheMenusRows(t *testing.T) {
	cfg := treeCfg()
	cfg.Border = true
	f := keyFixture{yaml: keysTestMenu, cfg: cfg}
	s, cols := newKeysState(t, f)
	rows := len(TreeVisibleItems(s))
	if got, want := FitRows(s, cfg, 40), 1+3+rows+1; got != want {
		t.Errorf("FitRows = %d, want %d: border, prompt bar, %d rows, border", got, want, rows)
	}
	if got := FitRows(s, cfg, 5); got != 5 {
		t.Errorf("FitRows in 5 rows = %d, want 5", got)
	}

	// A search fits the rows it leaves shown, as it expands folders.
	for _, p := range runes("wso") {
		pressKey(s, f, p, cols)
	}
	if got, want := FitRows(s, cfg, 40), 1+3+len(TreeVisibleItems(s))+1; got != want || want == 1+3+rows+1 {
		t.Errorf("FitRows searching = %d, want %d, other than the %d unsearched", got, want, 1+3+rows+1)
	}
}

// With the `/` pop-up open, the fitted view has room for the pop-up under
// the row it acts on, inside the border, so KeyPopupBox puts it there.
func TestFitRowsMakesRoomForTheKeyPopup(t *testing.T) {
	cfg := treeCfg()
	cfg.Border = true
	f := keyFixture{yaml: keysTestMenu, cfg: cfg, steps: keys(tcell.KeyDown)}
	s, cols := newKeysState(t, f)
	closed := FitRows(s, cfg, 40)
	pressKey(s, f, keyPress{key: tcell.KeyRune, ch: '/'}, cols)
	if !KeyPopupOpen(s) {
		t.Fatal("/ didn't open the pop-up")
	}
	h := FitRows(s, cfg, 40)
	if h <= closed {
		t.Errorf("with the pop-up open the view is %d rows, want more than the menu's %d", h, closed)
	}
	under := s.Contexts[len(s.Contexts)-2]
	row := firstItemRow(&under, cfg) + under.TreeCursor - under.TreeOffset
	_, y, _, bh := KeyPopupBox(s, cfg, 80, h)
	if y != row+1 || y+bh > h-1 {
		t.Errorf("in %d rows the pop-up is at rows %d-%d, want from %d, under its row %d, inside the border", h, y, y+bh-1, row+1, row)
	}
}
