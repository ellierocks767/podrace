# SPDX-License-Identifier: GPL-2.0-or-later
"""What the players of pair.py press."""

import random
FIRST_ROOM, ROOM_FRAMES = 3250, 1500  # As in tour.c.


def walk(seat):
    # Start a new game, join P2 in the diner, walk through Episode I and
    # Chapter 1, confirm Story, then walk both players across Negotiations.
    # Records are frame number and local action mask before input delay.
    if not seat:
        for frame in range(30, 721, 30):
            yield frame, 16
            yield frame + 3, 0
        yield 1220, 2
        yield 1290, 0
    else:
        yield 1320, 256
        yield 1325, 0
    yield 1360, 4
    yield 1570, 0
    yield 1720, 2
    yield 1820, 0
    yield 1850, 4
    yield 1990, 0
    if not seat:
        for frame in range(2010, 6500, 30):
            yield frame, 16
            yield frame + 3, 0
    yield 6500, 2
    yield 6810, 0


def after_movie(seat, script):
    # The opening movie starts at frame 260. Player 2 skips it, and the rest goes on from there.
    start, skip = 260, 400
    script = list(script)
    yield from ((frame, mask) for frame, mask in script if frame < start - 5)
    if seat:
        yield skip, 256
        yield skip + 4, 0
    yield from ((frame + skip - start, mask) for frame, mask in script if frame >= start - 5)


def resume(seat):
    # With a save in the first slot, the title's cursor is already on loading it, but the question
    # after it is on No. Then join Player 2, cross the diner and carry on as the tour does.
    if not seat:
        for frame, mask in ((570, 16), (660, 16), (760, 16), (860, 4), (900, 16), (1150, 16)):
            yield frame, mask
            yield frame + 3, 0
    else:
        yield 1440, 256
        yield 1445, 0
    yield 1500, 2
    yield 1645, 0
    for frame, mask in tour(seat):
        if frame >= 3200:
            yield frame, mask


def tour(seat):
    # Enter the diner and drop in, then take the test doors to the first
    # playable rooms of Negotiations and Invasion of Naboo. Each room has a
    # pause; P2's in Negotiations stops both mid-walk.
    for f, mask in walk(seat):
        if f >= 1360:
            break
        yield f, mask
    yield 1360 + seat * 5, 2
    yield 1445 + seat * 5, 4
    yield 1490 + seat * 5, 20
    yield 1495 + seat * 5, 4
    yield 1550, 0
    pause = lambda frame, held=0: ((frame, 256 | held), (frame + 4, held))
    menu = lambda frame: ((frame, 8), (frame + 4, 0), (frame + 14, 4), (frame + 18, 0))
    if not seat:
        for start in (1556, 2700):
            yield from pause(start)
            yield from menu(start + 26)
            yield from pause(start + 60)
        # Three menus, each so soon after the one before that it's still in the picture behind the next.
        for start in (2985, 2997, 3126, 3193):
            yield from pause(start)
    else:
        yield from pause(3000)
        yield from pause(3123)
    for start in (3200, 3500, 3800):
        for i in range(6):
            frame = start + 42 * i + seat * 5
            direction = (2, 4, 1, 8)[i % 4]
            yield frame, direction
            yield frame + 12, direction | (16 if i % 2 else 32)
            yield frame + 16, direction
            yield frame + 38, 0
        if start == 3200:
            yield 3454, 2
            if seat:
                yield from pause(3462, 2)
                yield from pause(3484, 2)
            yield 3495, 0
    if not seat:
        yield from pause(4050)
        yield 4080, 16
        yield 4084, 0
    yield 4090, 2
    yield 4190, 0


def stick(x, y):
    # A stick position as pad-word.h packs it: 22 steps each way, right and down positive.
    if x % 22 == 0 and y % 22 == 0:
        return (x < 0) | (x > 0) << 1 | (y < 0) << 2 | (y > 0) << 3
    cell = 16 + (x + 22) * 45 + y + 22
    return cell >> 4 << 9 | cell & 15


def fine(x, y):
    # A stick position as the game reads it and pad-word.h packs it now: 127 each way.
    bx, by = (128 + (int(v * 128 / 127) if v < 0 else v) for v in (x, y))
    if bx in (0, 128, 255) and by in (0, 128, 255):
        return (x < 0) | (x > 0) << 1 | (y < 0) << 2 | (y > 0) << 3
    return 1 << 18 | bx << 24 | by >> 1 << 9 | (by & 1) << 19


def gait(seat):
    # Player 1 crosses the diner and back at each tilt, so the state lines show its speed: a round
    # gate's corner as the game itself takes it, the same corner shaped, a little off it, half
    # tilt, and keys.
    for f, mask in walk(seat):
        if f >= 1360:
            break
        yield f, mask
    if not seat:
        for i, (x, y) in enumerate(((16, 16), (22, 22), (22, 18), (12, 12), (22, 0), (16, 0))):
            start = 1381 + 240 * i
            yield start, stick(x, -y)
            yield start + 60, 0
            yield start + 120, stick(-x, y)
            yield start + 180, 0


def soak(seat, seed, frames, analog=False):
    # Use the normal title/new game/drop-in sequence. Leave both pads
    # neutral through room loads and pair Start presses around each pause.
    for frame, mask in walk(seat):
        if frame >= 1360:
            break
        yield frame, mask
    rng = random.Random(2 * seed + seat)
    for start, end in ((1360, 4750), (6600, 12850), (13000, frames)):
        frame = start
        pause = start + 900
        while frame < end:
            if frame >= pause and frame + 130 < end:
                yield frame, 0
                if not seat:
                    yield frame + 10, 256
                    yield frame + 13, 0
                    yield frame + 70, 256
                    yield frame + 73, 0
                frame += 130
                pause += 2400
                continue
            if analog and rng.random() < 0.8:
                # Mostly what a controller gives now, and some of what older recordings hold.
                if rng.random() < 0.8:
                    direction = fine(rng.randint(-127, 127), rng.randint(-127, 127))
                else:
                    direction = stick(rng.randint(-22, 22), rng.randint(-22, 22))
            else:
                direction = rng.choice((0, 1, 2, 4, 8, 5, 6, 9, 10))
            action = rng.choice((0, 0, 16, 32, 32, 64, 128))
            yield frame, direction | action
            frame += rng.randint(3, 8)
        yield end, 0


def visit(seat, seed, rooms, room_frames=ROOM_FRAMES):
    # Random pads in one room after another, let go while each door opens.
    for frame, mask in walk(seat):
        if frame >= 1360:
            break
        yield frame, mask
    rng = random.Random(2 * seed + seat)
    for i in range(len(rooms)):
        frame = FIRST_ROOM + room_frames * i + 50
        end = frame + room_frames - 80
        while frame < end:
            # Hold a direction for a while: short steps only shuffle on the spot.
            yield frame, rng.choice((1, 2, 4, 8, 5, 6, 9, 10)) | rng.choice((0, 0, 16, 32, 32, 64, 128))
            frame += rng.randint(5, 40)
        yield end, 0


def room_list(text):
    # "2-4,8" is rooms 2, 3, 4 and 8 of the game's own list.
    rooms = []
    for part in text.split(","):
        first, _, last = part.partition("-")
        rooms += range(int(first), int(last or first) + 1)
    if not rooms or min(rooms) < 0 or max(rooms) > 123:
        raise ValueError(text)
    return rooms
