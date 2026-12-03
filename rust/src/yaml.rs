//! Menus in fzt's YAML tree format (Go: core/yaml.go, read by yaml.v3).
//!
//! A value is read as yaml.v3 reads it into the Go fzt's fields: at the top
//! level a scalar is its text as written; under `children`, which the Go fzt
//! decodes generically and encodes again, a number or boolean comes back in
//! yaml.v3's spelling (`0x1F` as `31`, `True` as `true`).

use std::collections::HashMap;

use yaml_rust2::parser::{Event, MarkedEventReceiver, Parser};
use yaml_rust2::scanner::{Marker, TScalarStyle};

use crate::state::{Item, ItemAction};

#[derive(Clone, Debug)]
enum Node {
    /// Its text, and whether it is plain (unquoted, untagged) so it resolves
    /// to a type; a `!!str` tag or quotes make it a string.
    Scalar(String, bool),
    Seq(Vec<Node>),
    Map(Vec<(Node, Node)>),
}

#[derive(Default)]
struct Builder {
    stack: Vec<(Node, usize)>,
    anchors: HashMap<usize, Node>,
    doc: Option<Node>,
    docs: usize,
    pending_key: Vec<Option<Node>>,
}

impl Builder {
    fn finish(&mut self, node: Node, anchor: usize) {
        if anchor > 0 {
            self.anchors.insert(anchor, node.clone());
        }
        match self.stack.last_mut() {
            Some((Node::Seq(items), _)) => items.push(node),
            Some((Node::Map(pairs), _)) => {
                let slot = self.pending_key.last_mut().expect("a mapping");
                match slot.take() {
                    None => *slot = Some(node),
                    Some(key) => pairs.push((key, node)),
                }
            }
            _ => {
                if self.docs == 1 && self.doc.is_none() {
                    self.doc = Some(node);
                }
            }
        }
    }
}

impl MarkedEventReceiver for Builder {
    fn on_event(&mut self, ev: Event, _mark: Marker) {
        match ev {
            Event::DocumentStart => self.docs += 1,
            Event::Scalar(value, style, anchor, tag) => {
                let tagged_str = tag.as_ref().is_some_and(|t| t.suffix == "str");
                let plain = style == TScalarStyle::Plain && !tagged_str;
                self.finish(Node::Scalar(value, plain), anchor);
            }
            Event::SequenceStart(anchor, _) => self.stack.push((Node::Seq(Vec::new()), anchor)),
            Event::MappingStart(anchor, _) => {
                self.stack.push((Node::Map(Vec::new()), anchor));
                self.pending_key.push(None);
            }
            Event::SequenceEnd => {
                if let Some((node, anchor)) = self.stack.pop() {
                    self.finish(node, anchor);
                }
            }
            Event::MappingEnd => {
                self.pending_key.pop();
                if let Some((node, anchor)) = self.stack.pop() {
                    self.finish(node, anchor);
                }
            }
            Event::Alias(id) => {
                let node = self
                    .anchors
                    .get(&id)
                    .cloned()
                    .unwrap_or(Node::Scalar(String::new(), true));
                self.finish(node, 0);
            }
            _ => {}
        }
    }
}

/// What yaml.v3 resolves a plain scalar to.
enum Resolved {
    Null,
    Bool(bool),
    Int(i128),
    Float(f64),
    Str,
}

fn resolve(text: &str) -> Resolved {
    match text {
        "" | "~" | "null" | "Null" | "NULL" => return Resolved::Null,
        "true" | "True" | "TRUE" => return Resolved::Bool(true),
        "false" | "False" | "FALSE" => return Resolved::Bool(false),
        ".inf" | ".Inf" | ".INF" | "+.inf" | "+.Inf" | "+.INF" => {
            return Resolved::Float(f64::INFINITY);
        }
        "-.inf" | "-.Inf" | "-.INF" => return Resolved::Float(f64::NEG_INFINITY),
        ".nan" | ".NaN" | ".NAN" => return Resolved::Float(f64::NAN),
        _ => {}
    }
    let first = text.as_bytes()[0];
    if first == b'.' {
        return parse_float(text).map_or(Resolved::Str, Resolved::Float);
    }
    if !(first.is_ascii_digit() || first == b'+' || first == b'-') {
        return Resolved::Str;
    }
    let plain = text.replace('_', "");
    if let Some(i) = parse_go_int(&plain) {
        return Resolved::Int(i);
    }
    if is_yaml_float(&plain)
        && let Some(f) = parse_float(&plain)
    {
        return Resolved::Float(f);
    }
    Resolved::Str
}

/// Go's `strconv.ParseInt(s, 0, 64)`, then `ParseUint(s, 0, 64)`.
fn parse_go_int(s: &str) -> Option<i128> {
    let (neg, digits) = match s.as_bytes().first()? {
        b'-' => (true, &s[1..]),
        b'+' => (false, &s[1..]),
        _ => (false, s),
    };
    let lower = digits.to_ascii_lowercase();
    let (radix, body) = if let Some(b) = lower.strip_prefix("0x") {
        (16, b.to_string())
    } else if let Some(b) = lower.strip_prefix("0o") {
        (8, b.to_string())
    } else if let Some(b) = lower.strip_prefix("0b") {
        (2, b.to_string())
    } else if lower.len() > 1 && lower.starts_with('0') {
        (8, lower[1..].to_string())
    } else {
        (10, lower.clone())
    };
    if body.is_empty() || !body.chars().all(|c| c.is_digit(radix)) {
        return None;
    }
    let v = u128::from_str_radix(&body, radix).ok()?;
    if neg {
        (v <= i64::MAX as u128 + 1).then(|| -(v as i128))
    } else if v <= u64::MAX as u128 && (s.as_bytes()[0] != b'+' || v <= i64::MAX as u128) {
        Some(v as i128)
    } else {
        None
    }
}

/// yaml.v3's float pattern: `^[-+]?(\.[0-9]+|[0-9]+(\.[0-9]*)?)([eE][-+]?[0-9]+)?$`.
fn is_yaml_float(s: &str) -> bool {
    let b = s.as_bytes();
    let mut i = 0;
    if i < b.len() && (b[i] == b'-' || b[i] == b'+') {
        i += 1;
    }
    let digits = |i: &mut usize| {
        let start = *i;
        while *i < b.len() && b[*i].is_ascii_digit() {
            *i += 1;
        }
        *i - start
    };
    if i < b.len() && b[i] == b'.' {
        i += 1;
        if digits(&mut i) == 0 {
            return false;
        }
    } else {
        if digits(&mut i) == 0 {
            return false;
        }
        if i < b.len() && b[i] == b'.' {
            i += 1;
            digits(&mut i);
        }
    }
    if i < b.len() && (b[i] == b'e' || b[i] == b'E') {
        i += 1;
        if i < b.len() && (b[i] == b'-' || b[i] == b'+') {
            i += 1;
        }
        if digits(&mut i) == 0 {
            return false;
        }
    }
    i == b.len()
}

fn parse_float(s: &str) -> Option<f64> {
    s.parse::<f64>().ok()
}

/// Go's `strconv.FormatFloat(f, 'g', -1, 64)` as yaml.v3 writes it.
fn format_float(f: f64) -> String {
    if f.is_nan() {
        return ".nan".into();
    }
    if f.is_infinite() {
        return if f > 0.0 {
            ".inf".into()
        } else {
            "-.inf".into()
        };
    }
    if f == 0.0 {
        return if f.is_sign_negative() {
            "-0".into()
        } else {
            "0".into()
        };
    }
    let sci = format!("{:e}", f.abs());
    let (mantissa, exp) = sci.split_once('e').expect("an exponent");
    let exp: i32 = exp.parse().expect("a number");
    let digits: String = mantissa.chars().filter(|c| *c != '.').collect();
    let sign = if f < 0.0 { "-" } else { "" };
    if !(-4..6).contains(&exp) {
        let mut m = digits[..1].to_string();
        if digits.len() > 1 {
            m.push('.');
            m.push_str(&digits[1..]);
        }
        let es = if exp < 0 { '-' } else { '+' };
        return format!("{sign}{m}e{es}{:02}", exp.abs());
    }
    let dp = exp + 1;
    let nd = digits.len() as i32;
    let body = if dp <= 0 {
        format!("0.{}{}", "0".repeat((-dp) as usize), digits)
    } else if dp >= nd {
        format!("{}{}", digits, "0".repeat((dp - nd) as usize))
    } else {
        format!("{}.{}", &digits[..dp as usize], &digits[dp as usize..])
    };
    format!("{sign}{body}")
}

/// A scalar read into a string field: its text, or with `generic` (under
/// `children`) yaml.v3's spelling of what it resolves to. None for null.
fn scalar_string(text: &str, plain: bool, generic: bool) -> Option<String> {
    if !plain {
        return Some(text.to_string());
    }
    match resolve(text) {
        Resolved::Null => None,
        _ if !generic => Some(text.to_string()),
        Resolved::Bool(b) => Some(b.to_string()),
        Resolved::Int(i) => Some(i.to_string()),
        Resolved::Float(f) => Some(format_float(f)),
        Resolved::Str => Some(text.to_string()),
    }
}

fn kind(node: &Node) -> &'static str {
    match node {
        Node::Scalar(..) => "!!str",
        Node::Seq(_) => "!!seq",
        Node::Map(_) => "!!map",
    }
}

fn string_field(node: &Node, generic: bool) -> Result<String, String> {
    match node {
        Node::Scalar(text, plain) => Ok(scalar_string(text, *plain, generic).unwrap_or_default()),
        other => Err(format!("cannot unmarshal {} into string", kind(other))),
    }
}

fn bool_field(node: &Node) -> Result<bool, String> {
    let Node::Scalar(text, plain) = node else {
        return Err(format!("cannot unmarshal {} into bool", kind(node)));
    };
    if *plain {
        match resolve(text) {
            Resolved::Null => return Ok(false),
            Resolved::Bool(b) => return Ok(b),
            _ => {}
        }
    }
    match text.as_str() {
        "y" | "Y" | "yes" | "Yes" | "YES" | "on" | "On" | "ON" => Ok(true),
        "n" | "N" | "no" | "No" | "NO" | "off" | "Off" | "OFF" => Ok(false),
        _ => Err(format!("cannot unmarshal !!str `{text}` into bool")),
    }
}

fn is_null(node: &Node) -> bool {
    matches!(node, Node::Scalar(text, true) if matches!(resolve(text), Resolved::Null))
}

#[derive(Default)]
struct Entry {
    name: String,
    description: String,
    url: String,
    action: String,
    hidden: bool,
    quick: bool,
    input: String,
    tags: Option<Vec<String>>,
    checklist: bool,
    ticked: bool,
    children: Option<Node>,
}

fn entries(node: &Node, generic: bool) -> Result<Vec<Entry>, String> {
    match node {
        n if is_null(n) => Ok(Vec::new()),
        Node::Seq(items) => items.iter().map(|n| entry(n, generic)).collect(),
        other => Err(format!(
            "cannot unmarshal {} into []core.YAMLEntry",
            kind(other)
        )),
    }
}

fn entry(node: &Node, generic: bool) -> Result<Entry, String> {
    let mut e = Entry::default();
    let pairs = match node {
        n if is_null(n) => return Ok(e),
        Node::Map(pairs) => pairs,
        Node::Scalar(text, _) => {
            return Err(format!(
                "cannot unmarshal !!str `{text}` into core.YAMLEntry"
            ));
        }
        Node::Seq(_) => return Err("cannot unmarshal !!seq into core.YAMLEntry".into()),
    };
    let mut seen = std::collections::HashSet::new();
    for (key, value) in pairs {
        let Node::Scalar(key, _) = key else { continue };
        if !seen.insert(key.clone()) {
            return Err(format!("mapping key \"{key}\" already defined"));
        }
        match key.as_str() {
            "name" => e.name = string_field(value, generic)?,
            "description" => e.description = string_field(value, generic)?,
            "url" => e.url = string_field(value, generic)?,
            "action" => e.action = string_field(value, generic)?,
            "input" => e.input = string_field(value, generic)?,
            "hidden" => e.hidden = bool_field(value)?,
            "quick" => e.quick = bool_field(value)?,
            "checklist" => e.checklist = bool_field(value)?,
            "ticked" => e.ticked = bool_field(value)?,
            "tags" => {
                e.tags = match value {
                    n if is_null(n) => None,
                    Node::Seq(items) => Some(
                        items
                            .iter()
                            .map(|n| string_field(n, generic))
                            .collect::<Result<Vec<_>, _>>()?,
                    ),
                    other => return Err(format!("cannot unmarshal {} into []string", kind(other))),
                }
            }
            "children" => e.children = (!is_null(value)).then(|| value.clone()),
            _ => {}
        }
    }
    Ok(e)
}

fn flatten(
    entries: Vec<Entry>,
    depth: isize,
    parent: isize,
    parent_path: &str,
    items: &mut Vec<Item>,
) -> Result<(), String> {
    for e in entries {
        let mut fields = vec![e.name.clone()];
        if !e.description.is_empty() {
            fields.push(e.description.clone());
        }
        let my_idx = items.len();
        let path = if parent_path.is_empty() {
            e.name.clone()
        } else {
            format!("{parent_path} › {}", e.name)
        };
        let action = if !e.url.is_empty() {
            Some(ItemAction {
                kind: "url".into(),
                target: e.url.clone(),
            })
        } else if !e.action.is_empty() {
            Some(ItemAction {
                kind: "command".into(),
                target: e.action.clone(),
            })
        } else {
            None
        };
        items.push(Item {
            fields,
            depth,
            parent_idx: parent,
            has_children: e.children.is_some(),
            path: path.clone(),
            action,
            hidden: e.hidden,
            quick: e.quick,
            input: e.input,
            tags: e.tags,
            checklist: e.checklist,
            ticked: e.ticked,
            property_of: -1,
            ..Default::default()
        });
        if parent >= 0 {
            items[parent as usize].children.push(my_idx);
        }
        match &e.children {
            // yaml.v3 decodes children into an interface{}: only a string
            // goes the file route (refused here, as in Go's
            // LoadYAMLFromString); a number, bool or timestamp is a folder
            // with nothing in it.
            Some(Node::Scalar(text, plain)) if !*plain || children_is_string(text) => {
                return Err(format!(
                    "resolving children for {}: menus given as text can't name files",
                    gostrings::strconv::quote(&e.name)
                ));
            }
            Some(node @ Node::Seq(_)) => {
                let inline = entries_of(node).map_err(|err| {
                    format!(
                        "parsing inline children for {}: {err}",
                        gostrings::strconv::quote(&e.name)
                    )
                })?;
                flatten(inline, depth + 1, my_idx as isize, &path, items)?;
            }
            _ => {}
        }
    }
    Ok(())
}

/// Whether a plain scalar under `children` decodes to a Go string: what
/// yaml.v3 resolves to neither null, bool, int, float nor timestamp.
fn children_is_string(text: &str) -> bool {
    !is_yaml_timestamp(text) && matches!(resolve(text), Resolved::Str)
}

/// yaml.v3's parseTimestamp: four digits and a dash, then what Go's
/// time.Parse takes for one of `2006-1-2T15:4:5.999999999Z07:00`, the same
/// with `t`, `2006-1-2 15:4:5.999999999` or `2006-1-2`.
fn is_yaml_timestamp(s: &str) -> bool {
    let b = s.as_bytes();
    if b.len() < 5 || !b[..4].iter().all(u8::is_ascii_digit) || b[4] != b'-' {
        return false;
    }
    // Go's getnum: one digit, or two when the second is one.
    fn num(v: &[u8]) -> Option<(u32, &[u8])> {
        let d = |i: usize| {
            v.get(i)
                .filter(|c| c.is_ascii_digit())
                .map(|c| (c - b'0') as u32)
        };
        let a = d(0)?;
        match d(1) {
            Some(c) => Some((a * 10 + c, &v[2..])),
            None => Some((a, &v[1..])),
        }
    }
    fn lit(v: &[u8], c: u8) -> Option<&[u8]> {
        (v.first() == Some(&c)).then(|| &v[1..])
    }
    let year: u32 = s[..4].parse().unwrap_or(0);
    fn date(v: &[u8]) -> Option<(u32, u32, &[u8])> {
        let (month, v) = num(v)?;
        let v = lit(v, b'-')?;
        let (day, v) = num(v)?;
        if !(1..=12).contains(&month) || day > 31 {
            return None;
        }
        Some((month, day, v))
    }
    let days_in = |m: u32| match m {
        2 if (year.is_multiple_of(4) && !year.is_multiple_of(100)) || year.is_multiple_of(400) => {
            29
        }
        2 => 28,
        4 | 6 | 9 | 11 => 30,
        _ => 31,
    };
    fn clock(v: &[u8]) -> Option<&[u8]> {
        let (h, v) = num(v)?;
        let v = lit(v, b':')?;
        let (m, v) = num(v)?;
        let v = lit(v, b':')?;
        let (sec, mut v) = num(v)?;
        if h >= 24 || m >= 60 || sec >= 60 {
            return None;
        }
        // An optional fraction: a period or comma and digits.
        if v.len() >= 2 && (v[0] == b'.' || v[0] == b',') && v[1].is_ascii_digit() {
            let mut i = 1;
            while i < v.len() && v[i].is_ascii_digit() {
                i += 1;
            }
            v = &v[i..];
        }
        Some(v)
    }
    let zone = |v: &[u8]| -> Option<()> {
        if v == b"Z" {
            return Some(());
        }
        if v.len() != 6 || !(v[0] == b'+' || v[0] == b'-') || v[3] != b':' {
            return None;
        }
        let two = |i: usize| {
            (v[i].is_ascii_digit() && v[i + 1].is_ascii_digit())
                .then(|| (v[i] - b'0') * 10 + (v[i + 1] - b'0'))
        };
        let (h, m) = (two(1)?, two(4)?);
        (h <= 24 && m <= 60).then_some(())
    };
    let rest = &b[5..];
    let Some((month, day, after)) = date(rest) else {
        return false;
    };
    if day < 1 || day > days_in(month) {
        return false;
    }
    if after.is_empty() {
        return true;
    }
    match after[0] {
        b'T' | b't' => clock(&after[1..]).and_then(zone).is_some(),
        b' ' => clock(&after[1..]).is_some_and(<[u8]>::is_empty),
        _ => false,
    }
}

fn entries_of(node: &Node) -> Result<Vec<Entry>, String> {
    entries(node, true)
}

/// Reads a menu in fzt's YAML tree format into a flat list of items.
pub fn load_yaml_from_str(content: &str) -> Result<Vec<Item>, String> {
    let mut builder = Builder::default();
    let mut parser = Parser::new_from_str(content);
    parser
        .load(&mut builder, true)
        .map_err(|e| format!("parsing YAML: {e}"))?;
    let Some(doc) = builder.doc else {
        return Ok(Vec::new());
    };
    let top = entries(&doc, false).map_err(|e| format!("parsing YAML: {e}"))?;
    let mut items = Vec::new();
    flatten(top, 0, -1, "", &mut items)?;
    Ok(items)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_a_tree() {
        let items = load_yaml_from_str(
            "- name: radio\n  description: Radios\n  children:\n    - {name: ambient, action: radio-random}\n- name: search\n  url: https://x\n",
        )
        .unwrap();
        assert_eq!(items.len(), 3);
        assert_eq!(items[0].children, vec![1]);
        assert_eq!(items[1].parent_idx, 0);
        assert_eq!(items[1].path, "radio › ambient");
        assert_eq!(items[2].action.as_ref().unwrap().kind, "url");
    }

    #[test]
    fn spells_values_as_yaml_v3_does() {
        let items = load_yaml_from_str(
            "- name: 0x1F\n  children:\n    - name: 0x1F\n    - name: 1e6\n    - name: True\n",
        )
        .unwrap();
        assert_eq!(items[0].fields[0], "0x1F");
        assert_eq!(items[1].fields[0], "31");
        assert_eq!(items[2].fields[0], "1e+06");
        assert_eq!(items[3].fields[0], "true");
    }

    #[test]
    fn formats_floats_as_go() {
        assert_eq!(format_float(1000.0), "1000");
        assert_eq!(format_float(1.5), "1.5");
        assert_eq!(format_float(0.00001), "1e-05");
        assert_eq!(format_float(123456.0), "123456");
        assert_eq!(format_float(1234567.0), "1.234567e+06");
    }

    /// What the Go fzt answers for each `children` value, recorded from it:
    /// accepted (a folder, or a leaf for null) or refused (a string, which
    /// would name a file).
    #[test]
    fn children_values_as_go_answers() {
        for (value, accepted) in [
            ("3", true),
            ("-3", true),
            ("0x1F", true),
            ("0o17", true),
            ("1_000", true),
            ("1.5", true),
            (".5", true),
            ("1e3", true),
            ("true", true),
            ("False", true),
            ("yes", false),
            ("no", false),
            ("on", false),
            ("~", true),
            ("null", true),
            ("", true),
            ("''", false),
            ("\"3\"", false),
            ("!!str 3", false),
            ("abc", false),
            ("2001-12-14", true),
            ("2001-2-3", true),
            ("2001-13-01", false),
            ("2001-02-29", false),
            ("2000-02-29", true),
            ("2001-12-14T21:59:43.10Z", true),
            ("2001-12-14t21:59:43.10-05:00", true),
            ("2001-12-14 21:59:43.10", true),
            ("2001-12-14 21:59:43.10 -5", false),
            ("2001-12-14T21:59:43Z", true),
            ("2001-12-14T24:00:00Z", false),
            ("2001-12-14T21:59:43+25:00", false),
            ("2001-12-14T1:2:3Z", true),
            ("2001-12-14x", false),
            ("20011-12-14", false),
            ("200-12-14", false),
            ("2001-12-14T21:59:43", false),
            ("2001-12-14 21:59", false),
            ("2001-1-1 1:1:1,5", true),
            (".inf", true),
            ("-.inf", true),
            (".nan", true),
            ("+12", true),
            ("0b101", true),
            ("9223372036854775808", true),
            ("18446744073709551616", true),
            ("{}", true),
            ("[]", true),
            ("{a: 1}", true),
            ("!!int 3", true),
            ("2001-12-14T21:59:43.1234567890123Z", true),
            ("1:20", false),
            ("0777", true),
        ] {
            let menu = format!(
                "- name: x
  children: {value}"
            );
            assert_eq!(
                load_yaml_from_str(&menu).is_ok(),
                accepted,
                "children: {value}"
            );
        }
    }

    #[test]
    fn a_bad_menu_is_an_error() {
        assert!(load_yaml_from_str("name: x").is_err());
        assert!(load_yaml_from_str("- [a]").is_err());
        assert!(load_yaml_from_str("").unwrap().is_empty());
    }
}
