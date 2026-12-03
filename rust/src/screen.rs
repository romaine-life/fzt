//! The cell screen fzt draws on (Go: render/canvas.go and render/ansi.go):
//! the [`Canvas`] every draw function takes, the in-memory [`MemScreen`] a
//! headless session draws into, and its ANSI text, which the browser and
//! the shared cases read.

use crate::style::{
    BOLD, Color, DARK_BLUE, DIM, GREEN, ITALIC, REVERSE, STRIKETHROUGH, Style, UNDERLINE,
};
use crate::uniseg;

/// What fzt draws on: a terminal screen or a [`MemScreen`].
pub trait Canvas {
    /// Puts a grapheme cluster (its first character and the rest) in a cell.
    fn set_content(&mut self, x: isize, y: isize, cluster: &str, style: Style);
    fn size(&self) -> (isize, isize);
    fn show_cursor(&mut self, x: isize, y: isize);
    fn hide_cursor(&mut self);
}

/// One cell: a whole grapheme cluster, as a tcell cell holds. A wide cluster
/// takes its cell and the next, whose text is empty.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Cell {
    pub text: String,
    pub style: Style,
}

impl Cell {
    fn blank() -> Cell {
        Cell {
            text: " ".into(),
            style: Style::DEFAULT,
        }
    }
}

/// A screen in memory (render.MemScreen).
#[derive(Clone, Debug)]
pub struct MemScreen {
    pub w: isize,
    pub h: isize,
    pub cells: Vec<Vec<Cell>>,
    pub cursor_x: isize,
    pub cursor_y: isize,
}

impl MemScreen {
    /// A blank screen, its size held to 1 to 500 wide and 1 to 200 tall.
    pub fn new(w: isize, h: isize) -> MemScreen {
        let w = w.clamp(1, 500);
        let h = h.clamp(1, 200);
        MemScreen {
            w,
            h,
            cells: vec![vec![Cell::blank(); w as usize]; h as usize],
            cursor_x: 0,
            cursor_y: 0,
        }
    }

    fn at(&mut self, x: isize, y: isize) -> &mut Cell {
        &mut self.cells[y as usize][x as usize]
    }

    fn text(&self, x: isize, y: isize) -> &str {
        &self.cells[y as usize][x as usize].text
    }

    /// Blanks cell (x, y) and whatever part of a wide cluster it shared.
    fn clear_cell(&mut self, x: isize, y: isize) {
        if self.text(x, y).is_empty() && x > 0 {
            self.at(x - 1, y).text = " ".into();
        }
        if x + 1 < self.w && self.text(x + 1, y).is_empty() {
            self.at(x + 1, y).text = " ".into();
        }
        self.at(x, y).text = " ".into();
    }

    /// Cell (x, y): its cluster, style and the columns it takes; the right
    /// half of a wide cluster takes 0 (MemScreen.Cell).
    pub fn cell(&self, x: isize, y: isize) -> (&str, Style, usize) {
        if x < 0 || x >= self.w || y < 0 || y >= self.h {
            return (" ", Style::DEFAULT, 1);
        }
        let c = &self.cells[y as usize][x as usize];
        if c.text.is_empty() {
            return (" ", c.style, 0);
        }
        let width = if x + 1 < self.w && self.text(x + 1, y).is_empty() {
            2
        } else {
            1
        };
        (&c.text, c.style, width)
    }

    /// Resets every cell to a space, leaving the cursor where it was.
    pub fn clear(&mut self) {
        for row in &mut self.cells {
            for c in row {
                *c = Cell::blank();
            }
        }
    }

    /// The text, each line's trailing spaces trimmed.
    pub fn snapshot(&self) -> String {
        self.cells
            .iter()
            .map(|row| {
                let line: String = row.iter().map(|c| c.text.as_str()).collect();
                line.trim_end_matches(' ').to_string()
            })
            .collect::<Vec<_>>()
            .join("\n")
    }

    /// The text with style marks: `[H]` before a highlighted cell (green and
    /// bold), `[S]` a selected one (the selection's background), `[*]` both.
    pub fn styled_snapshot(&self) -> String {
        self.cells
            .iter()
            .map(|row| {
                let mut line = String::new();
                for c in row {
                    if c.text.is_empty() {
                        continue;
                    }
                    let hl = c.style.fg == GREEN && c.style.attrs & BOLD != 0;
                    let sel = c.style.bg == DARK_BLUE;
                    line.push_str(match (hl, sel) {
                        (true, true) => "[*]",
                        (true, false) => "[H]",
                        (false, true) => "[S]",
                        _ => "",
                    });
                    line.push_str(&c.text);
                }
                line.trim_end_matches(' ').to_string()
            })
            .collect::<Vec<_>>()
            .join("\n")
    }

    /// The screen as ANSI text: a line per row, each with SGR codes where
    /// its style changes and a reset at its end (MemScreen.ToANSI).
    pub fn to_ansi(&self) -> String {
        let mut b = String::new();
        for (y, row) in self.cells.iter().enumerate() {
            let mut last: Option<Style> = None;
            for c in row {
                if c.text.is_empty() {
                    continue;
                }
                if last != Some(c.style) {
                    b.push_str(&sgr(c.style));
                    last = Some(c.style);
                }
                b.push_str(&c.text);
            }
            b.push_str("\x1b[0m");
            if (y as isize) < self.h - 1 {
                b.push('\n');
            }
        }
        b
    }
}

impl Canvas for MemScreen {
    /// One wider than a column takes the next cell too, or becomes a space at
    /// the right edge; writing over either half of a wide cluster blanks the
    /// other half.
    fn set_content(&mut self, x: isize, y: isize, cluster: &str, style: Style) {
        if x < 0 || x >= self.w || y < 0 || y >= self.h {
            return;
        }
        let mut cluster = cluster;
        let mut wide = uniseg::width(cluster) > 1;
        if wide && x + 1 >= self.w {
            cluster = " ";
            wide = false;
        }
        self.clear_cell(x, y);
        *self.at(x, y) = Cell {
            text: cluster.to_string(),
            style,
        };
        if wide {
            self.clear_cell(x + 1, y);
            *self.at(x + 1, y) = Cell {
                text: String::new(),
                style,
            };
        }
    }

    fn size(&self) -> (isize, isize) {
        (self.w, self.h)
    }

    fn show_cursor(&mut self, x: isize, y: isize) {
        self.cursor_x = x;
        self.cursor_y = y;
    }

    fn hide_cursor(&mut self) {
        self.cursor_x = -1;
        self.cursor_y = -1;
    }
}

/// A whole SGR sequence for a style: a reset, then its attributes and colours.
fn sgr(st: Style) -> String {
    let mut params = vec!["0".to_string()];
    for (bit, code) in [
        (BOLD, "1"),
        (DIM, "2"),
        (ITALIC, "3"),
        (UNDERLINE, "4"),
        (REVERSE, "7"),
        (STRIKETHROUGH, "9"),
    ] {
        if st.attrs & bit != 0 {
            params.push(code.into());
        }
    }
    if let Some(p) = color_sgr(st.fg, true) {
        params.push(p);
    }
    if let Some(p) = color_sgr(st.bg, false) {
        params.push(p);
    }
    format!("\x1b[{}m", params.join(";"))
}

fn color_sgr(c: Color, fg: bool) -> Option<String> {
    if c.is_default() {
        return None;
    }
    if let Some((r, g, b)) = c.components() {
        let layer = if fg { 38 } else { 48 };
        return Some(format!("{layer};2;{r};{g};{b}"));
    }
    let idx = c.index().unwrap_or(0);
    let (base, bright) = if fg { (30, 90) } else { (40, 100) };
    Some(match idx {
        0..=7 => (base + idx as u32).to_string(),
        8..=15 => (bright + idx as u32 - 8).to_string(),
        _ => format!("{};5;{idx}", if fg { 38 } else { 48 }),
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::style::{PROMPT_SURFACE_BG, YELLOW, bg, fg};

    #[test]
    fn a_wide_cluster_takes_two_cells_and_is_written_once() {
        let mut m = MemScreen::new(6, 1);
        m.set_content(0, 0, "a", Style::DEFAULT);
        m.set_content(1, 0, "🎵", fg(YELLOW).bold());
        m.set_content(3, 0, "b", bg(PROMPT_SURFACE_BG));
        assert_eq!(m.snapshot(), "a🎵b");
        assert_eq!(m.cell(1, 0).2, 2);
        assert_eq!(m.cell(2, 0).2, 0);
        assert_eq!(
            m.to_ansi(),
            "\x1b[0ma\x1b[0;1;93m🎵\x1b[0;48;5;236mb\x1b[0m  \x1b[0m"
        );
    }

    #[test]
    fn writing_over_half_a_wide_cluster_blanks_the_other_half() {
        let mut m = MemScreen::new(4, 1);
        m.set_content(0, 0, "🎵", Style::DEFAULT);
        m.set_content(1, 0, "x", Style::DEFAULT);
        assert_eq!(m.snapshot(), " x");
        m.set_content(3, 0, "🎵", Style::DEFAULT);
        assert_eq!(m.snapshot(), " x");
    }
}
