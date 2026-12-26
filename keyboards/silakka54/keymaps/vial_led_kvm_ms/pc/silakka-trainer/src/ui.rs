//! Drawing on the CPU: rounded boxes and text. No GPU memory is used.
use ab_glyph::{Font, FontRef, PxScale, ScaleFont, VariableFont};

pub type Rgb = (u8, u8, u8);
pub const BG: Rgb = (17, 18, 22);
pub const CARD: Rgb = (35, 37, 44);
pub const LINE: Rgb = (56, 59, 70);
pub const TEXT: Rgb = (232, 232, 236);
pub const DIM: Rgb = (142, 146, 160);
pub const FAINT: Rgb = (92, 96, 110);
pub const RED: Rgb = (240, 128, 116);
pub const GREEN: Rgb = (143, 214, 148);
pub const YELLOW: Rgb = (255, 200, 87);
pub const BLUE: Rgb = (120, 200, 255);
/// Colours of the layers, the same as on the key map panel.
pub const LAYER: [Rgb; 5] = [TEXT, BLUE, GREEN, (201, 160, 255), YELLOW];

pub struct Fonts {
    normal: FontRef<'static>,
    bold: FontRef<'static>,
}

impl Fonts {
    pub fn new() -> Self {
        let load = |w| {
            let mut f = FontRef::try_from_slice(include_bytes!("../assets/SpaceGrotesk.ttf")).expect("the font is built in");
            f.set_variation(b"wght", w);
            f
        };
        Fonts { normal: load(450.0), bold: load(650.0) }
    }
    fn get(&self, bold: bool) -> &FontRef<'static> {
        if bold { &self.bold } else { &self.normal }
    }
}

fn scale(f: &FontRef, px: f32) -> PxScale {
    PxScale::from(px * f.height_unscaled() / f.units_per_em().unwrap_or(1000.0))
}

/// All positions are in layout units; `s` changes them to pixels and `ox` moves them to the right.
pub struct Canvas<'a> {
    pub px: &'a mut [u32],
    pub w: usize,
    pub h: usize,
    pub s: f32,
    pub ox: f32,
    pub fonts: &'a Fonts,
}

impl Canvas<'_> {
    fn blend(&mut self, x: i32, y: i32, c: Rgb, a: f32) {
        if x < 0 || y < 0 || x as usize >= self.w || y as usize >= self.h || a <= 0.0 {
            return;
        }
        let p = &mut self.px[y as usize * self.w + x as usize];
        let mix = |sh: u32, v: u8| {
            let old = (*p >> sh & 255) as f32;
            ((old + (v as f32 - old) * a.min(1.0)).round() as u32) << sh
        };
        *p = mix(16, c.0) | mix(8, c.1) | mix(0, c.2);
    }

    pub fn clear(&mut self) {
        self.px.fill((BG.0 as u32) << 16 | (BG.1 as u32) << 8 | BG.2 as u32);
    }

    fn shape(&mut self, x: f32, y: f32, w: f32, h: f32, r: f32, c: Rgb) {
        let r = r.min(w / 2.0).min(h / 2.0).max(0.0);
        for py in y.floor() as i32..=(y + h).ceil() as i32 {
            for px in x.floor() as i32..=(x + w).ceil() as i32 {
                let dx = (px as f32 + 0.5 - x - w / 2.0).abs() - w / 2.0 + r;
                let dy = (py as f32 + 0.5 - y - h / 2.0).abs() - h / 2.0 + r;
                let d = (dx.max(0.0).powi(2) + dy.max(0.0).powi(2)).sqrt() + dx.max(dy).min(0.0) - r;
                self.blend(px, py, c, 0.5 - d);
            }
        }
    }

    pub fn rect(&mut self, x: f32, y: f32, w: f32, h: f32, r: f32, fill: Rgb, border: Rgb, bw: f32) {
        let s = self.s;
        let (x, y, w, h, r, b) = (self.ox + x * s, y * s, w * s, h * s, r * s, if bw > 0.0 { (bw * s).max(1.0) } else { 0.0 });
        if b > 0.0 {
            self.shape(x, y, w, h, r, border);
        }
        self.shape(x + b, y + b, w - 2.0 * b, h - 2.0 * b, r - b, fill);
    }

    pub fn width(&self, t: &str, size: f32, bold: bool) -> f32 {
        let f = self.fonts.get(bold);
        let f = f.as_scaled(scale(f, size));
        t.chars().map(|c| f.h_advance(f.glyph_id(c))).sum()
    }

    /// Text with its left edge at x and its middle line at y. Returns the width.
    pub fn text(&mut self, x: f32, y: f32, t: &str, size: f32, bold: bool, c: Rgb) -> f32 {
        let fonts = self.fonts;
        let f = fonts.get(bold);
        let sc = scale(f, size * self.s);
        let sf = f.as_scaled(sc);
        let mut cx = self.ox + x * self.s;
        let base = y * self.s + 0.35 * size * self.s;
        for ch in t.chars() {
            let id = sf.glyph_id(ch);
            if let Some(o) = f.outline_glyph(id.with_scale_and_position(sc, ab_glyph::point(cx, base))) {
                let b = o.px_bounds();
                o.draw(|gx, gy, a| self.blend(b.min.x as i32 + gx as i32, b.min.y as i32 + gy as i32, c, a));
            }
            cx += sf.h_advance(id);
        }
        self.width(t, size, bold)
    }

    pub fn center(&mut self, x: f32, y: f32, t: &str, size: f32, bold: bool, c: Rgb) {
        let w = self.width(t, size, bold);
        self.text(x - w / 2.0, y, t, size, bold, c);
    }
}
