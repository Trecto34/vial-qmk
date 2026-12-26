//! Silakka Trainer: learn the active keyboard layout and all its layers.
mod brain;
mod keys;
mod layout;
mod lesson;
mod ui;

use brain::{Brain, State};
use keys::{full, Mark, NAMES};
use layout::{finger, label, Layout, Pos, KC_MOUSE_TOGGLE, KC_NUM_TOGGLE, LAYER_FN};
use lesson::{Lesson, Want};
use std::num::NonZeroU32;
use std::rc::Rc;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};
use ui::*;
use winit::application::ApplicationHandler;
use winit::dpi::LogicalSize;
use winit::event::{ElementState, KeyEvent, MouseButton, WindowEvent};
use winit::event_loop::{ActiveEventLoop, ControlFlow, EventLoop};
use winit::keyboard::{Key, KeyCode, ModifiersState, NamedKey, PhysicalKey};
use winit::platform::wayland::WindowAttributesExtWayland;
use winit::window::{Window, WindowId};

const TABS: [(&str, &str); 12] = [
    ("guided", "Guided"), ("letters", "Letters"), ("marks", "Punctuation"), ("accents", "Accents"), ("pairs", "Key pairs"), ("symbols", "Symbols"), ("numbers", "Numbers"),
    ("nav", "Navigation"), ("numpad", "Numpad"), ("mouse", "Mouse"), ("mix", "Everything"), ("keys", "Shortcuts"),
];
const HESITATE: f64 = 1.5; // seconds without a press before the hint for a known key appears
const BREAK: f64 = 15.0 * 60.0;

#[derive(Clone, Copy, PartialEq)]
enum Act { Tab(usize), Goal(f64), Lang, Hints, Keyboard, New, Reset, Dot }

struct Mouse { dots: usize, at: (f32, f32), t0: Option<Instant>, done: Option<f64> }

struct App {
    layout: Layout,
    b: Brain,
    file: std::path::PathBuf,
    fonts: Rc<Fonts>,
    tab: usize,
    lesson: Option<Lesson>,
    note: String,
    active: f64, // seconds of practice since the start
    next_break: f64,
    reset_armed: bool,
    mouse: Mouse,
    hits: Vec<([f32; 4], Act)>,
    pointer: (f32, f32),
    mods: ModifiersState,
    mod_at: Instant, // when Shift or Ctrl went down
    t0: Instant,
    shown: Instant, // when the current key was shown
    drawn: Instant, // when the window was last drawn
    win: Option<(Rc<Window>, softbuffer::Surface<Rc<Window>, Rc<Window>>)>,
}

fn unix() -> f64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map_or(0.0, |d| d.as_secs_f64())
}

impl App {
    fn new(layout: Layout, dir: std::path::PathBuf) -> App {
        let file = dir.join(format!("{}.json", layout.name));
        let mut note = String::new();
        let st = match std::fs::read_to_string(&file) {
            Ok(t) => serde_json::from_str::<State>(&t).unwrap_or_else(|_| {
                let keep = file.with_extension("damaged.json");
                let _ = std::fs::rename(&file, &keep);
                note = format!("The progress file was damaged. It is now {}.", keep.display());
                State::default()
            }),
            Err(_) => State::default(),
        };
        let tab = TABS.iter().position(|t| t.0 == st.last).unwrap_or(0);
        let hard = lesson::hard_letters(&layout);
        let right = lesson::right_letters(&layout);
        let b = Brain::new(st, lesson::courses(&layout), hard, right, (unix() * 1000.0) as u64, unix());
        let mut a = App {
            layout, b, file, fonts: Rc::new(Fonts::new()), tab, lesson: None, note: String::new(), active: 0.0, next_break: BREAK, reset_armed: false,
            mouse: Mouse { dots: 0, at: (0.5, 0.5), t0: None, done: None }, hits: vec![], pointer: (0.0, 0.0),
            mods: ModifiersState::empty(), mod_at: Instant::now(), t0: Instant::now(), shown: Instant::now(), drawn: Instant::now(), win: None,
        };
        a.start();
        a.note = note;
        a
    }

    fn save(&mut self) {
        let ok = serde_json::to_string(&self.b.st).ok().and_then(|t| {
            std::fs::create_dir_all(self.file.parent()?).ok()?;
            let tmp = self.file.with_extension("tmp");
            std::fs::write(&tmp, t).ok()?;
            std::fs::rename(&tmp, &self.file).ok()
        });
        if ok.is_none() {
            self.note = format!("The progress could not be saved in {}.", self.file.display());
        }
    }

    fn start(&mut self) {
        self.b.now = unix();
        self.note.clear();
        self.reset_armed = false;
        self.mouse = Mouse { dots: 0, at: (0.5, 0.5), t0: None, done: None };
        let id = match TABS[self.tab].0 {
            "guided" => Some(self.b.guide()),
            "mouse" | "keys" => None,
            id => self.b.courses.iter().any(|c| c.id == id).then_some(id),
        };
        let guided = self.tab == 0;
        self.lesson = id.map(|id| Lesson::new(&mut self.b, &self.layout, id, guided));
        self.shown = Instant::now();
    }

    fn open_tab(&mut self, i: usize) {
        self.tab = i;
        self.b.st.last = TABS[i].0.into();
        self.start();
        self.save();
    }

    fn act(&mut self, a: Act) {
        let armed = std::mem::take(&mut self.reset_armed);
        match a {
            Act::Tab(i) => self.open_tab(i),
            Act::Goal(d) => {
                self.b.st.goal = (self.b.st.goal + d).clamp(10.0, 150.0);
                self.save();
            }
            Act::Lang => {
                self.b.st.lang = match self.b.st.lang.as_str() { "both" => "en", "en" => "pt", _ => "both" }.into();
                self.b.language_changed();
                self.start();
                self.save();
            }
            Act::Hints => {
                self.b.st.hints = match self.b.st.hints.as_str() { "always" => "late", "late" => "never", _ => "always" }.into();
                self.save();
            }
            Act::Keyboard => {
                self.b.st.keyboard = !self.b.st.keyboard;
                self.save();
            }
            Act::New => self.start(),
            Act::Reset if armed => {
                if let Some(id) = self.lesson.as_ref().map(|l| l.id) {
                    self.b.reset(id);
                    self.start();
                    self.save();
                }
            }
            Act::Reset => self.reset_armed = true,
            Act::Dot => {
                let t0 = *self.mouse.t0.get_or_insert_with(Instant::now);
                self.mouse.dots += 1;
                self.mouse.at = (self.b.rng.f() as f32, self.b.rng.f() as f32);
                if self.mouse.dots == 10 {
                    let s = t0.elapsed().as_secs_f64();
                    self.mouse.done = Some(s);
                    self.b.st.mouse_best = Some(self.b.st.mouse_best.map_or(s, |b| b.min(s)));
                    self.save();
                }
            }
        }
    }

    fn right(&mut self) {
        self.b.now = unix();
        self.note.clear();
        let now = self.t0.elapsed().as_secs_f64();
        let Some(l) = self.lesson.as_mut() else { return };
        l.right(&mut self.b, now);
        self.after_press();
    }

    fn after_press(&mut self) {
        self.shown = Instant::now();
        let Some(l) = self.lesson.as_ref() else { return };
        if !l.done() {
            return;
        }
        let (id, wpm, acc) = (l.id, l.wpm(), l.acc());
        self.active += l.time;
        let new = self.b.finish(id, wpm, acc);
        self.start();
        self.note = if !new.is_empty() {
            format!("New: {}. ", new.iter().map(|k| self.show_item(id, k)).collect::<Vec<_>>().join(" and "))
        } else if acc < 0.9 {
            format!("{:.0}% accuracy. Go slower: errors teach the wrong movement. ", acc * 100.0)
        } else {
            String::new()
        };
        if self.active > self.next_break {
            self.note += &format!("You practised for {:.0} minutes. Take a break now: the memory grows while you rest.", self.active / 60.0);
            self.next_break = self.active + BREAK;
        }
        self.save();
    }

    fn wrong(&mut self) {
        self.b.now = unix();
        if let Some(l) = self.lesson.as_mut() {
            l.wrong(&mut self.b, None);
        }
    }

    fn typed(&mut self, c: char) {
        self.b.now = unix();
        let now = self.t0.elapsed().as_secs_f64();
        let Some(l) = self.lesson.as_mut() else { return };
        let before = l.i;
        if l.typed(&mut self.b, c, now) {
            self.note = "You typed the keys one by one. Press the two marked keys together.".into();
        } else if l.i > before {
            self.note.clear();
            self.after_press();
        }
    }

    fn auto_key(&self) -> String {
        format!("hold {} and press {}", self.key_name(self.layout.hold(LAYER_FN)), self.key_name(Some((1, 5))))
    }

    fn key_name(&self, p: Option<Pos>) -> String {
        let t = p.map_or("?".into(), |p| self.layout.label(0, p));
        if t == "Fn" { NAMES[LAYER_FN].into() } else { full(&t).into() } // the same names as on the picture
    }

    fn key(&mut self, e: &KeyEvent) {
        let PhysicalKey::Code(code) = e.physical_key else { return };
        let (ctrl, shift) = (self.mods.control_key(), self.mods.shift_key());
        if e.logical_key == Key::Named(NamedKey::Tab) {
            if ctrl {
                let n = TABS.len();
                self.open_tab((self.tab + if shift { n - 1 } else { 1 }) % n);
            } else {
                self.start();
            }
            return;
        }
        if self.mods.super_key() || self.mods.alt_key() || e.repeat {
            return;
        }
        let Some(l) = self.lesson.as_mut() else { return };
        let Some(t) = l.toks.get(l.i) else { return };
        // A one-shot Shift or Ctrl comes together with the next key. An older one is a held key.
        let held = l.id == "pairs" && (ctrl || shift) && self.mod_at.elapsed() > Duration::from_millis(100);
        if held && matches!(t.item.as_deref(), Some("A" | "Ctrl")) && !matches!(e.logical_key, Key::Named(_)) {
            self.note = "Do not hold it. Tap it, release it, then press the key.".into();
            return self.wrong();
        }
        if let Want::Key(k) = t.want {
            use KeyCode::*;
            if matches!(code, ShiftLeft | ShiftRight | ControlLeft | ControlRight | AltLeft | AltRight | SuperLeft | SuperRight | NumLock) {
                return;
            }
            let k = &l.keys[k];
            let right = k.code == code && k.ctrl == ctrl && k.shift == shift;
            let digit = k.show.len() == 1 && k.show.as_bytes()[0].is_ascii_digit();
            if right && l.id == "numpad" && digit && e.logical_key.to_text() != Some(k.show.as_str()) {
                self.note = "Num Lock is off. Press the NumLk key on the numpad layer.".into();
            } else if right {
                self.right();
            } else {
                self.wrong();
            }
            return;
        }
        if ctrl {
            return;
        }
        match &e.logical_key {
            Key::Named(NamedKey::Backspace) | Key::Dead(_) if l.after && l.dead => {} // the accent key sends these
            Key::Named(NamedKey::Backspace) => {
                self.note = format!("You do not need Backspace here. If you did not press it, autocorrect is on: {} to turn it off.", self.auto_key());
            }
            Key::Named(NamedKey::Enter) => self.wrong(),
            Key::Dead(_) => {
                // Accent keys of the br layout, found by their place on the keyboard.
                let got = match (code, shift) {
                    (KeyCode::Quote, false) => '~', (KeyCode::Quote, true) => '^',
                    (KeyCode::BracketLeft, false) => '´', (KeyCode::BracketLeft, true) => '`',
                    _ => return,
                };
                if let Want::Char(c, s) = &t.want {
                    let low = c.to_lowercase().next().unwrap_or(*c);
                    l.dead = s.len() == 2 && layout::split_accent(low).map_or(*c, |x| x.0) == got;
                }
            }
            _ => {
                if let Some(text) = &e.text {
                    let text = text.to_string();
                    for c in text.chars().filter(|c| !c.is_control()) {
                        self.typed(c);
                    }
                }
            }
        }
    }

    // ---- drawing ---------------------------------------------------------------------------------

    fn draw(&mut self, px: &mut [u32], w: usize, h: usize, mul: f32) {
        // The page is 880 units high and at least 1000 wide; it grows and shrinks with the window.
        let s = (w as f32 / 1000.0).min(h as f32 / 890.0).clamp(0.4, 1.6 * mul);
        let width = (w as f32 / s - 40.0).min(1100.0);
        let ox = (w as f32 - width * s) / 2.0;
        let fonts = self.fonts.clone();
        let mut c = Canvas { px, w, h, s, ox, fonts: &fonts };
        c.clear();
        self.drawn = Instant::now();
        self.hits.clear();
        let mut x = c.text(0.0, 36.0, "Silakka ", 17.0, true, TEXT);
        x += c.text(x, 36.0, "Trainer", 17.0, true, RED) + 18.0;
        let (x0, mut y) = (x, 20.0);
        for (i, (id, name)) in TABS.iter().enumerate() {
            if matches!(*id, "pairs" | "marks") && !self.b.courses.iter().any(|c| c.id == *id) {
                continue; // this layout does not have it
            }
            let tw = c.width(name, 15.0, true) + 20.0;
            if x + tw > width {
                (x, y) = (x0, y + 38.0);
            }
            self.button(&mut c, x, y, tw, name, i == self.tab, Act::Tab(i));
            x += tw + 6.0;
        }
        y += 48.0;
        for line in wrap(&c, &self.about(), width.min(900.0), 15.5) {
            c.text(0.0, y + 10.0, &line, 15.5, false, DIM);
            y += 22.0;
        }
        y += 10.0;
        match TABS[self.tab].0 {
            "mouse" => self.draw_mouse(&mut c, y, width),
            "keys" => self.draw_shortcuts(&mut c, y, width),
            _ => self.draw_lesson(&mut c, y, width),
        }
    }

    fn button(&mut self, c: &mut Canvas, x: f32, y: f32, w: f32, t: &str, on: bool, a: Act) {
        c.rect(x, y, w, 32.0, 9.0, if on { TEXT } else { CARD }, if on { TEXT } else { LINE }, 1.0);
        c.center(x + w / 2.0, y + 16.0, t, 15.0, true, if on { BG } else { TEXT });
        self.hits.push(([c.ox + x * c.s, y * c.s, w * c.s, 32.0 * c.s], a));
    }

    fn about(&self) -> String {
        let f = self.key_name(self.layout.hold(LAYER_FN));
        let id = TABS[self.tab].0;
        match id {
            "guided" => format!("The teacher picks each lesson: first letters, then layers and symbols too. Turn the keyboard autocorrect off first: {} (both halves show a dim red light). Look at this screen, not at your hands.", self.auto_key()),
            "letters" => format!("A new letter opens when the open letters are fast, safe and correct. Turn the keyboard autocorrect off first: {}.", self.auto_key()),
            "marks" => "These keys need no layer. The right index finger types ' and / above, the comma beside A, and - below A. The ring finger types the period below U. After each one, go back to A.".into(),
            "accents" if self.layout.accent().is_some() => "Type the letter first, then tap the accent key: a gives ã, and c gives ç. If the accent is wrong, tap again for the next one.".into(),
            "accents" if self.layout.chord('á').is_some() => "Put one finger between the two marked keys and press both. The vowel and the key above it give ´. The vowel and the key below it give ã and ê. For the other accents, press the accent key first.".into(),
            "accents" => "Portuguese accents. Press the accent key first, then the vowel: ~ then a gives ã. Shift + ~ gives ^, and Shift + ´ gives `. The Shift item is for capital letters.".into(),
            "pairs" if self.lesson.is_none() => "This layout has no key pairs. You do not need this page.".into(),
            "pairs" => "Press the two marked keys together for the endings, the short words and ´. Tap Shift or Ctrl, release it, then press the key. The PC cannot see which key you used for ´, so check that yourself.".into(),
            "symbols" => format!("Hold {} with your right thumb, then press the marked symbol. For ~ and ^, release the thumb and press Space after them.", self.key_name(self.layout.hold(4))),
            "numbers" => "The number row. Reach up with the finger of the same column, then come back to the home row.".into(),
            "nav" => format!("Hold {f} with your thumb. The arrows are then under your right home row, and Ctrl, Shift, Alt and Super are under your left home row."),
            "numpad" => format!("Turn the numpad on first: hold {f} and press {}. 4 5 6 are on the right home row. To turn it off, tap the right inner thumb key two times.", self.key_name(self.layout.at(LAYER_FN, KC_NUM_TOGGLE))),
            "mouse" if self.layout.at(0, 0x5223).is_some() => "Hold Mouse with your right thumb. Move the pointer with the left hand, and click with the right index finger. Release the thumb to type again. Click ten dots.".into(),
            "mouse" => format!("Turn the mouse layer on or off: hold {f} and press {}. Move the pointer with the left hand, and click with the right index finger. Click ten dots.", self.key_name(self.layout.at(LAYER_FN, KC_MOUSE_TOGGLE))),
            "mix" => "Real sentences and commands with all letters, accents, capitals, numbers and symbols. Come here when the other courses feel easy.".into(),
            _ => "Hyprland takes these keys before this window sees them, so there is no drill. Read one line, then try it.".into(),
        }
    }

    /// The name of a course item. Lontra has no accent signs of its own: show the letters.
    fn show_item(&self, id: &str, i: &str) -> String {
        let letters = id == "accents" && self.layout.accent().is_some();
        match i {
            "A" => "Shift",
            "~" if letters => "ã õ",
            "´" if letters => "á é í ó ú",
            "^" if letters => "â ê ô",
            "`" if letters => "à",
            i => i,
        }
        .into()
    }

    fn draw_lesson(&mut self, c: &mut Canvas, mut y: f32, width: f32) {
        let Some(l) = self.lesson.take() else { return };
        let p = self.b.st.courses[l.id].clone();
        // The keys of the course: learned part as a green line, red border for the focus key.
        let items = &self.b.course(l.id).items;
        if items.len() > 1 {
            let mut shown: Vec<&String> = p.open.iter().collect();
            shown.extend(items.iter().filter(|i| !p.open.contains(i)));
            let mut x = 0.0;
            for it in shown {
                let (t, open) = (self.show_item(l.id, it), p.open.contains(it));
                let w = (c.width(&t, 15.0, true) + 14.0).max(33.0);
                if x + w > width {
                    (x, y) = (0.0, y + 36.0);
                }
                c.rect(x, y, w, 31.0, 8.0, CARD, if *it == l.focus { RED } else if open { LINE } else { CARD }, 1.0);
                c.center(x + w / 2.0, y + 14.0, &t, 15.0, true, if open { TEXT } else { FAINT });
                let lv = self.b.level(l.id, it) as f32;
                if lv > 0.0 {
                    c.rect(x + 5.0, y + 25.0, (w - 10.0) * lv, 3.0, 1.5, GREEN, GREEN, 0.0);
                }
                x += w + 5.0;
            }
            y += 42.0;
        }
        // Numbers of this lesson.
        let best = p.hist.iter().map(|h| h.0).fold(0.0, f64::max);
        let dash = |v: Option<f64>| v.map_or("–".to_string(), |v| format!("{v:.0}"));
        let mut x = 0.0;
        for (v, n) in [
            (dash((l.i > 5).then(|| l.wpm())), "WPM now".to_string()), (if l.i > 5 { format!("{:.0}%", l.acc() * 100.0) } else { "–".into() }, "correct now".into()),
            (p.hist.last().map_or("–".into(), |h| format!("{:.0} · {:.0}%", h.0, h.1 * 100.0)), "last lesson".into()), (dash((best > 0.0).then_some(best)), "best".into()),
            (format!("{}", p.hist.len()), "lessons".into()), (format!("{:.0}", (self.active + l.time) / 60.0), "minutes".into()),
        ] {
            x += c.text(x, y + 16.0, &v, 22.0, true, TEXT) + 5.0;
            x += c.text(x, y + 18.0, &n, 14.0, false, DIM) + 22.0;
        }
        if p.hist.len() > 1 && width - x > 120.0 {
            let h = &p.hist[p.hist.len().saturating_sub(40)..];
            let bw = 110.0 / h.len() as f32;
            for (i, v) in h.iter().enumerate() {
                let bh = (v.0 / best.max(1.0)) as f32 * 28.0;
                c.rect(width - 110.0 + i as f32 * bw, y + 30.0 - bh, (bw - 1.0).max(1.0), bh, 1.0, BLUE, BLUE, 0.0);
            }
        }
        y += 40.0;
        // Why this lesson.
        let mut why = if l.focus == "mix" { String::new() } else {
            let sk = p.skills.get(&l.focus).filter(|s| s.seen());
            let how = sk.map_or("new".to_string(), |s| format!("{:.0} WPM, {:.0}% correct, goal {:.0} WPM", 12000.0 / s.ms(), s.correct() * 100.0, 12000.0 / self.b.target(l.id, &l.focus)));
            format!("Focus: {} ({how})", self.show_item(l.id, &l.focus))
        };
        if self.tab == 0 {
            let name = TABS.iter().find(|t| t.0 == l.id).map_or("", |t| t.1);
            why = if why.is_empty() { name.into() } else { format!("{name}   ·   {why}") };
        }
        if let (brain::LETTERS, Some((a, b))) = (l.id, self.b.mixed_up()) {
            why += &format!("   ·   You often press {} for {}", b.to_uppercase(), a.to_uppercase());
        }
        c.text(0.0, y + 8.0, &why, 14.5, false, DIM);
        y += 24.0;
        y = self.draw_text(c, &l, y, width) + 12.0;
        // Note and hint.
        let hint = if self.lesson_hint(&l) { l.hint(&self.layout) } else { None };
        if !self.note.is_empty() {
            for line in wrap(c, &self.note, width, 16.0) {
                c.text(0.0, y + 10.0, &line, 16.0, false, YELLOW);
                y += 22.0;
            }
        }
        if let Some(h) = &hint {
            let mut x = 0.0;
            for (p, name) in &h.hold {
                x += c.text(x, y + 18.0, if h.tap { "Tap" } else { "Hold" }, 17.0, false, TEXT) + 8.0;
                x = cap(c, x, y, name);
                x += c.text(x, y + 19.0, &finger(*p), 14.0, false, DIM) + 12.0;
            }
            if let Some(go) = h.go {
                x += c.text(x, y + 18.0, if h.hold.is_empty() { "Press" } else if h.tap { "then press" } else { "and press" }, 17.0, false, TEXT) + 8.0;
                x = cap(c, x, y, &self.layout.label(h.layer, go));
                if let Some(b) = h.also {
                    x += c.text(x, y + 18.0, "and", 17.0, false, TEXT) + 8.0;
                    x = cap(c, x, y, &self.layout.label(0, b));
                }
                let base = self.layout.label(0, go);
                let place = if h.also.is_some() { "together".into() } else if h.layer > 0 && !base.is_empty() { format!("the {base} key, {}", finger(go)) } else { finger(go) };
                c.text(x, y + 19.0, &place, 14.0, false, DIM);
            }
        } else if self.note.is_empty() && self.b.st.hints == "late" {
            c.text(0.0, y + 18.0, "Try to remember. The hint comes if you wait or make an error.", 14.5, false, FAINT);
        }
        y += 46.0;
        if self.b.st.keyboard {
            y = self.draw_keys(c, &l, hint.as_ref(), y, width) + 16.0;
        }
        self.lesson = Some(l);
        // Settings.
        let mut x = 0.0;
        x += c.text(x, y + 16.0, "Goal", 14.5, false, DIM) + 8.0;
        self.button(c, x, y, 32.0, "−", false, Act::Goal(-5.0));
        x += 40.0;
        x += c.text(x, y + 16.0, &format!("{:.0} WPM", self.b.st.goal), 15.0, true, TEXT) + 8.0;
        self.button(c, x, y, 32.0, "+", false, Act::Goal(5.0));
        x += 48.0;
        let lang = match self.b.st.lang.as_str() { "en" => "Words: English", "pt" => "Words: Portuguese", _ => "Words: both" };
        let hints = match self.b.st.hints.as_str() { "late" => "Hints: after a wait", "never" => "Hints: off", _ => "Hints: always" };
        let keyboard = if self.b.st.keyboard { "Keyboard: shown" } else { "Keyboard: hidden" };
        for (t, a) in [(lang, Act::Lang), (hints, Act::Hints), (keyboard, Act::Keyboard), ("New lesson (Tab)", Act::New),
            (if self.reset_armed { "Click again to delete" } else { "Reset course" }, Act::Reset)] {
            let w = c.width(t, 15.0, true) + 22.0;
            self.button(c, x, y, w, t, a == Act::Reset && self.reset_armed, a);
            x += w + 8.0;
        }
    }

    /// Show the next key? "late": only for new keys, after an error, and when the user hesitates.
    fn lesson_hint(&self, l: &Lesson) -> bool {
        let t = l.toks.get(l.i);
        let new = t.and_then(|t| t.item.as_ref()).is_some_and(|i| self.b.st.courses[l.id].skills.get(i).is_none_or(|s| s.is_new()));
        match self.b.st.hints.as_str() {
            "late" => l.miss || l.dead || new || self.shown.elapsed().as_secs_f64() > HESITATE,
            "never" => false,
            _ => true,
        }
    }

    fn draw_text(&self, c: &mut Canvas, l: &Lesson, y: f32, width: f32) -> f32 {
        let keys = l.layer() > 0; // key caps, not text
        let (size, lh) = if keys { (18.0, 42.0) } else { (25.0, 42.0) };
        let widths: Vec<f32> = l.toks.iter().map(|t| c.width(&t.show, size, keys) + if keys { 28.0 } else { 1.2 }).collect();
        // Break lines only between words.
        let (mut pos, mut x, mut line, mut i) = (vec![], 0.0, 0, 0);
        while i < l.toks.len() {
            let mut j = i + 1;
            while !keys && j < l.toks.len() && l.toks[j - 1].show != " " {
                j += 1;
            }
            let ww: f32 = widths[i..j].iter().sum();
            if x + ww > width - 44.0 && x > 0.0 {
                (x, line) = (0.0, line + 1);
            }
            for w in &widths[i..j] {
                pos.push((x, line));
                x += w;
            }
            i = j;
        }
        let h = (line as f32 + 1.0).max(3.0) * lh + 26.0;
        c.rect(0.0, y, width, h, 14.0, BG, LINE, 1.0);
        for (i, t) in l.toks.iter().enumerate() {
            let (tx, ty) = (22.0 + pos[i].0, y + 13.0 + pos[i].1 as f32 * lh);
            let (cur, w) = (i == l.i, widths[i]);
            let back = if l.miss { RED } else { TEXT };
            let col = if cur { if l.miss { TEXT } else { BG } } else if i >= l.i { TEXT } else if l.bad.contains(&i) { RED } else { FAINT };
            if keys {
                c.rect(tx, ty + 4.0, w - 6.0, 34.0, 9.0, if cur { back } else { BG }, LINE, 1.0);
                c.center(tx + w / 2.0 - 3.0, ty + 21.0, &t.show, size, true, col);
            } else {
                if cur {
                    c.rect(tx - 1.0, ty + 3.0, w + 1.0, 36.0, 4.0, back, back, 0.0);
                }
                c.text(tx, ty + 21.0, &t.show, size, false, col);
            }
        }
        y + h
    }

    fn draw_keys(&self, c: &mut Canvas, l: &Lesson, h: Option<&lesson::Hint>, y: f32, width: f32) -> f32 {
        let u = width / keys::WIDTH;
        let layer = h.map_or(l.layer(), |h| h.layer);
        let mut k = Canvas { px: &mut *c.px, w: c.w, h: c.h, s: c.s * u, ox: c.ox, fonts: c.fonts };
        for &p in &self.layout.order {
            let mark = match h {
                Some(h) if h.go == Some(p) || h.also == Some(p) => Mark::Press,
                Some(h) if h.hold.iter().any(|x| x.0 == p) => Mark::Hold,
                _ => Mark::None,
            };
            keys::draw_key(&mut k, &self.layout, layer, p, (0.0, y / u), mark);
        }
        y + keys::HEIGHT * u
    }

    fn draw_mouse(&mut self, c: &mut Canvas, y: f32, width: f32) {
        let (h, r) = (560.0, 44.0);
        c.rect(0.0, y, width, h, 14.0, BG, LINE, 1.0);
        if let Some(s) = self.mouse.done {
            let best = self.b.st.mouse_best.unwrap_or(s);
            c.center(width / 2.0, y + h / 2.0 - 30.0, &format!("10 dots in {s:.1} s. Best: {best:.1} s."), 22.0, true, TEXT);
            self.button(c, width / 2.0 - 50.0, y + h / 2.0 + 10.0, 100.0, "Again", false, Act::New);
            return;
        }
        let (x, y) = (10.0 + self.mouse.at.0 * (width - r - 20.0), y + 10.0 + self.mouse.at.1 * (h - r - 20.0));
        c.rect(x, y, r, r, r / 2.0, RED, RED, 0.0);
        c.center(x + r / 2.0, y + r / 2.0, &(10 - self.mouse.dots).to_string(), 16.0, true, TEXT);
        self.hits.push(([c.ox + x * c.s, y * c.s, r * c.s, r * c.s], Act::Dot));
    }

    fn draw_shortcuts(&self, c: &mut Canvas, mut y: f32, width: f32) {
        for (k, a) in shortcuts(&self.layout) {
            c.text(0.0, y + 13.0, &k, 15.5, true, TEXT);
            c.text(300.0, y + 13.0, &a, 15.5, false, DIM);
            c.rect(0.0, y + 27.0, width, 1.0, 0.0, LINE, LINE, 0.0);
            y += 28.5;
        }
    }

    fn redraw(&mut self) {
        let Some((win, mut surface)) = self.win.take() else { return };
        let size = win.inner_size();
        if let (Some(w), Some(h)) = (NonZeroU32::new(size.width), NonZeroU32::new(size.height)) {
            if surface.resize(w, h).is_ok() {
                if let Ok(mut buf) = surface.buffer_mut() {
                    self.draw(&mut buf, size.width as usize, size.height as usize, win.scale_factor() as f32);
                    win.pre_present_notify();
                    let _ = buf.present();
                }
            }
        }
        self.win = Some((win, surface));
    }
}

/// A key cap in the hint line. Returns the x after it.
fn cap(c: &mut Canvas, x: f32, y: f32, t: &str) -> f32 {
    let t = full(t);
    let w = c.width(t, 16.0, true) + 22.0;
    c.rect(x, y + 2.0, w, 32.0, 8.0, CARD, LINE, 1.0);
    c.center(x + w / 2.0, y + 18.0, t, 16.0, true, TEXT);
    x + w + 8.0
}

fn wrap(c: &Canvas, t: &str, width: f32, size: f32) -> Vec<String> {
    let mut out = vec![String::new()];
    for w in t.split(' ') {
        let line = out.last_mut().unwrap();
        let next = if line.is_empty() { w.to_string() } else { format!("{line} {w}") };
        if c.width(&next, size, false) > width && !line.is_empty() { out.push(w.into()) } else { *line = next }
    }
    out
}

/// Written by hand from ~/.config/hypr/config/binds.lua: change both together.
fn shortcuts(l: &Layout) -> Vec<(String, String)> {
    let (files, editor) = match l.name.as_str() { "lontra" => ("E", "T"), "colemak" => ("Y", "T"), _ => ("Y", "E") };
    let (nav, prev, next, alt, pad) = match l.name.as_str() {
        "lontra" => ("arrows (right home row)", "- (below ↓)", "Y (below ↑)", "", "S"),
        "capivara" => ("K S T N", "M", "G", "Alt + ", "H"),
        "enthium" => ("K H T N", "M", "G", "Alt + ", "S"),
        _ => ("M N E I", "H", ",", "", "S"),
    };
    let base = |p: Pos| label(l.keys[0][p.0][p.1]);
    let fn_key = NAMES[LAYER_FN]; // as on the picture
    [
        (format!("Super + {nav}"), "Focus the window on the left, below, above, right"),
        (format!("Super + Shift + {nav}"), "Move the window"),
        ("Super + Alt + arrows".into(), "Resize the window"),
        (format!("Super + {prev} / {next}"), "Previous / next workspace"),
        (format!("Super + Shift + {prev} / {next}"), "Move the window to that workspace"),
        ("Super + 1–5".into(), "Go to a workspace"),
        ("Super + Shift + 1–5".into(), "Move the window to a workspace"),
        ("Super + Backspace".into(), "Go back to the last workspace"),
        ("Super + Alt + 1 / 2".into(), "Focus a monitor"),
        (format!("Super + Q{}", if l.name == "lontra" { " (the B key)" } else { "" }), "Close the window"),
        ("Super + D / F".into(), "Maximize / fullscreen"),
        ("Super + Alt + Space".into(), "Float the window"),
        (format!("Super + {pad}"), "Scratchpad"),
        ("Super + Space".into(), "App launcher"),
        ("Super + Enter".into(), "Terminal"),
        (format!("Super + {files}"), "Files"),
        ("Super + W".into(), "Browser"),
        (format!("Super + {editor}"), "Text editor"),
        ("Super + V".into(), "Clipboard history"),
        ("Super + L".into(), "Lock the screen"),
        (format!("Super + {alt}K"), "Show or hide the key map panel"),
        (format!("Super + {alt}G"), "Gaming workspace"),
        (format!("{fn_key} + {}", base((2, 5))), if l.name == "lontra" { "Gaming layer on / off" } else { "Gaming layer on. To stop it: Fn (left outer thumb) + G" }),
        (format!("{fn_key} + {}", base((1, 5))), "Autocorrect on / off"),
        ("Alt, two taps".into(), "Switch the KVM"),
    ].map(|(k, a)| (k, a.to_string())).to_vec()
}

impl ApplicationHandler for App {
    fn resumed(&mut self, el: &ActiveEventLoop) {
        if self.win.is_some() {
            return;
        }
        let attr = Window::default_attributes().with_title("Silakka Trainer").with_inner_size(LogicalSize::new(1100.0, 920.0))
            .with_name("silakka-trainer", "");
        let made = el.create_window(attr).map_err(|e| e.to_string()).and_then(|w| {
            let w = Rc::new(w);
            let ctx = softbuffer::Context::new(w.clone()).map_err(|e| e.to_string())?;
            Ok((w.clone(), softbuffer::Surface::new(&ctx, w).map_err(|e| e.to_string())?))
        });
        match made {
            Ok(w) => {
                w.0.request_redraw();
                self.win = Some(w);
            }
            Err(e) => {
                eprintln!("silakka-trainer: cannot open the window: {e}");
                el.exit();
            }
        }
    }

    fn window_event(&mut self, el: &ActiveEventLoop, _: WindowId, ev: WindowEvent) {
        match ev {
            WindowEvent::CloseRequested => {
                self.save();
                return el.exit();
            }
            WindowEvent::RedrawRequested => return self.redraw(),
            WindowEvent::ModifiersChanged(m) => {
                let on = |m: ModifiersState| m.shift_key() || m.control_key();
                if on(m.state()) && !on(self.mods) {
                    self.mod_at = Instant::now();
                }
                self.mods = m.state();
                return;
            }
            WindowEvent::CursorMoved { position: p, .. } => {
                self.pointer = (p.x as f32, p.y as f32);
                return;
            }
            WindowEvent::KeyboardInput { event, is_synthetic: false, .. } if event.state == ElementState::Pressed => self.key(&event),
            WindowEvent::MouseInput { state: ElementState::Pressed, button: MouseButton::Left, .. } => {
                let (x, y) = self.pointer;
                let hit = self.hits.iter().find(|(r, _)| x >= r[0] && x < r[0] + r[2] && y >= r[1] && y < r[1] + r[3]).map(|h| h.1);
                if let Some(a) = hit {
                    self.act(a);
                }
            }
            WindowEvent::Focused(true) => self.shown = Instant::now(),
            WindowEvent::Resized(_) | WindowEvent::ScaleFactorChanged { .. } => {}
            _ => return,
        }
        if let Some((w, _)) = &self.win {
            w.request_redraw();
        }
    }

    fn about_to_wait(&mut self, el: &ActiveEventLoop) {
        // Draw one more time when the late hint is due; then sleep until the next event.
        let due = self.shown + Duration::from_secs_f64(HESITATE + 0.02);
        let waiting = self.lesson.is_some() && self.b.st.hints == "late" && self.drawn < due;
        if waiting && Instant::now() < due {
            return el.set_control_flow(ControlFlow::WaitUntil(due));
        }
        el.set_control_flow(ControlFlow::Wait);
        if let (true, Some((w, _))) = (waiting, &self.win) {
            w.request_redraw();
        }
    }
}

fn main() {
    let run = || -> Result<(), String> {
        let layout = Layout::named(Layout::active())?;
        let dir = std::env::var("XDG_STATE_HOME").map(std::path::PathBuf::from)
            .unwrap_or_else(|_| std::path::PathBuf::from(std::env::var("HOME").unwrap_or_default()).join(".local/state")).join("silakka-trainer");
        let el = EventLoop::new().map_err(|e| e.to_string())?;
        el.run_app(&mut App::new(layout, dir)).map_err(|e| e.to_string())
    };
    if let Err(e) = run() {
        eprintln!("silakka-trainer: {e}");
        std::process::exit(1);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn app(name: &str, dir: &str) -> App {
        let d = std::env::temp_dir().join(format!("silakka-test-{}-{dir}", std::process::id()));
        App::new(Layout::named(name).unwrap(), d)
    }

    /// Draw every tab in several window sizes: all buttons stay in the window. SHOTS=dir also writes pictures.
    #[test]
    fn every_page_fits_the_window() {
        for name in ["lontra", "capivara", "enthium", "colemak"] {
            let mut a = app(name, name);
            for (w, h) in [(849, 1385), (1100, 920), (1706, 1385), (640, 700)] {
                for i in 0..TABS.len() {
                    a.open_tab(i);
                    let mut px = vec![0; w * h];
                    a.draw(&mut px, w, h, 1.0);
                    for (r, _) in &a.hits {
                        assert!(r[0] >= 0.0 && r[0] + r[2] <= w as f32 + 1.0 && r[1] + r[3] <= h as f32, "{name} {} {w}x{h}: a button is outside: {r:?}", TABS[i].1);
                    }
                    if let Ok(d) = std::env::var("SHOTS") {
                        let mut f = format!("P6 {w} {h} 255\n").into_bytes();
                        f.extend(px.iter().flat_map(|p| [(p >> 16) as u8, (p >> 8) as u8, *p as u8]));
                        std::fs::write(format!("{d}/{name}-{w}-{}.ppm", TABS[i].0), f).unwrap();
                    }
                }
            }
            let _ = std::fs::remove_dir_all(a.file.parent().unwrap());
        }
    }

    /// Each key of each course, with the space, has a highlight from the first moment.
    #[test]
    fn the_next_key_is_always_highlighted() {
        for name in ["lontra", "capivara", "enthium", "colemak"] {
            let mut a = app(name, &format!("hint-{name}"));
            for i in (0..TABS.len()).filter(|i| !["mouse", "keys"].contains(&TABS[*i].0)) {
                a.open_tab(i);
                if a.lesson.is_none() {
                    let none = match TABS[i].0 { "pairs" => ["lontra", "colemak"].contains(&name), "marks" => name != "lontra", _ => false };
                    assert!(none, "{name} has no {} lesson", TABS[i].1);
                    continue;
                }
                for _ in 0..3 {
                    let n = a.lesson.as_ref().unwrap().toks.len();
                    for k in 0..n {
                        let l = a.lesson.as_ref().unwrap();
                        assert!(a.lesson_hint(l), "{name} {}: no highlight on {:?}", TABS[i].1, l.toks[k].show);
                        assert!(l.hint(&a.layout).unwrap().go.is_some_and(|p| a.layout.order.contains(&p)));
                        a.right();
                    }
                }
            }
            a.act(Act::Hints);
            a.start();
            a.shown = Instant::now() - Duration::from_secs(2);
            assert!(a.b.st.hints == "late" && a.lesson_hint(a.lesson.as_ref().unwrap()));
            let _ = std::fs::remove_dir_all(a.file.parent().unwrap());
        }
    }

    #[test]
    fn progress_is_saved_and_a_damaged_file_is_kept() {
        let mut a = app("enthium", "save");
        a.open_tab(1);
        while a.b.st.courses["letters"].hist.is_empty() {
            let l = a.lesson.as_ref().unwrap();
            let Want::Char(c, _) = l.toks[l.i].want else { panic!() };
            a.typed(c);
        }
        assert_eq!(app("enthium", "save").b.st.courses["letters"].hist.len(), 1);
        std::fs::write(&a.file, "{broken").unwrap();
        let b = app("enthium", "save");
        assert!(b.note.contains("damaged") && a.file.with_extension("damaged.json").exists());
        let _ = std::fs::remove_dir_all(a.file.parent().unwrap());
    }

    /// An ending counts only when its characters come as fast as the firmware sends them.
    #[test]
    fn an_ending_needs_its_key_pair() {
        let mut a = app("enthium", "pairs");
        a.open_tab(TABS.iter().position(|t| t.0 == "pairs").unwrap());
        let l = a.lesson.as_mut().unwrap();
        l.toks = ["ção", "ções"].map(|e| lesson::Tok { show: e.into(), item: Some(e.into()), want: Want::Pair(e) }).into();
        let play = |l: &mut Lesson, b: &mut Brain, t: &str, gap: f64| t.chars().enumerate().fold(false, |_, (i, c)| l.typed(b, c, 10.0 + i as f64 * gap));
        assert!(play(l, &mut a.b, "ção", 0.12) && l.i == 0 && l.miss);
        assert!(!play(l, &mut a.b, "ções", 0.01) && l.i == 0);
        assert!(!play(l, &mut a.b, "ção", 0.01) && l.i == 1);
        assert!(!play(l, &mut a.b, "ções", 0.02) && l.done() && l.bad.len() == 1);
        let _ = std::fs::remove_dir_all(a.file.parent().unwrap());
    }

    /// One slip is one error, also when the user does not stop at it.
    #[test]
    fn one_slip_counts_one_time() {
        let mut a = app("enthium", "slip");
        a.open_tab(1);
        // (what the user types for "teatro rota ", errors that are right)
        for (typed, errors) in [
            ("teatro rota ", 0), ("heatro rota ", 1), ("teatro hota ", 1), ("tatro rota ", 1), ("teatro ota ", 1),
            ("hteatro rota ", 1), ("heteatro rota ", 1), ("eeteatro rota ", 1), ("teatro rotxa ", 1),
        ] {
            a.start();
            let l = a.lesson.as_mut().unwrap();
            l.toks = "teatro rota sorte".chars().map(|c| lesson::Tok { show: c.into(), item: None, want: Want::Char(c, a.layout.strokes(c, false).unwrap()) }).collect();
            typed.chars().for_each(|c| a.typed(c));
            let l = a.lesson.as_ref().unwrap();
            println!("{typed:18} errors {} (right: {errors}), position {}", l.bad.len(), l.i);
            assert_eq!((l.bad.len(), l.i), (errors, 12), "{typed}");
        }
        let _ = std::fs::remove_dir_all(a.file.parent().unwrap());
    }
}
