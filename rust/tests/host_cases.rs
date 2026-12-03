//! The shared cases (testdata/host, recorded from the Go fzt by
//! fzt-terminal's host/suite_test.go): every step must answer with the frame
//! the Go fzt answered, byte for byte as fzt.dll writes it. FZT_SUITE_FILE
//! names another file of cases to replay, such as a fresh random batch.

use std::path::PathBuf;

use fzt::gopath;
use fzt::host::{Frame, KeyEvent, Options, Prompt, Session};
use fzt::provider::{Provider, TreeProvider};
use fzt::state::Item;
use serde::Deserialize;
use sha2::{Digest, Sha256};

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct SuiteFile {
    engine_version: String,
    cases: Vec<Case>,
}

#[derive(Deserialize)]
struct Case {
    name: String,
    menu: String,
    options: Options,
    #[serde(default, deserialize_with = "fzt::frame::empty_if_nil")]
    steps: Vec<Step>,
    want: Vec<String>,
    /// The screen drawn with each answer; none in a file recorded before
    /// the renderer was shared.
    #[serde(default)]
    screens: Vec<String>,
    /// Folders loaded as they are entered, instead of the menu (see
    /// FolderFixture).
    #[serde(default)]
    files: Vec<String>,
    /// The only system the case plays on, when set.
    #[serde(default)]
    os: String,
}

/// The cases' filesystem, as fzt-terminal's suite builds it (folderFixture):
/// slash paths, each one's folders and a path ending in a slash being
/// folders, the rest files; the top rows are the first parts in the order
/// they first appear, and a folder lists its folders, then its files with
/// their full path as a second field, each in name order.
struct FolderFixture(Vec<String>);

impl FolderFixture {
    fn entries(&self) -> std::collections::HashMap<String, bool> {
        let mut out = std::collections::HashMap::new();
        for p in &self.0 {
            let parts: Vec<&str> = p.trim_end_matches('/').split('/').collect();
            for i in 0..parts.len() {
                let path = parts[..=i].join("/");
                let dir = i < parts.len() - 1 || p.ends_with('/');
                let e = out.entry(path).or_insert(false);
                *e = *e || dir;
            }
        }
        out
    }

    fn roots(&self) -> Vec<Item> {
        let mut seen: Vec<&str> = Vec::new();
        for p in &self.0 {
            let root = p.split('/').next().unwrap_or("");
            if !seen.contains(&root) {
                seen.push(root);
            }
        }
        seen.into_iter()
            .map(|r| Item {
                fields: vec![r.to_string()],
                has_children: true,
                parent_idx: -1,
                ..Default::default()
            })
            .collect()
    }
}

impl TreeProvider for FolderFixture {
    fn load_children(&self, parent_path: &str) -> Vec<Item> {
        let parent = parent_path.replace('\\', "/");
        let parent = parent.strip_suffix('/').unwrap_or(&parent);
        let (mut dirs, mut files) = (Vec::new(), Vec::new());
        for (path, is_dir) in self.entries() {
            let Some(i) = path.rfind('/') else { continue };
            if &path[..i] != parent {
                continue;
            }
            let name = &path[i + 1..];
            let mut item = Item {
                fields: vec![name.to_string()],
                has_children: is_dir,
                parent_idx: -1,
                ..Default::default()
            };
            if is_dir {
                dirs.push(item);
            } else {
                item.fields.push(gopath::join(&[parent_path, name]));
                files.push(item);
            }
        }
        dirs.sort_by(|a: &Item, b: &Item| a.fields[0].cmp(&b.fields[0]));
        files.sort_by(|a: &Item, b: &Item| a.fields[0].cmp(&b.fields[0]));
        dirs.extend(files);
        dirs
    }
}

fn this_os() -> &'static str {
    if cfg!(windows) {
        "windows"
    } else if cfg!(target_os = "macos") {
        "darwin"
    } else {
        "linux"
    }
}

#[derive(Deserialize, Debug)]
struct Step {
    key: Option<KeyEvent>,
    resize: Option<(u16, u16)>,
    prompt: Option<Prompt>,
    click: Option<isize>,
}

/// A frame's JSON as Go's encoding/json writes it: struct order, and `<`,
/// `>`, `&`, U+2028 and U+2029 escaped.
fn go_json(frame: &Frame) -> String {
    struct GoFormatter;
    impl serde_json::ser::Formatter for GoFormatter {
        fn write_string_fragment<W: ?Sized + std::io::Write>(
            &mut self,
            w: &mut W,
            fragment: &str,
        ) -> std::io::Result<()> {
            let mut start = 0;
            for (i, c) in fragment.char_indices() {
                let escaped = match c {
                    '<' => r"\u003c",
                    '>' => r"\u003e",
                    '&' => r"\u0026",
                    '\u{2028}' => r"\u2028",
                    '\u{2029}' => r"\u2029",
                    _ => continue,
                };
                w.write_all(&fragment.as_bytes()[start..i])?;
                w.write_all(escaped.as_bytes())?;
                start = i + c.len_utf8();
            }
            w.write_all(&fragment.as_bytes()[start..])
        }
    }
    let mut out = Vec::new();
    let mut ser = serde_json::Serializer::with_formatter(&mut out, GoFormatter);
    serde::Serialize::serialize(frame, &mut ser).expect("a frame serializes");
    String::from_utf8(out).expect("JSON is UTF-8")
}

fn hash(json: &str) -> String {
    let sum = Sha256::digest(json.as_bytes());
    sum[..8].iter().map(|b| format!("{b:02x}")).collect()
}

/// The screen the session draws now, its title's flash left out, as the Go
/// side hashes it: "<cursor x> <cursor y>" and a newline, then the ANSI text.
fn screen(session: &mut Session, dump: bool) -> (String, String) {
    let f = session.screen();
    let text = format!("{} {}\n{}", f.cursor_x, f.cursor_y, f.ansi);
    (hash(&text), if dump { text } else { String::new() })
}

type Answers = Vec<(String, String)>;

/// Plays a case, answering as the Go side records: a hash per frame, or
/// "error", and a hash per screen. With `dump`, each frame's JSON and each
/// screen's text too.
fn play(case: &Case, version: &str, dump: bool) -> (Answers, Answers) {
    let answer = |f: Frame| {
        let json = go_json(&f);
        (hash(&json), if dump { json } else { String::new() })
    };
    let refused = || ("error".to_string(), String::new());
    let (mut session, first) = if case.files.is_empty() {
        let Ok(opened) = Session::open_versioned(&case.menu, &case.options, version) else {
            return (vec![refused()], vec![refused()]);
        };
        opened
    } else {
        let f = FolderFixture(case.files.clone());
        let roots = f.roots();
        let mut s = Session::open_items(roots, &case.options, Some(Provider::new(f)), version);
        let first = s.frame();
        (s, first)
    };
    let mut out = vec![answer(first)];
    let mut screens = vec![screen(&mut session, dump)];
    for step in &case.steps {
        if let Some(key) = &step.key {
            out.push(session.key(key).map_or_else(|_| refused(), answer));
        } else if let Some((w, h)) = step.resize {
            out.push(answer(session.resize(w, h)));
        } else if let Some(p) = &step.prompt {
            out.push(answer(session.prompt(p)));
        } else if let Some(row) = step.click {
            out.push(answer(session.click(row)));
        } else {
            continue;
        }
        screens.push(screen(&mut session, dump));
    }
    (out, screens)
}

fn replay(path: PathBuf) -> Vec<String> {
    let text = std::fs::read_to_string(&path).unwrap_or_else(|e| panic!("{}: {e}", path.display()));
    let suite: SuiteFile =
        serde_json::from_str(&text).unwrap_or_else(|e| panic!("{}: {e}", path.display()));
    assert!(!suite.cases.is_empty(), "{} has no cases", path.display());
    let mut failures = Vec::new();
    for case in &suite.cases {
        if !case.os.is_empty() && case.os != this_os() {
            continue;
        }
        let (got, screens) = play(case, &suite.engine_version, false);
        let differs =
            got.len() != case.want.len() || got.iter().zip(&case.want).any(|(g, w)| g.0 != *w);
        let screen_differs = !case.screens.is_empty()
            && (screens.len() != case.screens.len()
                || screens.iter().zip(&case.screens).any(|(g, w)| g.0 != *w));
        if !differs && screen_differs {
            let (_, dumped) = play(case, &suite.engine_version, true);
            let i = dumped
                .iter()
                .zip(&case.screens)
                .position(|(g, w)| g.0 != *w)
                .unwrap_or(dumped.len().min(case.screens.len()));
            let step = if i == 0 {
                "opening".to_string()
            } else {
                format!("step {i} {:?}", case.steps.get(i - 1))
            };
            failures.push(format!(
                "{}: {:?}, {step}: drew screen {}, recorded {}\n  the Rust screen:\n{}",
                path.display(),
                case.name,
                dumped.get(i).map_or("nothing", |d| d.0.as_str()),
                case.screens.get(i).map_or("nothing", String::as_str),
                dumped.get(i).map_or("", |d| d.1.as_str()),
            ));
            continue;
        }
        if !differs {
            continue;
        }
        let (dumped, _) = play(case, &suite.engine_version, true);
        let i = dumped
            .iter()
            .zip(&case.want)
            .position(|(g, w)| g.0 != *w)
            .unwrap_or(dumped.len().min(case.want.len()));
        let step = if i == 0 {
            "opening".to_string()
        } else {
            format!("step {i} {:?}", case.steps.get(i - 1))
        };
        let frame = dumped.get(i).map_or("", |d| d.1.as_str());
        failures.push(format!(
            "{}: {:?}, {step}: answered {}, recorded {}\n  the Rust frame: {frame}\n  the Go frames: FZT_SUITE_DUMP={:?} go test ./host -run TestSharedCases -v (fzt-terminal)",
            path.display(),
            case.name,
            dumped.get(i).map_or("nothing", |d| d.0.as_str()),
            case.want.get(i).map_or("nothing", String::as_str),
            case.name,
        ));
    }
    failures
}

fn suite_dir() -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR"))
        .join("..")
        .join("testdata")
        .join("host")
}

fn check(failures: Vec<String>) {
    if !failures.is_empty() {
        let shown: Vec<_> = failures.iter().take(5).cloned().collect();
        panic!(
            "{} cases differ from the Go fzt's answers:\n\n{}",
            failures.len(),
            shown.join("\n\n")
        );
    }
}

#[test]
fn written_cases() {
    check(replay(suite_dir().join("cases.json")));
}

#[test]
fn random_cases() {
    check(replay(suite_dir().join("random.json")));
}

#[test]
fn cases_named_by_fzt_suite_file() {
    if let Ok(path) = std::env::var("FZT_SUITE_FILE") {
        check(replay(PathBuf::from(path)));
    }
}
