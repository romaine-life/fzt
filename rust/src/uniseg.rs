//! Grapheme clusters and their widths in terminal columns, as the Go fzt
//! measures them (github.com/rivo/uniseg v0.4.7: `FirstGraphemeClusterInString`
//! and `StringWidth`), so both fzts draw every cluster in the same cells. An
//! emoji or a wide CJK character takes two columns, and a skin-toned or joined
//! emoji is one cluster however many characters it has.

use super::uniseg_tables::{EAST_ASIAN, EMOJI_PRESENTATION, GRAPHEME};

// Grapheme properties, numbered as uniseg numbers them: a code point no table
// lists is PR_XX, an ASCII printable one PR_ANY.
#[allow(dead_code)]
pub(super) const PR_XX: u8 = 0;
pub(super) const PR_ANY: u8 = 1;
pub(super) const PR_PREPEND: u8 = 2;
pub(super) const PR_CR: u8 = 3;
pub(super) const PR_LF: u8 = 4;
pub(super) const PR_CONTROL: u8 = 5;
pub(super) const PR_EXTEND: u8 = 6;
pub(super) const PR_REGIONAL_INDICATOR: u8 = 7;
pub(super) const PR_SPACING_MARK: u8 = 8;
pub(super) const PR_L: u8 = 9;
pub(super) const PR_V: u8 = 10;
pub(super) const PR_T: u8 = 11;
pub(super) const PR_LV: u8 = 12;
pub(super) const PR_LVT: u8 = 13;
pub(super) const PR_ZWJ: u8 = 14;
pub(super) const PR_EXTENDED_PICTOGRAPHIC: u8 = 15;

// East Asian widths the width rule reads.
pub(super) const EA_A: u8 = 1;
pub(super) const EA_W: u8 = 2;
pub(super) const EA_F: u8 = 3;

// The cluster parser's states.
const GR_ANY: i32 = 0;
const GR_CR: i32 = 1;
const GR_CONTROL_LF: i32 = 2;
const GR_L: i32 = 3;
const GR_LVV: i32 = 4;
const GR_LVTT: i32 = 5;
const GR_PREPEND: i32 = 6;
const GR_EXT_PICT: i32 = 7;
const GR_EXT_PICT_ZWJ: i32 = 8;
const GR_RI_ODD: i32 = 9;
const GR_RI_EVEN: i32 = 10;

const SHIFT_PROP: i32 = 4;
const MASK_STATE: i32 = 0xf;

const VS15: char = '\u{FE0E}';
const VS16: char = '\u{FE0F}';

fn search(table: &[(u32, u32, u8)], r: char) -> u8 {
    let r = r as u32;
    let (mut from, mut to) = (0, table.len());
    while to > from {
        let middle = (from + to) / 2;
        let (lo, hi, p) = table[middle];
        if r < lo {
            to = middle;
        } else if r > hi {
            from = middle + 1;
        } else {
            return p;
        }
    }
    0
}

fn grapheme_property(r: char) -> u8 {
    match r as u32 {
        0x20..=0x7e => PR_ANY,
        0x0a => PR_LF,
        0x0d => PR_CR,
        0..=0x1f | 0x7f => PR_CONTROL,
        _ => search(GRAPHEME, r),
    }
}

fn emoji_presentation(r: char) -> bool {
    let r = r as u32;
    EMOJI_PRESENTATION
        .binary_search_by(|&(lo, hi)| {
            if hi < r {
                std::cmp::Ordering::Less
            } else if lo > r {
                std::cmp::Ordering::Greater
            } else {
                std::cmp::Ordering::Equal
            }
        })
        .is_ok()
}

fn east_asian(r: char) -> u8 {
    match r as u32 {
        0..=0x7f => 0,
        _ => search(EAST_ASIAN, r),
    }
}

/// A character's width with its grapheme property (uniseg's runeWidth).
fn rune_width(r: char, prop: u8) -> usize {
    match prop {
        PR_CONTROL | PR_CR | PR_LF | PR_EXTEND | PR_ZWJ => return 0,
        PR_REGIONAL_INDICATOR => return 2,
        PR_EXTENDED_PICTOGRAPHIC => return if emoji_presentation(r) { 2 } else { 1 },
        _ => {}
    }
    match r as u32 {
        0x2e3a => return 3,
        0x2e3b => return 4,
        _ => {}
    }
    match east_asian(r) {
        EA_W | EA_F => 2,
        // EA_A: uniseg's EastAsianAmbiguousWidth, 1
        _ => 1,
    }
}

/// The state, breaking instruction and rule number for a state and a
/// property (uniseg's grTransitions); None where no transition is listed.
fn transitions(state: i32, prop: u8) -> Option<(i32, bool, i32)> {
    Some(match (state, prop) {
        (GR_ANY, PR_CR) => (GR_CR, true, 50),
        (GR_ANY, PR_LF) => (GR_CONTROL_LF, true, 50),
        (GR_ANY, PR_CONTROL) => (GR_CONTROL_LF, true, 50),
        (GR_CR, PR_ANY) => (GR_ANY, true, 40),
        (GR_CONTROL_LF, PR_ANY) => (GR_ANY, true, 40),
        (GR_CR, PR_LF) => (GR_CONTROL_LF, false, 30),
        (GR_ANY, PR_L) => (GR_L, true, 9990),
        (GR_L, PR_L) => (GR_L, false, 60),
        (GR_L, PR_V) => (GR_LVV, false, 60),
        (GR_L, PR_LV) => (GR_LVV, false, 60),
        (GR_L, PR_LVT) => (GR_LVTT, false, 60),
        (GR_ANY, PR_LV) => (GR_LVV, true, 9990),
        (GR_ANY, PR_V) => (GR_LVV, true, 9990),
        (GR_LVV, PR_V) => (GR_LVV, false, 70),
        (GR_LVV, PR_T) => (GR_LVTT, false, 70),
        (GR_ANY, PR_LVT) => (GR_LVTT, true, 9990),
        (GR_ANY, PR_T) => (GR_LVTT, true, 9990),
        (GR_LVTT, PR_T) => (GR_LVTT, false, 80),
        (GR_ANY, PR_EXTEND) => (GR_ANY, false, 90),
        (GR_ANY, PR_ZWJ) => (GR_ANY, false, 90),
        (GR_ANY, PR_SPACING_MARK) => (GR_ANY, false, 91),
        (GR_ANY, PR_PREPEND) => (GR_PREPEND, true, 9990),
        (GR_PREPEND, PR_ANY) => (GR_ANY, false, 92),
        (GR_ANY, PR_EXTENDED_PICTOGRAPHIC) => (GR_EXT_PICT, true, 9990),
        (GR_EXT_PICT, PR_EXTEND) => (GR_EXT_PICT, false, 110),
        (GR_EXT_PICT, PR_ZWJ) => (GR_EXT_PICT_ZWJ, false, 110),
        (GR_EXT_PICT_ZWJ, PR_EXTENDED_PICTOGRAPHIC) => (GR_EXT_PICT, false, 110),
        (GR_ANY, PR_REGIONAL_INDICATOR) => (GR_RI_ODD, true, 9990),
        (GR_RI_ODD, PR_REGIONAL_INDICATOR) => (GR_RI_EVEN, false, 120),
        (GR_RI_EVEN, PR_REGIONAL_INDICATOR) => (GR_RI_ODD, true, 120),
        _ => return None,
    })
}

/// The parser's next state on `r`, `r`'s property, and whether a cluster
/// ends before `r` (uniseg's transitionGraphemeState).
fn transition(state: i32, r: char) -> (i32, u8, bool) {
    let prop = grapheme_property(r);
    if let Some((next, boundary, _)) = transitions(state, prop) {
        return (next, prop, boundary);
    }
    let any_prop = transitions(state, PR_ANY);
    let any_state = transitions(GR_ANY, prop);
    match (any_prop, any_state) {
        (Some((_, pb, prule)), Some((ss, sb, srule))) => {
            let boundary = if prule < srule { pb } else { sb };
            (ss, prop, boundary)
        }
        (Some((ps, pb, _)), None) => (ps, prop, pb),
        (None, Some((ss, sb, _))) => (ss, prop, sb),
        (None, None) => (GR_ANY, prop, true),
    }
}

/// The first grapheme cluster of `s`, the rest, the cluster's width, and the
/// state to pass with the rest (-1 to start). Go:
/// uniseg.FirstGraphemeClusterInString.
pub fn first_cluster(s: &str, state: i32) -> (&str, &str, usize, i32) {
    let mut chars = s.char_indices();
    let Some((_, r)) = chars.next() else {
        return ("", "", 0, state);
    };
    let mut length = r.len_utf8();
    if s.len() <= length {
        let prop = if state < 0 {
            grapheme_property(r)
        } else {
            (state >> SHIFT_PROP) as u8
        };
        return (
            s,
            "",
            rune_width(r, prop),
            GR_ANY | (i32::from(prop) << SHIFT_PROP),
        );
    }
    let (mut state, first_prop) = if state < 0 {
        let (st, p, _) = transition(state, r);
        (st, p)
    } else {
        (state, (state >> SHIFT_PROP) as u8)
    };
    let mut width = rune_width(r, first_prop);
    loop {
        let r = s[length..].chars().next().expect("more text");
        let (st, prop, boundary) = transition(state & MASK_STATE, r);
        state = st;
        if boundary {
            return (
                &s[..length],
                &s[length..],
                width,
                state | (i32::from(prop) << SHIFT_PROP),
            );
        }
        if first_prop == PR_EXTENDED_PICTOGRAPHIC {
            if r == VS15 {
                width = 1;
            } else if r == VS16 {
                width = 2;
            }
        } else if first_prop != PR_REGIONAL_INDICATOR && first_prop != PR_L {
            width += rune_width(r, prop);
        }
        length += r.len_utf8();
        if s.len() <= length {
            return (s, "", width, GR_ANY | (i32::from(prop) << SHIFT_PROP));
        }
    }
}

/// The columns `s` takes in a terminal. Go: core.Width (uniseg.StringWidth).
pub fn width(s: &str) -> usize {
    let (mut rest, mut state, mut w) = (s, -1, 0);
    while !rest.is_empty() {
        let (_, r, cw, st) = first_cluster(rest, state);
        rest = r;
        state = st;
        w += cw;
    }
    w
}

/// `s`'s grapheme clusters, each with its width.
pub fn clusters(s: &str) -> Clusters<'_> {
    Clusters { rest: s, state: -1 }
}

/// The iterator [`clusters`] returns.
pub struct Clusters<'a> {
    rest: &'a str,
    state: i32,
}

impl<'a> Iterator for Clusters<'a> {
    type Item = (&'a str, usize);

    fn next(&mut self) -> Option<Self::Item> {
        if self.rest.is_empty() {
            return None;
        }
        let (cluster, rest, w, st) = first_cluster(self.rest, self.state);
        self.rest = rest;
        self.state = st;
        Some((cluster, w))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    // Widths and clusters the Go fzt gets from uniseg for these strings
    // (written from a Go run of uniseg.StringWidth and
    // FirstGraphemeClusterInString on each).
    #[test]
    fn widths_as_uniseg_measures_them() {
        for (s, w) in [
            ("", 0),
            ("abc", 3),
            ("Ünïcode", 7),
            ("🎵", 2),
            ("emoji 🎵 song", 13),
            ("👍🏽", 2),
            ("👨‍👩‍👧", 2),
            ("🇺🇸", 2),
            ("©", 1),
            ("©\u{FE0F}", 2),
            ("⌚\u{FE0E}", 1),
            ("日本", 4),
            ("e\u{301}", 1),
            ("\u{F054}", 1),
            ("\u{F024B}", 1),
            ("한국", 4),
            ("\t", 0),
            ("⸺", 3),
            ("…", 1),
        ] {
            assert_eq!(width(s), w, "{s:?}");
        }
    }

    #[test]
    fn clusters_keep_joined_emoji_whole() {
        let got: Vec<_> = clusters("a👨‍👩‍👧e\u{301}🇺🇸🇫🇷").collect();
        assert_eq!(
            got,
            vec![("a", 1), ("👨‍👩‍👧", 2), ("e\u{301}", 1), ("🇺🇸", 2), ("🇫🇷", 2)]
        );
    }
}
