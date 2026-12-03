//! Names the release this crate was built from, for the `:` palette's
//! version row, as the Go fzt names its module version: the tag on the
//! commit Cargo checked out, else "dev".
//!
//! A clone of fzt has its tags. A program taking fzt as a git dependency
//! builds it from Cargo's checkout, a clone of Cargo's own database of the
//! repository, and Cargo keeps the tag the program asked for in that database
//! only, as `refs/remotes/origin/tags/<tag>`: so when the checkout's origin is
//! a folder on this machine, its tags are read too (FZT-83).

use std::path::Path;
use std::process::Command;

fn main() {
    let dir = std::env::var("CARGO_MANIFEST_DIR").unwrap();
    let version = release(Path::new(&dir)).unwrap_or_else(|| "dev".into());
    println!("cargo:rustc-env=FZT_ENGINE_VERSION={version}");
    println!("cargo:rerun-if-changed=build.rs");
}

/// The release tag on the commit `dir` is checked out at: the highest, if a
/// commit has more than one.
fn release(dir: &Path) -> Option<String> {
    let head = git(dir, &["rev-parse", "HEAD"])?;
    // The tags of the repository `dir` is in, each annotated one also listed
    // with the commit it names (`^{}`).
    let mut refs = git(dir, &["show-ref", "--dereference"]).unwrap_or_default();
    // Cargo's checkout: its origin is Cargo's database, a folder on this
    // machine. A clone whose origin is a server is never asked.
    if let Some(origin) = git(dir, &["config", "--get", "remote.origin.url"])
        && (origin.starts_with("file:") || Path::new(&origin).is_dir())
        && let Some(theirs) = git(dir, &["ls-remote", "origin"])
    {
        refs.push('\n');
        refs.push_str(&theirs);
    }
    refs.lines()
        .filter_map(|line| {
            let (sha, name) = line.split_once(char::is_whitespace)?;
            (sha == head).then_some(())?;
            let name = name.trim().trim_end_matches("^{}");
            let tag = name
                .strip_prefix("refs/tags/")
                .or_else(|| name.strip_prefix("refs/remotes/origin/tags/"))?;
            Some((version_number(tag)?, tag.to_string()))
        })
        .max()
        .map(|(_, tag)| tag)
}

/// A release tag's numbers (`v1.2.3` is [1, 2, 3]), or None for any other tag.
fn version_number(tag: &str) -> Option<Vec<u64>> {
    let parts: Vec<u64> = tag
        .strip_prefix('v')?
        .split('.')
        .map(|p| p.parse().ok())
        .collect::<Option<_>>()?;
    (parts.len() == 3).then_some(parts)
}

/// A git command's output in `dir`, trimmed, or None if it fails.
fn git(dir: &Path, args: &[&str]) -> Option<String> {
    Command::new("git")
        .args(args)
        .current_dir(dir)
        .output()
        .ok()
        .filter(|o| o.status.success())
        .and_then(|o| String::from_utf8(o.stdout).ok())
        .map(|s| s.trim().to_string())
        .filter(|s| !s.is_empty())
}
