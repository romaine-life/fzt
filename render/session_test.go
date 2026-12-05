package render

import (
	"strings"
	"testing"

	"forgejo.romaine.life/ordos/fzt/core"
)

// Tag mode shows as fzt-terminal's prompt icon, not in the hint text (FZT-70).
func TestPromptStateHintIgnoresTagMode(t *testing.T) {
	items, err := core.LoadYAMLFromString(`
- name: new-session
  tags: [session]
`)
	if err != nil {
		t.Fatal(err)
	}
	for _, tagMode := range []bool{true, false} {
		sess := NewTreeSession(items, core.Config{Tiered: true, TagMode: tagMode}, 80, 10, nil, nil)
		if got := sess.GetPromptState().Hint; got != "type to search…" {
			t.Errorf("tag mode %v: hint = %q, want type to search…", tagMode, got)
		}
	}
}

// With FitHeight the tree view's frame is the rows it needs (core.FitRows),
// drawn at that height, so a host placing it by its bottom row gets no empty
// rows; without it, the host's height.
func TestFitHeightFramesTheRowsItNeeds(t *testing.T) {
	items, err := core.LoadYAMLFromString(`
- name: one
- name: two
`)
	if err != nil {
		t.Fatal(err)
	}
	for _, fit := range []bool{true, false} {
		var drawn int
		draw := func(c Canvas, s *core.State, cfg core.Config, w, startY, h int) { drawn = h }
		cfg := core.Config{Tiered: true, TreeMode: true, Border: true, FitHeight: fit}
		sess := NewTreeSession(items, cfg, 40, 20, draw, nil)
		frame := sess.Resize(40, 20)
		want := 20
		if fit {
			want = core.FitRows(sess.State(), cfg, 20)
		}
		lines := strings.Count(strings.TrimRight(frame.ANSI, "\n"), "\n") + 1
		if _, h := sess.Screen().Size(); drawn != want || h != want || lines != want {
			t.Errorf("fit %v: drew %d rows, screen %d, frame %d lines, want %d", fit, drawn, h, lines, want)
		}
	}
}
