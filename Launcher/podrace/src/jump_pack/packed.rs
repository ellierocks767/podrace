// SPDX-License-Identifier: GPL-2.0-or-later
//! The packed file of moments: pc/replay-packed.h says what is in it, and reads it for the game.

use std::fs::File;
use std::io::{self, Read, Seek, SeekFrom, Write};
use std::path::Path;

use super::blocks::{bad, hash, long, read_at, restore, word, PAGE, ROWS};
use super::game_files::{GameFile, Run, BLOCK};
use super::old::{HEADER, MAGIC, PICTURE, UNIT, WORDS};

const VERSION: u32 = 9;
/// Pages that are packed together.
pub const PAGES: usize = 64;
/// Every so many moments, a step has all that changed since a page was a whole one.
pub const KEY: usize = 32;
/// More than this takes several times as long, for a hundredth.
const LEVEL: i32 = 9;
/// The widest picture that the game has room for.
pub const WIDEST: usize = 2048;
const COUNTS: usize = 10;
const MOST_DIRECTORY: usize = 1 << 28;

/// What a page has become.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum What {
    Zero,
    Changed,
    Whole(u32),
}

pub struct Pack {
    at: u32,
    size: u32,
    pub pages: u32,
    pub step: bool,
    pub runs: u32,
    hash: u64,
}

#[derive(Clone)]
pub struct Packing {
    pub key: u64,
    pub hash: u64,
    pub size: u32,
    pub about: [u32; 5],
    at: u32,
    packed: u32,
    row: u32,
    pub runs: u32,
}

/// All but the packs. `runs` has those of each pack and then those of each content.
#[derive(Default)]
pub struct Directory {
    pub files: Vec<GameFile>,
    pub packs: Vec<Pack>,
    pub wholes: Vec<u64>,
    pub contents: Vec<Packing>,
    pub runs: Vec<Run>,
    /// For each moment.
    pub states: Vec<Vec<u32>>,
    pub changes: Vec<Vec<(u32, What)>>,
    /// Contents count from 1, and a picture that is left out has none.
    pub assets: Vec<Vec<(u32, u32)>>,
    pub pictures: Vec<Vec<(u32, u32)>>,
}

impl Directory {
    fn keep_used_files(&mut self) {
        let mut number = vec![None; self.files.len()];
        let mut used = Vec::new();
        for run in &mut self.runs {
            run.file = *number[run.file as usize].get_or_insert_with(|| {
                used.push(self.files[run.file as usize].clone());
                used.len() as u32 - 1
            });
        }
        self.files = used;
    }

    fn write(&self) -> Vec<u8> {
        let mut words: Vec<u32> = Vec::new();
        let names: Vec<u8> = self.files.iter().flat_map(|file| file.name.bytes().chain([0])).collect();
        let sum = |lists: &[Vec<(u32, u32)>]| lists.iter().map(Vec::len).sum::<usize>();
        let changes = self.changes.iter().map(Vec::len).sum();
        let counts = [
            self.files.len(), names.len(), self.packs.len(), self.wholes.len(), self.runs.len(), self.contents.len(),
            self.states.len(), changes, sum(&self.assets), sum(&self.pictures),
        ];
        words.extend(counts.map(|count| count as u32));
        words.extend(self.files.iter().map(|file| file.name.len() as u32 + 1));
        words.extend(self.files.iter().map(|file| file.size));
        words.extend(self.files.iter().map(|file| file.time as u32));
        words.extend(self.files.iter().map(|file| (file.time >> 32) as u32));
        words.extend(names.chunks(4).map(|part| {
            let mut four = [0; 4];
            four[..part.len()].copy_from_slice(part);
            u32::from_le_bytes(four)
        }));
        let packs: [fn(&Pack) -> u32; 7] =
            [|p| p.at, |p| p.size, |p| p.pages, |p| p.step.into(), |p| p.runs, |p| p.hash as u32, |p| (p.hash >> 32) as u32];
        packs.iter().for_each(|column| words.extend(self.packs.iter().map(column)));
        words.extend(self.wholes.iter().map(|hash| *hash as u32));
        words.extend(self.wholes.iter().map(|hash| (*hash >> 32) as u32));
        let contents: [fn(&Packing) -> u32; 14] = [
            |c| c.key as u32, |c| (c.key >> 32) as u32, |c| c.hash as u32, |c| (c.hash >> 32) as u32, |c| c.size,
            |c| c.about[0], |c| c.about[1], |c| c.about[2], |c| c.about[3], |c| c.about[4],
            |c| c.at, |c| c.packed, |c| c.row, |c| c.runs,
        ];
        contents.iter().for_each(|column| words.extend(self.contents.iter().map(column)));
        let mut runs = [const { Vec::new() }; 4];
        let (mut file, mut offset, mut next) = (0, 0, 0);
        for count in self.packs.iter().map(|p| p.runs).chain(self.contents.iter().map(|c| c.runs)) {
            let mut before = 0;
            for run in &self.runs[next..next + count as usize] {
                runs[0].push(run.start - before);
                runs[1].push(run.length);
                runs[2].push(run.file.wrapping_sub(file));
                runs[3].push(run.offset.wrapping_sub(offset));
                before = run.start + run.length;
                file = run.file;
                offset = run.offset.wrapping_add(run.length.wrapping_mul(BLOCK as u32));
            }
            next += count as usize;
        }
        runs.iter().for_each(|column| words.extend(column));
        for at in 0..WORDS {
            let mut last = 0;
            words.extend(self.states.iter().map(|state| state[at] ^ std::mem::replace(&mut last, state[at])));
        }
        words.extend(self.changes.iter().map(|list| list.len() as u32));
        words.extend(self.assets.iter().chain(&self.pictures).map(|list| list.len() as u32));
        words.extend(self.changes.iter().flatten().map(|(page, _)| *page));
        let mut whole = 0;
        words.extend(self.changes.iter().flatten().map(|(_, what)| match what {
            What::Zero => 0,
            What::Changed => 1,
            What::Whole(which) if *which == whole => {
                whole += 1;
                2
            }
            What::Whole(which) => 2 + whole - which,
        }));
        for lists in [&self.assets, &self.pictures] {
            words.extend(lists.iter().flatten().map(|(what, _)| *what));
            // The pictures count on from the contents.
            let numbers = lists.iter().flatten().map(|(_, at)| if at & PICTURE == 0 { *at } else { self.contents.len() as u32 + 1 + (at ^ PICTURE) });
            let mut last = 0;
            words.extend(numbers.map(|number| number.wrapping_sub(std::mem::replace(&mut last, number))));
        }
        words.iter().flat_map(|word| word.to_le_bytes()).collect()
    }

    fn files(words: &mut Words) -> io::Result<([u32; COUNTS], Vec<GameFile>)> {
        let counts: [u32; COUNTS] = words.take(COUNTS)?.try_into().unwrap();
        let count = counts[0] as usize;
        let (lengths, sizes, low, high) = (words.take(count)?, words.take(count)?, words.take(count)?, words.take(count)?);
        let names = words.bytes((counts[1] as usize).next_multiple_of(4))?;
        let mut names = names.split(|byte| *byte == 0);
        let mut files = Vec::new();
        for i in 0..count {
            let name = names.next().and_then(|name| std::str::from_utf8(name).ok()).filter(|name| name.len() + 1 == lengths[i] as usize);
            let name = name.ok_or(bad("a game file has no name"))?.to_owned();
            files.push(GameFile { name, size: sizes[i], time: u64::from(low[i]) | u64::from(high[i]) << 32 });
        }
        Ok((counts, files))
    }

    fn read(bytes: &[u8]) -> io::Result<Self> {
        let mut words = Words(bytes);
        let (counts, files) = Self::files(&mut words)?;
        let [_, _, packs, wholes, runs, contents, moments, changes, assets, pictures] = counts.map(|count| count as usize);
        let wide = |low: u32, high: u32| u64::from(low) | u64::from(high) << 32;
        let p = words.columns::<7>(packs)?;
        let packs = (0..packs).map(|i| Pack {
            at: p[0][i], size: p[1][i], pages: p[2][i], step: p[3][i] != 0, runs: p[4][i], hash: wide(p[5][i], p[6][i]),
        });
        let packs: Vec<_> = packs.collect();
        let w = words.columns::<2>(wholes)?;
        let wholes = (0..wholes).map(|i| wide(w[0][i], w[1][i])).collect();
        let c = words.columns::<14>(contents)?;
        let contents = (0..contents).map(|i| Packing {
            key: wide(c[0][i], c[1][i]), hash: wide(c[2][i], c[3][i]), size: c[4][i], about: std::array::from_fn(|n| c[5 + n][i]),
            at: c[10][i], packed: c[11][i], row: c[12][i], runs: c[13][i],
        });
        let contents: Vec<_> = contents.collect();
        let all_contents = contents.len() as u32;
        let r = words.columns::<4>(runs)?;
        let (mut at, mut file, mut offset, mut all) = (0, 0u32, 0u32, Vec::new());
        for count in packs.iter().map(|p| p.runs).chain(contents.iter().map(|c| c.runs)) {
            let mut before = 0;
            for _ in 0..count {
                let get = |column: usize| r[column].get(at).copied().ok_or(bad("a run is missing"));
                file = file.wrapping_add(get(2)?);
                let run = Run { start: before + get(0)?, length: get(1)?, file, offset: offset.wrapping_add(get(3)?) };
                before = run.start + run.length;
                offset = run.offset.wrapping_add(run.length.wrapping_mul(BLOCK as u32));
                all.push(run);
                at += 1;
            }
        }
        let mut states = vec![Vec::with_capacity(WORDS); moments];
        for _ in 0..WORDS {
            let mut last = 0;
            for (state, word) in states.iter_mut().zip(words.take(moments)?) {
                last ^= word;
                state.push(last);
            }
        }
        let counts = words.columns::<3>(moments)?;
        let split = |counts: &[u32], all: Vec<(u32, u32)>| -> io::Result<Vec<Vec<(u32, u32)>>> {
            let mut rest = &all[..];
            let lists: Option<_> = counts.iter().map(|count| Some(rest.split_off(..*count as usize)?.to_vec())).collect();
            lists.filter(|_| rest.is_empty()).ok_or(bad("a list is cut off"))
        };
        let mut pairs = |count: usize| -> io::Result<Vec<(u32, u32)>> {
            Ok(words.take(count)?.into_iter().zip(words.take(count)?).collect())
        };
        let mut whole = 0;
        let changes = split(&counts[0], pairs(changes)?)?.into_iter().map(|list| {
            list.into_iter().map(|(page, what)| {
                (page, match what {
                    0 => What::Zero,
                    1 => What::Changed,
                    2 => {
                        whole += 1;
                        What::Whole(whole - 1)
                    }
                    back => What::Whole((whole + 2).wrapping_sub(back)),
                })
            }).collect()
        }).collect();
        let mut numbers = |count: usize| -> io::Result<Vec<(u32, u32)>> {
            let mut last = 0u32;
            Ok(pairs(count)?.into_iter().map(|(what, more)| {
                last = last.wrapping_add(more);
                (what, last.checked_sub(all_contents + 1).map_or(last, |picture| PICTURE | picture))
            }).collect())
        };
        let assets = split(&counts[1], numbers(assets)?)?;
        let pictures = split(&counts[2], numbers(pictures)?)?;
        Ok(Self { files, packs, wholes, contents, runs: all, states, changes, assets, pictures })
    }
}

/// 32-bit ones, from its start on.
struct Words<'a>(&'a [u8]);

impl Words<'_> {
    fn bytes(&mut self, count: usize) -> io::Result<Vec<u8>> {
        let (now, rest) = self.0.split_at_checked(count).ok_or(bad("the directory is cut off"))?;
        self.0 = rest;
        Ok(now.to_vec())
    }

    fn take(&mut self, count: usize) -> io::Result<Vec<u32>> {
        Ok(self.bytes(count * 4)?.chunks_exact(4).map(|four| word(four, 0)).collect())
    }

    fn columns<const N: usize>(&mut self, count: usize) -> io::Result<Vec<Vec<u32>>> {
        (0..N).map(|_| self.take(count)).collect()
    }
}

pub struct Writer {
    file: io::BufWriter<File>,
    at: u64,
    packer: zstd::bulk::Compressor<'static>,
    pub directory: Directory,
    content_runs: Vec<Run>,
}

impl Writer {
    pub fn new(file: File) -> io::Result<Self> {
        let mut file = io::BufWriter::with_capacity(1 << 20, file);
        file.write_all(&[0; HEADER])?;
        let packer = zstd::bulk::Compressor::new(LEVEL)?;
        Ok(Self { file, at: HEADER as u64, packer, directory: Directory::default(), content_runs: Vec::new() })
    }

    /// Returns where it is, in units.
    fn put(&mut self, bytes: &[u8]) -> io::Result<u32> {
        let at = u32::try_from(self.at / UNIT as u64).ok().filter(|at| *at < 1 << 28).ok_or(bad("there is too much"))?;
        self.file.write_all(bytes)?;
        let fill = bytes.len().next_multiple_of(UNIT) - bytes.len();
        self.file.write_all(&[0; UNIT][..fill])?;
        self.at += (bytes.len() + fill) as u64;
        Ok(at)
    }

    /// Whole pages, without what `runs` have, or those of a step.
    pub fn pack(&mut self, pages: &[u8], step: bool, runs: Vec<Run>) -> io::Result<()> {
        let packed = self.packer.compress(pages)?;
        let at = self.put(&packed)?;
        self.directory.packs.push(Pack {
            at,
            size: packed.len() as u32,
            pages: (pages.len() / PAGE) as u32,
            step,
            runs: runs.len() as u32,
            hash: hash(&packed),
        });
        self.directory.runs.extend(runs);
        Ok(())
    }

    pub fn compress(&mut self, bytes: &[u8]) -> io::Result<Vec<u8>> {
        self.packer.compress(bytes)
    }

    /// Returns its number, which counts from 1. `row`: of a picture that was predicted, or 0.
    pub fn content(&mut self, about: &super::old::Content, packed: &[u8], row: usize, runs: Vec<Run>) -> io::Result<u32> {
        let at = self.put(packed)?;
        self.directory.contents.push(Packing {
            key: about.key,
            hash: about.hash,
            size: about.data.len() as u32,
            about: about.about,
            at,
            packed: packed.len() as u32,
            row: row as u32,
            runs: runs.len() as u32,
        });
        self.content_runs.extend(runs);
        Ok(self.directory.contents.len() as u32)
    }

    /// `header`: the other kind's, for the same game.
    pub fn finish(mut self, mut header: [u8; HEADER]) -> io::Result<File> {
        self.directory.runs.append(&mut self.content_runs);
        self.directory.keep_used_files();
        let directory = self.directory.write();
        // It goes back a long way for what is alike, and there is only one of it.
        self.packer.set_compression_level(12)?;
        let packed = self.packer.compress(&directory)?;
        let at = self.put(&packed)?;
        let end = (self.at / UNIT as u64) as u32;
        let sum = hash(&packed);
        let words = [VERSION, end, 1, at, packed.len() as u32, directory.len() as u32, sum as u32, (sum >> 32) as u32];
        for (place, word) in [8, 32, 36, 40, 44, 48, 52, 56].into_iter().zip(words) {
            header[place..place + 4].copy_from_slice(&word.to_le_bytes());
        }
        self.file.flush()?;
        let mut file = self.file.into_inner().map_err(|e| e.into_error())?;
        file.seek(SeekFrom::Start(0))?;
        file.write_all(&header)?;
        Ok(file)
    }
}

/// One that is there, for a look at all of it.
pub struct Packed {
    file: File,
    pub header: [u8; HEADER],
    pub directory: Directory,
    unpacker: zstd::bulk::Decompressor<'static>,
}

fn header(file: &File) -> io::Result<[u8; HEADER]> {
    let mut header = [0; HEADER];
    read_at(file, &mut header, 0)?;
    let whole = header.starts_with(MAGIC) && word(&header, 8) == VERSION && word(&header, 36) != 0;
    if !whole || file.metadata()?.len() != u64::from(word(&header, 32)) * UNIT as u64 {
        return Err(bad("it isn't a complete packed file"));
    }
    Ok(header)
}

fn directory(file: &File, header: &[u8]) -> io::Result<Vec<u8>> {
    let (at, size) = (u64::from(word(header, 40)) * UNIT as u64, word(header, 44) as usize);
    if size > MOST_DIRECTORY || at + size as u64 > file.metadata()?.len() {
        return Err(bad("its directory is damaged"));
    }
    let mut packed = vec![0; size];
    read_at(file, &mut packed, at)?;
    if hash(&packed) != long(header, 52) {
        return Err(bad("its directory is damaged"));
    }
    Ok(packed)
}

/// The game files that a packed file refers to.
pub fn game_files(path: &Path) -> io::Result<Vec<GameFile>> {
    let file = File::open(path)?;
    let packed = directory(&file, &header(&file)?)?;
    let mut read = zstd::stream::read::Decoder::new(&packed[..])?;
    let mut bytes = vec![0; COUNTS * 4];
    read.read_exact(&mut bytes)?;
    let more = word(&bytes, 0) as u64 * 16 + u64::from(word(&bytes, 4)).next_multiple_of(4);
    (&mut read).take(more.min(MOST_DIRECTORY as u64)).read_to_end(&mut bytes)?;
    Ok(Directory::files(&mut Words(&bytes))?.1)
}

impl Packed {
    pub fn open(path: &Path) -> io::Result<Self> {
        let file = File::open(path)?;
        let header = header(&file)?;
        let mut unpacker = zstd::bulk::Decompressor::new()?;
        let size = word(&header, 48) as usize;
        let all = unpacker.decompress(&directory(&file, &header)?, size.min(MOST_DIRECTORY))?;
        Ok(Self { file, header, directory: Directory::read(&all)?, unpacker })
    }

    fn bytes(&self, at: u32, size: u32) -> io::Result<Vec<u8>> {
        let mut bytes = vec![0; (size as usize).min(MOST_DIRECTORY)];
        read_at(&self.file, &mut bytes, u64::from(at) * UNIT as u64)?;
        Ok(bytes)
    }

    pub fn pack(&mut self, which: usize) -> io::Result<Vec<u8>> {
        let pack = &self.directory.packs[which];
        let size = pack.pages as usize * PAGE;
        let bytes = self.bytes(pack.at, pack.size)?;
        if hash(&bytes) != pack.hash {
            return Err(bad("a pack is damaged"));
        }
        self.unpacker.decompress(&bytes, size).ok().filter(|pages| pages.len() == size).ok_or(bad("a pack is damaged"))
    }

    /// Without what its runs have.
    pub fn content(&mut self, which: usize) -> io::Result<Vec<u8>> {
        let Packing { at, packed, size, row, .. } = self.directory.contents[which];
        let bytes = self.bytes(at, packed)?;
        let (size, row) = (size as usize, row as usize);
        if row == 0 {
            return self.unpacker.decompress(&bytes, size);
        }
        let (mut out, mut from) = (Vec::with_capacity(size), &bytes[..]);
        while out.len() < size {
            let length = zstd::zstd_safe::find_frame_compressed_size(from).map_err(|_| bad("a picture is damaged"))?;
            let strip = self.unpacker.decompress(&from[..length], (size - out.len()).min(row * ROWS))?;
            out.extend(restore(&strip, row));
            from = &from[length..];
        }
        Ok(out)
    }
}
