//! The active Silakka54 layout, read from the Vial files, and how to type each character on it.
use std::collections::HashMap;

pub type Pos = (usize, usize); // (row, column) of the keyboard matrix; rows 5-9 are the right half

const FW: &str = "Projects/silakka54-firmware/";
pub const LAYER_FN: usize = 1;
pub const LAYER_PAD: usize = 2;
pub const LAYER_SYM: usize = 4;
const KC_FN: u16 = 0x5221;
const KC_SYM: u16 = 0x442A;
const KC_ACCENT: u16 = 0x7E17; // MS_ACCENT in keymap.c
pub const KC_SUPER_LAYER: u16 = 0x50A8; // layer 5 with Super held
pub const KC_NUM_TOGGLE: u16 = 0x5262;
pub const KC_MOUSE_TOGGLE: u16 = 0x5263;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Stroke {
    pub p: Pos,
    pub layer: usize,
    pub shift: bool,
}

pub struct Layout {
    pub name: String,
    pub keys: Vec<Vec<Vec<u16>>>,
    pub order: Vec<Pos>,
    pub ctrl: HashMap<u16, u16>, // letter that the keyboard sends with Ctrl -> key that was pressed
    combos: Vec<[u16; 5]>, // up to four keys pressed together, and what they send
    base: HashMap<char, Stroke>,
    sym: HashMap<char, Stroke>,
}

/// Characters of a key code on the br (ABNT2) host layout: (plain, shifted).
fn pair(code: u16) -> Option<(char, char)> {
    const DIGITS: [(char, char); 10] =
        [('1', '!'), ('2', '@'), ('3', '#'), ('4', '$'), ('5', '%'), ('6', '¨'), ('7', '&'), ('8', '*'), ('9', '('), ('0', ')')];
    Some(match code {
        0x1E..=0x27 => DIGITS[code as usize - 0x1E],
        0x2D => ('-', '_'),
        0x2E => ('=', '+'),
        0x2F => ('´', '`'),
        0x30 => ('[', '{'),
        0x31 => (']', '}'),
        0x33 => ('ç', 'Ç'),
        0x34 => ('~', '^'),
        0x35 => ('\'', '"'),
        0x36 => (',', '<'),
        0x37 => ('.', '>'),
        0x38 => (';', ':'),
        0x64 => ('\\', '|'),
        0x87 => ('/', '?'),
        _ => return None,
    })
}

pub fn label(kc: u16) -> String {
    let s = match kc {
        0x04..=0x1D => return ((b'A' + (kc - 4) as u8) as char).to_string(),
        0x3A..=0x45 => return format!("F{}", kc - 0x39),
        0x59..=0x62 => return ((kc - 0x58) % 10).to_string(),
        0x28 | 0x58 => "Enter",
        0x29 | 0x571F => "Esc",
        0x2A | 0x442A => "Bksp",
        0x2B => "Tab",
        0x2C => "Space",
        0x46 => "Print",
        0x47 => "ScrLk",
        0x4A => "Home",
        0x4B => "PgUp",
        0x4C => "Del",
        0x4D => "End",
        0x4E => "PgDn",
        0x4F => "→",
        0x50 => "←",
        0x51 => "↓",
        0x52 => "↑",
        0x53 => "NumLk",
        0x54 => "/",
        0x55 => "*",
        0x56 => "-",
        0x57 => "+",
        0x63 => ".",
        0x65 | 0x5701 => "Menu",
        0x67 => "=",
        0x85 => ",",
        0xA8 => "Mute",
        0xA9 => "Vol+",
        0xAA => "Vol-",
        0xAB => "Next",
        0xAC => "Prev",
        0xAD => "Stop",
        0xAE => "Play",
        0xB2 => "Calc",
        0xB6 => "Back",
        0xB7 => "Fwd",
        0xCD => "Ptr↑",
        0xCE => "Ptr↓",
        0xCF => "Ptr←",
        0xD0 => "Ptr→",
        0xD1 => "Click",
        0xD2 => "Right",
        0xD3 => "Mid",
        0xD9 => "Whl↑",
        0xDA => "Whl↓",
        0xDD => "Slow",
        0xDE => "Med",
        0xDF => "Fast",
        0xE0 => "Ctrl",
        0xE1 => "Shift",
        0xE2 | 0x571E => "Alt",
        0xE3 => "Super",
        0x7C73 => "CapsW",
        0x7E16 => "Magic",
        KC_ACCENT => "Accent",
        KC_SUPER_LAYER => "Super",
        0x0150 => "Desk ←",
        0x014F => "Desk →",
        0x011D => "Undo",
        0x5221 | 0x5227 => "Fn",
        0x5223 | 0x5263 => "Mouse",
        0x5262 => "Num",
        0x5702 => "0",
        _ => {
            let c = if kc < 0x100 { pair(kc).map(|p| p.0) } else if kc >> 8 == 2 { pair(kc & 0xFF).map(|p| p.1) } else { None };
            return c.map(String::from).unwrap_or_default();
        }
    };
    s.into()
}

/// 'ã' -> ('~', 'a'). ç has its own key.
pub fn split_accent(c: char) -> Option<(char, char)> {
    const T: [(char, &str, &str); 4] = [('´', "áéíóú", "aeiou"), ('`', "àèìòù", "aeiou"), ('~', "ãõñ", "aon"), ('^', "âêîôû", "aeiou")];
    T.iter().find_map(|(a, from, to)| from.chars().zip(to.chars()).find(|x| x.0 == c).map(|x| (*a, x.1)))
}

/// The letter under an accent that the accent key can type: 'ã' -> 'a', 'Ç' -> 'C'. None for all other characters.
pub fn without_accent(c: char) -> Option<char> {
    let i = "áàâãéêíóôõúçÁÀÂÃÉÊÍÓÔÕÚÇ".chars().position(|x| x == c)?;
    "aaaaeeiooouc".repeat(2).chars().nth(i).map(|l| if i < 12 { l } else { l.to_ascii_uppercase() })
}

impl Layout {
    /// Name of the active layout: `silakka-layout` writes it for Hyprland.
    pub fn active() -> &'static str {
        let home = std::env::var("HOME").unwrap_or_default();
        let vars = std::fs::read_to_string(format!("{home}/.config/hypr/config/variables.lua")).unwrap_or_default();
        let is = |name: &str| vars.lines().any(|l| {
            let l: String = l.split_whitespace().collect();
            l.starts_with(&format!("KEYBOARD=\"{name}\""))
        });
        ["lontra", "capivara", "enthium"].into_iter().find(|n| is(n)).unwrap_or("colemak")
    }

    pub fn named(name: &str) -> Result<Layout, String> {
        let file = match name {
            "lontra" => "vial-raw-lontra.json",
            "capivara" => "vial-raw-capivara.json",
            "enthium" => "vial-raw-enthium-pt.json",
            _ => "vial-raw-colemak-2026-12-22.json",
        };
        let path = format!("{}/{FW}{file}", std::env::var("HOME").unwrap_or_default());
        let text = std::fs::read_to_string(&path).map_err(|e| format!("cannot read the layout {path}: {e}"))?;
        #[derive(serde::Deserialize)]
        struct Override {
            trigger: u16,
            replacement: u16,
        }
        #[derive(serde::Deserialize)]
        struct Raw {
            layout_raw: Vec<Vec<Vec<u16>>>,
            key_override_raw: Vec<Override>,
            combo_raw: Vec<[u16; 5]>,
        }
        let raw: Raw = serde_json::from_str(&text).map_err(|e| format!("the layout file {path} is damaged: {e}"))?;
        let ctrl = raw.key_override_raw.iter().filter(|k| k.trigger != 0).map(|k| (k.replacement, k.trigger)).collect();
        let mut keys = raw.layout_raw;
        for kc in keys.iter_mut().flatten().flatten() {
            *kc = match *kc { 0x52A1 => 0xE0, 0x52A2 => 0xE1, kc => kc }; // one-shot Ctrl and Shift
        }
        if keys.len() < 5 || keys.iter().any(|l| l.len() < 10 || l.iter().any(|r| r.len() < 6)) {
            return Err(format!("the layout file {path} has the wrong size"));
        }
        let mut order = vec![];
        for r in 0..4 {
            for c in 0..6 {
                order.extend([(r, c), (r + 5, c)]);
            }
        }
        for c in 3..6 {
            order.extend([(4, c), (9, c)]);
        }
        let (mut base, mut sym) = (HashMap::new(), HashMap::new());
        for &p in &order {
            let kc = keys[0][p.0][p.1];
            if (4..=0x1D).contains(&kc) {
                base.entry((b'a' + (kc - 4) as u8) as char).or_insert(Stroke { p, layer: 0, shift: false });
            } else if let Some((a, b)) = pair(kc) {
                base.entry(a).or_insert(Stroke { p, layer: 0, shift: false });
                base.entry(b).or_insert(Stroke { p, layer: 0, shift: true });
            } else if kc == 0x2C {
                base.insert(' ', Stroke { p, layer: 0, shift: false });
            }
            let kc = keys[LAYER_SYM][p.0][p.1];
            let c = if kc < 0x100 { pair(kc).map(|x| x.0) } else if kc >> 8 == 2 { pair(kc & 0xFF).map(|x| x.1) } else { None };
            if let Some(c) = c {
                sym.entry(c).or_insert(Stroke { p, layer: LAYER_SYM, shift: false });
            }
        }
        Ok(Layout { name: name.into(), keys, order, ctrl, combos: raw.combo_raw, base, sym })
    }

    pub fn at(&self, layer: usize, code: u16) -> Option<Pos> {
        self.order.iter().copied().find(|p| self.keys[layer][p.0][p.1] == code)
    }

    /// The two base keys that send `code` when they are pressed together.
    #[allow(dead_code)] // only the trainer uses it
    pub fn combo(&self, code: u16) -> Option<[Pos; 2]> {
        let c = self.combos.iter().find(|c| c[4] == code && c[2] == 0)?;
        Some([self.at(0, c[0])?, self.at(0, c[1])?])
    }

    /// What the magic key types after `prev`. Keep the same pairs in ms_qmk_magic() of the firmware.
    #[allow(dead_code)] // only the trainer uses it
    pub fn magic(&self, prev: char) -> Option<(char, Pos)> {
        let p = self.at(0, 0x7E16)?;
        let c = prev.to_lowercase().next()?;
        let c = split_accent(c).map_or(c, |a| a.1);
        let next = if c == 'ç' { 'o' } else { *b"ubcdofghissssfepurstavwxyz".get((c as usize).wrapping_sub('a' as usize))? as char };
        Some((next, p))
    }

    /// The two keys that together type an accented letter (Capivara): the vowel and the key above or below it.
    #[allow(dead_code)] // only the trainer uses it
    pub fn chord(&self, c: char) -> Option<[Pos; 2]> {
        let low = c.to_lowercase().next().unwrap_or(c);
        self.combo(0x7E0B + "áéíóúãê".chars().position(|x| x == low)? as u16)
    }

    /// The accent key of Lontra. It comes after the letter: a, then accent, gives ã.
    pub fn accent(&self) -> Option<Pos> {
        self.at(0, KC_ACCENT)
    }

    pub fn label(&self, layer: usize, p: Pos) -> String {
        match (layer, p) {
            (LAYER_FN, (1, 5)) => "Autoc".into(), // the firmware handles these two keys (ms_qmk.c)
            (LAYER_FN, (2, 5)) => "Game".into(),
            _ => label(self.keys[layer][p.0][p.1]),
        }
    }

    pub fn hold(&self, layer: usize) -> Option<Pos> {
        self.at(0, if layer == LAYER_FN { KC_FN } else { KC_SYM })
    }

    pub fn shift(&self) -> Option<Pos> {
        self.at(0, 0xE1)
    }

    /// The keys to press for one character, or None if the layout cannot type it.
    pub fn strokes(&self, c: char, prefer_sym: bool) -> Option<Vec<Stroke>> {
        let pick = |c: char| {
            let s = self.sym.get(&c);
            // Lontra: a mark on the letter layer needs no thumb key.
            let plain = self.accent().is_some() && self.base.get(&c).is_some_and(|b| !b.shift);
            if prefer_sym && s.is_some() && !plain { s } else { self.base.get(&c).or(s) }.copied()
        };
        let low = c.to_lowercase().next().unwrap_or(c);
        if low != c {
            let mut s = self.strokes(low, prefer_sym)?;
            let i = if self.accent().is_some() { 0 } else { s.len() - 1 };
            s.get_mut(i)?.shift = true;
            return Some(s);
        }
        if let (Some(p), Some(letter)) = (self.accent(), without_accent(c)) {
            return Some(vec![pick(letter)?, Stroke { p, layer: 0, shift: false }]);
        }
        if let Some((accent, letter)) = split_accent(c) {
            return Some(vec![pick(accent)?, pick(letter)?]);
        }
        let s = pick(c)?;
        Some(if "´`~^".contains(c) { vec![s, *self.base.get(&' ')?] } else { vec![s] })
    }
}

pub fn finger(p: Pos) -> String {
    let side = if p.0 < 5 { "left" } else { "right" };
    if p.0 % 5 == 4 {
        return format!("{side} thumb");
    }
    format!("{side} {} finger", ["little", "little", "ring", "middle", "index", "index"][p.1])
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_character_of_the_word_lists_can_be_typed() {
        for n in ["lontra", "capivara", "enthium", "colemak"] {
            let l = Layout::named(n).unwrap();
            for w in [include_str!("../assets/en.txt"), include_str!("../assets/pt.txt")] {
                for c in w.chars().filter(|c| *c != '\n') {
                    assert!(l.strokes(c, false).is_some(), "{n} cannot type {c}");
                }
            }
            let a = l.strokes('Ã', false).unwrap();
            let shifted = if n == "lontra" { 0 } else { 1 }; // Shift goes with the letter
            assert!(a.len() == 2 && a[shifted].shift && !a[1 - shifted].shift);
            assert_eq!(l.strokes('ç', false).unwrap().len(), 2 - shifted);
            assert_eq!(l.strokes('~', true).unwrap().len(), 2);
            let near = |[a, b]: [Pos; 2]| a.1 == b.1 && a.0.abs_diff(b.0) == 1;
            assert_eq!("áéíóúãêÁ".chars().filter(|c| l.chord(*c).is_some_and(near)).count(), if n == "capivara" { 8 } else { 0 });
            // A magic partner is on the same finger as its letter, except for q -> u.
            for c in "aejklmnouç".chars().filter(|_| n == "capivara") {
                let (a, b) = (l.strokes(c, false).unwrap()[0].p, l.strokes(l.magic(c).unwrap().0, false).unwrap()[0].p);
                assert!(a != b && finger(a) == finger(b), "{c}");
            }
            assert_eq!(l.magic('ã').map(|m| m.0), (n == "capivara").then_some('u'));
            assert!(l.hold(LAYER_FN).is_some() && l.hold(LAYER_SYM).is_some() && l.shift().is_some());
        }
    }
}
