//! The launcher's type: Barlow for text, and the game's own menu font (lego_font_06 from LEGO
//! Star Wars: The Video Game, © LEGO and Lucasfilm; see the Launcher README) for the title, page
//! headings and room codes, drawn glyph by glyph from its atlas.

use eframe::egui::{
    self, Color32, ColorImage, Mesh, Painter, Pos2, Rect, TextureHandle, TextureOptions, Vec2,
};

/// The game's menu font: its atlas (white glyphs with a black outline) and the glyph boxes from
/// its .FNT file.
pub struct GameFont {
    texture: TextureHandle,
    /// Each glyph's box in the atlas, in 0..1 units.
    glyphs: Vec<Rect>,
    /// Glyph index by Latin-1 code; 255 for none.
    map: [u8; 256],
    /// The atlas's height in pixels: glyph boxes are measured against it.
    atlas: Vec2,
}

/// The font's glyphs overlap by a pixel at full size, as in the game's menus.
const GAP: f32 = -1.0;
/// A space's width at full size; the font has no space glyph.
const SPACE: f32 = 16.0;

impl GameFont {
    pub fn load(ctx: &egui::Context) -> Self {
        let image = image::load_from_memory(include_bytes!("../assets/lego_font_06.png"))
            .expect("bundled font atlas decodes")
            .to_rgba8();
        let size = [image.width() as usize, image.height() as usize];
        let texture = ctx.load_texture(
            "lego_font_06",
            ColorImage::from_rgba_unmultiplied(size, image.as_raw()),
            TextureOptions {
                mipmap_mode: Some(egui::TextureFilter::Linear),
                ..TextureOptions::LINEAR
            },
        );
        let (glyphs, map) = parse_fnt(include_bytes!("../assets/lego_font_06.fnt"));
        Self {
            texture,
            glyphs,
            map,
            atlas: Vec2::new(size[0] as f32, size[1] as f32),
        }
    }

    fn glyph(&self, c: char) -> Option<Rect> {
        let code = u8::try_from(u32::from(c)).ok()?;
        self.glyphs
            .get(usize::from(self.map[usize::from(code)]))
            .copied()
    }

    /// Full-size glyph height in pixels.
    fn line(&self) -> f32 {
        self.glyphs
            .first()
            .map_or(60.0, |g| g.height() * self.atlas.y)
    }

    /// `text`'s size at `height` points tall, with `spacing` extra points between letters.
    pub fn measure(&self, text: &str, height: f32, spacing: f32) -> Vec2 {
        let scale = height / self.line();
        let mut width = 0.0;
        for (i, c) in text.chars().enumerate() {
            if i > 0 {
                width += GAP * scale + spacing;
            }
            width += self.glyph(c).map_or(SPACE, |g| g.width() * self.atlas.x) * scale;
        }
        Vec2::new(width.max(0.0), height)
    }

    /// Paints `text` with its top left at `pos`, the glyphs' white fill tinted `color` (their
    /// outline stays black). Returns the rect it covers.
    pub fn paint(
        &self,
        painter: &Painter,
        pos: Pos2,
        text: &str,
        height: f32,
        spacing: f32,
        color: Color32,
    ) -> Rect {
        let scale = height / self.line();
        let mut mesh = Mesh::with_texture(self.texture.id());
        let mut x = pos.x;
        for (i, c) in text.chars().enumerate() {
            if i > 0 {
                x += GAP * scale + spacing;
            }
            match self.glyph(c) {
                Some(uv) => {
                    let w = uv.width() * self.atlas.x * scale;
                    let rect = Rect::from_min_size(Pos2::new(x, pos.y), Vec2::new(w, height));
                    mesh.add_rect_with_uv(rect, uv, color);
                    x += w;
                }
                None => x += SPACE * scale,
            }
        }
        painter.add(egui::Shape::mesh(mesh));
        Rect::from_min_max(pos, Pos2::new(x, pos.y + height))
    }
}

/// The .FNT's glyph boxes and character map: a byte per Latin-1 code from offset 32 naming its
/// glyph, then from offset 288 a box per glyph of five little-endian floats (u0 v0 u1 v1, then one
/// unused).
fn parse_fnt(bytes: &[u8]) -> (Vec<Rect>, [u8; 256]) {
    let mut map = [255u8; 256];
    map.copy_from_slice(&bytes[32..288]);
    let glyphs = bytes[288..]
        .as_chunks::<20>()
        .0
        .iter()
        .map(|g| {
            let f = |at: usize| f32::from_le_bytes([g[at], g[at + 1], g[at + 2], g[at + 3]]);
            Rect::from_min_max(Pos2::new(f(0), f(4)), Pos2::new(f(8), f(12)))
        })
        .collect();
    (glyphs, map)
}

/// Barlow for text and Barlow Condensed for headings (SIL OFL, assets/fonts/OFL.txt), with
/// egui's own fonts behind them for the symbols Barlow lacks.
pub fn fonts(ctx: &egui::Context) {
    let mut fonts = egui::FontDefinitions::default();
    for (name, bytes) in [
        (
            "barlow",
            &include_bytes!("../assets/fonts/Barlow-Medium.ttf")[..],
        ),
        (
            "barlow-condensed",
            &include_bytes!("../assets/fonts/BarlowCondensed-Bold.ttf")[..],
        ),
    ] {
        fonts
            .font_data
            .insert(name.into(), egui::FontData::from_static(bytes).into());
    }
    fonts
        .families
        .get_mut(&egui::FontFamily::Proportional)
        .unwrap()
        .insert(0, "barlow".into());
    let mut display = vec!["barlow-condensed".to_string()];
    display.extend(
        fonts.families[&egui::FontFamily::Proportional]
            .iter()
            .skip(1)
            .cloned(),
    );
    fonts
        .families
        .insert(egui::FontFamily::Name(DISPLAY.into()), display);
    ctx.set_fonts(fonts);
}

/// The heading font's family name.
pub const DISPLAY: &str = "display";

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fnt_maps_letters_and_digits() {
        let (glyphs, map) = parse_fnt(include_bytes!("../assets/lego_font_06.fnt"));
        assert_eq!(glyphs.len(), 121);
        for c in "Podrace ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789".chars() {
            let i = map[c as usize];
            if c == ' ' {
                assert_eq!(i, 255);
                continue;
            }
            let g = glyphs[usize::from(i)];
            assert!(g.width() > 0.0 && g.height() > 0.0 && g.max.x <= 1.0 && g.max.y <= 1.0);
        }
        // Each glyph is its own: no two letters share a box.
        assert_ne!(map[b'A' as usize], map[b'a' as usize]);
    }
}
