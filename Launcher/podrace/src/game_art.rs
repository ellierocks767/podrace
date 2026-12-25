//! The launcher's game art: LEGO Star Wars' own title logo and character portraits, read from the
//! player's copy of the game each time Podrace opens. Podrace ships none of it. Without a readable
//! copy the pages just go without.

use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::Arc;

use eframe::egui::{self, ColorImage, TextureHandle};

/// The characters the pages use.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Face {
    QuiGon,
    ObiWan,
    R2D2,
    C3PO,
    Maul,
    Sidious,
    Anakin,
    JarJar,
}

/// Every face, in `Face`'s order, with its place among the textures of the PC game's
/// Stuff/things.nup and of the GameCube game's Stuff/things.csc.
const FACES: [(Face, usize, usize); 8] = [
    (Face::QuiGon, 112, 113),
    (Face::ObiWan, 109, 110),
    (Face::R2D2, 113, 114),
    (Face::C3PO, 120, 120),
    (Face::Maul, 148, 148),
    (Face::Sidious, 147, 147),
    (Face::Anakin, 122, 122),
    (Face::JarJar, 108, 109),
];
/// The sizes the two games have them in.
const PC_FACE: usize = 128;
const GC_FACE: usize = 64;
const LOGO: [usize; 2] = [1024, 512];

/// The art as textures, once it's loaded.
pub struct GameArt {
    pub logo: TextureHandle,
    faces: Vec<TextureHandle>,
}

impl GameArt {
    pub fn face(&self, face: Face) -> egui::TextureId {
        self.faces[face as usize].id()
    }
}

struct Images {
    logo: ColorImage,
    faces: Vec<ColorImage>,
}

/// Where the art comes from: the PC game's folder (or its exe) and the GameCube disc image.
pub type Source = (Option<PathBuf>, Option<PathBuf>);

type Slot = (Source, Option<Arc<GameArt>>);

fn slot() -> egui::Id {
    egui::Id::unique("game-art")
}

pub fn get(ctx: &egui::Context) -> Option<Arc<GameArt>> {
    ctx.data(|d| d.get_temp::<Slot>(slot())).and_then(|s| s.1)
}

/// Loads the art in the background, once for each `source`.
pub fn update(ctx: &egui::Context, source: Source) {
    if ctx.data(|d| d.get_temp::<Slot>(slot())).is_some_and(|s| s.0 == source) {
        return;
    }
    // The art already up stays until the new copy's is ready.
    let shown = get(ctx);
    ctx.data_mut(|d| d.insert_temp::<Slot>(slot(), (source.clone(), shown)));
    let ctx = ctx.clone();
    std::thread::spawn(move || {
        let art = load(&source).map(|images| Arc::new(upload(&ctx, images)));
        ctx.data_mut(|d| {
            let current = d.get_temp::<Slot>(slot()).is_some_and(|s| s.0 == source);
            if current {
                d.insert_temp::<Slot>(slot(), (source, art));
            }
        });
        ctx.request_repaint();
    });
}

/// Has the next `update` read the art again, even from the same place: a disc or folder that
/// couldn't be read before may be complete now. Art already up stays until then.
pub fn reload(ctx: &egui::Context) {
    let shown = get(ctx);
    ctx.data_mut(|d| d.insert_temp::<Slot>(slot(), (Source::default(), shown)));
}

/// Loads the art before returning, for the page previews.
#[cfg(test)]
pub fn load_now(ctx: &egui::Context, source: Source) {
    let art = load(&source).map(|images| Arc::new(upload(ctx, images)));
    ctx.data_mut(|d| d.insert_temp::<Slot>(slot(), (source, art)));
}

fn upload(ctx: &egui::Context, images: Images) -> GameArt {
    let options = egui::TextureOptions {
        mipmap_mode: Some(egui::TextureFilter::Linear),
        ..egui::TextureOptions::LINEAR
    };
    GameArt {
        logo: ctx.load_texture("game-logo", images.logo, options),
        faces: images
            .faces
            .into_iter()
            .map(|face| ctx.load_texture("game-face", face, options))
            .collect(),
    }
}

/// The PC game's textures are the sharper ones, so they come first.
fn load((pc, disc): &Source) -> Option<Images> {
    pc.as_deref()
        .and_then(from_pc)
        .or_else(|| disc.as_deref().and_then(from_disc))
}

fn from_pc(game: &Path) -> Option<Images> {
    let root = if game.is_dir() { game } else { game.parent()? };
    let file = |path: &[&str]| {
        let path = path
            .iter()
            .try_fold(root.to_path_buf(), |dir, name| crate::pc::entry(&dir, name))?;
        std::fs::read(path).ok()
    };
    let things = file(&["lego_data", "Stuff", "things.nup"])?;
    let titles = file(&["lego_data", "Levels", "Titles", "titles.nup"])?;
    let portraits = dds_offsets(&things);
    Some(Images {
        logo: dxt3(&titles, *dds_offsets(&titles).first()?, LOGO)?,
        faces: FACES
            .iter()
            .map(|&(_, pc, _)| dxt3(&things, *portraits.get(pc)?, [PC_FACE; 2]))
            .collect::<Option<_>>()?,
    })
}

fn from_disc(disc: &Path) -> Option<Images> {
    // Only the game this launcher is for: any other disc has nothing at these paths.
    if crate::disc::read_id(disc)?.game != crate::disc::LSW1 {
        return None;
    }
    let disc = nod::Disc::new(disc).ok()?;
    let mut data = disc.open_partition_kind(nod::PartitionKind::Data).ok()?;
    let meta = data.meta().ok()?;
    let fst = meta.fst().ok()?;
    let mut file = |path: &str| {
        let (_, node) = fst.find(path)?;
        let mut bytes = Vec::new();
        data.open_file(node).ok()?.read_to_end(&mut bytes).ok()?;
        Some(bytes)
    };
    let things = file("/Stuff/things.csc")?;
    let titles = file("/Levels/Titles/titles.csc")?;
    Some(Images {
        logo: gx_texture(&titles, 0, LOGO)?,
        faces: FACES
            .iter()
            .map(|&(_, _, gc)| gx_texture(&things, gc, [GC_FACE; 2]))
            .collect::<Option<_>>()?,
    })
}

type Rgba = [u8; 4];

fn image(size: [usize; 2], pixels: &[Rgba]) -> ColorImage {
    ColorImage::from_rgba_unmultiplied(size, pixels.as_flattened())
}

fn rgb565(c: u16) -> Rgba {
    let part = |shift: u16, max: u16| ((c >> shift & max) as u32 * 255 / max as u32) as u8;
    [part(11, 31), part(5, 63), part(0, 31), 255]
}

/// `a` and `b` mixed in the ratio `x` to `y`.
fn mix(a: Rgba, b: Rgba, x: u32, y: u32) -> Rgba {
    std::array::from_fn(|i| ((a[i] as u32 * x + b[i] as u32 * y) / (x + y)) as u8)
}

/// Where each DDS texture inside one of the PC game's model files starts.
fn dds_offsets(file: &[u8]) -> Vec<usize> {
    const MAGIC: &[u8] = b"DDS \x7c\0\0\0";
    file.windows(MAGIC.len())
        .enumerate()
        .filter(|(_, bytes)| *bytes == MAGIC)
        .map(|(at, _)| at)
        .collect()
}

/// The largest level of the DXT3 texture at `at`, if it has this size.
fn dxt3(file: &[u8], at: usize, size: [usize; 2]) -> Option<ColorImage> {
    let [w, h] = size;
    let dds = file.get(at..)?;
    let word = |o: usize| Some(u32::from_le_bytes(dds.get(o..o + 4)?.try_into().ok()?));
    if word(12)? as usize != h || word(16)? as usize != w || dds.get(84..88)? != b"DXT3" {
        return None;
    }
    let blocks = dds.get(128..128 + w * h)?;
    let mut pixels = vec![[0; 4]; w * h];
    for (i, block) in blocks.as_chunks::<16>().0.iter().enumerate() {
        let (left, top) = (i % (w / 4) * 4, i / (w / 4) * 4);
        let alpha = u64::from_le_bytes(block[..8].try_into().ok()?);
        let a = rgb565(u16::from_le_bytes([block[8], block[9]]));
        let b = rgb565(u16::from_le_bytes([block[10], block[11]]));
        let colors = [a, b, mix(a, b, 2, 1), mix(a, b, 1, 2)];
        let picks = u32::from_le_bytes(block[12..].try_into().ok()?);
        for p in 0..16 {
            let mut color = colors[(picks >> (2 * p) & 3) as usize];
            color[3] = (alpha >> (4 * p) & 15) as u8 * 17;
            pixels[(top + p / 4) * w + left + p % 4] = color;
        }
    }
    Some(image(size, &pixels))
}

/// Texture `index` of one of the GameCube game's scene files, if it has this size: a TST0 section
/// lists them, 60 bytes each, with each one's data placed relative to its offset field.
fn gx_texture(file: &[u8], index: usize, size: [usize; 2]) -> Option<ColorImage> {
    const RGBA8: u16 = 6;
    const CMPR: u16 = 14;
    let [w, h] = size;
    let half = |o: usize| Some(u16::from_be_bytes(file.get(o..o + 2)?.try_into().ok()?));
    let word = |o: usize| Some(u32::from_be_bytes(file.get(o..o + 4)?.try_into().ok()?));
    let section = file.windows(4).position(|bytes| bytes == b"0TST")?;
    if index >= word(section + 8)? as usize {
        return None;
    }
    let entry = section + 16 + 60 * index;
    if half(entry)? as usize != w || half(entry + 2)? as usize != h {
        return None;
    }
    let start = (entry + 8).checked_add(word(entry + 8)? as usize)?;
    let data = file.get(start..)?;
    let mut pixels = vec![[0; 4]; w * h];
    match half(entry + 4)? {
        RGBA8 => {
            // 4x4 tiles: the sixteen alpha and red pairs, then the green and blue ones.
            for (i, tile) in data.get(..w * h * 4)?.as_chunks::<64>().0.iter().enumerate() {
                let (left, top) = (i % (w / 4) * 4, i / (w / 4) * 4);
                for p in 0..16 {
                    pixels[(top + p / 4) * w + left + p % 4] =
                        [tile[2 * p + 1], tile[32 + 2 * p], tile[33 + 2 * p], tile[2 * p]];
                }
            }
        }
        CMPR => {
            // 8x8 tiles of four DXT1 blocks.
            for (i, block) in data.get(..w * h / 2)?.as_chunks::<8>().0.iter().enumerate() {
                let (tile, part) = (i / 4, i % 4);
                let left = tile % (w / 8) * 8 + part % 2 * 4;
                let top = tile / (w / 8) * 8 + part / 2 * 4;
                let (ca, cb) = (
                    u16::from_be_bytes([block[0], block[1]]),
                    u16::from_be_bytes([block[2], block[3]]),
                );
                let (a, b) = (rgb565(ca), rgb565(cb));
                let colors = if ca > cb {
                    [a, b, mix(a, b, 2, 1), mix(a, b, 1, 2)]
                } else {
                    [a, b, mix(a, b, 1, 1), [0; 4]]
                };
                let picks = u32::from_be_bytes(block[4..].try_into().ok()?);
                for p in 0..16 {
                    pixels[(top + p / 4) * w + left + p % 4] =
                        colors[(picks >> (30 - 2 * p) & 3) as usize];
                }
            }
        }
        _ => return None,
    }
    Some(image(size, &pixels))
}

#[cfg(test)]
mod tests {
    use super::*;
    use eframe::egui::Color32;

    #[test]
    fn picking_the_same_copy_again_reads_it_again() {
        let ctx = egui::Context::default();
        let source: Source = (None, Some("missing.iso".into()));
        let seen = || ctx.data(|d| d.get_temp::<Slot>(slot())).unwrap().0;
        update(&ctx, source.clone());
        assert!(seen() == source);
        reload(&ctx);
        assert!(seen() != source);
        update(&ctx, source.clone());
        assert!(seen() == source);
    }

    #[test]
    fn faces_are_in_order() {
        for (i, (face, _, _)) in FACES.iter().enumerate() {
            assert_eq!(*face as usize, i);
        }
    }

    #[test]
    fn reads_a_dxt3_texture() {
        let mut file = vec![7; 5];
        let mut dds = vec![0; 128];
        dds[..8].copy_from_slice(b"DDS \x7c\0\0\0");
        dds[12] = 4;
        dds[16] = 4;
        dds[84..88].copy_from_slice(b"DXT3");
        // Opaque red, but for a clear first pixel and a blue last one.
        dds.extend([0xf0, 255, 255, 255, 255, 255, 255, 255]);
        dds.extend([0x00, 0xf8, 0x1f, 0x00, 0, 0, 0, 0x40]);
        file.extend(dds);
        assert_eq!(dds_offsets(&file), [5]);
        let image = dxt3(&file, 5, [4, 4]).unwrap();
        assert_eq!(image.pixels()[0], Color32::TRANSPARENT);
        assert_eq!(image.pixels()[1], Color32::RED);
        assert_eq!(image.pixels()[15], Color32::BLUE);
        // The wrong size, and a file cut short.
        assert!(dxt3(&file, 5, [8, 4]).is_none());
        assert!(dxt3(&file[..140], 5, [4, 4]).is_none());
    }

    #[test]
    fn reads_gamecube_textures() {
        let scene = |w: u16, h: u16, format: u16, data: &[u8]| {
            let mut file = b"junk0TST".to_vec();
            file.extend([0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0]);
            for v in [w, h, format, 1] {
                file.extend(v.to_be_bytes());
            }
            file.extend(52u32.to_be_bytes());
            file.extend([0; 48]);
            file.extend(data);
            file
        };
        // Red on the left block, clear on the one beside it.
        let mut data = vec![0xf8, 0, 0, 0, 0, 0, 0, 0];
        data.extend([0, 0, 0, 0, 255, 255, 255, 255]);
        data.extend([0; 16]);
        let file = scene(8, 8, 14, &data);
        let image = gx_texture(&file, 0, [8, 8]).unwrap();
        assert_eq!(image.pixels()[0], Color32::RED);
        assert_eq!(image.pixels()[4], Color32::TRANSPARENT);
        assert!(gx_texture(&file, 1, [8, 8]).is_none());
        assert!(gx_texture(&file[..file.len() - 1], 0, [8, 8]).is_none());

        let data = [[255, 1].repeat(16), [2, 3].repeat(16)].concat();
        let image = gx_texture(&scene(4, 4, 6, &data), 0, [4, 4]).unwrap();
        assert_eq!(image.pixels()[15], Color32::from_rgb(1, 2, 3));
    }

    /// `PODRACE_ART_PC` and `PODRACE_ART_DISC` name real copies of the game to read.
    #[test]
    #[ignore]
    fn reads_the_real_games() {
        let path = |name| std::env::var_os(name).map(PathBuf::from);
        for (name, source) in [
            ("pc", (path("PODRACE_ART_PC"), None)),
            ("disc", (None, path("PODRACE_ART_DISC"))),
        ] {
            if source != (None, None) {
                let started = std::time::Instant::now();
                assert!(load(&source).is_some(), "{name}: {source:?}");
                eprintln!("{name}: {:?}", started.elapsed());
            }
        }
    }
}
