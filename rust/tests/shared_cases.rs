//! Replays the cases in testdata/paths and testdata/ansi, recorded from the
//! Go fzt by core/shared_cases_test.go: Go's filepath answers (Clean, Split,
//! Dir, Base, Join, which the Rust fzt's paths go through, and fzt's
//! splitPath), and fzt's StripANSI and ParseANSI. Windows' path cases are
//! replayed on any system, with Windows' rules.

use std::path::PathBuf;

use fzt::ansi::{parse_ansi, strip_ansi};
use fzt::gopath::{base_os, clean_os, dir_os, join_os, split_os};
use fzt::provider::split_path_os;
use serde::Deserialize;

#[derive(Deserialize)]
struct PathCase {
    path: String,
    clean: String,
    split: [String; 2],
    dir: String,
    base: String,
    /// null where Go's answer is a nil slice.
    #[serde(rename = "splitPath")]
    split_path: Option<Vec<String>>,
}

#[derive(Deserialize)]
struct JoinCase {
    elems: Option<Vec<String>>,
    join: String,
}

#[derive(Deserialize)]
struct PathFile {
    paths: Vec<PathCase>,
    joins: Vec<JoinCase>,
}

#[derive(Deserialize)]
struct AnsiCase {
    #[serde(rename = "in")]
    input: String,
    strip: String,
    runes: Vec<(String, u64, u64, u16)>,
}

#[derive(Deserialize)]
struct AnsiFile {
    cases: Vec<AnsiCase>,
}

fn testdata(rel: &str) -> String {
    let p = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("..")
        .join("testdata")
        .join(rel);
    std::fs::read_to_string(&p).unwrap_or_else(|e| panic!("{}: {e}", p.display()))
}

fn check(failures: Vec<String>, of: usize) {
    if !failures.is_empty() {
        panic!(
            "{} of {of} cases differ from the Go fzt:\n{}",
            failures.len(),
            failures
                .iter()
                .take(20)
                .cloned()
                .collect::<Vec<_>>()
                .join("\n")
        );
    }
}

#[test]
fn windows_paths() {
    let f: PathFile = serde_json::from_str(&testdata("paths/windows.json")).unwrap();
    let mut failures = Vec::new();
    for c in &f.paths {
        let (d, b) = split_os(&c.path, true);
        let got = (
            clean_os(&c.path, true),
            [d, b],
            dir_os(&c.path, true),
            base_os(&c.path, true),
            split_path_os(&clean_os(&c.path, true), true),
        );
        let want = (
            c.clean.clone(),
            c.split.clone(),
            c.dir.clone(),
            c.base.clone(),
            c.split_path.clone().unwrap_or_default(),
        );
        if got != want {
            failures.push(format!("{:?}: Rust {got:?}, Go {want:?}", c.path));
        }
    }
    for c in &f.joins {
        let elems = c.elems.clone().unwrap_or_default();
        let refs: Vec<&str> = elems.iter().map(String::as_str).collect();
        let got = join_os(&refs, true);
        if got != c.join {
            failures.push(format!("Join{elems:?}: Rust {got:?}, Go {:?}", c.join));
        }
    }
    check(failures, f.paths.len() + f.joins.len());
}

#[test]
fn ansi() {
    let f: AnsiFile = serde_json::from_str(&testdata("ansi/cases.json")).unwrap();
    let mut failures = Vec::new();
    for c in &f.cases {
        let strip = strip_ansi(&c.input);
        let runes: Vec<(String, u64, u64, u16)> = parse_ansi(&c.input)
            .iter()
            .map(|r| {
                (
                    r.ch.to_string(),
                    r.style.fg.raw(),
                    r.style.bg.raw(),
                    r.style.attrs,
                )
            })
            .collect();
        if strip != c.strip || runes != c.runes {
            failures.push(format!(
                "{:?}: Rust {strip:?} {runes:?}, Go {:?} {:?}",
                c.input, c.strip, c.runes
            ));
        }
    }
    check(failures, f.cases.len());
}
