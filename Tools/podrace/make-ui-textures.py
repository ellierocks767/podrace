#!/usr/bin/env python3
"""Build Podrace's high-resolution UI pack for LEGO Star Wars (GL5E4F).

Dolphin's internal resolution scales the 3D scene and leaves textures that are
drawn at a fixed size (icons, studs, hearts, the HUD, the menu font) at the
resolution the GameCube uploaded. This reads a Dolphin texture dump of those
and, where the PC game has the same image at a larger size, uses that. Anything
else low-resolution is enlarged from the dump, which is the decoded GameCube
image, so the crop and the button glyphs stay the game's.

The dump is what Dolphin wrote with DumpTextures on, files named
tex1_<w>x<h>_<hash>....png. The PC game is the retail install (lego_data).

    python3 Tools/podrace/make-ui-textures.py \
        --dump ~/.local/share/podrace/User/Dump/Textures/GL5E4F \
        --pc "/path/to/LEGO Star Wars Game/lego_data" \
        --out Data/Sys/Textures/GL5E4F
"""

import argparse
import io
import struct
from pathlib import Path

import numpy as np
from PIL import Image

# Movie frames and EFB copies dumped as textures. Not UI art.
SKIP_PREFIXES = ("tex1_640x", "tex1_512x448", "tex1_480x")
# A PC texture has to look like the same picture, not merely the same character
# in a different crop. Scores are mean squared error of premultiplied color plus
# alpha, 0..65025.
PC_SCORE = 90.0


def dxt_byte_size(width, height, mips):
    size = 0
    for _ in range(max(int(mips), 1)):
        size += max(1, (width + 3) // 4) * max(1, (height + 3) // 4) * 16
        width = max(1, width // 2)
        height = max(1, height // 2)
    return size


def as_rgba(image):
    return np.asarray(image.convert("RGBA"))


def iter_embedded_dds(path):
    data = path.read_bytes()
    start = 0
    while True:
        start = data.find(b"DDS ", start)
        if start < 0:
            return
        height, width = struct.unpack_from("<II", data, start + 12)
        mips = struct.unpack_from("<I", data, start + 28)[0] or 1
        if 0 < width <= 1024 and 0 < height <= 1024:
            end = start + 128 + dxt_byte_size(width, height, mips)
            nxt = data.find(b"DDS ", start + 4)
            if nxt != -1:
                end = min(end, nxt)
            try:
                yield as_rgba(Image.open(io.BytesIO(data[start:end])))
            except Exception:
                pass
        start += 4


def load_pc(root: Path):
    images = []
    for path in root.rglob("*"):
        if not path.is_file():
            continue
        suffix = path.suffix.lower()
        try:
            if suffix in {".dds", ".png", ".tga", ".bmp"} and "thumbs" not in path.name.lower():
                image = Image.open(path)
                if max(image.size) <= 1024:
                    images.append(as_rgba(image))
            elif suffix in {".nup", ".hgp"} and path.stat().st_size < 6_000_000:
                images.extend(iter_embedded_dds(path))
        except Exception:
            continue
    return images


def resize(arr, width, height, resample):
    return np.asarray(Image.fromarray(arr, "RGBA").resize((width, height), resample))


def score(gc, pc):
    """How far `pc` is from `gc` once `pc` is scaled to `gc`'s size."""
    height, width = gc.shape[:2]
    scaled = resize(pc, width, height, Image.Resampling.BOX).astype(np.float32)
    base = gc.astype(np.float32)
    gc_rgb = base[..., :3] * (base[..., 3:4] / 255.0)
    pc_rgb = scaled[..., :3] * (scaled[..., 3:4] / 255.0)
    return float(((gc_rgb - pc_rgb) ** 2).mean() + ((base[..., 3] - scaled[..., 3]) ** 2).mean())


def worth_replacing(arr):
    """Flat color blocks do not get sharper by being larger."""
    rgb = arr[..., :3].astype(np.float32)
    opaque = arr[..., 3] > 16
    if opaque.mean() < 0.02:
        return False
    return float(rgb[opaque].std()) >= 18.0


def output_scale(width, height):
    """Integer scale that stays within 2048 on a side and at least doubles."""
    longest = max(width, height)
    if longest >= 1024:
        return 2 if longest * 2 <= 2048 else 0
    scale = min(4, 2048 // longest)
    return scale if scale >= 2 else 0


def best_pc(gc, pc_images, pc_shapes):
    """The PC image of the same picture at exactly 2x or 4x, or None."""
    height, width = gc.shape[:2]
    exact = [
        i
        for i, (ph, pw) in enumerate(pc_shapes)
        if (pw, ph) in ((width * 2, height * 2), (width * 4, height * 4))
    ]
    if not exact:
        return None
    top, top_i = min((score(gc, pc_images[i]), i) for i in exact)
    if top > PC_SCORE:
        return None
    return pc_images[top_i]


def save_png(arr, path: Path):
    Image.fromarray(arr, "RGBA").save(path, optimize=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dump", type=Path, required=True)
    parser.add_argument("--pc", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()

    print("loading PC textures...")
    pc_images = load_pc(args.pc)
    pc_shapes = [(image.shape[0], image.shape[1]) for image in pc_images]
    print(f"{len(pc_images)} PC textures")

    args.out.mkdir(parents=True, exist_ok=True)
    used_pc = 0
    enlarged = 0
    skipped = 0
    for path in sorted(args.dump.rglob("tex1_*.png")):
        if path.name.startswith(SKIP_PREFIXES):
            skipped += 1
            continue
        gc = as_rgba(Image.open(path))
        height, width = gc.shape[:2]
        scale = output_scale(width, height)
        if scale < 2 or not worth_replacing(gc):
            skipped += 1
            continue
        match = best_pc(gc, pc_images, pc_shapes)
        if match is not None:
            fitted = min(scale, match.shape[1] // width, match.shape[0] // height)
            if fitted >= 2:
                image = match
                if (match.shape[1], match.shape[0]) != (width * fitted, height * fitted):
                    image = resize(match, width * fitted, height * fitted, Image.Resampling.LANCZOS)
                source = "pc"
                used_pc += 1
            else:
                image = resize(gc, width * scale, height * scale, Image.Resampling.LANCZOS)
                source = "dump"
                enlarged += 1
        else:
            image = resize(gc, width * scale, height * scale, Image.Resampling.LANCZOS)
            source = "dump"
            enlarged += 1
        save_png(image, args.out / path.name)
        print(f"{source:4} {width}x{height} -> {image.shape[1]}x{image.shape[0]}  {path.name}")

    print(f"wrote {used_pc} from the PC game, {enlarged} enlarged from the dump, skipped {skipped}")


if __name__ == "__main__":
    main()
