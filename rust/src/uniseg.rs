//! Grapheme clusters and their widths in terminal columns, as the Go fzt measures
//! them: the uniseg crate (romaine-life/uniseg), which is github.com/rivo/uniseg
//! v0.4.7 in Rust, the library the Go fzt measures with. An emoji or a wide CJK
//! character takes two columns, and a skin-toned or joined emoji is one cluster
//! however many characters it has.

/// The first grapheme cluster of `s`, the rest, the cluster's width, and the
/// state to pass with the rest (-1 to start). Go:
/// uniseg.FirstGraphemeClusterInString.
pub fn first_cluster(s: &str, state: i32) -> (&str, &str, usize, i32) {
    ::uniseg::first_grapheme_cluster_in_string(s, state)
}

/// The columns `s` takes in a terminal. Go: core.Width (uniseg.StringWidth).
pub fn width(s: &str) -> usize {
    ::uniseg::string_width(s)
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
