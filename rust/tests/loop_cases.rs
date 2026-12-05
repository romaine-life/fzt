//! The menu loop's recorded cases (testdata/loop, recorded from the Go
//! fzt-terminal's sessionLoop by its tui/loopcases_test.go): each menu is
//! run on this fzt's own loop ([`fzt::terminal::run_loop_on`] over a served
//! terminal), the same keys are sent as a terminal sends them, and every
//! screen (drawn with the title's flash left out) and every pick must be the
//! Go one. They hold the item editor, rows in their own colours from ANSI
//! input and the palette's commands with no config folder (ATT-139).
#![cfg(feature = "terminal")]

use std::sync::mpsc;
use std::sync::{Arc, Mutex};
use std::time::Duration;

use fzt::column::parse_lines;
use fzt::draw::draw_unified;
use fzt::screen::MemScreen;
use fzt::state::{CommandItem, Config, Item};
use fzt::terminal::{Pick, run_loop_on, served};
use serde::Deserialize;

#[derive(Deserialize)]
struct File {
    engine_version: String,
    cases: Vec<Case>,
}

#[derive(Deserialize)]
struct Command {
    #[serde(rename = "Name")]
    name: String,
    #[serde(rename = "Description")]
    description: String,
    #[serde(rename = "Action")]
    action: String,
    #[serde(rename = "Children", default)]
    children: Option<Vec<Command>>,
}

impl Command {
    fn item(&self) -> CommandItem {
        CommandItem {
            name: self.name.clone(),
            description: self.description.clone(),
            action: self.action.clone(),
            children: self.children.iter().flatten().map(Command::item).collect(),
        }
    }
}

#[derive(Deserialize)]
struct Case {
    name: String,
    #[serde(default)]
    yaml: String,
    #[serde(default)]
    lines: Vec<String>,
    #[serde(default)]
    tiered: bool,
    #[serde(default)]
    ansi: bool,
    #[serde(default)]
    border: bool,
    #[serde(default)]
    app: bool,
    w: isize,
    h: isize,
    steps: Vec<String>,
    #[serde(default)]
    commands: Option<Vec<Command>>,
    screens: Vec<String>,
    picks: Vec<Option<Vec<String>>>,
}

/// Depth-prefixed rows linked as fzt's picker links them.
fn link_tree(rows: &mut [Item]) {
    let mut stack: Vec<usize> = Vec::new();
    for i in 0..rows.len() {
        while let Some(&top) = stack.last() {
            if rows[top].depth >= rows[i].depth {
                stack.pop();
            } else {
                break;
            }
        }
        rows[i].parent_idx = -1;
        rows[i].path = rows[i].fields[0].clone();
        if let Some(&p) = stack.last() {
            rows[i].parent_idx = p as isize;
            rows[i].path = format!("{} › {}", rows[p].path, rows[i].fields[0]);
            rows[p].children.push(i);
            rows[p].has_children = true;
        }
        stack.push(i);
    }
}

/// A step's bytes, as a terminal sends them through tmux.
fn step_bytes(step: &str) -> Vec<u8> {
    let (kind, arg) = step.split_once(':').unwrap();
    if kind == "t" {
        return arg.as_bytes().to_vec();
    }
    match arg {
        "enter" => b"\r".to_vec(),
        "shift-enter" => b"\x1b[13;2u".to_vec(),
        "esc" => b"\x1b[27u".to_vec(),
        "up" => b"\x1b[A".to_vec(),
        "down" => b"\x1b[B".to_vec(),
        "right" => b"\x1b[C".to_vec(),
        "left" => b"\x1b[D".to_vec(),
        "bs" => b"\x7f".to_vec(),
        "shift-bs" => b"\x1b[127;2u".to_vec(),
        "tab" => b"\t".to_vec(),
        "ctrl-u" => b"\x15".to_vec(),
        "ctrl-c" => b"\x03".to_vec(),
        other => panic!("no key {other}"),
    }
}

fn config(case: &Case) -> Config {
    let mut cfg = Config {
        tiered: true,
        depth_penalty: 5,
        border: case.border,
        env_tags: vec!["terminal".into()],
        ..Default::default()
    };
    if case.app {
        cfg.frontend_name = "automate".into();
        cfg.frontend_version = "v0.0.0-app".into();
        cfg.frontend_commands = case.commands.iter().flatten().map(Command::item).collect();
    } else {
        cfg.hide_palette = true;
    }
    cfg
}

/// Plays a case on the Rust loop: its screens and picks.
fn play(case: &Case, engine: &str) -> (Vec<String>, Vec<Vec<String>>) {
    let items = if !case.yaml.is_empty() {
        fzt::yaml::load_yaml_from_str(&case.yaml).unwrap()
    } else {
        let mut items = parse_lines(&case.lines, "\t", case.tiered, case.ansi);
        if case.tiered {
            link_tree(&mut items);
        }
        items
    };
    let cfg = config(case);
    let (screen, input) = served(case.w, case.h, Box::new(std::io::sink()));
    let picks: Arc<Mutex<Vec<Pick>>> = Arc::default();
    let (live_tx, live_rx) = mpsc::channel();
    let (loop_cfg, loop_picks, engine_owned) = (cfg.clone(), picks.clone(), engine.to_string());
    let runner = std::thread::spawn(move || {
        run_loop_on(
            screen,
            items,
            loop_cfg,
            &engine_owned,
            |live| live_tx.send(live.clone()).unwrap(),
            |p, _| loop_picks.lock().unwrap().push(p),
        )
        .unwrap();
    });
    let live = live_rx.recv().unwrap();
    let (w, h) = (case.w, case.h);
    let barrier = |cfg: &Config| -> String {
        let (tx, rx) = mpsc::channel();
        let cfg = cfg.clone();
        live.update(move |s| {
            let pulse = s.pulse_until;
            s.pulse_until = 0;
            let mut m = MemScreen::new(w, h);
            draw_unified(&mut m, s, &cfg, w, 0, h);
            s.pulse_until = pulse;
            let _ = tx.send(format!("{} {}\n{}", m.cursor_x, m.cursor_y, m.to_ansi()));
        });
        rx.recv_timeout(Duration::from_secs(10))
            .unwrap_or_else(|_| panic!("{}: the loop didn't answer", case.name))
    };
    let mut screens = vec![barrier(&cfg)];
    let mut got_picks = vec![Vec::new()];
    for step in &case.steps {
        input.input(&step_bytes(step));
        screens.push(barrier(&cfg));
        let drained: Vec<String> = picks
            .lock()
            .unwrap()
            .drain(..)
            .flat_map(|p| [p.kind, p.output])
            .collect();
        got_picks.push(drained);
    }
    live.close();
    runner.join().unwrap();
    (screens, got_picks)
}

#[test]
fn the_loop_answers_as_the_go_loop() {
    let path = concat!(env!("CARGO_MANIFEST_DIR"), "/../testdata/loop/cases.json");
    let file: File = serde_json::from_str(&std::fs::read_to_string(path).unwrap()).unwrap();
    let mut failed = Vec::new();
    let mut screens_total = 0;
    for case in &file.cases {
        let (screens, picks) = play(case, &file.engine_version);
        screens_total += screens.len();
        let want_picks: Vec<Vec<String>> = case
            .picks
            .iter()
            .map(|p| p.clone().unwrap_or_default())
            .collect();
        if let Some(i) = (0..screens.len().max(case.screens.len()))
            .find(|&i| screens.get(i) != case.screens.get(i))
        {
            failed.push(format!(
                "{}: screen {i} differs\n--- go\n{}\n--- rust\n{}",
                case.name,
                case.screens.get(i).map_or("nothing", String::as_str),
                screens.get(i).map_or("nothing", String::as_str)
            ));
        } else if picks != want_picks {
            failed.push(format!(
                "{}: picks differ\n--- go\n{want_picks:?}\n--- rust\n{picks:?}",
                case.name
            ));
        }
    }
    assert!(
        failed.is_empty(),
        "{} of {} cases differ:\n{}",
        failed.len(),
        file.cases.len(),
        failed.join("\n\n")
    );
    eprintln!(
        "{} cases, {screens_total} screens identical",
        file.cases.len()
    );
}
