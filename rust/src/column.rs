//! Rows read as delimited lines (Go: core/column.go's ParseLines), as fzt's
//! command line reads what is piped in.

use crate::ansi::{parse_ansi, strip_ansi};
use crate::state::Item;

/// Go's strings.Split: an empty separator splits after each character.
fn split(s: &str, sep: &str) -> Vec<String> {
    if sep.is_empty() {
        return s.chars().map(String::from).collect();
    }
    s.split(sep).map(String::from).collect()
}

/// Splits each line on `delimiter` into an item's fields. With `tiered`, the
/// first field is the row's depth (its digits read in turn); with `ansi`,
/// each field also keeps its colours ([`Item::styled_fields`]). The fields
/// are the text without its escapes; `original` is the line as it came.
pub fn parse_lines(lines: &[String], delimiter: &str, tiered: bool, ansi: bool) -> Vec<Item> {
    lines
        .iter()
        .map(|line| parse_line(line, delimiter, tiered, ansi))
        .collect()
}

fn parse_line(line: &str, delimiter: &str, tiered: bool, ansi: bool) -> Item {
    let mut clean = split(&strip_ansi(line), delimiter);
    let mut display = split(line, delimiter);
    let mut depth: isize = 0;
    if tiered && clean.len() > 1 {
        let mut d: isize = 0;
        for c in clean[0].chars() {
            if c.is_ascii_digit() {
                d = d.wrapping_mul(10).wrapping_add(c as isize - '0' as isize);
            }
        }
        depth = d;
        clean.remove(0);
        display.remove(0);
    }
    let styled_fields = if ansi {
        display.iter().map(|d| parse_ansi(d)).collect()
    } else {
        Vec::new()
    };
    Item {
        fields: clean,
        depth,
        original: line.to_string(),
        parent_idx: -1,
        styled_fields,
        ..Default::default()
    }
}
