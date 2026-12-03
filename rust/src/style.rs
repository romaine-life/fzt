//! Colours and styles as the Go fzt draws with them (tcell's `Color` and
//! `Style`, and fzt-terminal's tui/style.go): the Catppuccin Mocha roles every
//! fzt renderer uses, and their RGB values for a renderer that paints pixels
//! (fzt-picker's file dialog).

/// A colour, numbered as tcell numbers it, so frames written as ANSI name the
/// same colours byte for byte: the terminal's default, a palette entry, or
/// an RGB value.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct Color(u64);

const VALID: u64 = 1 << 32;
const IS_RGB: u64 = 1 << 33;

impl Color {
    /// The terminal's own colour (tcell.ColorDefault).
    pub const DEFAULT: Color = Color(0);

    /// Palette entry `n` (0 to 255).
    pub const fn palette(n: u8) -> Color {
        Color(VALID + n as u64)
    }

    /// tcell.PaletteColor(i) for any int, as an ANSI escape can name one
    /// past 255 (`38;5;300`): the index with the valid bit set.
    pub const fn palette_index(i: i64) -> Color {
        Color(i as u64 | VALID)
    }

    /// The colour as tcell's number.
    pub const fn raw(self) -> u64 {
        self.0
    }

    /// An RGB colour.
    pub const fn rgb(r: u8, g: u8, b: u8) -> Color {
        Color(VALID | IS_RGB | ((r as u64) << 16) | ((g as u64) << 8) | b as u64)
    }

    pub fn is_default(self) -> bool {
        self.0 == 0
    }

    pub fn is_rgb(self) -> bool {
        self.0 & IS_RGB != 0
    }

    /// The palette index, for a palette colour.
    pub fn index(self) -> Option<u8> {
        (self.0 & VALID != 0 && !self.is_rgb()).then_some((self.0 & 0xff) as u8)
    }

    /// The RGB components, for an RGB colour.
    pub fn components(self) -> Option<(u8, u8, u8)> {
        self.is_rgb()
            .then_some(((self.0 >> 16) as u8, (self.0 >> 8) as u8, self.0 as u8))
    }
}

// tcell's named colours fzt draws with. The first sixteen are the palette's;
// tcell gives the rest W3C RGB values.
pub const BLACK: Color = Color::palette(0);
pub const MAROON: Color = Color::palette(1);
pub const GREEN: Color = Color::palette(2);
pub const OLIVE: Color = Color::palette(3);
pub const NAVY: Color = Color::palette(4);
pub const PURPLE: Color = Color::palette(5);
pub const TEAL: Color = Color::palette(6);
pub const SILVER: Color = Color::palette(7);
pub const GRAY: Color = Color::palette(8);
pub const RED: Color = Color::palette(9);
pub const LIME: Color = Color::palette(10);
pub const YELLOW: Color = Color::palette(11);
pub const BLUE: Color = Color::palette(12);
pub const FUCHSIA: Color = Color::palette(13);
pub const AQUA: Color = Color::palette(14);
pub const WHITE: Color = Color::palette(15);
pub const DARK_BLUE: Color = Color::rgb(0x00, 0x00, 0x8b);
pub const DARK_CYAN: Color = Color::rgb(0x00, 0x8b, 0x8b);
pub const DARK_GRAY: Color = Color::rgb(0xa9, 0xa9, 0xa9);
pub const LIGHT_GRAY: Color = Color::rgb(0xd3, 0xd3, 0xd3);

/// Text attributes, as tcell's AttrMask numbers them.
pub type Attrs = u16;
pub const BOLD: Attrs = 1;
pub const BLINK: Attrs = 2;
pub const REVERSE: Attrs = 4;
pub const UNDERLINE: Attrs = 8;
pub const DIM: Attrs = 16;
pub const ITALIC: Attrs = 32;
pub const STRIKETHROUGH: Attrs = 64;

/// A cell's colours and attributes (tcell.Style).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct Style {
    pub fg: Color,
    pub bg: Color,
    pub attrs: Attrs,
}

impl Style {
    /// tcell.StyleDefault.
    pub const DEFAULT: Style = Style {
        fg: Color::DEFAULT,
        bg: Color::DEFAULT,
        attrs: 0,
    };

    pub const fn fg(self, c: Color) -> Style {
        Style { fg: c, ..self }
    }

    pub const fn bg(self, c: Color) -> Style {
        Style { bg: c, ..self }
    }

    pub const fn attrs(self, a: Attrs) -> Style {
        Style { attrs: a, ..self }
    }

    pub const fn bold(self) -> Style {
        Style {
            attrs: self.attrs | BOLD,
            ..self
        }
    }

    pub const fn italic(self) -> Style {
        Style {
            attrs: self.attrs | ITALIC,
            ..self
        }
    }

    pub const fn reverse(self) -> Style {
        Style {
            attrs: self.attrs | REVERSE,
            ..self
        }
    }
}

/// A style with only a foreground.
pub const fn fg(c: Color) -> Style {
    Style::DEFAULT.fg(c)
}

/// A style with only a background.
pub const fn bg(c: Color) -> Style {
    Style::DEFAULT.bg(c)
}

// The roles every fzt renderer draws with (tui/style.go).
pub const SELECTION_BG: Color = DARK_BLUE;
pub const HIGHLIGHT_FG: Color = GREEN;
pub const FOLDER_ICON_FG: Color = YELLOW;
pub const FOLDER_NAME_FG: Color = DARK_CYAN;
pub const FILE_ICON_FG: Color = WHITE;
pub const BORDER_FG: Color = DARK_GRAY;
pub const HINT_FG: Color = DARK_GRAY;
pub const PROMPT_ACTIVE_FG: Color = YELLOW;
pub const QUERY_FG: Color = WHITE;
pub const GHOST_FG: Color = DARK_GRAY;
pub const HEADER_FG: Color = DARK_CYAN;
pub const NAV_MODE_FG: Color = DARK_CYAN;
pub const SEARCH_MODE_FG: Color = YELLOW;
pub const TITLE_FG: Color = DARK_CYAN;
/// The search box's background: palette 236, #303030.
pub const PROMPT_SURFACE_BG: Color = Color::palette(236);
pub const SEPARATOR_FG: Color = DARK_GRAY;
pub const BREADCRUMB_FG: Color = DARK_CYAN;
pub const VERSION_FG: Color = DARK_GRAY;
pub const LABEL_FG: Color = DARK_GRAY;
pub const PATH_FG: Color = DARK_GRAY;
pub const TITLE_SUCCESS_FG: Color = GREEN;
pub const TITLE_ERROR_FG: Color = RED;
/// "Registered but no action": distinct from success.
pub const TITLE_NEUTRAL_FG: Color = LIGHT_GRAY;
pub const SYNC_ICON_FG: Color = YELLOW;
/// The background check couldn't sign in or reach the menu.
pub const SYNC_FAILED_FG: Color = RED;
/// A checklist's ticked box.
pub const TICKED_FG: Color = GREEN;
/// A checklist's empty box.
pub const UNTICKED_FG: Color = DARK_GRAY;
/// The menu under the `/` pop-up, faded so the pop-up reads as on top.
pub const UNDER_POPUP_FG: Color = Color::rgb(0x58, 0x5b, 0x70);
/// The empty command panel's placeholder, dimmer than its border and label.
pub const PANEL_HINT_FG: Color = Color::rgb(0x55, 0x55, 0x55);

/// A key in the `/` pop-up: light text on the search box's grey.
pub const KEYCAP_STYLE: Style = Style::DEFAULT.fg(LIGHT_GRAY).bg(PROMPT_SURFACE_BG);

/// A checklist's boxes, Nerd Font icons two cells wide like the folder and
/// file icons they stand in for.
pub const TICKED_ICON: char = '\u{F0132}';
pub const UNTICKED_ICON: char = '\u{F0131}';

/// The font a renderer painting pixels uses (fzt-picker's file dialog). GDI
/// does no font fallback, so the face must be one home-sync installs on every
/// PC, named by its legacy family name.
pub const DEFAULT_FONT_NAME: &str = "CaskaydiaMono NF";
/// Points, as Windows Terminal's default.
pub const DEFAULT_FONT_SIZE: u32 = 12;

/// The default background and foreground: Catppuccin Mocha's base and text.
pub const BASE_BG_RGB: (u8, u8, u8) = (0x1e, 0x1e, 0x2e);
pub const TEXT_FG_RGB: (u8, u8, u8) = (0xcd, 0xd6, 0xf4);

/// A named colour's Catppuccin Mocha RGB (tui.PaletteRGB).
fn palette_rgb(c: Color) -> Option<(u8, u8, u8)> {
    Some(match c {
        BLACK => (0x45, 0x47, 0x5a),
        MAROON => (0xeb, 0xa0, 0xac),
        GREEN => (0xa6, 0xe3, 0xa1),
        OLIVE => (0xf9, 0xe2, 0xaf),
        NAVY => (0x89, 0xb4, 0xfa),
        PURPLE => (0xf5, 0xc2, 0xe7),
        TEAL => (0x94, 0xe2, 0xd5),
        SILVER => (0xba, 0xc2, 0xde),
        GRAY => (0x58, 0x5b, 0x70),
        RED => (0xf3, 0x8b, 0xa8),
        LIME => (0xa6, 0xe3, 0xa1),
        YELLOW => (0xf9, 0xe2, 0xaf),
        BLUE => (0x89, 0xb4, 0xfa),
        FUCHSIA => (0xcb, 0xa6, 0xf7),
        AQUA => (0x89, 0xdc, 0xeb),
        WHITE => (0xcd, 0xd6, 0xf4),
        DARK_BLUE => (0x89, 0xb4, 0xfa),
        DARK_CYAN => (0x94, 0xe2, 0xd5),
        DARK_GRAY => (0x58, 0x5b, 0x70),
        _ => return None,
    })
}

/// A colour's RGB as a pixel renderer paints it (tui.ColorToRGB): the
/// named colours as Catppuccin Mocha, the 256-colour palette as xterm's, an
/// RGB colour as itself, and the default as the default foreground.
pub fn color_to_rgb(c: Color) -> (u8, u8, u8) {
    if c.is_default() {
        return TEXT_FG_RGB;
    }
    if let Some(rgb) = palette_rgb(c) {
        return rgb;
    }
    if let Some(rgb) = c.components() {
        return rgb;
    }
    xterm_rgb(c.index().unwrap_or(0))
}

/// The xterm 256-colour palette's RGB for entry `n` (tcell's colour table).
fn xterm_rgb(n: u8) -> (u8, u8, u8) {
    const SIXTEEN: [(u8, u8, u8); 16] = [
        (0x00, 0x00, 0x00),
        (0x80, 0x00, 0x00),
        (0x00, 0x80, 0x00),
        (0x80, 0x80, 0x00),
        (0x00, 0x00, 0x80),
        (0x80, 0x00, 0x80),
        (0x00, 0x80, 0x80),
        (0xc0, 0xc0, 0xc0),
        (0x80, 0x80, 0x80),
        (0xff, 0x00, 0x00),
        (0x00, 0xff, 0x00),
        (0xff, 0xff, 0x00),
        (0x00, 0x00, 0xff),
        (0xff, 0x00, 0xff),
        (0x00, 0xff, 0xff),
        (0xff, 0xff, 0xff),
    ];
    match n {
        0..=15 => SIXTEEN[n as usize],
        16..=231 => {
            let n = n - 16;
            let level = |v: u8| if v == 0 { 0 } else { 0x37 + 0x28 * v };
            (level(n / 36), level((n / 6) % 6), level(n % 6))
        }
        _ => {
            let v = 8 + 10 * (n - 232);
            (v, v, v)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn xterm_palette_matches_tcell() {
        // tcell's table: 16 is black, 21 blue, 236 #303030, 255 #eeeeee.
        assert_eq!(xterm_rgb(16), (0, 0, 0));
        assert_eq!(xterm_rgb(21), (0, 0, 0xff));
        assert_eq!(xterm_rgb(196), (0xff, 0, 0));
        assert_eq!(xterm_rgb(100), (0x87, 0x87, 0));
        assert_eq!(xterm_rgb(244), (0x80, 0x80, 0x80));
        assert_eq!(xterm_rgb(7), (0xc0, 0xc0, 0xc0));
        assert_eq!(xterm_rgb(236), (0x30, 0x30, 0x30));
        assert_eq!(xterm_rgb(255), (0xee, 0xee, 0xee));
        assert_eq!(color_to_rgb(PROMPT_SURFACE_BG), (0x30, 0x30, 0x30));
        assert_eq!(color_to_rgb(SELECTION_BG), (0x89, 0xb4, 0xfa));
        assert_eq!(color_to_rgb(UNDER_POPUP_FG), (0x58, 0x5b, 0x70));
        assert_eq!(color_to_rgb(Color::DEFAULT), TEXT_FG_RGB);
    }
}
