//! The picture of the keyboard: the panel and the trainer draw the same keys. One layer at a time.
use crate::layout::{Layout, Pos, KC_SUPER_LAYER};
use crate::ui::*;

const KW: f32 = 76.0;
const KH: f32 = 52.0;
const KH_NUM: f32 = 34.0; // the number row is lower
const GAP: f32 = 6.0;
pub const WIDTH: f32 = 1040.0;
#[allow(dead_code)] // only the trainer uses it
pub const HEIGHT: f32 = 274.0;
const STAGGER: [f32; 6] = [12.0, 12.0, 4.0, 0.0, 4.0, 8.0]; // the columns of the real keyboard, from the outer one
const HOME: Rgb = (46, 49, 59);
const EMPTY: Rgb = (22, 23, 28);
const QUIET: Rgb = (70, 73, 84);
pub const NAMES: [&str; 8] = ["Letters", "Navigation", "Numbers", "Mouse", "Symbols", "Desktop", "Game", "Game keys"];

/// Press: press this key now. Hold: keep it down, or tap it first.
#[derive(Clone, Copy, PartialEq)]
pub enum Mark {
    None,
    Press,
    #[allow(dead_code)] // only the trainer uses it
    Hold,
}

/// Left, top, width and height of a key.
pub fn place((r, c): Pos) -> (f32, f32, f32, f32) {
    let (x, row) = (c as f32 * (KW + GAP), r % 5);
    let y = STAGGER[c] + if row == 0 { 0.0 } else { KH_NUM + GAP + (row - 1) as f32 * (KH + GAP) };
    (if r < 5 { x } else { WIDTH - x - KW }, y, KW, if row == 0 { KH_NUM } else { KH })
}

/// The layer that a key turns on while it is held (true) or until the next press (false).
pub fn opens(kc: u16) -> Option<(usize, bool)> {
    match kc {
        0x4000..=0x4FFF => Some(((kc >> 8 & 15) as usize, true)),
        0x5220..=0x523F => Some(((kc & 31) as usize, true)),
        0x5260..=0x527F => Some(((kc & 31) as usize, false)),
        KC_SUPER_LAYER => Some((5, true)),
        _ => None,
    }
    .filter(|l| l.0 < NAMES.len())
}

pub fn layer_colour(layer: usize) -> Rgb {
    LAYER.get(layer).copied().filter(|_| layer > 0).unwrap_or(RED)
}

fn mix(a: Rgb, b: Rgb, t: f32) -> Rgb {
    let m = |a: u8, b: u8| (a as f32 + (b as f32 - a as f32) * t) as u8;
    (m(a.0, b.0), m(a.1, b.1), m(a.2, b.2))
}

/// The short names of layout.rs in full words. Two words go on two lines.
pub fn full(t: &str) -> &str {
    match t {
        "Bksp" => "Backspace",
        "Ptr↑" => "↑",
        "Ptr↓" => "↓",
        "Ptr←" => "←",
        "Ptr→" => "→",
        "Whl↑" => "Scroll ↑",
        "Whl↓" => "Scroll ↓",
        "Right" => "Right click",
        "Mid" => "Middle click",
        "Fwd" => "Forward",
        "Vol+" => "Volume +",
        "Vol-" => "Volume −",
        "Prev" => "Previous",
        "CapsW" => "Caps word",
        "Autoc" => "Auto correct",
        "NumLk" => "Num lock",
        "ScrLk" => "Scroll lock",
        "PgUp" => "Page up",
        "PgDn" => "Page down",
        "Del" => "Delete",
        "Med" => "Medium",
        "Num" => "Numbers",
        "Desk ←" => "Desktop ←",
        "Desk →" => "Desktop →",
        t => t,
    }
}

/// One or two centred lines, made smaller if they do not fit.
fn words(c: &mut Canvas, (x, y, w, h): (f32, f32, f32, f32), t: &str, size: f32, col: Rgb) {
    let lines: Vec<&str> = t.split(' ').collect();
    let wide = lines.iter().map(|l| c.width(l, size, true)).fold(1.0, f32::max);
    let size = size * ((w - 10.0) / wide).min(1.0);
    let top = y + h / 2.0 - (lines.len() - 1) as f32 * (size + 2.0) / 2.0;
    for (i, l) in lines.iter().enumerate() {
        c.center(x + w / 2.0, top + i as f32 * (size + 2.0), l, size, true, col);
    }
}

/// One key of a layer. `at` is the top left corner of the keyboard.
pub fn draw_key(c: &mut Canvas, l: &Layout, layer: usize, p: Pos, at: (f32, f32), mark: Mark) {
    let (x, y, w, h) = place(p);
    let k @ (x, y, w, h) = (x + at.0, y + at.1, w, h);
    let kc = |layer: usize| l.keys[layer][p.0][p.1];
    let own = l.label(layer, p);
    let t = if own.is_empty() && kc(layer) == 1 { l.label(0, p) } else { own.clone() };
    let t = full(&t);
    let one = t.chars().count() == 1;
    let tint = opens(kc(layer)).filter(|_| layer > 0).map_or(layer_colour(layer), |l| layer_colour(l.0)); // a key that opens another layer
    // The thumb key that holds this layer.
    if mark != Mark::Press && layer > 0 && opens(kc(0)) == Some((layer, true)) {
        c.rect(x, y, w, h, 11.0, tint, tint, 0.0);
        return words(c, k, NAMES[layer], 13.0, BG);
    }
    let home = p.0 % 5 == 2 && (1..5).contains(&p.1);
    let used = layer == 0 || !own.is_empty();
    let fill = match (mark, used) {
        (Mark::Press, _) => RED,
        (Mark::Hold, _) => YELLOW,
        (_, false) => EMPTY,
        _ if layer > 0 => mix(CARD, tint, 0.13),
        _ if home => HOME,
        _ => CARD,
    };
    c.rect(x, y, w, h, 11.0, fill, fill, 0.0);
    let on = mark != Mark::None;
    if home && p.1 == 4 && !on {
        c.rect(x + w / 2.0 - 8.0, y + h - 7.0, 16.0, 2.5, 1.2, DIM, DIM, 0.0); // the bump under each index finger
    }
    let ink = match () {
        _ if on => BG,
        _ if !used => QUIET,
        _ if layer > 0 => mix(tint, TEXT, 0.35),
        _ if one && p.0 % 5 > 0 => TEXT,
        _ => DIM,
    };
    let size: f32 = match (one, p.0 % 5) { (true, 0) => 16.0, _ if ",.'´`".contains(t) => 32.0, (true, _) => 24.0, _ => 13.0 };
    let size = if used { size } else { size.min(15.0) };
    match opens(kc(0)).filter(|_| layer == 0) {
        // A thumb key with a layer: its name in the colour of that layer.
        Some((l, _)) if matches!(t, "Fn" | "Mouse") => words(c, k, NAMES[l], 13.0, if on { BG } else { layer_colour(l) }),
        Some((l, _)) => {
            words(c, (x, y - 8.0, w, h), t, size, ink);
            words(c, (x, y + 10.0, w, h), NAMES[l], 11.0, if on { BG } else { layer_colour(l) });
        }
        None => words(c, k, t, size, ink),
    }
}
