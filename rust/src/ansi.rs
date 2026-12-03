//! Text with ANSI escapes, as fzt reads it from its input (Go:
//! core/ansi.go): [`strip_ansi`] takes the escapes out, [`parse_ansi`] turns
//! the text into characters each carrying the style the escapes set.

use crate::style::{BOLD, Color, DIM, ITALIC, REVERSE, Style, UNDERLINE};

/// One character and the style it is drawn in (Go: core.StyledRune).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct StyledRune {
    pub ch: char,
    pub style: Style,
}

/// The text with every escape sequence taken out: CSI (`ESC [ … letter`),
/// OSC (`ESC ] … BEL` or `ESC ] … ESC \`) and character-set choices
/// (`ESC ( B`), as Go's pattern
/// `\x1b\[[0-9;]*[a-zA-Z]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b[()][0-9A-Za-z]`
/// matches them.
pub fn strip_ansi(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = String::with_capacity(s.len());
    let mut i = 0;
    let mut kept = 0;
    while i < b.len() {
        if b[i] == 0x1b
            && let Some(len) = escape_len(&b[i..])
        {
            out.push_str(&s[kept..i]);
            i += len;
            kept = i;
            continue;
        }
        i += 1;
    }
    out.push_str(&s[kept..]);
    out
}

/// The length of the escape at the start of b, if the pattern matches one.
fn escape_len(b: &[u8]) -> Option<usize> {
    match b.get(1)? {
        b'[' => {
            let mut j = 2;
            while j < b.len() && (b[j].is_ascii_digit() || b[j] == b';') {
                j += 1;
            }
            (j < b.len() && b[j].is_ascii_alphabetic()).then_some(j + 1)
        }
        b']' => {
            let mut j = 2;
            while j < b.len() && b[j] != 0x07 && b[j] != 0x1b {
                j += 1;
            }
            match b.get(j)? {
                0x07 => Some(j + 1),
                _ => (b.get(j + 1) == Some(&b'\\')).then_some(j + 2),
            }
        }
        b'(' | b')' => b.get(2).filter(|c| c.is_ascii_alphanumeric()).map(|_| 3),
        _ => None,
    }
}

/// The text as styled characters: SGR escapes (`ESC [ … m`) set the style
/// of the characters after them, any other escape is skipped.
pub fn parse_ansi(s: &str) -> Vec<StyledRune> {
    let runes: Vec<char> = s.chars().collect();
    let mut out = Vec::new();
    let mut style = Style::DEFAULT;
    let is_letter = |c: char| c.is_ascii_alphabetic();
    let mut i = 0;
    while i < runes.len() {
        if runes[i] == '\x1b' && i + 1 < runes.len() && runes[i + 1] == '[' {
            let mut j = i + 2;
            while j < runes.len() && (runes[j].is_ascii_digit() || runes[j] == ';') {
                j += 1;
            }
            if j < runes.len() && runes[j] == 'm' {
                let params: String = runes[i + 2..j].iter().collect();
                style = apply_sgr(style, &params);
                i = j + 1;
                continue;
            }
            i = if j < runes.len() { j + 1 } else { j };
            continue;
        } else if runes[i] == '\x1b' {
            let mut j = i + 1;
            while j < runes.len() && !is_letter(runes[j]) {
                j += 1;
            }
            i = if j < runes.len() { j + 1 } else { j };
            continue;
        }
        out.push(StyledRune {
            ch: runes[i],
            style,
        });
        i += 1;
    }
    out
}

/// Go's strconv.Atoi over a run of digits: the value and whether it parsed;
/// one too big for an int is the largest int, with an error.
fn atoi(s: &str) -> (i64, bool) {
    if s.is_empty() || !s.bytes().all(|c| c.is_ascii_digit()) {
        return (0, false);
    }
    let mut n: i64 = 0;
    for c in s.bytes() {
        match n
            .checked_mul(10)
            .and_then(|v| v.checked_add((c - b'0') as i64))
        {
            Some(v) => n = v,
            None => return (i64::MAX, false),
        }
    }
    (n, true)
}

fn set(style: Style, attr: u16, on: bool) -> Style {
    let attrs = if on {
        style.attrs | attr
    } else {
        style.attrs & !attr
    };
    style.attrs(attrs)
}

/// An RGB colour from Go ints, as tcell.NewRGBColor(int32(r), …) makes it.
fn rgb(r: i64, g: i64, b: i64) -> Color {
    Color::rgb(r as i32 as u8, g as i32 as u8, b as i32 as u8)
}

/// The style after an SGR escape's parameters (Go: applySGR).
fn apply_sgr(mut style: Style, params: &str) -> Style {
    if params.is_empty() || params == "0" {
        return Style::DEFAULT;
    }
    let parts: Vec<&str> = params.split(';').collect();
    let mut i = 0;
    while i < parts.len() {
        let (n, ok) = atoi(parts[i]);
        if !ok {
            i += 1;
            continue;
        }
        match n {
            0 => style = Style::DEFAULT,
            1 => style = set(style, BOLD, true),
            2 => style = set(style, DIM, true),
            3 => style = set(style, ITALIC, true),
            4 => style = set(style, UNDERLINE, true),
            7 => style = set(style, REVERSE, true),
            22 => style = set(set(style, BOLD, false), DIM, false),
            23 => style = set(style, ITALIC, false),
            24 => style = set(style, UNDERLINE, false),
            27 => style = set(style, REVERSE, false),
            30..=37 => style = style.fg(Color::palette_index(n - 30)),
            39 => style = style.fg(Color::DEFAULT),
            40..=47 => style = style.bg(Color::palette_index(n - 40)),
            49 => style = style.bg(Color::DEFAULT),
            90..=97 => style = style.fg(Color::palette_index(n - 90 + 8)),
            100..=107 => style = style.bg(Color::palette_index(n - 100 + 8)),
            38 | 48 if i + 1 < parts.len() => {
                let (mode, _) = atoi(parts[i + 1]);
                let mut c = None;
                if mode == 5 && i + 2 < parts.len() {
                    c = Some(Color::palette_index(atoi(parts[i + 2]).0));
                    i += 2;
                } else if mode == 2 && i + 4 < parts.len() {
                    c = Some(rgb(
                        atoi(parts[i + 2]).0,
                        atoi(parts[i + 3]).0,
                        atoi(parts[i + 4]).0,
                    ));
                    i += 4;
                }
                if let Some(c) = c {
                    style = if n == 38 { style.fg(c) } else { style.bg(c) };
                }
            }
            _ => {}
        }
        i += 1;
    }
    style
}
