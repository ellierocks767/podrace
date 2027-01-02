// SPDX-License-Identifier: GPL-2.0-or-later
//! Packs the file of moments that lets a PC replay go anywhere at once (pc/replay-cache.c). The hidden game writes it
//! in a hurry. Once it's done, this makes one of an eighth of the size from it, which the game reads as quickly
//! (pc/replay-packed.h). What the game's own files have is only referred to, pages are kept as how they differ from the
//! moment before, and the rest is packed better and more of it together.
//!
//! It runs in a process of its own, `podrace --pack-jumps`, which only takes what time and memory nothing else needs.

mod blocks;
mod game_files;
mod old;
mod packed;
#[cfg(test)]
pub mod tests;

use std::collections::{HashMap, VecDeque};
use std::fs::{self, File};
use std::io::{self, Read};
use std::path::{Path, PathBuf};
use std::process::{ChildStdin, Command, Stdio};
use std::sync::{Arc, OnceLock};

use blocks::{bad, predict, xor, PAGE, ROWS};
use game_files::{GameFiles, Index, Noted, Run};
use old::{Blob, Content, Moment, Old, Page, PICTURE, PLACES, ZERO};
use packed::{Packed, What, Writer, KEY, PAGES, WIDEST};

use crate::update;

const ARGUMENT: &str = "--pack-jumps";
pub const EXTENSION: &str = "packed";
/// How the name of one begins until it's done.
const PACKING: &str = ".packing-";

/// Where the packed one of this file of moments is.
pub fn packed_path(moments: &Path) -> PathBuf {
    moments.with_extension(EXTENSION)
}

/// Whether there is a packed one that fits the game in this folder. One that doesn't goes, as nothing would ever make
/// it fit again.
pub fn ready(moments: &Path, game: &Path) -> bool {
    let path = packed_path(moments);
    let fits = match packed::game_files(&path) {
        Ok(files) => files.iter().all(|file| file.unchanged(game)),
        // There is none, or something else has it for now.
        Err(e) if e.raw_os_error().is_some() => return false,
        Err(_) => false,
    };
    // The game's drive may only be away.
    if !fits && game.exists() {
        let _ = fs::remove_file(path);
    }
    fits
}

/// Whether this is a whole file of moments that can be packed.
pub fn packable(moments: &Path) -> bool {
    Old::open(moments).is_ok()
}

/// Removes what one that was killed has left in this folder.
pub fn clean(folder: &Path) {
    remove(folder, PACKING);
}

fn remove(folder: &Path, prefix: &str) {
    for entry in fs::read_dir(folder).into_iter().flatten().filter_map(Result::ok) {
        if entry.file_name().to_string_lossy().starts_with(prefix) {
            let _ = fs::remove_file(entry.path());
        }
    }
}

/// How this process begins the name of its own.
fn own() -> String {
    format!("{PACKING}{}-", std::process::id())
}

/// One that is being packed.
pub struct Work {
    pub moments: PathBuf,
    /// It stops when this goes.
    _stop: ChildStdin,
    ended: Arc<OnceLock<Result<(), String>>>,
}

impl Work {
    /// `wake` is called once it's done.
    pub fn start(moments: &Path, game: &Path, wake: Arc<dyn Fn() + Send + Sync>) -> io::Result<Self> {
        let mut command = Command::new(std::env::current_exe()?);
        #[cfg(not(test))]
        command.arg(ARGUMENT).arg(game).arg(moments);
        #[cfg(test)]
        command.args(tests::CHILD).env("PODRACE_TEST_PACK_GAME", game).env("PODRACE_TEST_PACK", moments);
        command.stdin(Stdio::piped()).stdout(Stdio::null()).stderr(Stdio::piped());
        #[cfg(windows)]
        {
            use std::os::windows::process::CommandExt;
            use windows_sys::Win32::System::Threading::{CREATE_NO_WINDOW, IDLE_PRIORITY_CLASS};
            command.creation_flags(CREATE_NO_WINDOW | IDLE_PRIORITY_CLASS);
        }
        let mut child = command.spawn()?;
        let stop = child.stdin.take().ok_or(io::ErrorKind::BrokenPipe)?;
        let ended = Arc::new(OnceLock::new());
        let result = ended.clone();
        std::thread::spawn(move || {
            let done = child.wait_with_output().map_err(|e| e.to_string()).and_then(|out| {
                let why = String::from_utf8_lossy(&out.stderr).trim().to_owned();
                out.status.success().then_some(()).ok_or(if why.is_empty() { out.status.to_string() } else { why })
            });
            let _ = result.set(done);
            wake();
        });
        Ok(Self { moments: moments.into(), _stop: stop, ended })
    }

    /// None while it's at work.
    pub fn done(&self) -> Option<&Result<(), String>> {
        self.ended.get()
    }
}

/// `podrace --pack-jumps GAME MOMENTS`, which ends when its input does. Returns whether it was asked for, and worked.
pub fn main() -> Option<bool> {
    let mut args = std::env::args_os().skip(1);
    if args.next()? != ARGUMENT {
        return None;
    }
    Some(run(&PathBuf::from(args.next()?), &PathBuf::from(args.next()?)))
}

fn run(game: &Path, moments: &Path) -> bool {
    #[cfg(unix)]
    unsafe {
        libc::setpriority(libc::PRIO_PROCESS, 0, 19);
    }
    // Then the launcher has closed, or the computer is needed for something else.
    let folder = folder(moments).to_owned();
    std::thread::spawn(move || {
        let _ = io::stdin().read(&mut [0]);
        remove(&folder, &own());
        std::process::exit(1);
    });
    let began = std::time::Instant::now();
    let packed = pack(moments, game);
    match &packed {
        Ok((before, after)) => println!("packed {before} bytes to {after} in {:.1} s", began.elapsed().as_secs_f64()),
        Err(e) => eprintln!("{e}"),
    }
    packed.is_ok()
}

fn folder(moments: &Path) -> &Path {
    moments.parent().unwrap_or(Path::new("."))
}

/// Makes the packed one beside it, and looks at all of that. The caller removes the other. Returns how large they are.
pub fn pack(moments: &Path, game: &Path) -> io::Result<(u64, u64)> {
    let mut old = Old::to_pack(moments)?;
    let mut noted = Noted::new();
    each(&mut old, |data| {
        noted.note(data);
        Ok(())
    })?;
    let index = Index::new(GameFiles::list(game), &noted);
    drop(noted);
    let folder = folder(moments);
    let new = |path: &Path| File::options().read(true).write(true).create_new(true).open(path);
    let (file, part) = tempfile::Builder::new().prefix(&own()).suffix(".part").make_in(folder, new)?.into_parts();
    let mut runs = Vec::new();
    each(&mut old, |data| {
        runs.push(index.find(data)?);
        Ok(())
    })?;
    game_files::keep_together(&mut runs);
    old.rewind();
    let file = write(&mut old, &index.game, runs.into(), file)?;
    file.sync_all()?;
    // The moments were kept then, which is what goes first when there are too many.
    file.set_modified(fs::metadata(moments)?.modified()?)?;
    let size = file.metadata()?.len();
    drop((file, index)); // Windows renames no open file.
    if size >= old.len() {
        return Err(bad("it got no smaller"));
    }
    old.rewind();
    check(&mut old, &part, game)?;
    update::rename(&part, &packed_path(moments))?;
    update::sync_folder(folder);
    Ok((old.len(), size))
}

/// Pictures of the screen are in no file, and their bytes are 32-bit pixels in one level.
fn screen(content: &Content) -> bool {
    const FORMATS: [u32; 2] = [21, 22]; // With alpha and without.
    content.about[0] & 0xff == 0 && content.about[0] >> 16 == 1 && FORMATS.contains(&content.about[3])
}

/// A square, or a screen of 4:3.
fn rows(size: usize) -> impl Iterator<Item = usize> {
    let pixels = size / 4;
    let square = pixels.isqrt();
    let wide = (pixels * 4 / 3).isqrt();
    let fits = move |width: &usize| *width >= 16 && *width * 4 <= WIDEST && size % (width * 4) == 0;
    [square, wide].into_iter().filter(fits).map(|width| width * 4)
}

fn places(moment: &Moment) -> impl Iterator<Item = u32> + '_ {
    let listed = moment.assets.iter().chain(&moment.pictures).map(|(_, at)| *at);
    listed.chain(PLACES.iter().map(|place| moment.state[*place])).filter(|at| *at != 0)
}

/// Everything that the game's files can have, each part once, in the order that `write` comes to it.
fn each(old: &mut Old, mut of: impl FnMut(&[u8]) -> io::Result<()>) -> io::Result<()> {
    let mut seen = old.left_out.clone();
    let mut pages = Vec::new();
    old.rewind();
    while let Some(moment) = old.moment()? {
        for (_, at) in &moment.pages {
            if *at != ZERO && seen.insert(*at) {
                let blob = old.blob(*at)?;
                if !blob.changed {
                    pages.extend_from_slice(&blob.page[..]);
                }
            }
        }
        pages.chunks(PAGES * PAGE).try_for_each(&mut of)?;
        pages.clear();
        for at in places(&moment).filter(|at| seen.insert(*at)) {
            let content = old.content(at)?;
            if !screen(&content) {
                of(&content.data)?;
            }
        }
    }
    Ok(())
}

/// What each of the game's pages is at a moment.
struct Pages {
    now: Vec<Option<Box<Page>>>,
    /// The last whole one it was, or ZERO, and whether it has changed since.
    whole: Vec<(u32, bool)>,
}

impl Pages {
    fn new(count: u32) -> Self {
        Self { now: vec![None; count as usize], whole: vec![(ZERO, false); count as usize] }
    }

    /// Returns what it was.
    fn set(&mut self, page: u32, at: u32, blob: Option<&Blob>) -> Option<Box<Page>> {
        let page = page as usize;
        if blob.is_some_and(|blob| blob.changed) {
            self.whole[page].1 = true;
        } else {
            self.whole[page] = (at, false);
        }
        std::mem::replace(&mut self.now[page], blob.map(|blob| blob.page.clone()))
    }

    /// Those that aren't a whole one, each with the one it was last.
    fn changed(&self) -> impl Iterator<Item = (usize, u32)> + '_ {
        self.whole.iter().enumerate().filter(|(_, (_, changed))| *changed).map(|(page, (at, _))| (page, *at))
    }
}

/// `runs`: what the game's files have of each part, in the order of `each`.
fn write(old: &mut Old, game: &GameFiles, mut runs: VecDeque<Vec<Run>>, file: File) -> io::Result<File> {
    let mut writer = Writer::new(file)?;
    writer.directory.files.clone_from(&game.files);
    let mut pages = Pages::new(old.pages);
    let (mut wholes, mut contents) = (HashMap::new(), HashMap::new());
    let mut batch = Vec::with_capacity(PAGES * PAGE);
    // Of the pictures with each place, the last one's step and number. The game can freeze the same at several steps.
    let mut latest: HashMap<u32, (u32, u32)> = HashMap::new();
    let (left_out, mut frozen) = (old.left_out.clone(), 0);
    while let Some(moment) = old.moment()? {
        let key = writer.directory.states.len() % KEY == 0;
        let (mut changes, mut step) = (Vec::with_capacity(moment.pages.len()), Vec::new());
        for &(page, at) in &moment.pages {
            let blob = if at == ZERO { None } else { Some(old.blob(at)?) };
            let before = pages.set(page, at, blob.as_ref());
            let what = match blob {
                None => What::Zero,
                Some(blob) if blob.changed => {
                    let mut change = blob.page;
                    before.inspect(|before| xor(&mut change[..], &before[..]));
                    step.extend_from_slice(&change[..]);
                    What::Changed
                }
                Some(blob) => {
                    let next = wholes.len() as u32;
                    What::Whole(*wholes.entry(at).or_insert_with(|| {
                        batch.extend_from_slice(&blob.page[..]);
                        writer.directory.wholes.push(blob.hash);
                        next
                    }))
                }
            };
            changes.push((page, what));
            if batch.len() == PAGES * PAGE {
                write_wholes(&mut writer, game, &mut runs, &mut batch)?;
            }
        }
        if !batch.is_empty() {
            write_wholes(&mut writer, game, &mut runs, &mut batch)?;
        }
        if key {
            step.clear();
            for (page, at) in pages.changed() {
                let mut change = pages.now[page].clone().ok_or(bad("a page that changed isn't there"))?;
                if at != ZERO {
                    xor(&mut change[..], &old.whole(at)?[..]);
                }
                step.extend_from_slice(&change[..]);
            }
        }
        for part in step.chunks(PAGES * PAGE) {
            writer.pack(part, true, Vec::new())?;
        }
        let mut number = |at: u32| -> io::Result<u32> {
            if at == 0 {
                return Ok(0);
            }
            if let Some(number) = contents.get(&at) {
                return Ok(*number);
            }
            let number = write_content(&mut writer, game, &mut runs, old.content(at)?)?;
            contents.insert(at, number);
            Ok(number)
        };
        for (step, at) in &moment.pictures {
            let last = latest.entry(*at).or_default();
            *last = (*last).max((*step, frozen));
            frozen += 1;
        }
        let mut list = |from: &[(u32, u32)], instead: &dyn Fn(u32) -> u32| -> io::Result<Vec<_>> {
            from.iter().map(|(what, at)| Ok((*what, if left_out.contains(at) { instead(*at) } else { number(*at)? }))).collect()
        };
        let (assets, pictures) = (list(&moment.assets, &|at| PICTURE | latest[&at].1)?, list(&moment.pictures, &|_| 0)?);
        let mut state = moment.state;
        for place in &PLACES {
            state[*place] = number(state[*place])?;
        }
        writer.directory.changes.push(changes);
        writer.directory.assets.push(assets);
        writer.directory.pictures.push(pictures);
        writer.directory.states.push(state);
    }
    writer.finish(old.header)
}

/// Takes what the game's files have from `data`, which is the next part.
fn take(game: &GameFiles, runs: &mut VecDeque<Vec<Run>>, data: &mut [u8]) -> io::Result<Vec<Run>> {
    let runs = runs.pop_front().ok_or(bad("more than was looked at"))?;
    game.refer(data, &runs)?;
    Ok(runs)
}

fn write_wholes(writer: &mut Writer, game: &GameFiles, runs: &mut VecDeque<Vec<Run>>, batch: &mut Vec<u8>) -> io::Result<()> {
    let runs = take(game, runs, batch)?;
    writer.pack(batch, false, runs)?;
    batch.clear();
    Ok(())
}

fn write_content(writer: &mut Writer, game: &GameFiles, runs: &mut VecDeque<Vec<Run>>, mut content: Content) -> io::Result<u32> {
    if !screen(&content) {
        let runs = take(game, runs, &mut content.data)?;
        let packed = writer.compress(&content.data)?;
        return writer.content(&content, &packed, 0, runs);
    }
    let (mut best, mut row) = (writer.compress(&content.data)?, 0);
    for width in rows(content.data.len()) {
        let mut packed = Vec::new();
        for strip in content.data.chunks(width * ROWS) {
            packed.extend(writer.compress(&predict(strip, width))?);
        }
        if packed.len() < best.len() {
            (best, row) = (packed, width);
        }
    }
    writer.content(&content, &best, row, Vec::new())
}

/// Reads all of the packed one, and compares every byte of what comes out with the other.
fn check(old: &mut Old, path: &Path, game: &Path) -> io::Result<()> {
    const DIFFERENT: &str = "it came out different";
    let same = |same: bool| if same { Ok(()) } else { Err(bad(DIFFERENT)) };
    let mut packed = Packed::open(path)?;
    let directory = std::mem::take(&mut packed.directory);
    packed.directory.packs = directory.packs;
    packed.directory.contents = directory.contents;
    same(packed.header[12..32] == old.header[12..32])?;
    let files = GameFiles::new(game, directory.files);
    let of_packs = packed.directory.packs.iter().map(|pack| pack.runs as usize).sum();
    let (mut runs, mut content_runs) = directory.runs.split_at_checked(of_packs).ok_or(bad(DIFFERENT))?;
    let mut pages = Pages::new(old.pages);
    let (mut wholes, mut contents) = (HashMap::new(), HashMap::new());
    let (left_out, mut frozen) = (old.left_out.clone(), Vec::new());
    let (mut pack, mut whole_pages, mut whole_at) = (0, Vec::new(), 0);
    for m in 0.. {
        let Some(moment) = old.moment()? else {
            same(m == directory.states.len() && pack == packed.directory.packs.len())?;
            break;
        };
        let changes = directory.changes.get(m).ok_or(bad(DIFFERENT))?;
        same(changes.len() == moment.pages.len())?;
        let mut stepped = Vec::new();
        for (&(page, at), &(its, what)) in moment.pages.iter().zip(changes) {
            same(page == its)?;
            let blob = if at == ZERO { None } else { Some(old.blob(at)?) };
            let before = pages.set(page, at, blob.as_ref());
            match (what, blob) {
                (What::Zero, None) => {}
                (What::Changed, Some(blob)) if blob.changed => stepped.push((before, blob.page)),
                (What::Whole(which), Some(blob)) if !blob.changed => {
                    let next = wholes.len() as u32;
                    let known = *wholes.entry(at).or_insert(which);
                    same(known == which)?;
                    if wholes.len() as u32 == next {
                        continue;
                    }
                    same(which == next && directory.wholes.get(which as usize) == Some(&blob.hash))?;
                    if whole_at == whole_pages.len() {
                        whole_pages = packed.pack(pack)?;
                        same(!packed.directory.packs[pack].step)?;
                        let own = packed.directory.packs[pack].runs as usize;
                        files.refer(&mut whole_pages, runs.split_off(..own).ok_or(bad(DIFFERENT))?)?;
                        (pack, whole_at) = (pack + 1, 0);
                    }
                    same(whole_pages[whole_at..whole_at + PAGE] == blob.page[..])?;
                    whole_at += PAGE;
                }
                _ => return Err(bad(DIFFERENT)),
            }
        }
        same(whole_at == whole_pages.len())?;
        if m % KEY == 0 {
            stepped.clear();
            for (page, at) in pages.changed() {
                let whole = if at == ZERO { None } else { Some(old.whole(at)?) };
                stepped.push((whole, pages.now[page].clone().ok_or(bad(DIFFERENT))?));
            }
        }
        for part in stepped.chunks(PAGES) {
            let mut step = packed.pack(pack)?;
            same(packed.directory.packs[pack].step && step.len() == part.len() * PAGE)?;
            pack += 1;
            for (from, (before, after)) in step.chunks_mut(PAGE).zip(part) {
                before.as_ref().inspect(|before| xor(from, &before[..]));
                same(*from == after[..])?;
            }
        }
        let mut compare = |at: u32, number: u32| -> io::Result<()> {
            if at == 0 {
                return same(number == 0);
            }
            let next = contents.len() as u32 + 1;
            let known = *contents.entry(at).or_insert(number);
            same(known == number)?;
            if contents.len() as u32 == next {
                same(number == next)?;
                let content = old.content(at)?;
                let about = packed.directory.contents.get(number as usize - 1).cloned().ok_or(bad(DIFFERENT))?;
                let mut data = packed.content(number as usize - 1)?;
                files.refer(&mut data, content_runs.split_off(..about.runs as usize).ok_or(bad(DIFFERENT))?)?;
                same(data == content.data && about.size as usize == data.len())?;
                same(about.key == content.key && about.hash == content.hash && about.about == content.about)?;
            }
            Ok(())
        };
        frozen.extend(&moment.pictures);
        for (theirs, its, pictures) in [(&moment.assets, &directory.assets[m], false), (&moment.pictures, &directory.pictures[m], true)] {
            same(theirs.len() == its.len())?;
            for (&(what, at), &(same_what, number)) in theirs.iter().zip(its) {
                same(what == same_what)?;
                if !left_out.contains(&at) {
                    compare(at, number)?;
                } else if pictures {
                    same(number == 0)?;
                } else {
                    // It's the last one of those that were the same.
                    let latest = frozen.iter().filter(|(_, other)| *other == at).max().ok_or(bad(DIFFERENT))?;
                    same(number & PICTURE != 0 && frozen.get((number ^ PICTURE) as usize) == Some(latest))?;
                }
            }
        }
        for (place, (&word, &its)) in moment.state.iter().zip(&directory.states[m]).enumerate() {
            if PLACES.contains(&place) {
                compare(word, its)?;
            } else {
                same(word == its)?;
            }
        }
    }
    same(runs.is_empty() && content_runs.is_empty() && contents.len() == packed.directory.contents.len())
}
