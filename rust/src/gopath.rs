//! Go's `path/filepath` rules, which the Go fzt's paths go through (Go:
//! internal/filepathlite and path/filepath, go1.26): Clean, Join, Split, Dir
//! and Base, with Windows' volume names (`C:`, `\\host\share`, `\\?\`) where
//! the build is for Windows. Each function has a form taking `windows`, so
//! both systems' rules are tested on either.

/// The separator Go's filepath writes here.
pub const SEPARATOR: char = if cfg!(windows) { '\\' } else { '/' };

fn sep(windows: bool) -> u8 {
    if windows { b'\\' } else { b'/' }
}

fn is_sep(c: u8, windows: bool) -> bool {
    c == b'/' || (windows && c == b'\\')
}

/// Whether c separates path elements here (Go: os.IsPathSeparator).
pub fn is_path_separator(c: char) -> bool {
    c.is_ascii() && is_sep(c as u8, cfg!(windows))
}

fn to_upper(c: u8) -> u8 {
    c.to_ascii_uppercase()
}

fn path_has_prefix_fold(s: &[u8], prefix: &[u8]) -> bool {
    if s.len() < prefix.len() {
        return false;
    }
    for i in 0..prefix.len() {
        if is_sep(prefix[i], true) {
            if !is_sep(s[i], true) {
                return false;
            }
        } else if to_upper(prefix[i]) != to_upper(s[i]) {
            return false;
        }
    }
    !(s.len() > prefix.len() && !is_sep(s[prefix.len()], true))
}

fn unc_len(path: &[u8], prefix_len: usize) -> usize {
    let mut count = 0;
    for (i, &c) in path.iter().enumerate().skip(prefix_len) {
        if is_sep(c, true) {
            count += 1;
            if count == 2 {
                return i;
            }
        }
    }
    path.len()
}

fn volume_name_len_os(path: &[u8], windows: bool) -> usize {
    if !windows {
        return 0;
    }
    if path.len() >= 2 && path[1] == b':' {
        return 2;
    }
    if path.is_empty() || !is_sep(path[0], true) {
        return 0;
    }
    if path_has_prefix_fold(path, br"\\.\UNC") {
        return unc_len(path, br"\\.\UNC\".len());
    }
    if path_has_prefix_fold(path, br"\\.")
        || path_has_prefix_fold(path, br"\\?")
        || path_has_prefix_fold(path, br"\??")
    {
        if path.len() == 3 {
            return 3;
        }
        let rest = &path[4..];
        return match rest.iter().position(|&c| is_sep(c, true)) {
            None => path.len(),
            Some(i) => path.len() - (rest.len() - i - 1) - 1,
        };
    }
    if path.len() >= 2 && is_sep(path[1], true) {
        return unc_len(path, 2);
    }
    0
}

fn from_slash_os(path: Vec<u8>, windows: bool) -> Vec<u8> {
    if !windows {
        return path;
    }
    path.into_iter()
        .map(|c| if c == b'/' { b'\\' } else { c })
        .collect()
}

fn string(b: Vec<u8>) -> String {
    // Every cut is beside an ASCII separator, so the bytes stay UTF-8.
    String::from_utf8(b).unwrap_or_else(|e| String::from_utf8_lossy(e.as_bytes()).into_owned())
}

struct LazyBuf<'a> {
    path: &'a [u8],
    out: Vec<u8>,
    diverged: bool,
}

impl LazyBuf<'_> {
    fn len(&self) -> usize {
        self.out.len()
    }

    fn push(&mut self, c: u8) {
        if !self.diverged && !(self.out.len() < self.path.len() && self.path[self.out.len()] == c) {
            self.diverged = true;
        }
        self.out.push(c);
    }
}

/// Go's filepath.Clean for either system.
pub fn clean_os(path: &str, windows: bool) -> String {
    string(clean_bytes(path.as_bytes(), windows))
}

fn clean_bytes(original: &[u8], windows: bool) -> Vec<u8> {
    let vol_len = volume_name_len_os(original, windows);
    let vol = &original[..vol_len];
    let path = &original[vol_len..];
    if path.is_empty() {
        if vol_len > 1 && is_sep(original[0], windows) && is_sep(original[1], windows) {
            return from_slash_os(original.to_vec(), windows);
        }
        let mut out = original.to_vec();
        out.push(b'.');
        return out;
    }
    let rooted = is_sep(path[0], windows);
    let n = path.len();
    let s = sep(windows);
    // Go's lazybuf: `diverged` is whether the output has stopped being a
    // prefix of the input (lazybuf.buf set), which postClean reads.
    let mut out = LazyBuf {
        path,
        out: Vec::with_capacity(n + 2),
        diverged: false,
    };
    let (mut r, mut dotdot) = (0usize, 0usize);
    if rooted {
        out.push(s);
        r = 1;
        dotdot = 1;
    }
    while r < n {
        // An empty element, or a `.` one.
        if is_sep(path[r], windows)
            || (path[r] == b'.' && (r + 1 == n || is_sep(path[r + 1], windows)))
        {
            r += 1;
        } else if path[r] == b'.'
            && path[r + 1] == b'.'
            && (r + 2 == n || is_sep(path[r + 2], windows))
        {
            r += 2;
            if out.len() > dotdot {
                // Back to the last separator, which goes too (Go reads the
                // byte at w as it steps w back).
                let mut w = out.len() - 1;
                while w > dotdot && !is_sep(out.out[w], windows) {
                    w -= 1;
                }
                out.out.truncate(w);
            } else if !rooted {
                if out.len() > 0 {
                    out.push(s);
                }
                out.push(b'.');
                out.push(b'.');
                dotdot = out.len();
            }
        } else {
            if (rooted && out.len() != 1) || (!rooted && out.len() != 0) {
                out.push(s);
            }
            while r < n && !is_sep(path[r], windows) {
                out.push(path[r]);
                r += 1;
            }
        }
    }
    if out.len() == 0 {
        out.push(b'.');
    }
    let (diverged, mut out) = (out.diverged, out.out);
    // Go's postClean: a relative path is never turned into a rooted one.
    if windows && vol_len == 0 && diverged {
        let first = out
            .iter()
            .position(|&c| is_sep(c, true))
            .unwrap_or(out.len());
        if out[..first].contains(&b':') {
            out.splice(0..0, [b'.', s]);
        } else if out.len() >= 3 && is_sep(out[0], true) && out[1] == b'?' && out[2] == b'?' {
            out.splice(0..0, [s, b'.']);
        }
    }
    let mut full = vol.to_vec();
    full.extend(out);
    from_slash_os(full, windows)
}

/// Go's filepath.Clean.
pub fn clean(path: &str) -> String {
    clean_os(path, cfg!(windows))
}

/// Go's filepath.Join for either system.
pub fn join_os(elems: &[&str], windows: bool) -> String {
    if !windows {
        return match elems.iter().position(|e| !e.is_empty()) {
            Some(i) => clean_os(&elems[i..].join("/"), false),
            None => String::new(),
        };
    }
    let mut b: Vec<u8> = Vec::new();
    let mut last: u8 = 0;
    for e in elems {
        let mut e = e.as_bytes();
        if b.is_empty() {
        } else if is_sep(last, true) {
            while !e.is_empty() && is_sep(e[0], true) {
                e = &e[1..];
            }
            if b.len() == 1 && e.starts_with(b"??") && (e.len() == 2 || is_sep(e[2], true)) {
                b.extend_from_slice(br".\");
            }
        } else if last == b':' {
        } else {
            b.push(b'\\');
            last = b'\\';
        }
        if !e.is_empty() {
            b.extend_from_slice(e);
            last = e[e.len() - 1];
        }
    }
    if b.is_empty() {
        return String::new();
    }
    string(clean_bytes(&b, true))
}

/// Go's filepath.Join.
pub fn join(elems: &[&str]) -> String {
    join_os(elems, cfg!(windows))
}

/// Go's filepath.Split for either system: the path up to and including its
/// last separator, and the rest.
pub fn split_os(path: &str, windows: bool) -> (String, String) {
    let p = path.as_bytes();
    let vol = volume_name_len_os(p, windows);
    let mut i = p.len() as isize - 1;
    while i >= vol as isize && !is_sep(p[i as usize], windows) {
        i -= 1;
    }
    let cut = (i + 1) as usize;
    (path[..cut].to_string(), path[cut..].to_string())
}

/// Go's filepath.Split.
pub fn split(path: &str) -> (String, String) {
    split_os(path, cfg!(windows))
}

/// Go's filepath.Dir for either system.
pub fn dir_os(path: &str, windows: bool) -> String {
    let p = path.as_bytes();
    let vol = volume_name_len_os(p, windows);
    let mut i = p.len() as isize - 1;
    while i >= vol as isize && !is_sep(p[i as usize], windows) {
        i -= 1;
    }
    let d = clean_os(&path[vol..(i + 1) as usize], windows);
    let v = string(from_slash_os(p[..vol].to_vec(), windows));
    if d == "." && vol > 2 {
        return v;
    }
    v + &d
}

/// Go's filepath.Dir.
pub fn dir(path: &str) -> String {
    dir_os(path, cfg!(windows))
}

/// Go's filepath.Base for either system.
pub fn base_os(path: &str, windows: bool) -> String {
    if path.is_empty() {
        return ".".into();
    }
    let mut p = path;
    while !p.is_empty() && is_sep(p.as_bytes()[p.len() - 1], windows) {
        p = &p[..p.len() - 1];
    }
    p = &p[volume_name_len_os(p.as_bytes(), windows)..];
    if let Some(i) = p.bytes().rposition(|c| is_sep(c, windows)) {
        p = &p[i + 1..];
    }
    if p.is_empty() {
        return (sep(windows) as char).to_string();
    }
    p.to_string()
}

/// Go's filepath.Base.
pub fn base(path: &str) -> String {
    base_os(path, cfg!(windows))
}

#[cfg(test)]
mod tests {
    use super::*;

    // Go's own filepath tests (path_test.go's cleantests, wincleantests,
    // jointests, winjointests, dirtests, windirtests), carried over.
    #[test]
    fn clean_unix() {
        for (i, o) in [
            ("abc", "abc"),
            ("abc/def", "abc/def"),
            ("a/b/c", "a/b/c"),
            (".", "."),
            ("..", ".."),
            ("../..", "../.."),
            ("../../abc", "../../abc"),
            ("/abc", "/abc"),
            ("/", "/"),
            ("", "."),
            ("abc/", "abc"),
            ("abc/def/", "abc/def"),
            ("/abc/", "/abc"),
            ("abc//def//ghi", "abc/def/ghi"),
            ("//abc", "/abc"),
            ("///abc", "/abc"),
            ("abc/./def", "abc/def"),
            ("/./abc/def", "/abc/def"),
            ("abc/.", "abc"),
            ("abc/def/ghi/../jkl", "abc/def/jkl"),
            ("abc/def/../ghi/../jkl", "abc/jkl"),
            ("abc/def/..", "abc"),
            ("abc/def/../..", "."),
            ("/abc/def/../..", "/"),
            ("abc/def/../../..", ".."),
            ("/abc/def/../../..", "/"),
            ("abc/def/../../../ghi/jkl/../../../mno", "../../mno"),
            ("/../abc", "/abc"),
            ("a/../b:/../../c", "../c"),
            ("abc/./../def", "def"),
            ("abc//./../def", "def"),
            ("abc/../../././../def", "../../def"),
        ] {
            assert_eq!(clean_os(i, false), o, "Clean({i:?})");
        }
    }

    #[test]
    fn clean_windows() {
        for (i, o) in [
            ("c:", "c:."),
            ("c:\\", "c:\\"),
            ("c:\\abc", "c:\\abc"),
            ("c:abc\\..\\..\\.\\.\\..\\def", "c:..\\..\\def"),
            ("c:\\abc\\def\\..\\..", "c:\\"),
            ("c:\\..\\abc", "c:\\abc"),
            ("c:..\\abc", "c:..\\abc"),
            ("c:\\b:\\..\\..\\..\\d", "c:\\d"),
            ("\\", "\\"),
            ("/", "\\"),
            ("\\\\i\\..\\c$", "\\\\i\\..\\c$"),
            ("\\\\i\\..\\i\\c$", "\\\\i\\..\\i\\c$"),
            ("\\\\i\\..\\I\\c$", "\\\\i\\..\\I\\c$"),
            ("\\\\host\\share\\foo\\..\\bar", "\\\\host\\share\\bar"),
            ("//host/share/foo/../baz", "\\\\host\\share\\baz"),
            (
                "\\\\host\\share\\foo\\..\\..\\..\\..\\bar",
                "\\\\host\\share\\bar",
            ),
            ("\\\\.\\C:\\a\\..\\..\\..\\..\\bar", "\\\\.\\C:\\bar"),
            ("\\\\.\\C:\\\\\\\\a", "\\\\.\\C:\\a"),
            ("\\\\a\\b\\..\\c", "\\\\a\\b\\c"),
            ("\\\\a\\b", "\\\\a\\b"),
            (".\\c:", ".\\c:"),
            (".\\c:\\foo", ".\\c:\\foo"),
            (".\\c:foo", ".\\c:foo"),
            ("//abc", "\\\\abc"),
            ("///abc", "\\\\\\abc"),
            ("//abc//", "\\\\abc\\\\"),
            ("\\\\?\\C:\\", "\\\\?\\C:\\"),
            ("\\\\?\\C:\\a", "\\\\?\\C:\\a"),
            ("a/../c:", ".\\c:"),
            ("a\\..\\c:", ".\\c:"),
            ("a/../c:/a", ".\\c:\\a"),
            ("a/../../c:", "..\\c:"),
            ("foo:bar", "foo:bar"),
            ("/a/../??/a", "\\.\\??\\a"),
            ("abc", "abc"),
            ("abc/def/../..", "."),
            ("", "."),
        ] {
            assert_eq!(clean_os(i, true), o, "Clean({i:?})");
        }
    }

    #[test]
    fn join_both() {
        for (e, o) in [
            (&[][..], ""),
            (&[""][..], ""),
            (&["/"][..], "/"),
            (&["a"][..], "a"),
            (&["a", "b"][..], "a/b"),
            (&["a", ""][..], "a"),
            (&["", "b"][..], "b"),
            (&["/", "a"][..], "/a"),
            (&["/", "a/b"][..], "/a/b"),
            (&["/", ""][..], "/"),
            (&["/a", "b"][..], "/a/b"),
            (&["a", "/b"][..], "a/b"),
            (&["/a", "/b"][..], "/a/b"),
            (&["a/", "b"][..], "a/b"),
            (&["a/", ""][..], "a"),
            (&["", ""][..], ""),
            (&["//", "a"][..], "/a"),
        ] {
            assert_eq!(join_os(e, false), o, "Join({e:?})");
        }
        for (e, o) in [
            (&["directory", "file"][..], "directory\\file"),
            (&["C:\\Windows\\", "System32"][..], "C:\\Windows\\System32"),
            (&["C:\\Windows\\", ""][..], "C:\\Windows"),
            (&["C:\\", "Windows"][..], "C:\\Windows"),
            (&["C:", "a"][..], "C:a"),
            (&["C:", "a\\b"][..], "C:a\\b"),
            (&["C:", "a", "b"][..], "C:a\\b"),
            (&["C:", "", "b"][..], "C:b"),
            (&["C:", "", "", "b"][..], "C:b"),
            (&["C:", ""][..], "C:."),
            (&["C:", "", ""][..], "C:."),
            (&["C:", "\\a"][..], "C:\\a"),
            (&["C:", "", "\\a"][..], "C:\\a"),
            (&["C:.", "a"][..], "C:a"),
            (&["C:a", "b"][..], "C:a\\b"),
            (&["C:a", "b", "d"][..], "C:a\\b\\d"),
            (&["\\\\host\\share", "foo"][..], "\\\\host\\share\\foo"),
            (&["\\\\host\\share\\foo"][..], "\\\\host\\share\\foo"),
            (
                &["//host/share", "foo/bar"][..],
                "\\\\host\\share\\foo\\bar",
            ),
            (&["\\"][..], "\\"),
            (&["\\", ""][..], "\\"),
            (&["\\", "a"][..], "\\a"),
            (&["\\\\", "a"][..], "\\\\a"),
            (&["\\", "a", "b"][..], "\\a\\b"),
            (&["\\\\", "a", "b"][..], "\\\\a\\b"),
            (&["\\", "\\\\a\\b", "c"][..], "\\a\\b\\c"),
            (&["\\\\a", "b", "c"][..], "\\\\a\\b\\c"),
            (&["\\\\a\\", "b", "c"][..], "\\\\a\\b\\c"),
            (&["//", "a"][..], "\\\\a"),
            (&["a:\\b\\c", "x\\..\\y:\\..\\..\\z"][..], "a:\\b\\z"),
            (&["\\", "??\\a"][..], "\\.\\??\\a"),
        ] {
            assert_eq!(join_os(e, true), o, "Join({e:?})");
        }
    }

    #[test]
    fn dir_split_base() {
        for (i, o) in [
            ("", "."),
            (".", "."),
            ("/.", "/"),
            ("/", "/"),
            ("/foo", "/"),
            ("x/", "x"),
            ("abc", "."),
            ("abc/def", "abc"),
            ("a/b/.x", "a/b"),
            ("a/b/c.", "a/b"),
            ("a/b/c.x", "a/b"),
        ] {
            assert_eq!(dir_os(i, false), o, "Dir({i:?})");
        }
        for (i, o) in [
            ("c:\\", "c:\\"),
            ("c:.", "c:."),
            ("c:\\a\\b", "c:\\a"),
            ("c:a\\b", "c:a"),
            ("c:a\\b\\c", "c:a\\b"),
            ("\\\\host\\share", "\\\\host\\share"),
            ("\\\\host\\share\\", "\\\\host\\share\\"),
            ("\\\\host\\share\\a", "\\\\host\\share\\"),
            ("\\\\host\\share\\a\\b", "\\\\host\\share\\a"),
            ("\\\\\\\\", "\\\\\\\\"),
        ] {
            assert_eq!(dir_os(i, true), o, "Dir({i:?})");
        }
        assert_eq!(split_os("a/b", false), ("a/".into(), "b".into()));
        assert_eq!(split_os("c:", true), ("c:".into(), "".into()));
        assert_eq!(split_os("c:\\", true), ("c:\\".into(), "".into()));
        assert_eq!(split_os("c:\\a", true), ("c:\\".into(), "a".into()));
        assert_eq!(
            split_os("\\\\host\\share\\a", true),
            ("\\\\host\\share\\".into(), "a".into())
        );
        for (i, o) in [
            ("", "."),
            (".", "."),
            ("/.", "."),
            ("/", "/"),
            ("////", "/"),
            ("x/", "x"),
            ("abc", "abc"),
            ("a/b/c.x", "c.x"),
        ] {
            assert_eq!(base_os(i, false), o, "Base({i:?})");
        }
        for (i, o) in [
            ("c:", "\\"),
            ("c:.", "."),
            ("c:\\a\\b", "b"),
            ("c:a\\b", "b"),
            ("\\\\host\\share\\", "\\"),
            ("\\\\host\\share\\a", "a"),
        ] {
            assert_eq!(base_os(i, true), o, "Base({i:?})");
        }
    }
}
