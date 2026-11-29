package core

import "testing"

// A typed hyphen matches a space in the text, at the score an exact match gets:
// "string-lab" finds the menu entry "string lab" by its name (FZT2-9).
func TestHyphenMatchesSpace(t *testing.T) {
	spaced := FuzzyMatch("string lab", "string-lab")
	exact := FuzzyMatch("string-lab", "string-lab")
	if spaced == nil {
		t.Fatal(`"string-lab" did not match "string lab"`)
	}
	if spaced.Score != exact.Score {
		t.Errorf(`"string lab" scored %d, "string-lab" %d; want equal`, spaced.Score, exact.Score)
	}

	ts, _ := ScoreItem([]string{"string lab", "See the guitar's six strings"}, "string-lab", nil, nil)
	if ts.Name == 0 {
		t.Errorf(`"string-lab" did not match "string lab" at the name tier: %+v`, ts)
	}
}

// The equivalence is only between hyphen and space: a hyphen still doesn't
// match a letter, and a letter doesn't match a space.
func TestHyphenMatchesNothingElse(t *testing.T) {
	if FuzzyMatch("stringlab", "string-lab") != nil {
		t.Error(`"string-lab" matched "stringlab", which has no separator`)
	}
	if FuzzyMatch("string_lab", "string-lab") != nil {
		t.Error(`"string-lab" matched "string_lab": underscore is not part of the equivalence`)
	}
}
