//! Terminal input as the Go fzt reads it (tcell v2.13's inputProcessor,
//! input.go, with its key normalising in key.go): characters in, keys, mouse
//! clicks and paste markers out. tcell reads a Windows console in virtual
//! terminal input mode and parses the escape sequences itself, asking the
//! terminal for three keyboard protocols (xterm's modifyOtherKeys, kitty's
//! CSI u and win32-input-mode), which is how Shift+Enter and Shift+Backspace
//! reach fzt through tmux. The keys fzt doesn't bind come out as
//! [`TKey::Other`]; the engine takes them as a key that does nothing.

/// A key, as far as fzt tells keys apart.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TKey {
    Rune,
    Enter,
    Escape,
    Tab,
    Backtab,
    Backspace,
    Delete,
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
    PgUp,
    PgDn,
    /// Ctrl and a letter: its lower-case letter is the event's character.
    Ctrl,
    /// Any other key (a function key, Insert, a lone modifier).
    Other,
}

pub const MOD_SHIFT: u8 = 1;
pub const MOD_CTRL: u8 = 2;
pub const MOD_ALT: u8 = 4;
pub const MOD_META: u8 = 8;

/// What the terminal sent.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum TermEvent {
    Key {
        key: TKey,
        ch: char,
        mods: u8,
    },
    /// A mouse button (1 left, 2 middle, 3 right; 0 none, a release) or the
    /// wheel (4 up, 5 down, 6 left, 7 right), at a cell.
    Mouse {
        x: isize,
        y: isize,
        button: u8,
        mods: u8,
    },
    Paste(bool),
    Focus(bool),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum State {
    Init,
    Esc,
    Csi,
    Osc,
    Str,
    St,
    Ss2,
    Ss3,
    Lfk,
}

/// The parser: feed it what the terminal sent; it answers events.
#[derive(Debug)]
pub struct Input {
    state: State,
    str_state: State,
    params: Vec<u8>,
    interm: Vec<u8>,
    escaped: bool,
    btn_down: bool,
    surrogate: u32,
    pending_utf16: Option<u16>,
    utf8: Vec<u8>,
    rows: isize,
    cols: isize,
    nested: Option<Box<Input>>,
    out: Vec<TermEvent>,
}

impl Default for Input {
    fn default() -> Self {
        Input {
            state: State::Init,
            str_state: State::Init,
            params: Vec::new(),
            interm: Vec::new(),
            escaped: false,
            btn_down: false,
            surrogate: 0,
            pending_utf16: None,
            utf8: Vec::new(),
            rows: 1,
            cols: 1,
            nested: None,
            out: Vec::new(),
        }
    }
}

/// An event as tcell's NewEventKey makes it: control characters as their
/// keys, Ctrl and a letter as Ctrl, a shifted character without its Shift,
/// Shift+Tab as Backtab.
fn key_event(mut key: TKey, mut ch: char, mut mods: u8) -> TermEvent {
    if key == TKey::Rune && ((ch as u32) < 0x20 || ch == '\x7f') {
        let c = ch as u32;
        match c {
            0x08 | 0x7f => {
                key = TKey::Backspace;
                ch = '\0';
            }
            0x09 => {
                key = TKey::Tab;
                ch = '\0';
            }
            0x0d => {
                key = TKey::Enter;
                ch = '\0';
            }
            0x1b => {
                key = TKey::Escape;
                ch = '\0';
            }
            0x00 => {
                key = TKey::Other;
                ch = '\0';
                if mods == 0 {
                    mods = MOD_CTRL;
                }
            }
            _ if (0x01..=0x1a).contains(&c) => {
                key = TKey::Ctrl;
                ch = char::from_u32(c + 0x60).unwrap_or('\0');
                if mods == 0 {
                    mods = MOD_CTRL;
                }
            }
            _ => {
                key = TKey::Other;
                ch = '\0';
                if mods == 0 {
                    mods = MOD_CTRL;
                }
            }
        }
    }
    if key == TKey::Rune && mods == MOD_CTRL && ch.is_ascii_alphabetic() {
        key = TKey::Ctrl;
        ch = ch.to_ascii_lowercase();
    }
    if key == TKey::Rune && mods == MOD_SHIFT && ch != '\0' {
        mods = 0;
    }
    if key == TKey::Ctrl && mods & MOD_SHIFT != 0 {
        ch = ch.to_ascii_uppercase();
    }
    if key == TKey::Tab && mods & MOD_SHIFT != 0 {
        key = TKey::Backtab;
        mods &= !MOD_SHIFT;
    }
    TermEvent::Key { key, ch, mods }
}

/// The key a control code stands for (tcell's Key(n) for n < 0x20 or 0x7f).
fn control_key(n: u32, mods: u8) -> TermEvent {
    match n {
        0x08 | 0x7f => TermEvent::Key {
            key: TKey::Backspace,
            ch: '\0',
            mods,
        },
        0x09 => key_event(TKey::Tab, '\0', mods),
        0x0d => TermEvent::Key {
            key: TKey::Enter,
            ch: '\0',
            mods,
        },
        0x1b => TermEvent::Key {
            key: TKey::Escape,
            ch: '\0',
            mods,
        },
        0x01..=0x1a => TermEvent::Key {
            key: TKey::Ctrl,
            ch: char::from_u32(n + 0x60).unwrap_or('\0'),
            mods,
        },
        _ => TermEvent::Key {
            key: TKey::Other,
            ch: '\0',
            mods,
        },
    }
}

/// The keys CSI sequences name (tcell's csiAllKeys), by final byte and first
/// parameter: the ones fzt binds, the rest as Other, with the modifier a
/// sequence carries in itself.
fn csi_key(mode: char, p: i64) -> Option<(TKey, u8)> {
    use TKey::*;
    Some(match (mode, p) {
        ('A', 0) => (Up, 0),
        ('B', 0) => (Down, 0),
        ('C', 0) => (Right, 0),
        ('D', 0) => (Left, 0),
        ('F', 0) => (End, 0),
        ('H', 0) => (Home, 0),
        ('L', 0) | ('P', 0) | ('Q', 0) | ('S', 0) => (Other, 0),
        ('Z', 0) => (Backtab, 0),
        ('a', 0) => (Up, MOD_SHIFT),
        ('b', 0) => (Down, MOD_SHIFT),
        ('c', 0) => (Right, MOD_SHIFT),
        ('d', 0) => (Left, MOD_SHIFT),
        ('q', 146) => (End, 0),
        ('q', 150) => (PgUp, 0),
        ('q', 154) => (PgDn, 0),
        ('q', 1..=36) | ('q', 144) => (Other, 0),
        ('z', 214) => (Home, 0),
        ('z', 216) => (PgUp, 0),
        ('z', 220) => (End, 0),
        ('z', 222) => (PgDn, 0),
        ('z', 224..=235) | ('z', 247) => (Other, 0),
        ('^', 7) => (Home, MOD_CTRL),
        ('^', 8) => (End, MOD_CTRL),
        ('^', 11..=15) | ('^', 17..=21) | ('^', 23..=26) | ('^', 28..=29) | ('^', 31..=34) => {
            (Other, 0)
        }
        ('@', 23) | ('@', 24) => (Other, 0),
        ('$', 2) => (Other, MOD_SHIFT),
        ('$', 3) => (Delete, MOD_SHIFT),
        ('$', 7) => (Home, MOD_SHIFT),
        ('$', 8) => (End, MOD_SHIFT),
        ('$', 23) | ('$', 24) => (Other, 0),
        ('~', 1) | ('~', 7) => (Home, 0),
        ('~', 2) => (Other, 0),
        ('~', 3) => (Delete, 0),
        ('~', 4) | ('~', 8) => (End, 0),
        ('~', 5) => (PgUp, 0),
        ('~', 6) => (PgDn, 0),
        ('~', 11..=15) | ('~', 17..=21) | ('~', 23..=26) | ('~', 28..=29) | ('~', 31..=34) => {
            (Other, 0)
        }
        _ => return None,
    })
}

/// SS3 keys (application mode, older terminals).
fn ss3_key(c: char) -> Option<TKey> {
    match c {
        'A' => Some(TKey::Up),
        'B' => Some(TKey::Down),
        'C' => Some(TKey::Right),
        'D' => Some(TKey::Left),
        'F' => Some(TKey::End),
        'H' => Some(TKey::Home),
        'P' | 'Q' | 'R' | 'S' | 't' | 'u' | 'v' | 'l' | 'w' | 'x' => Some(TKey::Other),
        _ => None,
    }
}

/// Kitty CSI u's key numbers for keys that aren't characters.
fn csi_u_key(n: i64) -> Option<(TKey, char)> {
    Some(match n {
        27 => (TKey::Escape, '\0'),
        9 => (TKey::Tab, '\0'),
        13 | 57414 => (TKey::Enter, '\0'),
        127 => (TKey::Backspace, '\0'),
        57358..=57363 | 57376..=57398 | 57416 | 57425 => (TKey::Other, '\0'),
        57399..=57408 => (TKey::Rune, char::from_u32((n - 57399) as u32 + '0' as u32)?),
        57409 => (TKey::Rune, '.'),
        57410 => (TKey::Rune, '/'),
        57411 => (TKey::Rune, '*'),
        57412 => (TKey::Rune, '-'),
        57413 => (TKey::Rune, '+'),
        57415 => (TKey::Rune, '='),
        57417 => (TKey::Left, '\0'),
        57418 => (TKey::Right, '\0'),
        57419 => (TKey::Up, '\0'),
        57420 => (TKey::Down, '\0'),
        57421 => (TKey::PgUp, '\0'),
        57422 => (TKey::PgDn, '\0'),
        57423 => (TKey::Home, '\0'),
        57424 => (TKey::End, '\0'),
        57426 => (TKey::Delete, '\0'),
        _ => return None,
    })
}

/// Windows virtual keys win32-input-mode names.
fn win_key(vk: i64) -> Option<TKey> {
    Some(match vk {
        0x08 => TKey::Backspace,
        0x09 => TKey::Tab,
        0x0d => TKey::Enter,
        0x1b => TKey::Escape,
        0x21 => TKey::PgUp,
        0x22 => TKey::PgDn,
        0x23 => TKey::End,
        0x24 => TKey::Home,
        0x25 => TKey::Left,
        0x26 => TKey::Up,
        0x27 => TKey::Right,
        0x28 => TKey::Down,
        0x2e => TKey::Delete,
        0x03 | 0x0c | 0x13 | 0x2a | 0x2c | 0x2d | 0x2f | 0x70..=0x87 => TKey::Other,
        _ => return None,
    })
}

/// A CSI modifier parameter's modifiers (tcell's calcModifier).
fn modifier(n: i64) -> u8 {
    let n = n - 1;
    let mut m = 0;
    if n & 1 != 0 {
        m |= MOD_SHIFT;
    }
    if n & 2 != 0 {
        m |= MOD_ALT;
    }
    if n & 4 != 0 {
        m |= MOD_CTRL;
    }
    if n & (8 | 32) != 0 {
        m |= MOD_META;
    }
    m
}

impl Input {
    /// The screen's size, to clip mouse positions to.
    pub fn set_size(&mut self, cols: isize, rows: isize) {
        self.cols = cols;
        self.rows = rows;
        if let Some(n) = self.nested.as_mut() {
            n.set_size(cols, rows);
        }
    }

    fn post(&mut self, ev: TermEvent) {
        let ev = match ev {
            TermEvent::Key { key, ch, mods } if self.escaped => {
                self.escaped = false;
                TermEvent::Key {
                    key,
                    ch,
                    mods: mods | MOD_ALT,
                }
            }
            ev => ev,
        };
        self.out.push(ev);
    }

    /// Whether an Escape is waiting to see if a sequence follows it. If
    /// nothing more arrives within 50 ms, [`Input::esc_timeout`] makes it a key.
    pub fn escape_pending(&self) -> bool {
        self.state == State::Esc
    }

    /// The pending Escape, as a key: nothing followed it.
    pub fn esc_timeout(&mut self) -> Vec<TermEvent> {
        if self.state == State::Esc {
            self.state = State::Init;
            self.escaped = false;
            self.post(TermEvent::Key {
                key: TKey::Escape,
                ch: '\0',
                mods: 0,
            });
        }
        std::mem::take(&mut self.out)
    }

    /// Bytes from a terminal (UTF-8).
    pub fn scan_utf8(&mut self, bytes: &[u8]) -> Vec<TermEvent> {
        self.utf8.extend_from_slice(bytes);
        let mut chars = Vec::new();
        let mut i = 0;
        while i < self.utf8.len() {
            let b = self.utf8[i];
            if b < 0x7f {
                chars.push(b as char);
                i += 1;
                continue;
            }
            let len = match b {
                0xc0..=0xdf => 2,
                0xe0..=0xef => 3,
                0xf0..=0xf7 => 4,
                _ => 1,
            };
            if i + len > self.utf8.len() {
                break;
            }
            match std::str::from_utf8(&self.utf8[i..i + len]) {
                Ok(s) => chars.push(s.chars().next().unwrap_or('\u{fffd}')),
                Err(_) => {
                    chars.push(char::from_u32(b as u32).unwrap_or('\u{fffd}'));
                    i += 1;
                    continue;
                }
            }
            i += len;
        }
        self.utf8.drain(..i);
        self.scan(&chars)
    }

    /// UTF-16 units from a Windows console's key records.
    pub fn scan_utf16(&mut self, units: &[u16]) -> Vec<TermEvent> {
        let mut chars = Vec::new();
        for &u in units {
            if let Some(hi) = self.pending_utf16.take() {
                let c = char::decode_utf16([hi, u]).next().and_then(Result::ok);
                chars.push(c.unwrap_or('\u{fffd}'));
                continue;
            }
            if (0xd800..=0xdbff).contains(&u) {
                self.pending_utf16 = Some(u);
            } else {
                chars.push(char::from_u32(u as u32).unwrap_or('\u{fffd}'));
            }
        }
        self.scan(&chars)
    }

    fn scan(&mut self, chars: &[char]) -> Vec<TermEvent> {
        for &r in chars {
            self.scan_one(r);
        }
        std::mem::take(&mut self.out)
    }

    fn scan_one(&mut self, r: char) {
        if r as u32 > 0x7f {
            self.state = State::Init;
            self.post(key_event(TKey::Rune, r, 0));
            return;
        }
        match self.state {
            State::Init => match r {
                '\x1b' => self.state = State::Esc,
                '\t' => self.post(key_event(TKey::Tab, '\0', 0)),
                '\x08' | '\x7f' => self.post(key_event(TKey::Backspace, '\0', 0)),
                '\r' => self.post(key_event(TKey::Enter, '\0', 0)),
                _ if (r as u32) < 0x20 => self.post(control_key(r as u32, MOD_CTRL)),
                _ => self.post(key_event(TKey::Rune, r, 0)),
            },
            State::Esc => match r {
                '[' => {
                    self.state = State::Csi;
                    self.params.clear();
                    self.interm.clear();
                }
                ']' => self.state = State::Osc,
                'N' => self.state = State::Ss2,
                'O' => self.state = State::Ss3,
                'X' | '^' | '_' => self.state = State::Str,
                '\\' => self.state = State::Init,
                '\t' => {
                    self.state = State::Init;
                    self.post(key_event(TKey::Backtab, '\0', 0));
                }
                '\x1b' => self.escaped = true,
                _ => {
                    self.state = State::Init;
                    let mut mods = MOD_ALT;
                    let mut c = r;
                    if (r as u32) < 0x20 {
                        mods |= MOD_CTRL;
                        c = char::from_u32(r as u32 + 0x60).unwrap_or(r);
                    }
                    self.post(key_event(TKey::Rune, c, mods));
                }
            },
            State::Csi => {
                let b = r as u32;
                if r == '\x1b' {
                    self.state = State::Esc;
                } else if (0x30..=0x3f).contains(&b) {
                    self.params.push(b as u8);
                } else if (0x20..=0x2f).contains(&b) {
                    self.interm.push(b as u8);
                } else if (0x40..=0x7f).contains(&b) {
                    let params = std::mem::take(&mut self.params);
                    let interm = std::mem::take(&mut self.interm);
                    self.handle_csi(r, &params, &interm);
                } else {
                    self.state = State::Init;
                }
            }
            State::Ss2 => self.state = State::Init,
            State::Ss3 => {
                self.state = State::Init;
                if r == '\x1b' {
                    self.state = State::Esc;
                } else if let Some(k) = ss3_key(r) {
                    self.post(key_event(k, '\0', 0));
                }
            }
            State::Str => match r {
                '\x1b' => {
                    self.str_state = State::Str;
                    self.state = State::St;
                }
                '\x07' => self.state = State::Init,
                _ => {}
            },
            State::Osc => match r {
                '\x1b' => {
                    self.str_state = State::Osc;
                    self.state = State::St;
                }
                '\x07' => self.state = State::Init,
                _ => {}
            },
            State::St => {
                if r == '\\' || r == '\x07' {
                    self.state = State::Init;
                } else {
                    self.state = self.str_state;
                }
            }
            State::Lfk => {
                if matches!(r, 'A'..='E') {
                    self.post(key_event(TKey::Other, '\0', 0));
                }
                self.state = State::Init;
            }
        }
    }

    fn handle_mouse(&mut self, mode: char, p: &[i64]) {
        if p.len() < 3 {
            return;
        }
        let mut btn = p[0];
        let x = (p[1] - 1).min(self.cols as i64 - 1).max(0) as isize;
        let y = (p[2] - 1).min(self.rows as i64 - 1).max(0) as isize;
        let motion = btn & 0x20 != 0;
        let scroll = btn & 0x42 == 0x40;
        btn &= !0x20;
        if mode == 'm' {
            btn |= 3;
            btn &= !0x40;
            self.btn_down = false;
        } else if motion {
            if !self.btn_down {
                btn |= 3;
                btn &= !0x40;
            }
        } else if !scroll {
            self.btn_down = true;
        }
        let button = match btn & 0x43 {
            0 => 1,
            1 => 3,
            2 => 2,
            0x40 => 4,
            0x41 => 5,
            0x42 => 6,
            0x43 => 7,
            _ => 0,
        };
        let mut mods = 0;
        if btn & 0x4 != 0 {
            mods |= MOD_SHIFT;
        }
        if btn & 0x8 != 0 {
            mods |= MOD_ALT;
        }
        if btn & 0x10 != 0 {
            mods |= MOD_CTRL;
        }
        self.post(TermEvent::Mouse { x, y, button, mods });
    }

    fn handle_win_key(&mut self, p: &[i64]) {
        let mut p = p.to_vec();
        while p.len() < 6 {
            p.push(0);
        }
        if p[3] == 0 {
            return;
        }
        if p[0] == 0 && p[1] == 0 && p[2] > 0 && p[2] < 0x80 {
            let (cols, rows) = (self.cols, self.rows);
            let nested = self.nested.get_or_insert_with(|| {
                Box::new(Input {
                    cols,
                    rows,
                    ..Default::default()
                })
            });
            let evs = nested.scan_utf8(&[p[2] as u8]);
            self.out.extend(evs);
            return;
        }
        let mut key = TKey::Rune;
        let mut chr = p[2] as u32;
        let rpt = p[5].max(1);
        if let Some(k) = win_key(p[0]) {
            chr = 0;
            key = k;
        } else if chr == 0 && (0x30..=0x39).contains(&p[0]) {
            chr = p[0] as u32;
        } else if chr < 0x20 && (0x41..=0x5a).contains(&p[0]) {
            // Ctrl and a letter, by its virtual key.
            key = TKey::Ctrl;
            chr = p[0] as u32 + 0x20;
        } else if (0xd800..=0xdbff).contains(&chr) {
            self.surrogate = chr;
            return;
        } else if (0xdc00..=0xdfff).contains(&chr) {
            chr = 0x10000 + ((self.surrogate - 0xd800) << 10) + (chr - 0xdc00);
        } else if matches!(p[0], 0x10 | 0x11 | 0x12 | 0x14) {
            self.surrogate = 0;
            return;
        }
        self.surrogate = 0;
        let mut mods = 0;
        if p[4] & 0x10 != 0 {
            mods |= MOD_SHIFT;
        }
        if p[4] & 0x0c != 0 {
            mods |= MOD_CTRL;
        }
        if p[4] & 0x03 != 0 {
            mods |= MOD_ALT;
        }
        if key == TKey::Rune && chr > 0x20 && mods == MOD_SHIFT {
            mods = 0;
        }
        if chr != 0 && mods & (MOD_CTRL | MOD_ALT) == MOD_CTRL | MOD_ALT {
            mods = 0;
        }
        let ch = char::from_u32(chr).unwrap_or('\0');
        for _ in 0..rpt {
            if key != TKey::Rune || chr != 0 {
                let ev = if key == TKey::Ctrl {
                    TermEvent::Key {
                        key,
                        ch: if mods & MOD_SHIFT != 0 {
                            ch.to_ascii_uppercase()
                        } else {
                            ch
                        },
                        mods,
                    }
                } else {
                    key_event(key, ch, mods)
                };
                self.post(ev);
            }
        }
    }

    fn handle_csi(&mut self, mode: char, params: &[u8], interm: &[u8]) {
        self.state = State::Init;
        if !interm.is_empty() {
            return;
        }
        let mut pstr = String::from_utf8_lossy(params).into_owned();
        let has_lt = pstr.starts_with('<');
        if has_lt {
            pstr.remove(0);
        }
        let mut p: Vec<i64> = Vec::new();
        if pstr.as_bytes().first().is_some_and(u8::is_ascii_digit) {
            for part in pstr.split(';') {
                if let Ok(n) = part.parse::<i32>() {
                    p.push(n as i64);
                }
            }
        }
        let p0 = p.first().copied().unwrap_or(0);
        if has_lt && (mode == 'm' || mode == 'M') {
            self.handle_mouse(mode, &p);
        }
        match mode {
            'I' => return self.post(TermEvent::Focus(true)),
            'O' => return self.post(TermEvent::Focus(false)),
            '[' => {
                self.state = State::Lfk;
                return;
            }
            'u' => {
                if !p.is_empty() && !has_lt {
                    let (key, ch) = match csi_u_key(p0) {
                        Some(k) => k,
                        None => (TKey::Rune, char::from_u32(p0 as u32).unwrap_or('\0')),
                    };
                    let mods = p.get(1).map_or(0, |&m| modifier(m));
                    self.post(key_event(key, ch, mods));
                }
                return;
            }
            '_' if !p.is_empty() => return self.handle_win_key(&p),
            '~' if p.len() >= 2 => {
                let mods = modifier(p[1]);
                if p0 == 200 || p0 == 201 {
                    return self.post(TermEvent::Paste(p0 == 200));
                }
                if let Some((k, _)) = csi_key('~', p0) {
                    return self.post(key_event(k, '\0', mods));
                }
                if p0 == 27 && p.len() > 2 && p[2] > 0 && p[2] <= 0xff {
                    let c = p[2] as u32;
                    if c < 0x20 || c == 0x7f {
                        self.post(control_key(c, mods));
                    } else {
                        let ch = char::from_u32(c).unwrap_or('\0');
                        self.post(key_event(TKey::Rune, ch, mods));
                    }
                    return;
                }
            }
            _ => {}
        }
        if mode == '~' && (p0 == 200 || p0 == 201) && !has_lt {
            return self.post(TermEvent::Paste(p0 == 200));
        }
        if !has_lt && let Some((k, m)) = csi_key(mode, p0) {
            let mods = if mode == '~' && p.len() > 1 && m == 0 {
                modifier(p[1])
            } else {
                m
            };
            return self.post(key_event(k, '\0', mods));
        }
        if p0 == 1
            && p.len() > 1
            && let Some(k) = ss3_key(mode)
        {
            self.post(key_event(k, '\0', modifier(p[1])));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn key(key: TKey, ch: char, mods: u8) -> TermEvent {
        TermEvent::Key { key, ch, mods }
    }

    fn scan(s: &str) -> Vec<TermEvent> {
        let mut i = Input::default();
        i.set_size(80, 24);
        let mut evs = i.scan_utf8(s.as_bytes());
        evs.extend(i.esc_timeout());
        evs
    }

    #[test]
    fn plain_keys() {
        assert_eq!(
            scan("a\x7f\r\t\x1b[Z\x15\x03é"),
            vec![
                key(TKey::Rune, 'a', 0),
                key(TKey::Backspace, '\0', 0),
                key(TKey::Enter, '\0', 0),
                key(TKey::Tab, '\0', 0),
                key(TKey::Backtab, '\0', 0),
                key(TKey::Ctrl, 'u', MOD_CTRL),
                key(TKey::Ctrl, 'c', MOD_CTRL),
                key(TKey::Rune, 'é', 0),
            ]
        );
    }

    #[test]
    fn named_keys_and_their_modifiers() {
        assert_eq!(
            scan("\x1b[A\x1b[1;2A\x1b[3~\x1b[5;5~\x1bOH\x1b[1~\x1b[4~\x1b[15~"),
            vec![
                key(TKey::Up, '\0', 0),
                key(TKey::Up, '\0', MOD_SHIFT),
                key(TKey::Delete, '\0', 0),
                key(TKey::PgUp, '\0', MOD_CTRL),
                key(TKey::Home, '\0', 0),
                key(TKey::Home, '\0', 0),
                key(TKey::End, '\0', 0),
                key(TKey::Other, '\0', 0),
            ]
        );
    }

    #[test]
    fn the_three_keyboard_protocols_carry_shift() {
        // modifyOtherKeys, kitty CSI u, win32-input-mode
        assert_eq!(
            scan(
                "\x1b[27;2;127~\x1b[27;2;13~\x1b[127;2u\x1b[13;2u\x1b[8;14;8;1;16;1_\x1b[13;28;13;1;16;1_"
            ),
            vec![
                key(TKey::Backspace, '\0', MOD_SHIFT),
                key(TKey::Enter, '\0', MOD_SHIFT),
                key(TKey::Backspace, '\0', MOD_SHIFT),
                key(TKey::Enter, '\0', MOD_SHIFT),
                key(TKey::Backspace, '\0', MOD_SHIFT),
                key(TKey::Enter, '\0', MOD_SHIFT),
            ]
        );
        // win32-input-mode: a typed A, its key-up dropped, and Ctrl+U
        assert_eq!(
            scan("\x1b[65;30;65;1;16;1_\x1b[65;30;65;0;16;1_\x1b[85;22;21;1;8;1_"),
            vec![key(TKey::Rune, 'A', 0), key(TKey::Ctrl, 'u', MOD_CTRL)]
        );
    }

    #[test]
    fn escape_alone_waits_and_alt_keys() {
        let mut i = Input::default();
        assert!(i.scan_utf8(b"\x1b").is_empty());
        assert!(i.escape_pending());
        assert_eq!(i.esc_timeout(), vec![key(TKey::Escape, '\0', 0)]);
        assert_eq!(scan("\x1bx"), vec![key(TKey::Rune, 'x', MOD_ALT)]);
    }

    #[test]
    fn mouse_and_paste() {
        assert_eq!(
            scan("\x1b[<0;5;3M\x1b[<0;5;3m\x1b[<64;1;1M\x1b[<65;200;200M\x1b[200~hi\r\x1b[201~"),
            vec![
                TermEvent::Mouse {
                    x: 4,
                    y: 2,
                    button: 1,
                    mods: 0
                },
                TermEvent::Mouse {
                    x: 4,
                    y: 2,
                    button: 0,
                    mods: 0
                },
                TermEvent::Mouse {
                    x: 0,
                    y: 0,
                    button: 4,
                    mods: 0
                },
                TermEvent::Mouse {
                    x: 79,
                    y: 23,
                    button: 5,
                    mods: 0
                },
                TermEvent::Paste(true),
                key(TKey::Rune, 'h', 0),
                key(TKey::Rune, 'i', 0),
                key(TKey::Enter, '\0', 0),
                TermEvent::Paste(false),
            ]
        );
    }
}
