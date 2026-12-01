//! Go's string rules where fzt's results depend on them: `unicode.ToLower`,
//! `strings.EqualFold` and `unicode.IsSpace`, byte-for-byte as the Go fzt
//! applies them, so both fzts rank and complete the same way.

/// Go's `unicode.ToLower`: the simple mapping, one character to one.
pub fn to_lower(c: char) -> char {
    let mut lower = c.to_lowercase();
    let first = lower.next().unwrap_or(c);
    // The one character whose full lowercase is two (İ) maps simply to its first.
    first
}

/// Go's `unicode.ToUpper`: the simple mapping, which leaves a character
/// whose uppercase is several (ß) as it is.
pub fn to_upper(c: char) -> char {
    let mut upper = c.to_uppercase();
    let first = upper.next().unwrap_or(c);
    if upper.next().is_some() { c } else { first }
}

/// Go's `strings.ToLower`.
pub fn lower(s: &str) -> Vec<char> {
    s.chars().map(to_lower).collect()
}

/// Go's `unicode.IsSpace`.
pub fn is_space(c: char) -> bool {
    c.is_whitespace()
}

/// Go's `strings.Fields`.
pub fn fields(s: &str) -> Vec<&str> {
    s.split(is_space).filter(|f| !f.is_empty()).collect()
}

/// Go's caseOrbit table (unicode/tables.go): the characters whose fold
/// orbit has more than two members.
const CASE_ORBIT: &[(u32, u32)] = &[
    (0x004B, 0x006B),
    (0x0053, 0x0073),
    (0x006B, 0x212A),
    (0x0073, 0x017F),
    (0x00B5, 0x039C),
    (0x00C5, 0x00E5),
    (0x00DF, 0x1E9E),
    (0x00E5, 0x212B),
    (0x0130, 0x0130),
    (0x0131, 0x0131),
    (0x017F, 0x0053),
    (0x01C4, 0x01C5),
    (0x01C5, 0x01C6),
    (0x01C6, 0x01C4),
    (0x01C7, 0x01C8),
    (0x01C8, 0x01C9),
    (0x01C9, 0x01C7),
    (0x01CA, 0x01CB),
    (0x01CB, 0x01CC),
    (0x01CC, 0x01CA),
    (0x01F1, 0x01F2),
    (0x01F2, 0x01F3),
    (0x01F3, 0x01F1),
    (0x0345, 0x0399),
    (0x0392, 0x03B2),
    (0x0395, 0x03B5),
    (0x0398, 0x03B8),
    (0x0399, 0x03B9),
    (0x039A, 0x03BA),
    (0x039C, 0x03BC),
    (0x03A0, 0x03C0),
    (0x03A1, 0x03C1),
    (0x03A3, 0x03C2),
    (0x03A6, 0x03C6),
    (0x03A9, 0x03C9),
    (0x03B2, 0x03D0),
    (0x03B5, 0x03F5),
    (0x03B8, 0x03D1),
    (0x03B9, 0x1FBE),
    (0x03BA, 0x03F0),
    (0x03BC, 0x00B5),
    (0x03C0, 0x03D6),
    (0x03C1, 0x03F1),
    (0x03C2, 0x03C3),
    (0x03C3, 0x03A3),
    (0x03C6, 0x03D5),
    (0x03C9, 0x2126),
    (0x03D0, 0x0392),
    (0x03D1, 0x03F4),
    (0x03D5, 0x03A6),
    (0x03D6, 0x03A0),
    (0x03F0, 0x039A),
    (0x03F1, 0x03A1),
    (0x03F4, 0x0398),
    (0x03F5, 0x0395),
    (0x0412, 0x0432),
    (0x0414, 0x0434),
    (0x041E, 0x043E),
    (0x0421, 0x0441),
    (0x0422, 0x0442),
    (0x042A, 0x044A),
    (0x0432, 0x1C80),
    (0x0434, 0x1C81),
    (0x043E, 0x1C82),
    (0x0441, 0x1C83),
    (0x0442, 0x1C84),
    (0x044A, 0x1C86),
    (0x0462, 0x0463),
    (0x0463, 0x1C87),
    (0x1C80, 0x0412),
    (0x1C81, 0x0414),
    (0x1C82, 0x041E),
    (0x1C83, 0x0421),
    (0x1C84, 0x1C85),
    (0x1C85, 0x0422),
    (0x1C86, 0x042A),
    (0x1C87, 0x0462),
    (0x1C88, 0xA64A),
    (0x1E60, 0x1E61),
    (0x1E61, 0x1E9B),
    (0x1E9B, 0x1E60),
    (0x1E9E, 0x00DF),
    (0x1FBE, 0x0345),
    (0x2126, 0x03A9),
    (0x212A, 0x004B),
    (0x212B, 0x00C5),
    (0xA64A, 0xA64B),
    (0xA64B, 0x1C88),
];

/// Go's `unicode.SimpleFold`, on code points (an invalid byte decodes to
/// U+FFFD, which folds to itself).
fn simple_fold(r: u32) -> u32 {
    if let Ok(i) = CASE_ORBIT.binary_search_by_key(&r, |&(from, _)| from) {
        return CASE_ORBIT[i].1;
    }
    if r < 0x80 {
        let b = r as u8;
        return if b.is_ascii_uppercase() {
            r + 32
        } else if b.is_ascii_lowercase() {
            r - 32
        } else {
            r
        };
    }
    let Some(c) = char::from_u32(r) else { return r };
    let l = to_lower(c);
    if l != c {
        return l as u32;
    }
    to_upper(c) as u32
}

/// Go's `utf8.DecodeRune`: an invalid byte is U+FFFD, one byte wide.
fn decode(b: &[u8]) -> (u32, usize) {
    for n in 1..=4.min(b.len()) {
        if let Ok(s) = std::str::from_utf8(&b[..n]) {
            return (s.chars().next().map_or(0xFFFD, |c| c as u32), n);
        }
    }
    (0xFFFD, 1)
}

/// Go's `strings.EqualFold`, on bytes, since the Go fzt compares byte
/// slices that may cut a character.
pub fn equal_fold(s: &[u8], t: &[u8]) -> bool {
    let (mut s, mut t) = (s, t);
    while !s.is_empty() {
        if t.is_empty() {
            return false;
        }
        let (mut sr, sn) = decode(s);
        let (mut tr, tn) = decode(t);
        s = &s[sn..];
        t = &t[tn..];
        if sr == tr {
            continue;
        }
        if tr < sr {
            std::mem::swap(&mut tr, &mut sr);
        }
        if tr < 0x80 {
            if (b'A' as u32..=b'Z' as u32).contains(&sr) && tr == sr + 32 {
                continue;
            }
            return false;
        }
        let mut r = simple_fold(sr);
        while r != sr && r < tr {
            r = simple_fold(r);
        }
        if r == tr {
            continue;
        }
        return false;
    }
    t.is_empty()
}

/// A Go string's bytes from `from` to `to`, read back as text the way Go's
/// JSON writes a string cut inside a character.
pub fn byte_slice(s: &str, from: usize, to: usize) -> String {
    String::from_utf8_lossy(&s.as_bytes()[from..to]).into_owned()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn folds_as_go_does() {
        assert!(equal_fold(b"Repo", b"rEPO"));
        assert!(equal_fold("ſ".as_bytes(), b"S"));
        assert!(equal_fold("K".as_bytes(), b"k"));
        assert!(!equal_fold("ı".as_bytes(), b"I"));
        assert!(equal_fold("ß".as_bytes(), "ẞ".as_bytes()));
        assert!(!equal_fold(b"ab", b"abc"));
        // A cut character never matches a whole one.
        assert!(!equal_fold(&"é".as_bytes()[..1], b"e"));
    }

    #[test]
    fn lowers_as_go_does() {
        assert_eq!(to_lower('İ'), 'i');
        assert_eq!(to_upper('ß'), 'ß');
    }
}
