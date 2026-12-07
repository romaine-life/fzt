//! A program that takes the Rust fzt as a git dependency, by tag, sees that tag as
//! fzt's version, as a Go program sees the module version it requires (FZT-83). Cargo
//! keeps a git dependency's tag only in its own database, not in the checkout it builds
//! from, so the build script has to find it there.
//!
//! The test makes a repository of this crate's files with a tag on its one commit, and
//! builds a program that takes fzt from it by that tag and prints fzt's version.

use std::path::{Path, PathBuf};
use std::process::Command;

fn run(cmd: &mut Command) -> String {
    let out = cmd.output().unwrap_or_else(|e| panic!("{cmd:?}: {e}"));
    assert!(
        out.status.success(),
        "{cmd:?} failed:\n{}\n{}",
        String::from_utf8_lossy(&out.stdout),
        String::from_utf8_lossy(&out.stderr)
    );
    String::from_utf8(out.stdout).unwrap()
}

/// A file as the checkout's HEAD commits it. A world batch tests this crate with its
/// manifests rewritten and the workspace's own Cargo.toml set aside (pipeline-templates
/// world-workspace.mjs), so the working tree isn't the crate's files.
fn committed(root: &Path, file: &str) -> Vec<u8> {
    let mut cmd = git(root);
    cmd.arg("show").arg(format!("HEAD:{file}"));
    let out = cmd.output().unwrap_or_else(|e| panic!("{cmd:?}: {e}"));
    assert!(
        out.status.success(),
        "{cmd:?} failed:\n{}",
        String::from_utf8_lossy(&out.stderr)
    );
    out.stdout
}

fn git(dir: &Path) -> Command {
    let mut cmd = Command::new("git");
    cmd.current_dir(dir)
        .args([
            "-c",
            "user.name=fzt test",
            "-c",
            "user.email=fzt-test@invalid",
        ])
        .args([
            "-c",
            "commit.gpgsign=false",
            "-c",
            "tag.gpgsign=false",
            "-c",
            "core.autocrlf=false",
        ]);
    cmd
}

/// A file URL for a local folder, as Cargo takes it.
fn file_url(path: &Path) -> String {
    let p = path.to_string_lossy().replace('\\', "/");
    if p.starts_with('/') {
        format!("file://{p}")
    } else {
        format!("file:///{p}")
    }
}

#[test]
fn a_git_dependency_sees_its_tag() {
    let crate_dir = Path::new(env!("CARGO_MANIFEST_DIR"));
    let root = crate_dir.parent().unwrap();
    // One folder, reused, so Cargo keeps one database for it rather than one per run,
    // and the program's build folder is kept between runs.
    let work: PathBuf = std::env::temp_dir().join("fzt-version-test");
    let repo = work.join("fzt");
    let app = work.join("app");
    let _ = std::fs::remove_dir_all(&repo);
    let _ = std::fs::remove_dir_all(&app);

    // The repository: the workspace manifest and lock, and the crate's files, as committed.
    let files = run(git(root).args([
        "ls-tree",
        "-r",
        "-z",
        "--name-only",
        "HEAD",
        "--",
        "Cargo.toml",
        "Cargo.lock",
        "rust",
    ]));
    for file in files.split('\0').filter(|f| !f.is_empty()) {
        let to = repo.join(file);
        std::fs::create_dir_all(to.parent().unwrap()).unwrap();
        std::fs::write(&to, committed(root, file)).unwrap();
    }
    run(git(&repo).args(["init", "-q", "-b", "main"]));
    run(git(&repo).args(["add", "-A"]));
    run(git(&repo).args(["commit", "-q", "-m", "fzt"]));
    run(git(&repo).args(["tag", "-a", "v9.8.7", "-m", "v9.8.7"]));

    // The program: takes fzt from that repository by its tag and prints its version. It
    // is built without the terminal loop, which it doesn't need, and with this
    // workspace's lock, so it builds the same dependencies.
    std::fs::create_dir_all(app.join("src")).unwrap();
    std::fs::write(
        app.join("Cargo.toml"),
        format!(
            "[package]\nname = \"app\"\nversion = \"0.1.0\"\nedition = \"2024\"\n\n\
             [dependencies]\nfzt = {{ git = \"{}\", tag = \"v9.8.7\", default-features = false }}\n\n\
             [workspace]\n",
            file_url(&repo)
        ),
    )
    .unwrap();
    std::fs::write(app.join("Cargo.lock"), committed(root, "Cargo.lock")).unwrap();
    std::fs::write(
        app.join("src/main.rs"),
        "fn main() { print!(\"{}\", fzt::host::ENGINE_VERSION); }\n",
    )
    .unwrap();

    let cargo = std::env::var("CARGO").unwrap_or_else(|_| "cargo".into());
    let version = run(Command::new(cargo)
        .current_dir(&app)
        .args(["run", "--quiet"])
        .env("CARGO_TARGET_DIR", work.join("target")));
    assert_eq!(version, "v9.8.7");
}
