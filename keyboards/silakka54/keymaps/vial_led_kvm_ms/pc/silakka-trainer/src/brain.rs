//! The teacher. It measures each key and each key pair, and picks the text that teaches the most.
use serde::{Deserialize, Serialize};
use std::collections::{BTreeMap, BTreeSet, HashMap, VecDeque};

pub const LETTERS: &str = "letters";
const NEW_SAMPLES: f64 = 12.0; // clean hits before a key can count as learned
const MIN_ACC: f64 = 0.92;
const FOCUS: f64 = 0.8; // share of words with the focus key while a key is blocked
const LESSON: usize = 120; // characters
const DAY: f64 = 86400.0;

/// What we know about one key (or one key pair).
#[derive(Serialize, Deserialize, Clone, Debug)]
pub struct Skill {
    n: f64,          // practice that still counts: errors and long gaps make it smaller
    m: f64,          // mean of ln(milliseconds): one slow press cannot spoil it
    v: f64,          // variance of ln(milliseconds)
    acc: f64,        // recent accuracy for the teacher; it starts low, so a new key must prove itself
    days: f64,       // memory strength: after this many days, recall is 37%
    at: f64,         // time of the last press, seconds
    #[serde(default)]
    recent: u64, // the last presses, newest in bit 0: 1 = correct
    #[serde(default)]
    tries: u32,
    pub passed: bool, // it reached the goal once; it stays open for new keys until accuracy falls
}

impl Default for Skill {
    fn default() -> Self {
        Skill { n: 0.0, m: 1300f64.ln(), v: 0.25, acc: 0.85, days: 1.0, at: 0.0, recent: 0, tries: 0, passed: false }
    }
}

impl Skill {
    pub fn ms(&self) -> f64 {
        self.m.exp()
    }
    /// Careful estimate: the time is probably better than this.
    fn ms_sure(&self) -> f64 {
        (self.m + (self.v / (self.n.min(16.0) + 1.0)).sqrt()).exp()
    }
    /// Probability that the finger still remembers the key.
    pub fn recall(&self, now: f64) -> f64 {
        if self.at == 0.0 { 0.0 } else { (-(now - self.at).max(0.0) / DAY / self.days).exp() }
    }
    pub fn seen(&self) -> bool {
        self.n >= 1.0
    }
    /// Real accuracy of the last 50 presses, for the user.
    pub fn correct(&self) -> f64 {
        let n = self.tries.min(50);
        if n == 0 { self.acc } else { (self.recent & ((1 << n) - 1)).count_ones() as f64 / n as f64 }
    }
    pub fn is_new(&self) -> bool {
        self.n < 8.0
    }
    fn press(&mut self, ms: Option<f64>, ok: bool, now: f64) {
        if self.at > 0.0 && now - self.at > 4.0 * 3600.0 {
            // First press after a pause is a memory test: a pass makes the memory stronger.
            let r = self.recall(now);
            let good = ok && ms.is_none_or(|m| m < 2.0 * self.ms());
            self.days = if good { (self.days * (1.5 + 2.0 * (1.0 - r))).min(120.0) } else { (self.days * 0.5).max(0.5) };
            self.n *= 0.5 + 0.5 * r;
        }
        self.at = now;
        self.recent = self.recent << 1 | ok as u64;
        self.tries += 1;
        self.acc += 0.06 * (ok as u8 as f64 - self.acc);
        if !ok {
            self.n *= 0.9;
        } else if let Some(ms) = ms {
            let (rate, d) = ((1.0 / (self.n + 3.0)).max(0.06), ms.max(30.0).ln() - self.m);
            self.m += rate * d;
            self.v = (1.0 - rate) * (self.v + rate * d * d);
            self.n = (self.n + 1.0).min(150.0);
        }
    }
    /// Time that this skill still costs on each use, divided by the practice it already has.
    /// Learning follows a power curve, so this is close to the gain of one more press.
    fn gain(&self, floor: f64, now: f64) -> f64 {
        let slow = (self.ms() - floor).max(0.0);
        let errors = (1.0 - self.acc) * 1500.0;
        let forgotten = (1.0 - self.recall(now)) * self.ms() * 0.5;
        (slow + errors + forgotten) / (self.n + 10.0)
    }
}

#[derive(Serialize, Deserialize, Clone, Default)]
pub struct Progress {
    pub open: Vec<String>,
    pub skills: BTreeMap<String, Skill>,
    pub hist: Vec<(f64, f64)>, // (WPM, accuracy)
}

#[derive(Serialize, Deserialize, Clone)]
#[serde(default)]
pub struct State {
    pub goal: f64,
    pub lang: String,
    pub hints: String,
    pub last: String,
    pub mouse_best: Option<f64>,
    pub courses: BTreeMap<String, Progress>,
    pairs: BTreeMap<String, Skill>,
    confused: BTreeMap<String, f64>, // "expected pressed" -> how often, recent errors count more
    again: BTreeMap<String, u8>,     // missed word -> clean repeats that it still needs
    turn: u32,
    side_turns: BTreeMap<String, u32>, // course -> turn of its last guided lesson
    pub keyboard: bool, // false: the key map is hidden, the hint text stays
}

impl Default for State {
    fn default() -> Self {
        State {
            goal: 25.0, lang: "both".into(), hints: "always".into(), last: "guided".into(), mouse_best: None,
            courses: BTreeMap::new(), pairs: BTreeMap::new(), confused: BTreeMap::new(), again: BTreeMap::new(),
            turn: 0, side_turns: BTreeMap::new(), keyboard: true,
        }
    }
}

pub struct Rng(pub u64);
impl Rng {
    pub fn f(&mut self) -> f64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        (self.0 >> 11) as f64 / (1u64 << 53) as f64
    }
    pub fn below(&mut self, n: usize) -> usize {
        ((self.f() * n as f64) as usize).min(n.saturating_sub(1))
    }
    pub fn normal(&mut self) -> f64 {
        (-2.0 * self.f().max(1e-12).ln()).sqrt() * (std::f64::consts::TAU * self.f()).cos()
    }
}

pub struct Course {
    pub id: &'static str,
    pub items: Vec<String>,
    pub start: usize,
    pub ease: f64, // allowed time compared with a plain key: layers and accents need more
}

pub struct Word {
    pub w: String,
    pub f: f64,
    pub pt: bool,
}

pub struct Brain {
    pub st: State,
    pub courses: Vec<Course>,
    pub words: Vec<Word>,
    pub rng: Rng,
    hard: BTreeSet<char>, // letters on the little fingers: they get 20% more time
    right: BTreeSet<char>, // letters on the right half: the first letters take one from each half
    use_key: HashMap<char, f64>,
    use_pair: HashMap<(char, char), f64>,
    recent: VecDeque<String>,
    pub now: f64,
}

/// One measured press, sent by the lesson.
pub struct Press<'a> {
    pub item: Option<&'a str>,
    pub prev: Option<char>,
    pub ch: Option<char>,
    pub ms: Option<f64>,
    pub ok: bool,
}

pub fn plain(w: &str) -> bool {
    w.bytes().all(|b| b.is_ascii_lowercase())
}

impl Brain {
    pub fn new(st: State, courses: Vec<Course>, hard: BTreeSet<char>, right: BTreeSet<char>, seed: u64, now: f64) -> Brain {
        let mut words = vec![];
        for (pt, text) in [(false, include_str!("../assets/en.txt")), (true, include_str!("../assets/pt.txt"))] {
            let list: Vec<(&str, f64)> = text.lines().filter_map(|l| l.split_once(' ')).map(|(w, f)| (w, f.parse().unwrap_or(1.0))).collect();
            let total: f64 = list.iter().map(|x| x.1).sum();
            words.extend(list.into_iter().map(|(w, f)| Word { w: w.into(), f: f / total, pt }));
        }
        let mut b = Brain { st, courses, words, rng: Rng(seed | 1), hard, right, use_key: HashMap::new(), use_pair: HashMap::new(), recent: VecDeque::new(), now };
        b.language_changed();
        b
    }

    fn speaks(lang: &str, w: &Word) -> bool {
        lang == "both" || (lang == "pt") == w.pt
    }

    /// Count how often each letter and pair occurs in the text that the user really types.
    pub fn language_changed(&mut self) {
        let (mut k, mut p) = (HashMap::new(), HashMap::new());
        for w in self.words.iter().filter(|w| Self::speaks(&self.st.lang, w) && plain(&w.w)) {
            let c: Vec<char> = w.w.chars().collect();
            for x in &c {
                *k.entry(*x).or_insert(0.0) += w.f;
            }
            for x in c.windows(2) {
                *p.entry((x[0], x[1])).or_insert(0.0) += w.f;
            }
        }
        let total: f64 = k.values().sum();
        k.values_mut().chain(p.values_mut()).for_each(|v| *v /= total);
        (self.use_key, self.use_pair) = (k, p);
        for c in &self.courses {
            self.st.courses.entry(c.id.into()).or_default();
        }
        for i in 0..self.courses.len() {
            let (id, start) = (self.courses[i].id, self.courses[i].start);
            if self.st.courses[id].open.is_empty() {
                let mut first = self.courses[i].items.clone();
                if id == LETTERS {
                    let u = |s: &String| self.use_key.get(&s.chars().next().unwrap()).copied().unwrap_or(0.0);
                    first.sort_by(|a, b| u(b).total_cmp(&u(a)));
                    // The most used letter of each half comes first, so both hands start with one key.
                    let mut top = vec![];
                    for right in [false, true] {
                        if let Some(i) = first.iter().position(|s| self.right.contains(&s.chars().next().unwrap()) == right) {
                            top.push(first.remove(i));
                        }
                    }
                    top.append(&mut first);
                    first = top;
                }
                first.truncate(start);
                self.st.courses.get_mut(id).unwrap().open = first;
            }
        }
    }

    pub fn course(&self, id: &str) -> &Course {
        self.courses.iter().find(|c| c.id == id).expect("known course")
    }

    /// Goal time in ms for one item.
    pub fn target(&self, id: &str, item: &str) -> f64 {
        let hard = id == LETTERS && item.chars().next().is_some_and(|c| self.hard.contains(&c));
        let mods = if item.contains(' ') { 1.4 } else { 1.0 };
        12000.0 / self.st.goal * self.course(id).ease * mods * if hard { 1.2 } else { 1.0 }
    }

    /// 0..1 for the bar under each key.
    pub fn level(&self, id: &str, item: &str) -> f64 {
        let Some(s) = self.st.courses[id].skills.get(item) else { return 0.0 };
        (self.target(id, item) / s.ms_sure()).min(1.0) * (s.n / NEW_SAMPLES).min(1.0) * (s.acc / MIN_ACC).min(1.0)
    }

    pub fn press(&mut self, id: &str, p: Press) {
        let now = self.now;
        if let Some(it) = p.item {
            let target = self.target(id, it);
            let s = self.st.courses.get_mut(id).unwrap().skills.entry(it.into()).or_default();
            s.press(p.ms, p.ok, now);
            let pass = s.n >= NEW_SAMPLES && s.acc >= MIN_ACC && s.ms_sure() <= target;
            s.passed = pass || (s.passed && s.acc >= 0.85);
        }
        if let (LETTERS, Some(a), Some(b)) = (id, p.prev, p.ch) {
            if a.is_ascii_lowercase() && b.is_ascii_lowercase() {
                self.st.pairs.entry(format!("{a}{b}")).or_default().press(p.ms, p.ok, now);
            }
        }
    }

    pub fn confuse(&mut self, want: char, got: char) {
        if want.is_ascii_lowercase() && got.is_ascii_lowercase() {
            self.st.confused.values_mut().for_each(|v| *v *= 0.97);
            *self.st.confused.entry(format!("{want}{got}")).or_default() += 1.0;
            self.st.confused.retain(|_, v| *v > 0.3);
        }
    }

    /// The two keys that the user mixes most.
    pub fn mixed_up(&self) -> Option<(char, char)> {
        let (k, v) = self.st.confused.iter().max_by(|a, b| a.1.total_cmp(b.1))?;
        let mut c = k.chars();
        (*v >= 2.0).then_some((c.next()?, c.next()?))
    }

    pub fn word_done(&mut self, w: &str, clean: bool) {
        if !clean {
            if self.st.again.len() < 12 {
                self.st.again.insert(w.into(), 2);
            }
        } else if let Some(n) = self.st.again.get_mut(w) {
            *n -= 1;
            if *n == 0 {
                self.st.again.remove(w);
            }
        }
    }

    /// The key that most needs work: first a key that stops the next one, then the best gain.
    pub fn focus(&self, id: &str) -> String {
        let (p, none) = (&self.st.courses[id], Skill::default());
        let score = |it: &String| {
            let s = p.skills.get(it).unwrap_or(&none);
            let need = if s.passed { 0.0 } else { 10.0 + s.ms_sure() / self.target(id, it) + 5.0 * (1.0 - s.acc) };
            let usage = if id == LETTERS { self.use_key.get(&it.chars().next().unwrap()).copied().unwrap_or(0.0).sqrt() } else { 1.0 };
            need + usage * s.gain(self.target(id, it) / 2.0, self.now) / 1000.0
        };
        p.open.iter().max_by(|a, b| score(a).total_cmp(&score(b))).cloned().unwrap_or_default()
    }

    /// The next letter is the one that opens the most real text.
    fn next_item(&self, id: &str) -> Option<String> {
        let open = &self.st.courses[id].open;
        let mut left = self.course(id).items.iter().filter(|i| !open.contains(i));
        if id != LETTERS {
            return left.next().cloned();
        }
        let set: BTreeSet<char> = open.iter().flat_map(|s| s.chars()).collect();
        let mut value: HashMap<char, f64> = left.map(|s| s.chars().next().unwrap()).map(|c| (c, self.use_key.get(&c).copied().unwrap_or(0.0) * 0.2)).collect();
        for w in self.words.iter().filter(|w| Self::speaks(&self.st.lang, w) && plain(&w.w)) {
            let mut miss = w.w.chars().filter(|c| !set.contains(c));
            if let Some(a) = miss.next() {
                if miss.all(|b| a == b) {
                    if let Some(v) = value.get_mut(&a) {
                        *v += w.f;
                    }
                }
            }
        }
        value.into_iter().max_by(|a, b| a.1.total_cmp(&b.1).then(b.0.cmp(&a.0))).map(|x| x.0.to_string())
    }

    /// Save the lesson result. Returns the keys that this result opened.
    pub fn finish(&mut self, id: &str, wpm: f64, acc: f64) -> Vec<String> {
        let mut out = vec![];
        let p = self.st.courses.get_mut(id).unwrap();
        p.hist.push((wpm, acc));
        let extra = p.hist.len().saturating_sub(200);
        p.hist.drain(..extra);
        let p = &self.st.courses[id];
        // The second test stops one stubborn key from blocking the course for ever.
        let done = |i: &String| p.skills.get(i).is_some_and(|s| s.passed || (s.n >= 120.0 && s.acc >= 0.9));
        if acc >= 0.9 && p.open.iter().all(done) {
            let fast = p.open.iter().all(|i| p.skills[i].ms_sure() < 0.7 * self.target(id, i));
            // Letters open one at a time (2, 3, 4...). Other courses may open two when fast.
            for _ in 0..if fast && id != LETTERS { 2 } else { 1 } {
                if let Some(n) = self.next_item(id) {
                    self.st.courses.get_mut(id).unwrap().open.push(n.clone());
                    out.push(n);
                }
            }
        }
        out
    }

    /// The course for the next guided lesson.
    pub fn guide(&mut self) -> &'static str {
        self.st.turn += 1;
        let letters = &self.st.courses[LETTERS].open;
        let (count, all) = (letters.len(), self.course(LETTERS).items.len());
        let side_turn = if count == all { self.st.turn % 2 == 0 } else { count >= 12 && self.st.turn % 4 == 0 };
        if !side_turn {
            return LETTERS;
        }
        if count == all && self.st.turn % 6 == 0 {
            return "mix";
        }
        let mut best = (f64::MAX, LETTERS);
        for id in ["marks", "accents", "pairs", "symbols", "nav", "numbers"] {
            let words_pt = id == "accents" || id == "pairs";
            if (words_pt && self.st.lang == "en") || !self.courses.iter().any(|c| c.id == id) {
                continue;
            }
            let (p, c) = (&self.st.courses[id], self.course(id));
            let known: f64 = c.items.iter().filter_map(|i| p.skills.get(i)).map(|s| if s.passed { s.recall(self.now) } else { 0.3 * s.recall(self.now) }).sum();
            let waited = self.st.turn - self.st.side_turns.get(id).copied().unwrap_or(0).min(self.st.turn);
            let v = known / c.items.len() as f64 - 0.02 * waited as f64;
            if v < best.0 {
                best = (v, id);
            }
        }
        self.st.side_turns.insert(best.1.into(), self.st.turn);
        best.1
    }

    // ---- text ------------------------------------------------------------------------------------

    fn gain_of(&self, w: &[char], floor: f64, noise: &HashMap<char, f64>) -> f64 {
        let none = Skill::default();
        let skills = &self.st.courses[LETTERS].skills;
        let mut sum = 0.0;
        for (i, c) in w.iter().enumerate() {
            let s = skills.get(c.encode_utf8(&mut [0; 4]) as &str).unwrap_or(&none);
            sum += self.use_key.get(c).unwrap_or(&0.0).sqrt() * s.gain(floor, self.now) * noise.get(c).unwrap_or(&1.0);
            if i > 0 {
                let mut b = [0; 2];
                (b[0], b[1]) = (w[i - 1] as u8, *c as u8);
                let s = std::str::from_utf8(&b).ok().and_then(|k| self.st.pairs.get(k)).unwrap_or(&none);
                sum += self.use_pair.get(&(w[i - 1], *c)).unwrap_or(&0.0).sqrt() * s.gain(floor, self.now);
            }
        }
        sum / (w.len() + 1) as f64
    }

    /// A word that is not real, but that you can say. Used when the open letters give few real words.
    fn invented(&mut self, open: &BTreeSet<char>, focus: char) -> String {
        let mut next: BTreeMap<char, Vec<(char, f64)>> = BTreeMap::new();
        for ((a, b), f) in self.use_pair.iter().filter(|(k, _)| open.contains(&k.0) && open.contains(&k.1)) {
            next.entry(*a).or_default().push((*b, *f));
        }
        next.values_mut().for_each(|v| v.sort_by_key(|x| x.0)); // HashMap order must not change the text
        let starts: Vec<char> = next.keys().copied().collect();
        if starts.is_empty() {
            return focus.to_string().repeat(3); // two letters with no pair between them: the focus key alone
        }
        let mut w = String::new();
        for _ in 0..40 {
            let mut c = starts[self.rng.below(starts.len())];
            w = c.into();
            for _ in 0..2 + self.rng.below(4) {
                let Some(v) = next.get(&c) else { break };
                let mut r = self.rng.f() * v.iter().map(|x| x.1).sum::<f64>();
                c = v.iter().find(|x| { r -= x.1; r <= 0.0 }).unwrap_or(&v[0]).0;
                w.push(c);
            }
            if w.len() > 2 && w.contains(focus) {
                break;
            }
        }
        w
    }

    /// Text for the letters course: most words hold the focus key, then the best gain, then 10% natural.
    pub fn letter_lesson(&mut self) -> Vec<String> {
        let open: BTreeSet<char> = self.st.courses[LETTERS].open.iter().flat_map(|s| s.chars()).collect();
        let focus = self.focus(LETTERS).chars().next().unwrap_or('e');
        let floor = 12000.0 / self.st.goal / 2.0;
        // Uncertain keys get a random push, so the teacher also tests what it does not know yet.
        let mut noise = HashMap::new();
        for c in &open {
            let n = self.st.courses[LETTERS].skills.get(&c.to_string()).map_or(0.0, |s| s.n);
            noise.insert(*c, (self.rng.normal() * 0.5 / (n + 1.0).sqrt()).exp());
        }
        let pool: Vec<(usize, f64)> = self.words.iter().enumerate()
            .filter(|(_, w)| Self::speaks(&self.st.lang, w) && plain(&w.w) && w.w.chars().all(|c| open.contains(&c)))
            .map(|(i, w)| (i, w.f)).collect();
        let hot: Vec<(usize, f64)> = pool.iter().copied().filter(|x| self.words[x.0].w.contains(focus)).collect();
        // Keys that still stop the next letter. Words full of them open the course faster.
        let skills = &self.st.courses[LETTERS].skills;
        let blocked: BTreeSet<char> = open.iter().copied().filter(|c| !skills.get(&c.to_string()).is_some_and(|s| s.passed)).collect();
        let share = if blocked.is_empty() { 0.45 } else { FOCUS };
        let mixed = self.mixed_up();
        let mut again: Vec<String> = self.st.again.keys().filter(|w| plain(w) && w.chars().all(|c| open.contains(&c))).take(3).cloned().collect();
        let (mut out, mut len) = (Vec::<String>::new(), 0);
        while len < LESSON {
            let r = self.rng.f();
            let w = if out.len() % 4 == 1 && !again.is_empty() {
                again.remove(0) // a missed word comes back after some other words, not at once
            } else {
                let from = if r < share { &hot } else { &pool };
                if from.len() < 10 {
                    self.invented(&open, focus)
                } else if r >= 0.9 {
                    let i = Self::draw(&mut self.rng, from, 1.0);
                    self.words[i].w.clone()
                } else {
                    let mut best = (f64::MIN, 0);
                    for _ in 0..30 {
                        let i = Self::draw(&mut self.rng, from, 0.5);
                        let c: Vec<char> = self.words[i].w.chars().collect();
                        let mut g = self.gain_of(&c, floor, &noise);
                        if r < share && !blocked.is_empty() {
                            g *= c.iter().filter(|x| blocked.contains(x)).count() as f64 / (c.len() + 1) as f64;
                        }
                        if mixed.is_some_and(|(a, b)| c.contains(&a) && c.contains(&b)) {
                            g *= 1.4;
                        }
                        if self.recent.contains(&self.words[i].w) {
                            g *= 0.15;
                        }
                        if g > best.0 {
                            best = (g, i);
                        }
                    }
                    self.words[best.1].w.clone()
                }
            };
            if out.last() == Some(&w) {
                continue;
            }
            self.recent.push_back(w.clone());
            if self.recent.len() > 40 {
                self.recent.pop_front();
            }
            len += w.chars().count() + 1;
            out.push(w);
        }
        out
    }

    /// Random entry with probability ~ frequency^power.
    fn draw(rng: &mut Rng, v: &[(usize, f64)], power: f64) -> usize {
        let mut r = rng.f() * v.iter().map(|x| x.1.powf(power)).sum::<f64>();
        v.iter().find(|x| { r -= x.1.powf(power); r <= 0.0 }).unwrap_or(&v[0]).0
    }

    /// One item of a course without letters: half for the focus key, the rest by gain.
    pub fn pick(&mut self, id: &str, focus: &str) -> String {
        if self.rng.f() < 0.5 {
            return focus.into();
        }
        let (p, none) = (&self.st.courses[id], Skill::default());
        let w: Vec<(usize, f64)> = p.open.iter().enumerate().map(|(i, it)| {
            let s = p.skills.get(it).unwrap_or(&none);
            (i, s.gain(self.target(id, it) / 2.0, self.now) + 3.0)
        }).collect();
        let i = Self::draw(&mut self.rng, &w, 1.0);
        self.st.courses[id].open[i].clone()
    }

    pub fn reset(&mut self, id: &str) {
        self.st.courses.remove(id);
        if id == LETTERS {
            self.st.pairs.clear();
            self.st.confused.clear();
            self.st.again.clear();
        }
        self.language_changed(); // opens the first keys again
    }

    pub fn missed_words(&self) -> Vec<String> {
        self.st.again.keys().cloned().collect()
    }
}

#[cfg(test)]
pub mod tests {
    use super::*;

    pub fn letters() -> Vec<Course> {
        vec![Course { id: LETTERS, items: ('a'..='z').map(String::from).collect(), start: 6, ease: 1.0 }]
    }

    /// A pretend student: each key and pair gets faster with practice (power curve) and is forgotten a little each night.
    struct Student {
        keys: HashMap<char, f64>,
        pairs: HashMap<(char, char), f64>,
        rng: Rng,
    }
    impl Student {
        fn new(seed: u64) -> Self {
            Student { keys: HashMap::new(), pairs: HashMap::new(), rng: Rng(seed) }
        }
        fn ms(&self, prev: Option<char>, c: char) -> f64 {
            let slow = if "qzpxbwvj".contains(c) { 1.25 } else { 1.0 };
            let k = 160.0 + 1300.0 * (1.0 + self.keys.get(&c).unwrap_or(&0.0)).powf(-0.5) * slow;
            k + prev.map_or(0.0, |p| 250.0 * (1.0 + self.pairs.get(&(p, c)).unwrap_or(&0.0)).powf(-0.5))
        }
        fn error(&self, c: char) -> f64 {
            0.02 + 0.18 * (1.0 + self.keys.get(&c).unwrap_or(&0.0)).powf(-0.6)
        }
        fn practise(&mut self, prev: Option<char>, c: char) -> (f64, bool) {
            let ms = self.ms(prev, c) * (self.rng.normal() * 0.25).exp();
            let ok = self.rng.f() > self.error(c);
            *self.keys.entry(c).or_default() += 1.0;
            if let Some(p) = prev {
                *self.pairs.entry((p, c)).or_default() += 1.0;
            }
            (ms, ok)
        }
        fn night(&mut self) {
            self.keys.values_mut().chain(self.pairs.values_mut()).for_each(|v| *v *= 0.93);
        }
        /// Expected ms per letter on normal text, with the cost of errors.
        fn real_text(&self, b: &Brain) -> f64 {
            let (mut t, mut n) = (0.0, 0.0);
            for w in b.words.iter().filter(|w| plain(&w.w)) {
                let mut prev = None;
                for c in w.w.chars() {
                    t += w.f * (self.ms(prev, c) + 1500.0 * self.error(c));
                    n += w.f;
                    prev = Some(c);
                }
            }
            t / n
        }
    }

    /// Returns (lessons until all letters were open, final ms per letter).
    fn school(seed: u64, lessons: usize, how: &str) -> (Option<usize>, f64) {
        let mut b = Brain::new(State::default(), letters(), BTreeSet::new(), BTreeSet::new(), seed, 1e9);
        let (mut s, mut all) = (Student::new(seed + 99), None);
        for l in 0..lessons {
            if l % 12 == 0 && l > 0 {
                b.now += DAY;
                s.night();
            }
            let open: BTreeSet<char> = b.st.courses[LETTERS].open.iter().flat_map(|s| s.chars()).collect();
            let text = if how == "teacher" {
                b.letter_lesson()
            } else {
                let pool: Vec<(usize, f64)> = b.words.iter().enumerate().filter(|(_, w)| plain(&w.w) && w.w.chars().all(|c| open.contains(&c))).map(|(i, w)| (i, w.f)).collect();
                let focus = b.focus(LETTERS);
                let hot: Vec<(usize, f64)> = pool.iter().copied().filter(|x| b.words[x.0].w.contains(&focus)).map(|x| (x.0, 1.0)).collect();
                let (mut v, mut n) = (vec![], 0);
                while n < LESSON {
                    let w = if how == "keybr" && hot.len() > 9 { &b.words[Brain::draw(&mut b.rng, &hot, 1.0)] } else { &b.words[Brain::draw(&mut b.rng, &pool, 1.0)] }.w.clone();
                    n += w.len() + 1;
                    v.push(w);
                }
                v
            };
            let (mut hits, mut bad, mut time) = (0.0, 0.0, 0.0);
            for w in &text {
                assert!(w.chars().all(|c| open.contains(&c)), "{w} has a closed letter");
                let (mut prev, mut clean) = (None, true);
                for c in w.chars() {
                    let (ms, ok) = s.practise(prev, c);
                    b.press(LETTERS, Press { item: Some(&c.to_string()), prev, ch: Some(c), ms: ok.then_some(ms), ok });
                    b.now += ms / 1000.0;
                    (hits, time) = (hits + 1.0, time + ms);
                    if !ok {
                        bad += 1.0;
                        clean = false;
                    }
                    prev = Some(c);
                }
                b.word_done(w, clean);
            }
            b.finish(LETTERS, hits / 5.0 / (time / 60000.0), 1.0 - bad / hits);
            if all.is_none() && b.st.courses[LETTERS].open.len() == 26 {
                all = Some(l + 1);
            }
        }
        (all, s.real_text(&b))
    }

    #[test]
    fn teacher_beats_plain_text_and_random_words() {
        let run = |how: &str| {
            let r: Vec<_> = (1..=8).map(|i| school(i * 7919, 150, how)).collect();
            let open = r.iter().filter(|x| x.0.is_some()).count();
            let (l, ms) = (r.iter().map(|x| x.0.unwrap_or(150)).sum::<usize>() / 8, r.iter().map(|x| x.1).sum::<f64>() / 8.0);
            println!("{how}: 26 letters open in {l} lessons ({open} of 8 students), {ms:.0} ms per letter after 150 lessons");
            (l, ms, open)
        };
        let (t, k, p) = (run("teacher"), run("keybr"), run("plain"));
        assert_eq!(t.2, 8, "every student must reach 26 letters");
        assert!(t.0 <= k.0 && t.0 < p.0 && t.1 <= k.1 * 1.01);
    }

    #[test]
    fn memory_and_errors() {
        let mut s = Skill::default();
        for i in 0..30 {
            s.press(Some(300.0), true, 1000.0 + i as f64);
        }
        assert!(s.ms() < 480.0 && s.acc > MIN_ACC && s.correct() == 1.0);
        let day2 = 1030.0 + DAY;
        assert!(s.recall(day2) < 0.5);
        let (days, n) = (s.days, s.n);
        s.press(Some(320.0), true, day2);
        assert!(s.days > 2.0 * days && s.n < n, "a pass after a night makes the memory stronger");
        let before = s.gain(240.0, day2);
        s.press(None, false, day2 + 1.0);
        assert_eq!(s.correct(), 31.0 / 32.0);
        assert!(s.gain(240.0, day2 + 1.0) > before, "an error makes the key more important");
    }

    #[test]
    fn missed_word_returns_until_it_is_clean_two_times() {
        let mut b = Brain::new(State::default(), letters(), BTreeSet::new(), BTreeSet::new(), 5, 1e9);
        let w = b.letter_lesson()[0].clone();
        b.word_done(&w, false);
        assert!(b.letter_lesson().contains(&w));
        b.word_done(&w, true);
        b.word_done(&w, true);
        assert!(b.missed_words().is_empty());
    }
}
