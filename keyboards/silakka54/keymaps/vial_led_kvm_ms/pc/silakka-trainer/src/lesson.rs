//! Courses, lesson text and the running lesson.
use crate::brain::{plain, Brain, Course, Press, LETTERS};
use crate::layout::{split_accent, without_accent, Layout, Pos, Stroke, LAYER_FN, LAYER_PAD, LAYER_SYM};
use std::collections::BTreeSet;
use winit::keyboard::KeyCode;

pub struct KeyDef {
    pub show: String,
    pub code: KeyCode,
    pub hid: u16,
    pub ctrl: bool,
    pub shift: bool,
}

pub enum Want {
    Char(char, Vec<Stroke>),
    Key(usize), // index in the key list of the course
    Pair(&'static str), // a word ending that two keys type together
}

pub struct Tok {
    pub show: String,
    pub item: Option<String>,
    pub want: Want,
}

const SNIPPETS: [&str; 20] = [
    "cd ~/.config/hypr", "git commit -m \"fix\"", "ls -la | grep foo", "x = (a + b) * 2;", "if (x != null) { y = [1]; }",
    "echo $HOME && pwd", "<div id='main'>", "user@host:/tmp", "# TODO: check_this", "a[i] >= 0 ? 'yes' : 'no'", "rm -i ./old_file",
    "foo_bar(\"baz\", 10);", "sudo pacman -Syu", "curl -s http://localhost:8080/", "100% & more", "C:\\temp\\new",
    "{ \"key\": \"value\" }", "for f in *.txt; do", "s/^foo$/bar/", "let y = x > 3 && z < 7;",
];

/// Punctuation that Lontra has on the letter layer, around the right index finger.
const MARKS: &str = ",.-/'";
const MARK_TEXTS: [&str; 14] = [
    "don't", "it's", "you're", "can't", "that's", "i'm", "what's", "ls -la", "cd ../", "./run.sh", "rm -r ./tmp", "and/or", "e-mail", "guarda-chuva",
];

/// Word endings that the firmware types for two keys (MS_CAO and MS_COES in keymap.c).
const ENDINGS: [(&str, u16); 6] = [("ção", 0x7E09), ("ções", 0x7E0A), ("que", 0x7E12), ("com", 0x7E13), ("você", 0x7E14), ("you", 0x7E15)];
const KC_ACUTE: u16 = 0x2F;
/// The firmware types an ending in about 40 ms. Fingers need much more time.
const BURST: f64 = 0.15;

pub fn courses(l: &Layout) -> Vec<Course> {
    let chars = |s: &str| s.chars().map(String::from).collect();
    let shows = |v: Vec<KeyDef>| v.into_iter().map(|k| k.show).collect();
    let mut v = vec![
        Course { id: LETTERS, items: chars("abcdefghijklmnopqrstuvwxyz"), start: 2, ease: 1.0 },
        Course { id: "accents", items: chars("~´ç^A`"), start: 2, ease: 1.4 },
        Course { id: "pairs", items: ["ção", "´", "A", "ções", "Ctrl", "que", "com", "você", "you"].into_iter()
            .filter(|i| ENDINGS.iter().find(|e| e.0 == *i).is_none_or(|e| l.combo(e.1).is_some())).map(String::from).collect(), start: 2, ease: 1.6 },
        Course { id: "symbols", items: chars("-/_:\"~=&|;()@*{}[]><#$+?!'%\\^"), start: 4, ease: 1.6 },
        Course { id: "numbers", items: chars("1234567890"), start: 4, ease: 1.3 },
        Course { id: "nav", items: shows(nav_keys()), start: 4, ease: 1.5 },
        Course { id: "numpad", items: shows(pad_keys()), start: 4, ease: 1.3 },
        Course { id: "mix", items: vec!["mix".into()], start: 1, ease: 1.3 },
    ];
    if l.accent().is_some() {
        v.iter_mut().filter(|c| c.id == "symbols").for_each(|c| c.items.retain(|i| !MARKS.contains(i.as_str())));
        v.insert(1, Course { id: "marks", items: chars(MARKS), start: 2, ease: 1.2 });
    }
    if [KC_ACUTE, ENDINGS[0].1, ENDINGS[1].1].iter().any(|k| l.combo(*k).is_none()) {
        v.retain(|c| c.id != "pairs"); // Colemak has no key pairs
    }
    v
}

pub fn nav_keys() -> Vec<KeyDef> {
    use KeyCode::*;
    let k = |show: &str, code, hid, ctrl, shift| KeyDef { show: show.into(), code, hid, ctrl, shift };
    let mut v = vec![
        k("←", ArrowLeft, 0x50, false, false), k("↓", ArrowDown, 0x51, false, false), k("↑", ArrowUp, 0x52, false, false),
        k("→", ArrowRight, 0x4F, false, false), k("Home", Home, 0x4A, false, false), k("End", End, 0x4D, false, false),
        k("Del", Delete, 0x4C, false, false), k("PgUp", PageUp, 0x4B, false, false), k("PgDn", PageDown, 0x4E, false, false),
        k("Ctrl →", ArrowRight, 0x4F, true, false), k("Ctrl ←", ArrowLeft, 0x50, true, false), k("Shift →", ArrowRight, 0x4F, false, true),
        k("Shift ←", ArrowLeft, 0x50, false, true), k("Shift ↑", ArrowUp, 0x52, false, true), k("Shift ↓", ArrowDown, 0x51, false, true),
        k("Ctrl Shift →", ArrowRight, 0x4F, true, true), k("Ctrl Shift ←", ArrowLeft, 0x50, true, true),
    ];
    for (i, c) in [F1, F2, F3, F4, F5, F6, F7, F8, F9, F10].into_iter().enumerate() {
        v.push(k(&format!("F{}", i + 1), c, 0x3A + i as u16, false, false));
    }
    v
}

pub fn pad_keys() -> Vec<KeyDef> {
    use KeyCode::*;
    [("4", Numpad4, 0x5C), ("5", Numpad5, 0x5D), ("6", Numpad6, 0x5E), ("7", Numpad7, 0x5F), ("8", Numpad8, 0x60), ("9", Numpad9, 0x61),
     ("1", Numpad1, 0x59), ("2", Numpad2, 0x5A), ("3", Numpad3, 0x5B), ("0", Numpad0, 0x62), ("+", NumpadAdd, 0x57),
     ("-", NumpadSubtract, 0x56), ("*", NumpadMultiply, 0x55), ("/", NumpadDivide, 0x54), ("Enter", NumpadEnter, 0x58)]
        .into_iter().map(|(s, code, hid)| KeyDef { show: s.into(), code, hid, ctrl: false, shift: false }).collect()
}

fn ctrl_keys() -> Vec<KeyDef> {
    use KeyCode::*;
    [("Ctrl+C", KeyC, 0x06), ("Ctrl+V", KeyV, 0x19), ("Ctrl+X", KeyX, 0x1B), ("Ctrl+Z", KeyZ, 0x1D)]
        .into_iter().map(|(s, code, hid)| KeyDef { show: s.into(), code, hid, ctrl: true, shift: false }).collect()
}

pub fn keys_of(id: &str) -> Vec<KeyDef> {
    match id { "pairs" => ctrl_keys(), "nav" => nav_keys(), "numpad" => pad_keys(), _ => vec![] }
}

/// Letters that the little fingers type.
pub fn hard_letters(l: &Layout) -> BTreeSet<char> {
    ('a'..='z').filter(|c| l.strokes(*c, false).is_some_and(|s| s[0].p.1 < 2 && s[0].p.0 % 5 < 4)).collect()
}

/// Letters on the right half of the keyboard (matrix rows 5-9).
pub fn right_letters(l: &Layout) -> BTreeSet<char> {
    ('a'..='z').filter(|c| l.strokes(*c, false).is_some_and(|s| s[0].p.0 >= 5)).collect()
}

fn item_of(id: &str, c: char) -> Option<String> {
    match id {
        "accents" => {
            let low = c.to_lowercase().next().unwrap_or(c);
            if low == 'ç' { Some("ç".into()) } else if let Some(a) = split_accent(low) { Some(a.0.into()) } else { (low != c).then(|| "A".into()) }
        }
        "pairs" => if c.is_uppercase() { Some("A".into()) } else { split_accent(c).filter(|a| a.0 == '´').map(|_| "´".into()) },
        "mix" => (c != ' ').then(|| "mix".into()),
        "symbols" => (!c.is_alphanumeric() && !" .,".contains(c)).then(|| c.into()),
        "numbers" => c.is_ascii_digit().then(|| c.into()),
        "marks" => MARKS.contains(c).then(|| c.into()),
        _ => c.is_ascii_lowercase().then(|| c.into()),
    }
}

/// The items of the pairs course in one word, or None if the word has other accents. `known`: all items of the course.
fn pair_items(w: &str, known: &[String]) -> Option<Vec<String>> {
    let (mut rest, mut v) = (w.to_string(), vec![]);
    for (e, _) in ENDINGS {
        if rest.contains(e) && known.iter().any(|k| k == e) {
            rest = rest.replace(e, "");
            v.push(e.to_string());
        }
    }
    for c in rest.chars().filter(|c| !c.is_ascii()) {
        v.push(item_of("pairs", c)?);
    }
    Some(v)
}

fn capital(w: &str) -> String {
    let mut c = w.chars();
    c.next().map(|f| f.to_uppercase().chain(c).collect()).unwrap_or_default()
}

/// Text of one lesson. `limit` holds the letters that the user already learns (guided mode).
fn text(b: &mut Brain, id: &str, focus: &str, limit: Option<&BTreeSet<char>>) -> String {
    let fits = |w: &str| limit.is_none_or(|l| w.chars().all(|c| {
        let c = split_accent(c).map_or(c, |x| x.1);
        c == 'ç' || !c.is_alphabetic() || l.contains(&c.to_ascii_lowercase())
    }));
    let open: BTreeSet<char> = b.st.courses[id].open.iter().flat_map(|s| s.chars()).collect();
    let mut out: Vec<String> = vec![];
    let full = |out: &Vec<String>, n: usize| out.iter().map(|w| w.chars().count() + 1).sum::<usize>() >= n;
    match id {
        LETTERS => out = b.letter_lesson(),
        "accents" => {
            let has = |w: &str| w.chars().filter_map(|c| item_of("accents", c)).collect::<Vec<_>>();
            let all: Vec<String> = b.words.iter().filter(|w| w.pt).map(|w| w.w.clone())
                .filter(|w| { let h = has(w); !h.is_empty() && h.iter().all(|x| open.contains(&x.chars().next().unwrap())) }).collect();
            let near: Vec<String> = all.iter().filter(|w| fits(w)).cloned().collect();
            let pool = if near.len() < 10 { all } else { near };
            let mut again: Vec<String> = b.missed_words().into_iter().filter(|w| pool.contains(w)).take(3).collect();
            while !full(&out, 100) {
                let it = b.pick(id, focus);
                let hot: Vec<&String> = pool.iter().filter(|w| has(w).contains(&it)).collect();
                let w = if out.len() % 4 == 1 && !again.is_empty() { again.remove(0) }
                    else if hot.is_empty() { pool[b.rng.below(pool.len())].clone() } else { hot[b.rng.below(hot.len())].clone() };
                out.push(if open.contains(&'A') && (it == "A" || b.rng.f() < 0.25) { capital(&w) } else { w });
            }
        }
        "pairs" => {
            let known = b.courses.iter().find(|c| c.id == id).map(|c| c.items.clone()).unwrap_or_default();
            let all: Vec<(String, Vec<String>)> = b.words.iter().filter(|w| (w.pt || w.w.contains("you")) && w.w.chars().count() > 2)
                .filter_map(|w| Some((w.w.clone(), pair_items(&w.w, &known)?)))
                .filter(|(_, h)| h.iter().all(|x| b.st.courses[id].open.contains(x))).collect();
            while !full(&out, 110) {
                let it = b.pick(id, focus);
                if it == "Ctrl" {
                    let k = ctrl_keys();
                    out.push(k[b.rng.below(k.len())].show.clone());
                    continue;
                }
                let hot: Vec<&String> = all.iter().filter(|(w, h)| if it == "A" { w.as_bytes()[0].is_ascii() && w.len() < 9 } else { h.contains(&it) }).map(|x| &x.0).collect();
                let near: Vec<&String> = hot.iter().filter(|w| fits(w)).copied().collect();
                let pool = if near.len() < 10 { hot } else { near };
                let w = pool[b.rng.below(pool.len())];
                out.push(if it == "A" { capital(w) } else { w.clone() });
            }
        }
        "marks" => {
            let words: Vec<String> = b.words.iter().filter(|w| (2..8).contains(&w.w.len()) && plain(&w.w) && fits(&w.w)).take(600).map(|w| w.w.clone()).collect();
            while !full(&out, 100) {
                let m = b.pick(id, focus);
                let ready: Vec<&str> = MARK_TEXTS.into_iter().filter(|t| t.contains(&m) && fits(t) && t.chars().all(|c| item_of(id, c).is_none_or(|_| open.contains(&c)))).collect();
                let mut word = || words[b.rng.below(words.len())].clone();
                let (x, y) = (word(), word());
                out.push(match m.as_str() {
                    _ if !ready.is_empty() && b.rng.f() < 0.5 => ready[b.rng.below(ready.len())].into(),
                    "-" | "/" => format!("{x}{m}{y}"),
                    "'" => format!("'{x}'"),
                    _ => format!("{x}{m}"),
                });
            }
        }
        "symbols" => {
            let known = b.courses.iter().find(|c| c.id == id).map(|c| c.items.concat()).unwrap_or_default();
            let snip: Vec<&str> = SNIPPETS.into_iter().filter(|s| fits(s) && s.chars().all(|c| !known.contains(c) || open.contains(&c))).collect();
            let words: Vec<String> = b.words.iter().filter(|w| !w.pt && w.w.len() < 6 && plain(&w.w) && fits(&w.w)).take(300).map(|w| w.w.clone()).collect();
            while !full(&out, 90) {
                if !snip.is_empty() && b.rng.f() < 0.25 {
                    out.push(snip[b.rng.below(snip.len())].into());
                    continue;
                }
                let s = b.pick(id, focus);
                let (x, y) = (&words[b.rng.below(words.len())], &words[b.rng.below(words.len())]);
                const PAIRS: [&str; 6] = ["()", "[]", "{}", "<>", "\"\"", "''"];
                // A bracket whose partner is still closed is typed alone.
                let both = PAIRS.iter().find(|p| p.contains(s.as_str())).filter(|p| p.chars().all(|c| open.contains(&c)));
                out.push(match (both, s.as_str()) {
                    (Some(p), _) => format!("{}{x}{}", &p[..1], &p[1..]),
                    (_, "-" | "/" | "_" | ":" | "=" | "&" | "|" | "@" | "*" | "+" | "\\") => format!("{x}{s}{y}"),
                    (_, "#" | "$" | "~" | "^" | "(" | "[" | "{" | "<") => format!("{s}{x}"),
                    _ => format!("{x}{s}"),
                });
            }
        }
        "numbers" => while !full(&out, 65) {
            let n = 2 + b.rng.below(3);
            out.push((0..n).map(|_| b.pick(id, focus)).collect());
        },
        _ => {
            let lang = b.st.lang.clone();
            let pool: Vec<String> = [false, true].into_iter().filter(|pt| lang == "both" || (lang == "pt") == *pt)
                .flat_map(|pt| b.words.iter().filter(move |w| w.pt == pt).take(1500)).map(|w| w.w.clone()).collect();
            while !full(&out, 150) {
                if b.rng.f() < 0.35 {
                    out.push(SNIPPETS[b.rng.below(SNIPPETS.len())].into());
                } else {
                    let n = 4 + b.rng.below(4);
                    let mut s: Vec<String> = (0..n).map(|_| pool[b.rng.below(pool.len())].clone()).collect();
                    s[0] = capital(&s[0]);
                    if n > 5 {
                        s[2].push(',');
                    }
                    out.push(s.join(" ") + [".", ".", "?", "!"][b.rng.below(4)]);
                }
            }
        }
    }
    out.join(" ")
}

pub struct Lesson {
    pub id: &'static str,
    pub focus: String,
    pub toks: Vec<Tok>,
    pub keys: Vec<KeyDef>,
    pub i: usize,
    pub dead: bool,  // the first of the two keys of an accented letter is done
    pub after: bool, // the accent key comes after the letter (Lontra)
    pub miss: bool,  // the current key already had an error
    pub bad: BTreeSet<usize>,
    pub last: Option<f64>, // seconds
    pub time: f64,         // active seconds
    strokes: usize,
    since: Vec<char>, // what the user typed since the error on the current key
    burst: (usize, f64), // characters of a word ending so far, and the time of the first one
    untimed: bool,    // the next presses were typed already: they have no time of their own
    word: String,
    word_bad: bool,
}

pub struct Hint {
    pub go: Option<Pos>,
    pub also: Option<Pos>, // press it together with `go`
    pub tap: bool,         // tap the `hold` keys: they are one-shot keys
    pub hold: Vec<(Pos, String)>,
    pub layer: usize,
}

impl Lesson {
    pub fn new(b: &mut Brain, l: &Layout, id: &'static str, guided: bool) -> Lesson {
        let (focus, keys) = (b.focus(id), keys_of(id));
        let mut toks = vec![];
        if !keys.is_empty() && id != "pairs" {
            for _ in 0..30 {
                let mut it = b.pick(id, &focus);
                if toks.last().is_some_and(|t: &Tok| t.show == it) {
                    it = b.pick(id, &focus); // fewer repeats of the same key
                }
                let k = keys.iter().position(|k| k.show == it).expect("known key");
                toks.push(Tok { show: it.clone(), item: Some(it), want: Want::Key(k) });
            }
        } else {
            let letters: BTreeSet<char> = b.st.courses[LETTERS].open.iter().flat_map(|s| s.chars()).collect();
            let t = text(b, id, &focus, guided.then_some(&letters));
            let sym = id == "symbols" || id == "mix";
            let known = b.courses.iter().find(|c| c.id == id).map(|c| c.items.clone()).unwrap_or_default();
            let mut rest = t.as_str();
            while let Some(c) = rest.chars().next() {
                if id == "pairs" {
                    if let Some((e, _)) = ENDINGS.iter().find(|e| rest.starts_with(e.0) && l.combo(e.1).is_some()) {
                        toks.push(Tok { show: (*e).into(), item: Some((*e).into()), want: Want::Pair(e) });
                        rest = &rest[e.len()..];
                        continue;
                    }
                    if let Some(k) = keys.iter().position(|k| rest.starts_with(&k.show)) {
                        toks.push(Tok { show: keys[k].show.clone(), item: Some("Ctrl".into()), want: Want::Key(k) });
                        rest = &rest[keys[k].show.len()..];
                        continue;
                    }
                }
                rest = &rest[c.len_utf8()..];
                if let Some(s) = l.strokes(c, sym) {
                    toks.push(Tok { show: c.into(), item: item_of(id, c).filter(|i| known.contains(i)), want: Want::Char(c, s) });
                }
            }
        }
        Lesson { id, focus, toks, keys, i: 0, dead: false, after: l.accent().is_some(), miss: false, bad: BTreeSet::new(), last: None, time: 0.0, strokes: 0, since: vec![], burst: (0, 0.0), untimed: false, word: String::new(), word_bad: false }
    }

    pub fn layer(&self) -> usize {
        match self.id { "nav" => LAYER_FN, "numpad" => LAYER_PAD, _ => 0 }
    }

    pub fn done(&self) -> bool {
        self.i >= self.toks.len()
    }

    fn prev_letter(&self) -> Option<char> {
        match self.toks.get(self.i.checked_sub(1)?)?.want { Want::Char(c, _) => Some(c), _ => None }
    }

    pub fn right(&mut self, b: &mut Brain, now: f64) {
        let t = &self.toks[self.i];
        let n = if let Want::Char(_, s) = &t.want { s.len() } else { 1 };
        let gap = self.last.map(|l| (now - l).max(0.0));
        // The first key, a key after an error, and a long pause do not tell the real speed.
        let ms = gap.filter(|g| !self.miss && !self.untimed && *g < 6.0).map(|g| g * 1000.0 / n as f64);
        let ch = if let Want::Char(c, _) = t.want { Some(c) } else { None };
        if !self.miss {
            b.press(self.id, Press { item: t.item.as_deref(), prev: self.prev_letter(), ch, ms, ok: true });
        }
        if let Some(g) = gap {
            self.time += g.min(6.0);
            self.strokes += if let Want::Pair(e) = t.want { e.chars().count() } else { n };
        }
        self.word_bad |= self.miss;
        if let Some(c) = ch.filter(|c| *c != ' ') {
            self.word.extend(c.to_lowercase());
        }
        let last = self.i + 1 == self.toks.len();
        if (ch == Some(' ') || last) && !self.word.is_empty() {
            if self.id == LETTERS || self.id == "accents" {
                b.word_done(&self.word, !self.word_bad);
            }
            self.word.clear();
            self.word_bad = false;
        }
        self.last = Some(now);
        self.i += 1;
        self.miss = false;
        self.dead = false;
        self.burst.0 = 0;
        self.since.clear();
    }

    /// One character of a word ending. Returns true if the user typed the ending key by key.
    fn ending(&mut self, b: &mut Brain, e: &str, got: char, now: f64) -> bool {
        if e.chars().nth(self.burst.0) != Some(got) {
            self.burst.0 = 0;
            self.wrong(b, Some(got));
            return false;
        }
        if self.burst.0 == 0 {
            self.burst.1 = now;
        }
        self.burst.0 += 1;
        if self.burst.0 < e.chars().count() {
            return false;
        }
        self.burst.0 = 0;
        if now - self.burst.1 <= BURST {
            self.right(b, now);
            return false;
        }
        self.wrong(b, None);
        true
    }

    /// One typed character. Returns true if the user typed a word ending without its key pair. An error stops the lesson at that key, but when the next keys show that
    /// the user typed on, the lesson follows: one slip must not become many errors.
    pub fn typed(&mut self, b: &mut Brain, got: char, now: f64) -> bool {
        if let Some(Tok { want: Want::Pair(e), .. }) = self.toks.get(self.i) {
            return self.ending(b, e, got, now);
        }
        let ch = |i: usize| self.toks.get(i).and_then(|t| if let Want::Char(c, _) = t.want { Some(c) } else { None });
        let Some(want) = ch(self.i) else { return false };
        if self.miss {
            self.since.push(got);
            let next = |n: usize| (1..=n).map(|k| ch(self.i + k)).collect::<Option<Vec<char>>>();
            let wrong_key = self.since.len() == 3 && next(2).is_some_and(|n| self.since[1..] == n[..]);
            let left_out = self.since.len() == 3 && next(3).is_some_and(|n| self.since == n);
            if wrong_key || left_out {
                self.untimed = true;
                for _ in 0..if left_out { 4 } else { 3 } {
                    self.right(b, now);
                }
                self.untimed = false;
                return false;
            }
        }
        // Lontra: the plain letter comes first, and the accent key can show another accent of it first.
        let letter = without_accent(want).filter(|_| self.after && !self.miss);
        if got != want && letter.is_some_and(|l| without_accent(got).unwrap_or(got) == l) {
            self.dead = true;
        } else if got == want {
            self.right(b, now);
        } else {
            if !self.miss {
                self.since.push(got);
            }
            self.wrong(b, Some(got));
        }
        false
    }

    pub fn wrong(&mut self, b: &mut Brain, got: Option<char>) {
        self.dead = false;
        if self.miss {
            return; // one error for each key
        }
        self.miss = true;
        self.bad.insert(self.i);
        let t = &self.toks[self.i];
        let ch = if let Want::Char(c, _) = t.want { Some(c) } else { None };
        b.press(self.id, Press { item: t.item.as_deref(), prev: self.prev_letter(), ch, ms: None, ok: false });
        if let (Some(w), Some(g)) = (ch, got) {
            b.confuse(w, g);
        }
    }

    pub fn wpm(&self) -> f64 {
        if self.time > 0.0 { self.strokes as f64 / 5.0 / (self.time / 60.0) } else { 0.0 }
    }

    /// Part of the keys that were right at the first press.
    pub fn acc(&self) -> f64 {
        let n = self.i + self.miss as usize;
        if n == 0 { 1.0 } else { 1.0 - self.bad.len() as f64 / n as f64 }
    }

    /// What to press now.
    pub fn hint(&self, l: &Layout) -> Option<Hint> {
        let two = |code: u16| l.combo(code).map(|[a, b]| Hint { go: Some(a), also: Some(b), tap: false, hold: vec![], layer: 0 });
        Some(match &self.toks.get(self.i)?.want {
            Want::Pair(e) => two(ENDINGS.iter().find(|x| x.0 == *e)?.1)?,
            Want::Char(c, _) if !self.dead && self.prev_letter().and_then(|p| l.magic(p)).is_some_and(|m| m.0 == *c) => {
                Hint { go: self.prev_letter().and_then(|p| l.magic(p)).map(|m| m.1), also: None, tap: false, hold: vec![], layer: 0 }
            }
            Want::Char(c, _) if !self.dead && l.chord(*c).is_some() => {
                let [a, b] = l.chord(*c)?;
                let hold = if c.is_uppercase() { l.shift().map(|p| (p, "Shift".to_string())).into_iter().collect() } else { vec![] };
                Hint { go: Some(a), also: Some(b), tap: true, hold, layer: 0 }
            }
            Want::Char(c, _) if self.id == "pairs" && !self.dead && item_of("pairs", *c).is_some_and(|i| i == "´") => two(KC_ACUTE)?,
            Want::Key(k) if self.id == "pairs" => {
                let hid = self.keys[*k].hid;
                let hold = l.at(0, 0xE0).map(|p| (p, "Ctrl".to_string())).into_iter().collect();
                Hint { go: l.at(0, *l.ctrl.get(&hid).unwrap_or(&hid)), also: None, tap: true, hold, layer: 0 }
            }
            Want::Key(k) => {
                let (k, layer) = (&self.keys[*k], self.layer());
                let mut hold = vec![];
                if layer == LAYER_FN {
                    hold.extend(l.hold(LAYER_FN).map(|p| (p, "Navigation".to_string())));
                    if k.ctrl {
                        hold.extend(l.at(LAYER_FN, 0xE0).map(|p| (p, "Ctrl".to_string())));
                    }
                    if k.shift {
                        hold.extend(l.at(LAYER_FN, 0xE1).map(|p| (p, "Shift".to_string())));
                    }
                }
                let go = l.at(layer, k.hid).or_else(|| if k.hid == 0x62 { l.at(LAYER_PAD, 0x5702) } else { None });
                Hint { go, also: None, tap: false, hold, layer }
            }
            Want::Char(_, s) => {
                let s = s[(self.dead && s.len() > 1) as usize];
                let mut hold = vec![];
                if s.layer == LAYER_SYM {
                    hold.extend(l.hold(LAYER_SYM).map(|p| (p, l.label(0, p))));
                }
                if s.shift {
                    hold.extend(l.shift().map(|p| (p, "Shift".to_string())));
                }
                Hint { go: Some(s.p), also: None, tap: self.id == "pairs", hold, layer: s.layer }
            }
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::brain::State;

    /// Lontra: a letter and then the accent key is one correct character. A letter without its accent is an error.
    #[test]
    fn the_accent_key_comes_after_the_letter() {
        let l = Layout::named("lontra").unwrap();
        let mut b = Brain::new(State::default(), courses(&l), hard_letters(&l), right_letters(&l), 42, 1e9);
        for (typed, errors, at) in [("naão", 0, 3), ("naáão", 0, 3), ("nao", 1, 1), ("não", 0, 3)] {
            let mut le = Lesson::new(&mut b, &l, LETTERS, false);
            le.toks = "não é".chars().map(|c| Tok { show: c.into(), item: None, want: Want::Char(c, l.strokes(c, false).unwrap()) }).collect();
            for (i, c) in typed.chars().enumerate() {
                if i == 2 && typed == "naão" {
                    assert!(le.hint(&l).unwrap().go == l.accent());
                }
                le.typed(&mut b, c, 10.0 + i as f64);
            }
            assert_eq!((le.bad.len(), le.i), (errors, at), "{typed}");
        }
    }

    /// The letters start with two keys: one on each half of the keyboard.
    /// Lontra: the five marks have their own course, need no thumb key, and are not taught again as symbols.
    #[test]
    fn marks_need_no_layer() {
        let l = Layout::named("lontra").unwrap();
        let c = courses(&l);
        let items = |id: &str| c.iter().find(|c| c.id == id).unwrap().items.concat();
        assert_eq!(items("marks"), MARKS);
        assert!(!items("symbols").contains(|c| MARKS.contains(c)));
        let mut b = Brain::new(Default::default(), courses(&l), hard_letters(&l), right_letters(&l), 7, 0.0);
        for id in ["marks", "symbols", "mix"] {
            for _ in 0..20 {
                let mut les = Lesson::new(&mut b, &l, id, false);
                for i in 0..les.toks.len() {
                    les.i = i;
                    if les.toks[i].show.chars().all(|c| MARKS.contains(c)) {
                        let h = les.hint(&l).unwrap();
                        assert!(h.layer == 0 && h.hold.is_empty(), "{id}: {}", les.toks[i].show);
                    }
                }
            }
        }
    }

    #[test]
    fn letters_start_with_one_key_per_half() {
        for name in ["lontra", "capivara", "enthium", "colemak"] {
            let l = Layout::named(name).unwrap();
            let right = right_letters(&l);
            let b = Brain::new(State::default(), courses(&l), hard_letters(&l), right.clone(), 42, 1e9);
            let open = &b.st.courses[LETTERS].open;
            assert_eq!(open.len(), 2, "{name}: {open:?}");
            assert_eq!(open.iter().filter(|s| right.contains(&s.chars().next().unwrap())).count(), 1, "{name}: {open:?}");
        }
    }

    /// Every course, both layouts: play lessons until all keys are open; each key must have a hint.
    #[test]
    fn every_course_can_be_finished() {
        for name in ["lontra", "capivara", "enthium", "colemak"] {
            let l = Layout::named(name).unwrap();
            let mut b = Brain::new(State::default(), courses(&l), hard_letters(&l), right_letters(&l), 42, 1e9);
            for c in courses(&l) {
                let mut n = 0;
                loop {
                    let mut le = Lesson::new(&mut b, &l, c.id, n % 2 == 0);
                    assert!(le.toks.len() >= 30, "{} is too short", c.id);
                    while !le.done() {
                        let h = le.hint(&l).unwrap();
                        assert!(h.go.is_some(), "{name} {}: no key for {}", c.id, le.toks[le.i].show);
                        if let Some(it) = &le.toks[le.i].item {
                            assert!(b.st.courses[c.id].open.contains(it), "{}: {it} is closed", c.id);
                        }
                        b.now += 0.2;
                        if le.i == 3 && !le.miss {
                            le.wrong(&mut b, Some('x'));
                            le.wrong(&mut b, Some('x'));
                        }
                        let now = b.now;
                        le.right(&mut b, now);
                    }
                    assert_eq!(le.bad.len(), 1);
                    b.finish(c.id, le.wpm(), le.acc());
                    n += 1;
                    if b.st.courses[c.id].open.len() == c.items.len() && n > 3 {
                        break;
                    }
                    assert!(n < 300, "{name} {} stays at {:?}", c.id, b.st.courses[c.id].open);
                }
                println!("{name} {}: all open after {n} lessons", c.id);
            }
            let seen: BTreeSet<&str> = (0..40).map(|_| b.guide()).collect();
            assert!(seen.len() == courses(&l).len() - 1, "guided mode must use all courses but the numpad: {seen:?}");
        }
    }
}
