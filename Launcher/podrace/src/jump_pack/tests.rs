// SPDX-License-Identifier: GPL-2.0-or-later
//! Files of moments like the game's, but small and made up, and a game folder to go with them.

use super::*;

const COUNT: usize = 200;
const MOMENTS: usize = 70;
const GOLDEN: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../testdata/jumps");

struct Random(u32);

impl Random {
    fn next(&mut self) -> u32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 17;
        self.0 ^= self.0 << 5;
        self.0
    }
    fn below(&mut self, n: usize) -> usize {
        self.next() as usize % n
    }
}

/// Nothing is packed, which the format allows.
fn literals(data: &[u8]) -> Vec<u8> {
    let mut out = vec![(data.len().min(15) as u8) << 4];
    if data.len() >= 15 {
        let mut left = data.len() - 15;
        while left >= 255 {
            out.push(255);
            left -= 255;
        }
        out.push(left as u8);
    }
    out.extend(data);
    out
}

#[derive(Default)]
struct Game {
    file: Vec<u8>,
    part: Vec<u8>,
    now: Vec<Vec<u8>>,
    /// The place of each page's last whole one.
    full: Vec<u32>,
    was: Vec<u32>,
}

impl Game {
    fn add(&mut self, bytes: &[u8]) -> u32 {
        self.part.resize(self.part.len().next_multiple_of(16), 0);
        let at = (self.file.len() + self.part.len()) / 16;
        self.part.extend(bytes);
        at as u32
    }

    fn blob(&mut self, page: usize, change: bool) -> u32 {
        let (base, data) = match change {
            true => {
                let mut data = self.now[page].clone();
                xor(&mut data, &self.whole(self.full[page]));
                (self.full[page], literals(&data))
            }
            false => (0, literals(&self.now[page])),
        };
        let mut bytes = base.to_le_bytes().to_vec();
        bytes.extend((data.len() as u16).to_le_bytes());
        bytes.extend((PAGE as u16).to_le_bytes());
        bytes.extend(blocks::hash(&self.now[page]).to_le_bytes());
        bytes.extend(data);
        let at = self.add(&bytes);
        if !change {
            self.full[page] = at;
        }
        at
    }

    fn whole(&self, at: u32) -> Vec<u8> {
        let from = at as usize * 16;
        let bytes = self.file.get(from..).filter(|rest| !rest.is_empty()).unwrap_or_else(|| &self.part[from - self.file.len()..]);
        let packed = usize::from(bytes[4]) | usize::from(bytes[5]) << 8;
        let mut page = vec![0; PAGE];
        blocks::unpack(&bytes[16..16 + packed], &mut page).unwrap();
        page
    }

    fn content(&mut self, about: [u32; 5], data: &[u8]) -> u32 {
        let packed = literals(data);
        let mut bytes = (u64::from(data[0]) * 77 + data.len() as u64).to_le_bytes().to_vec();
        bytes.extend((packed.len() as u32).to_le_bytes());
        bytes.extend((data.len() as u32).to_le_bytes());
        about.iter().for_each(|word| bytes.extend(word.to_le_bytes()));
        bytes.extend([0; 4]);
        bytes.extend(blocks::hash(data).to_le_bytes());
        bytes.extend(packed);
        self.add(&bytes)
    }
}

/// A picture of `width` by `height`, like a screen: smooth, with some noise.
fn picture(random: &mut Random, width: usize, height: usize) -> Vec<u8> {
    let shade = random.below(100);
    (0..width * height)
        .flat_map(|i| {
            let light = (shade + i % width + i / width * 2 + random.below(3)) as u8;
            [light, light.wrapping_add(20), light / 2, 255]
        })
        .collect()
}

/// What `Work` starts in place of the launcher, which the tests aren't.
pub const CHILD: [&str; 3] = ["--exact", "--ignored", "jump_pack::tests::for_work"];

#[test]
#[ignore = "only for Work"]
fn for_work() {
    let path = |name| PathBuf::from(std::env::var_os(name).expect("Work sets this"));
    assert!(run(&path("PODRACE_TEST_PACK_GAME"), &path("PODRACE_TEST_PACK")));
}

/// The folder has a game in it then, and the file is complete.
pub fn make(folder: &Path, seed: u32) -> PathBuf {
    let mut random = Random(seed);
    let mut room: Vec<u8> = Vec::new();
    // Numbers that vary a little, as the places of corners do.
    for i in 0..10_000u32 {
        room.extend((i.wrapping_mul(2_654_435_761) >> 20 | 0x3f80_0000).to_le_bytes());
    }
    let levels = folder.join("lego_data/Levels");
    fs::create_dir_all(&levels).unwrap();
    fs::write(levels.join("room.nup"), &room).unwrap();
    fs::write(levels.join("quiet.wgt"), &room[..5000]).unwrap();

    let mut game = Game { now: vec![vec![0; PAGE]; COUNT], full: vec![0; COUNT], was: vec![ZERO; COUNT], ..Default::default() };
    let mut header = old::MAGIC.to_vec();
    for word in [8, 0x2c00_0000, 0x2000_0000, 0x2800_0000, COUNT as u32, MOMENTS as u32 * 60] {
        header.extend((word as u32).to_le_bytes());
    }
    header.resize(64, 0);
    game.file = header;
    let (mut asset, mut exposures) = (0, 0);
    for m in 0..MOMENTS {
        game.part = vec![0; 16];
        let mut list: Vec<(u32, u32)> = Vec::new();
        for page in 0..COUNT {
            let at = match random.below(if m == 0 || m == 40 { 3 } else { 24 }) {
                0 if page % 3 != 1 => {
                    // From the game's file, with a few places that the game has put an address in. Some are all new.
                    let from = random.below(room.len() - PAGE);
                    game.now[page] = room[from..from + PAGE].to_vec();
                    for _ in 0..random.below(4) {
                        game.now[page][random.below(PAGE)] = random.next() as u8;
                    }
                    if page % 29 == 0 {
                        game.now[page] = (0..PAGE).map(|i| (random.next() % 9 * (i as u32 % 5)) as u8).collect();
                    }
                    game.blob(page, false)
                }
                1 if game.was[page] != ZERO && page % 7 == 0 => {
                    game.now[page].fill(0);
                    ZERO
                }
                2..=12 if game.full[page] != 0 && page % 2 == 0 => {
                    for _ in 0..1 + random.below(12) {
                        game.now[page][random.below(PAGE)] = random.next() as u8;
                    }
                    game.blob(page, true)
                }
                // As it was when it was last kept whole.
                13 if game.full[page] != 0 => {
                    game.now[page] = game.whole(game.full[page]);
                    game.full[page]
                }
                _ => continue,
            };
            if at != game.was[page] {
                game.was[page] = at;
                list.push((page as u32, at));
            }
        }
        let (mut assets, mut pictures) = (Vec::new(), Vec::new());
        if m % 9 == 0 {
            asset += 2;
            let size = 3000 + random.below(5000);
            let from = random.below(room.len() - size);
            assets.push((asset, game.content([1 | 1 << 8, size as u32, 0, 0, 0x112], &room[from..from + size])));
            let shown = picture(&mut random, 80, 80);
            assets.push((asset + 1, game.content([2 << 8 | 1 << 16, 0, 0, 21, 0], &shown)));
            // Frozen at two steps, and listed like the game does.
            if m == 18 {
                pictures.push((m as u32 * 60 + 31, assets[1].1));
            }
            pictures.push((m as u32 * 60 + 30, assets[1].1));
        }
        let mirror = if m % 5 == 0 { let small = picture(&mut random, 32, 24); game.content([2 << 8 | 1 << 16, 0, 0, 22, 0], &small) } else { 0 };
        let sound: Vec<u8> = (0..300 + m).map(|i| (i / 7 + m) as u8).collect();
        let sound = game.content([0; 5], &sound);
        let everything: Vec<u8> = game.now.concat();
        let mut state = vec![m as u32 * 60 + 60, blocks::hash(&everything) as u32, list.len() as u32, assets.len() as u32, pictures.len() as u32];
        // One of the pauses is in a room with HDR.
        if m == 36 {
            exposures = game.content([2 << 8 | 1 << 16, 0, 0, 114, 0], &[9; 256]);
        }
        state.extend([m as u32 / 5 * 300, mirror, exposures, sound, u32::from(m % 9 == 0)]);
        // What was in view before it.
        state.extend([[u32::MAX >> 10, 0, 0, 0], [0; 4]][usize::from(m % 9 != 0)]);
        state.push(random.below(2) as u32);
        state.extend((0..36).map(|i| if i % 9 == 0 { random.next() % 50 } else { i }));
        assert_eq!(state.len(), 51);
        let bytes: Vec<u8> = state.iter().copied().chain(list.iter().chain(&assets).chain(&pictures).flat_map(|(a, b)| [*a, *b])).flat_map(u32::to_le_bytes).collect();
        let at = game.add(&bytes) - (game.file.len() / 16) as u32;
        game.part.resize(game.part.len().next_multiple_of(16), 0);
        let head = [0x5452_4150, (game.part.len() / 16) as u32, at, bytes.len() as u32];
        game.part[..16].copy_from_slice(&head.iter().flat_map(|word| word.to_le_bytes()).collect::<Vec<u8>>());
        let part = std::mem::take(&mut game.part);
        game.file.extend(part);
    }
    let end = (game.file.len() / 16) as u32;
    game.file[32..36].copy_from_slice(&end.to_le_bytes());
    game.file[36] = 1;
    let moments = folder.join("run.seek");
    fs::write(&moments, &game.file).unwrap();
    moments
}

fn flip(path: &Path, at: usize) {
    let mut bytes = fs::read(path).unwrap();
    bytes[at] ^= 0x10;
    fs::write(path, bytes).unwrap();
}

#[test]
fn a_packed_file_has_all_of_the_other() {
    for seed in 1..6 {
        let folder = tempfile::tempdir().unwrap();
        let moments = make(folder.path(), seed);
        let (before, after) = pack(&moments, folder.path()).unwrap();
        assert!(after * 8 < before, "{before} to {after}");
        assert!(ready(&moments, folder.path()) && moments.exists());
        let files = packed::game_files(&packed_path(&moments)).unwrap();
        assert_eq!(files.iter().map(|file| &file.name[..]).collect::<Vec<_>>(), ["lego_data/Levels/room.nup"]);
    }
}

/// The pictures that the game can make again, and that what shows one of them knows which it is.
#[test]
fn a_picture_is_left_out_where_the_game_can_make_it() {
    let folder = tempfile::tempdir().unwrap();
    let moments = make(folder.path(), 8);
    pack(&moments, folder.path()).unwrap();
    let directory = Packed::open(&packed_path(&moments)).unwrap().directory;
    let shown = directory.assets.iter().flatten().filter(|(_, at)| at & PICTURE != 0).map(|(_, at)| at ^ PICTURE);
    let gone = directory.pictures.iter().flatten().zip(0..).filter(|((_, at), _)| *at == 0).map(|(_, number)| number);
    // The first is from before the first moment, and the sixth from a room with HDR. The third and fourth are the same, and
    // the third is from the later step.
    assert_eq!(shown.collect::<Vec<u32>>(), [1, 2, 4, 6, 7, 8]);
    assert_eq!(gone.collect::<Vec<u32>>(), [1, 2, 3, 4, 6, 7, 8]);

    let moment = |frame: u32, exposures: u32, assets: &[(u32, u32)], pictures: &[(u32, u32)]| {
        let mut state = vec![0; old::WORDS];
        (state[old::FRAME], state[old::EXPOSURES]) = (frame, exposures);
        Moment { state, assets: assets.to_vec(), pictures: pictures.to_vec(), ..Default::default() }
    };
    let out = |all: &[Moment]| {
        let mut places: Vec<_> = old::left_out(all).into_iter().collect();
        places.sort();
        places
    };
    let pause = |exposures| [moment(120, 5, &[], &[]), moment(240, exposures, &[(9, 7)], &[(130, 7)]), moment(360, exposures, &[], &[])];
    assert_eq!(out(&pause(5)), [7]);
    assert_eq!(out(&pause(6)), [0; 0]);
    assert_eq!(out(&pause(5)[1..]), [0; 0]);
    // The moment before it is a long way off.
    let mut far = pause(5);
    far.iter_mut().skip(1).for_each(|moment| moment.state[old::FRAME] += 480);
    far[1].pictures[0].0 += 480;
    assert_eq!(out(&far), [0; 0]);
    // Something else looked the same before, or another one of them stays, and so the contents are there anyway.
    let mut before = pause(5);
    before[0].assets.push((3, 7));
    assert_eq!(out(&before), [0; 0]);
    let mut twice = Vec::from(pause(5));
    twice.extend([moment(480, 6, &[(11, 7)], &[(370, 7)]), moment(600, 6, &[(13, 8)], &[(490, 8)])]);
    assert_eq!(out(&twice), [8]);
}

/// The disc's names are in upper case, and Linux is strict.
#[test]
fn a_game_that_is_as_on_its_disc_has_what_a_room_needs() {
    let folder = tempfile::tempdir().unwrap();
    let moments = make(folder.path(), 2);
    fs::rename(folder.path().join("lego_data"), folder.path().join("LEGO_DATA")).unwrap();
    pack(&moments, folder.path()).unwrap();
    assert_eq!(packed::game_files(&packed_path(&moments)).unwrap().len(), 1);
    assert!(ready(&moments, folder.path()));
}

/// What goes wrong leaves the file as it was, and nothing beside it.
#[test]
fn a_damaged_file_is_not_packed() {
    let folder = tempfile::tempdir().unwrap();
    let moments = make(folder.path(), 7);
    let whole = fs::read(&moments).unwrap();
    for at in [9, 20_000, whole.len() / 2, whole.len() - 3000] {
        flip(&moments, at);
        assert!(pack(&moments, folder.path()).is_err(), "{at}");
        fs::write(&moments, &whole).unwrap();
    }
    fs::write(&moments, &whole[..whole.len() - 1]).unwrap();
    assert!(pack(&moments, folder.path()).is_err());
    let mut unfinished = whole.clone();
    unfinished[36] = 0;
    fs::write(&moments, &unfinished).unwrap();
    assert!(pack(&moments, folder.path()).is_err());
    assert_eq!(fs::read_dir(folder.path()).unwrap().count(), 2, "the game and the file");
}

/// Every byte of a packed file counts, or it isn't used.
#[test]
fn damage_in_a_packed_file_is_noticed() {
    let folder = tempfile::tempdir().unwrap();
    let moments = make(folder.path(), 8);
    pack(&moments, folder.path()).unwrap();
    let path = packed_path(&moments);
    let whole = fs::read(&path).unwrap();
    let mut random = Random(5);
    let mut looked = Old::to_pack(&moments).unwrap();
    check(&mut looked, &path, folder.path()).unwrap();
    for _ in 0..60 {
        let at = 64 + random.below(whole.len() - 64);
        flip(&path, at);
        looked.rewind();
        // What fills up a unit is no part of it.
        assert!(check(&mut looked, &path, folder.path()).is_err() || whole[at] == 0, "{at}");
        fs::write(&path, &whole).unwrap();
    }
}

#[test]
fn a_changed_game_file_makes_it_useless() {
    let folder = tempfile::tempdir().unwrap();
    let moments = make(folder.path(), 9);
    let room = folder.path().join("lego_data/Levels/room.nup");
    pack(&moments, folder.path()).unwrap();
    fs::remove_file(folder.path().join("lego_data/Levels/quiet.wgt")).unwrap();
    assert!(ready(&moments, folder.path()), "nothing of that one was in it");
    assert!(!ready(&moments, &folder.path().join("away")) && packed_path(&moments).exists(), "its drive may come back");
    let bytes = fs::read(&room).unwrap();
    flip(&room, 100);
    File::options().append(true).open(&room).unwrap().set_modified(std::time::SystemTime::UNIX_EPOCH).unwrap();
    assert!(!ready(&moments, folder.path()) && !packed_path(&moments).exists());
    fs::write(&room, &bytes).unwrap();
    pack(&moments, folder.path()).unwrap();
    fs::remove_file(&room).unwrap();
    assert!(!ready(&moments, folder.path()) && !packed_path(&moments).exists());
}

/// The one in testdata is for pc/replay-packed-test.c, which reads it as the game does. PODRACE_TEST_MAKE_JUMPS=1 makes
/// it again, after a change to the format.
#[test]
fn the_one_for_the_game_is_as_this_makes_it() {
    let folder = tempfile::tempdir().unwrap();
    let moments = make(folder.path(), 3);
    let golden = Path::new(GOLDEN);
    if std::env::var_os("PODRACE_TEST_MAKE_JUMPS").is_some() {
        pack(&moments, folder.path()).unwrap();
        fs::create_dir_all(golden.join("lego_data/Levels")).unwrap();
        fs::copy(packed_path(&moments), golden.join("run.packed")).unwrap();
        fs::copy(folder.path().join("lego_data/Levels/room.nup"), golden.join("lego_data/Levels/room.nup")).unwrap();
    }
    check(&mut Old::to_pack(&moments).unwrap(), &golden.join("run.packed"), golden).unwrap();
}

#[test]
fn a_picture_comes_back_from_its_guesses() {
    let mut random = Random(4);
    for (width, height) in [(1, 1), (16, 1), (40, 64), (33, 7)] {
        let bytes: Vec<u8> = (0..width * height * 4).map(|_| random.next() as u8).collect();
        assert_eq!(blocks::restore(&predict(&bytes, width * 4), width * 4), bytes);
    }
}

/// One place that is used enough stays whole, with its gaps and however many parts use it. The rest goes.
#[test]
fn what_is_alone_in_a_game_file_is_kept_instead() {
    let run = |start, length, file, blocks: u32| Run { start, length, file, offset: blocks * 256 };
    // 16 blocks are enough here, and 128 are too far to go on from.
    let mut all = [
        vec![run(0, 9, 1, 100), run(20, 4, 1, 5_000), run(30, 15, 2, 100)],
        vec![run(0, 9, 1, 100), run(9, 7, 1, 230), run(40, 4, 1, 5_004)],
        vec![run(7, 8, 1, 5_136), run(0, 15, 2, 100)],
    ];
    game_files::keep_together(&mut all);
    assert_eq!(all, [
        vec![run(0, 9, 1, 100), run(20, 4, 1, 5_000)],
        vec![run(0, 9, 1, 100), run(9, 7, 1, 230), run(40, 4, 1, 5_004)],
        vec![run(7, 8, 1, 5_136)],
    ]);
}
