//! Names the release this crate was built from, for the `:` palette's
//! version row, as the Go fzt names its module version: the tag on the
//! commit Cargo checked out, else "dev".

use std::process::Command;

fn main() {
    let tag = Command::new("git")
        .args(["describe", "--tags", "--exact-match", "HEAD"])
        .current_dir(env!("CARGO_MANIFEST_DIR"))
        .output()
        .ok()
        .filter(|o| o.status.success())
        .and_then(|o| String::from_utf8(o.stdout).ok())
        .map(|t| t.trim().to_string())
        .filter(|t| !t.is_empty())
        .unwrap_or_else(|| "dev".into());
    println!("cargo:rustc-env=FZT_ENGINE_VERSION={tag}");
    println!("cargo:rerun-if-changed=build.rs");
}
