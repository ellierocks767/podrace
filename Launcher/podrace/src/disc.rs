//! Reads a GameCube disc image's game ID and revision without decompressing it: plain ISO/GCM,
//! CISO, and WIA/RVZ (which keep a copy of the disc header uncompressed).

use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::Path;

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DiscId {
    pub game: String,
    pub revision: u8,
}

pub const LSW1: &str = "GL5E4F";

fn read_at(file: &mut File, offset: u64, out: &mut [u8]) -> std::io::Result<()> {
    file.seek(SeekFrom::Start(offset))?;
    file.read_exact(out)
}

fn parse_header(header: &[u8; 8]) -> Option<DiscId> {
    let game = &header[..6];
    if !game.iter().all(|b| b.is_ascii_alphanumeric()) {
        return None;
    }
    Some(DiscId {
        game: String::from_utf8_lossy(game).into_owned(),
        revision: header[7],
    })
}

/// The disc's ID, or None when the file isn't a disc image this can read (GCZ, NFS, ...).
pub fn read_id(path: &Path) -> Option<DiscId> {
    let mut file = File::open(path).ok()?;
    let mut magic = [0u8; 4];
    read_at(&mut file, 0, &mut magic).ok()?;
    let header_offset = match &magic {
        b"WIA\x01" | b"RVZ\x01" => 0x58,
        b"CISO" => 0x8000,
        _ => 0,
    };
    let mut header = [0u8; 8];
    read_at(&mut file, header_offset, &mut header).ok()?;
    parse_header(&header)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn header() {
        let id = parse_header(b"GL5E4F\x00\x00").unwrap();
        assert_eq!(
            id,
            DiscId {
                game: LSW1.into(),
                revision: 0
            }
        );
        assert!(parse_header(&[0; 8]).is_none());
    }
}
