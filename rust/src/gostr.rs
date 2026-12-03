//! Go's string rules where fzt's results depend on them: `unicode.ToLower`,
//! `unicode.ToUpper`, `unicode.IsSpace`, `strings.Fields` and `strings.EqualFold`,
//! from gostrings, the house's port of them (ATT-52), so both fzts rank and
//! complete the same way. Kept under these names for the programs built on fzt.

pub use gostrings::strings::fields;
pub use gostrings::unicode::{is_space, to_lower, to_upper};

/// Go's `strings.ToLower`, as the characters fzt's scorer walks.
pub fn lower(s: &str) -> Vec<char> {
    s.chars().map(to_lower).collect()
}

/// Go's `strings.EqualFold`, on bytes, since the Go fzt compares byte
/// slices that may cut a character.
pub fn equal_fold(s: &[u8], t: &[u8]) -> bool {
    gostrings::strings::equal_fold_bytes(s, t)
}

/// A Go string's bytes from `from` to `to`, read back as text the way Go's
/// JSON writes a string cut inside a character.
pub fn byte_slice(s: &str, from: usize, to: usize) -> String {
    String::from_utf8_lossy(&s.as_bytes()[from..to]).into_owned()
}
