//! Silakka54 key map and live WPM, as a panel at the bottom of the side monitor.
//! It reads the HID reports of the keyboard. It has its own reserved space, so it never covers a window.
#[allow(dead_code)] // shared with the trainer
mod layout;
#[allow(dead_code)]
mod ui;

use layout::{Layout, Pos};
use smithay_client_toolkit as sctk;
use sctk::compositor::{CompositorHandler, CompositorState, Region};
use sctk::output::{OutputHandler, OutputState};
use sctk::reexports::client::globals::registry_queue_init;
use sctk::reexports::client::protocol::{wl_output, wl_shm, wl_surface};
use sctk::reexports::client::{Connection, QueueHandle};
use sctk::registry::{ProvidesRegistryState, RegistryState};
use sctk::shell::wlr_layer::{Anchor, KeyboardInteractivity, Layer, LayerShell, LayerShellHandler, LayerSurface, LayerSurfaceConfigure};
use sctk::shell::WaylandSurface;
use sctk::shm::{slot::SlotPool, Shm, ShmHandler};
use std::collections::{BTreeSet, HashMap, VecDeque};
use std::io::Read;
use std::os::fd::{AsFd, AsRawFd};
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};
use ui::*;

type Res<T> = Result<T, Box<dyn std::error::Error>>;

const W: usize = 1080;
const H: usize = 296;
const KW: f32 = 78.0;
const KH: f32 = 49.0;
const GAP: f32 = 6.0;
const MX: f32 = 22.0; // margins
const MY: f32 = 12.0;
const LIT_S: f64 = 0.35; // how long a pressed key stays red
const SAVE_S: f64 = 15.0;
/// layer, name, right corner, bottom corner
const CORNERS: [(usize, &str, bool, bool); 4] = [(4, "Symbols", false, false), (2, "Numpad", true, false), (1, "Fn", false, true), (3, "Mouse", true, true)];

/// Top left pixel of a key.
fn place((r, c): Pos) -> (f32, f32) {
    let x = MX + c as f32 * (KW + GAP);
    (if r < 5 { x } else { W as f32 - x - KW }, MY + (r % 5) as f32 * (KH + GAP))
}

/// The drawn key map of one layout, and the way back from a HID code to a key.
struct Board {
    layout: Layout,
    place_of: HashMap<u16, Pos>,
    normal: Vec<u32>,
    pressed: Vec<u32>,
    fonts: Fonts,
}

impl Board {
    fn new(name: &str) -> Result<Board, String> {
        let layout = Layout::named(name)?;
        let mut place_of = HashMap::new();
        for layer in [3, 2, 1, 4, 0] {
            // the last one wins: base, symbols, Fn, numpad
            for &p in &layout.order {
                let kc = match layout.keys[layer][p.0][p.1] { 0x442A => 0x2A, 0x571E => 0xE2, 0x571F => 0x29, kc => kc };
                place_of.insert(kc, p);
            }
        }
        let mut b = Board { layout, place_of, normal: vec![], pressed: vec![], fonts: Fonts::new() };
        (b.normal, b.pressed) = (b.draw(false), b.draw(true));
        Ok(b)
    }

    fn canvas<'a>(&'a self, px: &'a mut [u32]) -> Canvas<'a> {
        Canvas { px, w: W, h: H, s: 1.0, ox: 0.0, fonts: &self.fonts }
    }

    fn draw(&self, on: bool) -> Vec<u32> {
        let mut px = vec![0; W * H];
        let mut c = self.canvas(&mut px);
        c.clear();
        for &p in &self.layout.order {
            let (x, y) = place(p);
            c.rect(x, y, KW, KH, 9.0, if on { RED } else { CARD }, if on { RED } else { LINE }, 1.0);
            let t = self.layout.label(0, p);
            let one = t.chars().count() == 1;
            c.center(x + KW / 2.0, y + KH / 2.0, &t, if one { 19.0 } else { 13.0 }, true, if one || on { TEXT } else { DIM });
            for (layer, _, right, bottom) in CORNERS {
                let t = self.layout.label(layer, p);
                let size = if t.chars().count() == 1 { 13.0 } else { 10.0 };
                let tx = if right { x + KW - 7.0 - c.width(&t, size, true) } else { x + 7.0 };
                c.text(tx, if bottom { y + KH - 10.0 } else { y + 10.0 }, &t, size, true, if on { TEXT } else { LAYER[layer] });
            }
        }
        // Colour legend, bottom right.
        let (x0, y0) = (W as f32 - MX - 3.0 * (KW + GAP) + 14.0, MY + 4.0 * (KH + GAP) + 11.0);
        c.text(x0, y0, if self.layout.name == "enthium" { "ENTHIUM PT" } else { "COLEMAK DH" }, 12.0, true, DIM);
        for (layer, name, right, bottom) in CORNERS {
            let (x, y) = (x0 + if right { 90.0 } else { 0.0 }, y0 + if bottom { 34.0 } else { 18.0 });
            c.rect(x, y - 3.5, 7.0, 7.0, 3.5, LAYER[layer], LAYER[layer], 0.0);
            c.text(x + 12.0, y, name, 11.0, true, TEXT);
        }
        px
    }

    /// The key of a pressed HID code. For Fn it is a guess: the keyboard does not report its layers.
    fn find(&self, code: u16, mods: u8) -> Option<Pos> {
        let code = if mods & 0x11 != 0 { *self.layout.ctrl.get(&code).unwrap_or(&code) } else { code };
        let shifted = if mods & 0x22 != 0 { self.place_of.get(&(code | 0x200)) } else { None };
        if shifted.is_some() && !self.layout.keys[0].iter().flatten().any(|k| *k == code) {
            return shifted.copied();
        }
        self.place_of.get(&code).copied()
    }

    fn frame(&self, s: &Shown) -> Vec<u32> {
        let mut px = self.normal.clone();
        for &p in &s.lit {
            let (x, y) = place(p);
            for row in y as usize..(y + KH) as usize + 1 {
                let a = row * W + x as usize;
                px[a..a + KW as usize + 1].copy_from_slice(&self.pressed[a..a + KW as usize + 1]);
            }
        }
        let y = MY + 4.0 * (KH + GAP);
        let mut c = self.canvas(&mut px);
        let x = MX + 10.0 + c.text(MX + 2.0, y + 31.0, &s.wpm.to_string(), 44.0, true, TEXT);
        c.text(x, y + 20.0, "WPM", 13.0, true, RED);
        c.text(x, y + 38.0, &format!("avg {}  ·  peak {}  ·  {}", s.avg5, s.peak, s.keys), 12.0, false, DIM);
        px
    }
}

#[derive(PartialEq, Clone, Default)]
struct Shown {
    lit: BTreeSet<Pos>,
    wpm: usize,
    avg5: usize,
    peak: usize,
    keys: usize,
}

#[derive(serde::Serialize, serde::Deserialize, Default)]
struct Stats {
    date: String,
    keys: usize,
    peak: usize,
}

/// Presses, lit keys and the numbers of today.
#[derive(Default)]
struct Meter {
    presses: VecDeque<f64>, // times of the last 300 s
    lit: HashMap<Pos, f64>, // key -> time when it goes dark
    prev: BTreeSet<u16>,
    prev_mods: u8,
    stats: Stats,
}

impl Meter {
    fn report(&mut self, b: &Board, data: &[u8; 8], now: f64) {
        let mods = data[0];
        let codes: BTreeSet<u16> = data[2..].iter().map(|c| *c as u16).filter(|c| *c >= 4).collect(); // 1-3 are error codes
        for &c in codes.difference(&self.prev) {
            if c <= 0x38 {
                // letters, digits, space, punctuation
                self.presses.push_back(now);
                self.stats.keys += 1;
            }
            if let Some(p) = b.find(c, mods) {
                self.lit.insert(p, now + LIT_S);
            }
        }
        for bit in 0..8 {
            if (mods & !self.prev_mods) >> bit & 1 == 1 {
                if let Some(p) = b.place_of.get(&(0xE0 + bit % 4)) {
                    self.lit.insert(*p, now + LIT_S);
                }
            }
        }
        (self.prev, self.prev_mods) = (codes, mods);
    }

    fn show(&mut self, now: f64) -> Shown {
        while self.presses.front().is_some_and(|t| now - t > 300.0) {
            self.presses.pop_front();
        }
        self.lit.retain(|_, t| *t > now);
        let wpm = self.presses.iter().filter(|t| now - **t <= 60.0).count() / 5;
        self.stats.peak = self.stats.peak.max(wpm);
        Shown { lit: self.lit.keys().copied().collect(), wpm, avg5: self.presses.len() / 25, peak: self.stats.peak, keys: self.stats.keys }
    }
}

/// The keyboard interface of the Silakka54 (boot keyboard descriptor).
fn find_keyboard() -> Option<PathBuf> {
    let mut all: Vec<PathBuf> = std::fs::read_dir("/sys/class/hidraw").ok()?.flatten().map(|e| e.path()).collect();
    all.sort();
    let ours = |p: &Path| {
        std::fs::read(p.join("device/report_descriptor")).is_ok_and(|d| d.starts_with(&[5, 1, 9, 6]))
            && std::fs::read_to_string(p.join("device/uevent")).is_ok_and(|u| u.contains("00001212"))
    };
    all.into_iter().find(|p| ours(p)).map(|p| Path::new("/dev").join(p.file_name().unwrap()))
}

fn unix() -> f64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map_or(0.0, |d| d.as_secs_f64())
}

/// Local date, as 2026-12-31.
fn today() -> String {
    // SAFETY: both pointers are valid for the call, and localtime_r keeps none of them.
    let tm = unsafe {
        let (t, mut tm) = (libc::time(std::ptr::null_mut()), std::mem::zeroed());
        libc::localtime_r(&t, &mut tm);
        tm
    };
    format!("{:04}-{:02}-{:02}", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday)
}

fn load_stats(path: &Path) -> Stats {
    let s: Stats = std::fs::read_to_string(path).ok().and_then(|t| serde_json::from_str(&t).ok()).unwrap_or_default();
    if s.date == today() { s } else { Stats { date: today(), ..Default::default() } }
}

fn save_json(path: &Path, v: &impl serde::Serialize) {
    let tmp = path.with_extension("json.tmp");
    let done = std::fs::create_dir_all(path.parent().unwrap()).and_then(|_| std::fs::write(&tmp, serde_json::to_string(v).unwrap())).and_then(|_| std::fs::rename(&tmp, path));
    if let Err(e) = done {
        eprintln!("cannot save {}: {e}", path.display());
    }
}

struct Panel {
    registry: RegistryState,
    outputs: OutputState,
    shm: Shm,
    pool: SlotPool,
    layer: Option<LayerSurface>,
    ready: bool,
    closed: bool,
}

impl Panel {
    fn show(&mut self, px: &[u32]) -> Res<()> {
        // shortcut: drawn at scale 1; draw larger if the side monitor gets a scale above 1.
        let (buf, bytes) = self.pool.create_buffer(W as i32, H as i32, W as i32 * 4, wl_shm::Format::Xrgb8888)?;
        for (b, p) in bytes.chunks_exact_mut(4).zip(px) {
            b.copy_from_slice(&p.to_le_bytes());
        }
        let s = self.layer.as_ref().ok_or("no panel surface")?.wl_surface();
        s.damage_buffer(0, 0, W as i32, H as i32);
        buf.attach_to(s)?;
        s.commit();
        Ok(())
    }
}

fn main() -> Res<()> {
    let conn = Connection::connect_to_env()?;
    let (globals, mut queue) = registry_queue_init::<Panel>(&conn)?;
    let qh = queue.handle();
    let (compositor, shell, shm) = (CompositorState::bind(&globals, &qh)?, LayerShell::bind(&globals, &qh)?, Shm::bind(&globals, &qh)?);
    let pool = SlotPool::new(W * H * 4 * 2, &shm)?;
    let mut panel = Panel { registry: RegistryState::new(&globals), outputs: OutputState::new(&globals, &qh), shm, pool, layer: None, ready: false, closed: false };
    queue.roundtrip(&mut panel)?;
    queue.roundtrip(&mut panel)?; // the monitor sizes arrive in the second answer
    // The portrait monitor, or None: the compositor then picks one.
    let side = panel.outputs.outputs().find(|o| panel.outputs.info(o).and_then(|i| i.logical_size).is_some_and(|(w, h)| h > w));
    // "Bottom" layer: a fullscreen window hides the panel.
    let layer = shell.create_layer_surface(&qh, compositor.create_surface(&qh), Layer::Bottom, Some("silakka-keymap"), side.as_ref());
    layer.set_anchor(Anchor::BOTTOM);
    layer.set_size(W as u32, H as u32);
    layer.set_exclusive_zone(H as i32);
    layer.set_keyboard_interactivity(KeyboardInteractivity::None);
    let nothing = Region::new(&compositor)?;
    layer.wl_surface().set_input_region(Some(nothing.wl_region())); // the mouse goes through
    layer.commit();
    panel.layer = Some(layer);

    let home = PathBuf::from(std::env::var("HOME")?);
    let stats_file = home.join(".local/state/colemak-wpm/stats.json");
    let live_file = PathBuf::from(std::env::var("XDG_RUNTIME_DIR").unwrap_or("/tmp".into())).join("colemak-wpm.json");
    let mut board = Board::new(Layout::active())?;
    let mut meter = Meter { stats: load_stats(&stats_file), ..Default::default() };
    let mut shown: Option<Shown> = None;
    let mut keyboard: Option<std::fs::File> = None;
    let (mut next_check, mut next_save) = (0.0, unix() + SAVE_S);

    loop {
        queue.dispatch_pending(&mut panel)?;
        if panel.closed {
            return Err("the monitor went away".into()); // systemd starts the panel again
        }
        let now = unix();
        if now >= next_check {
            next_check = now + 1.0;
            if meter.stats.date != today() {
                meter.stats = load_stats(&stats_file);
            }
            let name = Layout::active();
            if name != board.layout.name {
                board = Board::new(name)?;
                meter.lit.clear();
                shown = None;
            }
            if keyboard.is_none() {
                if let Some(p) = find_keyboard() {
                    match std::fs::File::open(&p) {
                        Ok(f) => {
                            println!("keyboard: {}", p.display());
                            keyboard = Some(f);
                            (meter.prev, meter.prev_mods) = (BTreeSet::new(), 0);
                        }
                        Err(e) => eprintln!("cannot open {}: {e}", p.display()),
                    }
                }
            }
        }
        if now >= next_save {
            next_save = now + SAVE_S;
            save_json(&stats_file, &meter.stats);
        }
        if panel.ready {
            let s = meter.show(now);
            if shown.as_ref() != Some(&s) {
                panel.show(&board.frame(&s))?;
                save_json(&live_file, &serde_json::json!({"wpm": s.wpm, "avg5": s.avg5, "peak": s.peak, "keys": s.keys, "time": now}));
                shown = Some(s);
            }
        }
        conn.flush()?;

        // Sleep until a key, a compositor message, a key that goes dark, or the next check.
        let wake = meter.lit.values().copied().fold(next_check, f64::min);
        let Some(guard) = queue.prepare_read() else { continue };
        let mut fds = [
            libc::pollfd { fd: conn.as_fd().as_raw_fd(), events: libc::POLLIN, revents: 0 },
            libc::pollfd { fd: keyboard.as_ref().map_or(-1, |k| k.as_raw_fd()), events: libc::POLLIN, revents: 0 },
        ];
        // SAFETY: fds is a valid array of two entries, and both files stay open during the call.
        unsafe { libc::poll(fds.as_mut_ptr(), 2, ((wake - now).max(0.0) * 1000.0) as i32 + 1) };
        if fds[0].revents != 0 { guard.read().map(drop)? } else { drop(guard) }
        if let (true, Some(k)) = (fds[1].revents != 0, keyboard.as_mut()) {
            let mut data = [0; 64];
            match k.read(&mut data) {
                Ok(8) => meter.report(&board, data[..8].try_into().unwrap(), unix()),
                Ok(n) if n > 0 => {}
                _ => keyboard = None, // unplugged: look for it again each second
            }
        }
    }
}

impl LayerShellHandler for Panel {
    fn closed(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &LayerSurface) {
        self.closed = true;
    }
    fn configure(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &LayerSurface, _: LayerSurfaceConfigure, _: u32) {
        self.ready = true;
    }
}

impl CompositorHandler for Panel {
    fn scale_factor_changed(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &wl_surface::WlSurface, _: i32) {}
    fn transform_changed(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &wl_surface::WlSurface, _: wl_output::Transform) {}
    fn frame(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &wl_surface::WlSurface, _: u32) {}
    fn surface_enter(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &wl_surface::WlSurface, _: &wl_output::WlOutput) {}
    fn surface_leave(&mut self, _: &Connection, _: &QueueHandle<Self>, _: &wl_surface::WlSurface, _: &wl_output::WlOutput) {}
}

impl OutputHandler for Panel {
    fn output_state(&mut self) -> &mut OutputState {
        &mut self.outputs
    }
    fn new_output(&mut self, _: &Connection, _: &QueueHandle<Self>, _: wl_output::WlOutput) {}
    fn update_output(&mut self, _: &Connection, _: &QueueHandle<Self>, _: wl_output::WlOutput) {}
    fn output_destroyed(&mut self, _: &Connection, _: &QueueHandle<Self>, _: wl_output::WlOutput) {}
}

impl ShmHandler for Panel {
    fn shm_state(&mut self) -> &mut Shm {
        &mut self.shm
    }
}

impl ProvidesRegistryState for Panel {
    fn registry(&mut self) -> &mut RegistryState {
        &mut self.registry
    }
    sctk::registry_handlers![OutputState];
}

sctk::delegate_compositor!(Panel);
sctk::delegate_output!(Panel);
sctk::delegate_shm!(Panel);
sctk::delegate_layer!(Panel);
sctk::delegate_registry!(Panel);

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn keys_light_up_and_words_are_counted() {
        for name in ["enthium", "colemak"] {
            let b = Board::new(name).unwrap();
            assert_eq!(b.find(0x2D, 0x02), Some((2, 2)), "_ is on the symbol layer");
            let mut m = Meter::default();
            for i in 0..50 {
                m.report(&b, &[0, 0, 0x08, 0, 0, 0, 0, 0], 100.0 + i as f64);
                m.report(&b, &[0; 8], 100.1 + i as f64);
            }
            m.report(&b, &[0x02, 0, 1, 1, 1, 1, 1, 1], 150.0); // Shift, and a rollover error
            let s = m.show(150.0);
            assert_eq!((s.wpm, s.avg5, s.peak, s.keys), (10, 2, 10, 50));
            assert!(s.lit.contains(b.place_of.get(&0xE1).unwrap()));
            let s = m.show(500.0);
            assert_eq!((s.wpm, s.avg5, s.peak, s.lit.len()), (0, 0, 10, 0));
            if let Ok(d) = std::env::var("SHOTS") {
                let mut f = format!("P6 {W} {H} 255\n").into_bytes();
                let s = Shown { lit: b.find(0x08, 0).into_iter().collect(), wpm: 38, avg5: 31, peak: 42, keys: 1019 };
                f.extend(b.frame(&s).iter().flat_map(|p| [(p >> 16) as u8, (p >> 8) as u8, *p as u8]));
                std::fs::write(format!("{d}/panel-{name}.ppm"), f).unwrap();
                let all: Vec<_> = (0..256u16).flat_map(|c| [0u8, 1, 2, 3].map(|m| (c, m))).map(|(c, m)| b.find(c, m)).collect();
                std::fs::write(format!("{d}/find-{name}.json"), serde_json::to_string(&all).unwrap()).unwrap();
            }
        }
    }
}
