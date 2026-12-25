//! The launcher's banner art: two racers' light trails leaving a sunrise over a dark planet.
//!
//! Original, and computed here once per launch instead of shipped as a picture. Light is added up
//! in linear color and dithered, so the long dark gradients don't band.

use std::sync::OnceLock;

use super::*;

/// The scene's size in points. It's drawn larger than that for high-density screens, as wide as
/// the smallest texture limit graphics drivers have.
pub(super) const W: f32 = 1160.0;
pub(super) const H: f32 = 132.0;
const PIXELS: usize = 2048;
const DENSITY: f32 = PIXELS as f32 / W;

type Rgb = [f32; 3];

/// Where the sun crests the planet's edge.
const SUN_X: f32 = W - 176.0;
/// The planet's highest point is just past the right edge, so its edge climbs across the banner.
const PLANET_X: f32 = W + 60.0;
const PLANET_TOP: f32 = 88.0;
const PLANET_R: f32 = 4200.0;

pub(super) fn texture(ctx: &egui::Context) -> egui::TextureId {
    let id = egui::Id::unique("banner-scene");
    if let Some(t) = ctx.data(|d| d.get_temp::<egui::TextureHandle>(id)) {
        return t.id();
    }
    static IMAGE: OnceLock<std::sync::Arc<egui::ColorImage>> = OnceLock::new();
    let image = IMAGE.get_or_init(|| std::sync::Arc::new(render())).clone();
    let t = ctx.load_texture("banner-scene", image, egui::TextureOptions::LINEAR);
    ctx.data_mut(|d| d.insert_temp(id, t.clone()));
    t.id()
}

fn render() -> egui::ColorImage {
    let (w, h) = (PIXELS, (H * DENSITY) as usize);
    let stars = stars();
    let mut pixels = vec![Color32::BLACK; w * h];
    let threads = std::thread::available_parallelism().map_or(2, |n| n.get().clamp(1, 8));
    let rows = h.div_ceil(threads);
    std::thread::scope(|scope| {
        for (band, out) in pixels.chunks_mut(rows * w).enumerate() {
            let stars = &stars;
            scope.spawn(move || {
                for (i, px) in out.iter_mut().enumerate() {
                    let (col, row) = (i % w, band * rows + i / w);
                    let at = |n: usize| (n as f32 + 0.5) / DENSITY;
                    let light = light(at(col), at(row), stars);
                    let noise = hash(col as i32, row as i32) - 0.5;
                    let ch = |v: f32| {
                        let v = (1.0 - (-v).exp()).powf(1.0 / 2.2);
                        (v * 255.0 + 0.5 + noise).clamp(0.0, 255.0) as u8
                    };
                    *px = Color32::from_rgb(ch(light[0]), ch(light[1]), ch(light[2]));
                }
            });
        }
    });
    egui::ColorImage::new([w, h], pixels)
}

/// Height above the planet's edge, negative on the planet.
fn altitude(x: f32, y: f32) -> f32 {
    let (dx, dy) = (x - PLANET_X, PLANET_TOP + PLANET_R - y);
    dx.hypot(dy) - PLANET_R
}

/// The planet's edge at `x`.
fn edge_y(x: f32) -> f32 {
    PLANET_TOP + PLANET_R - (PLANET_R * PLANET_R - (x - PLANET_X).powi(2)).sqrt()
}

fn light(x: f32, y: f32, stars: &[Star]) -> Rgb {
    let alt = altitude(x, y);
    let sun = [SUN_X, edge_y(SUN_X) + 1.0];
    let (dx, dy) = (x - sun[0], y - sun[1]);
    let r = dx.hypot(dy);
    // How much of the sunrise reaches this stretch of the planet's edge.
    let dawn = (-(dx / 230.0).powi(2)).exp();
    let mut c = [0.0; 3];

    // Half a pixel of cover on each side keeps the edge smooth.
    let sky = (alt * DENSITY + 0.5).clamp(0.0, 1.0);
    if sky > 0.0 {
        let mut s = [0.0009, 0.0011, 0.0024];
        // Dust: cool and faint across the sky, warmer toward the sun.
        let warp = fbm(x * 0.006 + 9.0, y * 0.011);
        let dust = fbm(x * 0.008 + warp * 1.6, y * 0.019 + warp * 1.2);
        let dust = ((dust - 0.40) * 2.6).clamp(0.0, 1.0).powi(2);
        let near = (-r / 260.0).exp();
        add(&mut s, [0.006, 0.011, 0.032], dust * (1.0 - near));
        add(&mut s, [0.100, 0.022, 0.018], dust * near);
        // Dawn: a wide red glow that hugs the horizon, then a tight gold one.
        let glow = (dx / 2.6).hypot(dy);
        add(&mut s, [0.26, 0.048, 0.010], (-glow / 24.0).exp());
        add(&mut s, [1.10, 0.42, 0.08], (-glow / 11.0).exp());
        add(&mut s, [3.4, 2.1, 0.85], (-r / 11.0).exp());
        // The sun's face.
        let disc = ((12.0 - r) / 3.0).clamp(0.0, 1.0);
        add(&mut s, [5.0, 3.9, 2.0], disc * disc * (3.0 - 2.0 * disc));
        // Air along the edge.
        let alt = alt.max(0.0);
        add(&mut s, [0.55, 0.16, 0.035], (-alt / 6.0).exp() * (0.03 + 0.97 * dawn));
        add(&mut s, [2.4, 1.35, 0.50], (-alt / 1.3).exp() * (0.03 + 0.97 * dawn));
        let dim = (r / 150.0).clamp(0.0, 1.0).powi(2);
        for star in stars {
            let (sx, sy) = (x - star.x, y - star.y);
            if sx.abs() < star.reach && sy.abs() < star.reach {
                add(&mut s, star.tint, star.shine(sx, sy) * dim);
            }
        }
        add(&mut c, s, sky);
    }
    if sky < 1.0 {
        let depth = (-alt).max(0.0);
        let mut p = [0.0012, 0.0012, 0.0022];
        // Cloud tops catch the first light.
        let cloud = fbm(x * 0.022, depth * 0.11 + 40.0);
        let cloud = ((cloud - 0.38) * 2.4).clamp(0.0, 1.0);
        add(&mut p, [0.50, 0.13, 0.030], (-depth / 7.0).exp() * dawn * (0.15 + 0.85 * cloud));
        add(&mut p, [1.6, 0.8, 0.28], (-depth / 0.9).exp() * dawn);
        add(&mut c, p, 1.0 - sky);
    }

    // Two racers side by side, in the game's player colors, on their way out of the picture.
    for (start, climb, tint) in [
        (14.0, 66.0, [0.10, 0.36, 1.0]),
        (26.0, 46.0, [0.12, 0.85, 0.22]),
    ] {
        let from = SUN_X + start;
        let t = (x - from) / (W - from);
        if t <= 0.0 {
            continue;
        }
        let y0 = edge_y(from) - 3.0;
        let path = y0 - climb * t.powf(1.75);
        let slope = climb * 1.75 * t.powf(0.75) / (W - from);
        let off = (y - path).abs() / (1.0 + slope * slope).sqrt();
        let near = (t / 0.35).min(1.0).powi(2) * (0.35 + 0.65 * t);
        let half = 0.35 + 0.75 * t;
        add(&mut c, [2.6, 2.6, 2.6], (-(off / half).powi(2)).exp() * near);
        add(&mut c, tint, (-off / (1.0 + 3.0 * t)).exp() * near * 0.8);
    }
    c
}

struct Star {
    x: f32,
    y: f32,
    size: f32,
    reach: f32,
    glint: f32,
    tint: Rgb,
}

impl Star {
    fn shine(&self, x: f32, y: f32) -> f32 {
        let core = (-(x * x + y * y) / (self.size * self.size)).exp();
        if self.glint == 0.0 {
            return core;
        }
        let ray = |along: f32, across: f32| {
            (-along.abs() / self.glint - (across / 0.35).powi(2)).exp()
        };
        core + 0.35 * (ray(x, y) + ray(y, x))
    }
}

fn stars() -> Vec<Star> {
    let mut stars = Vec::new();
    for i in 0..260 {
        let n = |k| hash(i, k);
        let (x, y) = (n(101) * W, n(202) * H);
        if altitude(x, y) < 4.0 {
            continue;
        }
        // Many faint, few bright.
        let m = n(303).powi(5);
        let bright = 0.03 + 1.1 * m;
        let cool = n(404);
        stars.push(Star {
            x,
            y,
            size: 0.5 + 0.35 * m,
            reach: 3.0,
            glint: 0.0,
            tint: [bright * (0.75 + 0.25 * cool), bright * 0.88, bright * (1.1 - 0.35 * cool)],
        });
    }
    for (x, y, bright) in [(W - 452.0, 26.0, 1.5), (W - 610.0, 70.0, 0.7), (W - 250.0, 20.0, 0.8)] {
        stars.push(Star {
            x,
            y,
            size: 0.9,
            reach: 14.0,
            glint: 2.2,
            tint: [bright, bright * 0.95, bright * 0.88],
        });
    }
    stars
}

fn add(c: &mut Rgb, light: Rgb, amount: f32) {
    for (c, l) in c.iter_mut().zip(light) {
        *c += l * amount;
    }
}

fn hash(x: i32, y: i32) -> f32 {
    let mut n = (x as u32).wrapping_mul(0x9e37_79b1) ^ (y as u32).wrapping_mul(0x85eb_ca77);
    n = (n ^ (n >> 15)).wrapping_mul(0x2c1b_3c6d);
    n = (n ^ (n >> 12)).wrapping_mul(0x297a_2d39);
    (n ^ (n >> 15)) as f32 / u32::MAX as f32
}

/// Four octaves of value noise, 0 to 1.
fn fbm(mut x: f32, mut y: f32) -> f32 {
    let (mut sum, mut amp) = (0.0, 0.533);
    for _ in 0..4 {
        let (ix, iy) = (x.floor(), y.floor());
        let ease = |t: f32| t * t * (3.0 - 2.0 * t);
        let (fx, fy) = (ease(x - ix), ease(y - iy));
        let (ix, iy) = (ix as i32, iy as i32);
        let row = |iy| hash(ix, iy) + (hash(ix + 1, iy) - hash(ix, iy)) * fx;
        sum += amp * (row(iy) + (row(iy + 1) - row(iy)) * fy);
        amp *= 0.5;
        (x, y) = (x * 2.03 + 17.0, y * 2.03 + 31.0);
    }
    sum
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    #[ignore]
    fn render_scene() {
        let started = std::time::Instant::now();
        let image = render();
        eprintln!("{:?}", started.elapsed());
        if let Ok(out) = std::env::var("PODRACE_UI_SNAPSHOT_DIR") {
            let [w, h] = image.resolution();
            let bytes = image.pixels().iter().flat_map(|p| p.to_array()).collect();
            image::RgbaImage::from_raw(w as u32, h as u32, bytes)
                .unwrap()
                .save(std::path::Path::new(&out).join("scene.png"))
                .unwrap();
        }
    }
}
