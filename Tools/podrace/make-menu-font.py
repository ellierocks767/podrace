#!/usr/bin/env python3
"""Build the scalable LEGO_FONT_06 assets from the launcher atlas."""

import struct
from pathlib import Path

from fontTools.feaLib.builder import addOpenTypeFeaturesFromString
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont
from PIL import Image, ImageChops, ImageFilter
from potrace import Bitmap

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "Launcher/podrace/assets/lego_font_06"
OUTPUT = ROOT / "assets/fonts"
UNITS_PER_EM = 1024
CELL_HEIGHT = 59
# The flat bottoms of uppercase letters sit 43 px from the top of the cell.
BASELINE = 43
TRACE_SCALE = 4
UNITS_PER_PIXEL = UNITS_PER_EM / CELL_HEIGHT

# Negative adjustments in original atlas pixels. The launcher atlas uses a
# uniform overlap, which leaves visible gaps next to diagonals and overhangs.
KERNING = {
    "AT Av Aw Ay Fa Fe Fo LT PA Ta Te To Tr Tu Tw Ty Va Ve Vo WA Ya Ye Yo": -2,
    "AV AW AY FA LA LV LW LY TA VA YA": -3,
    "Ac Ao": -1,
    "F, F. P, P. T, T. V, V. W, W. Y, Y.": -4,
    "r, r. v, v. w, w. y, y.": -2,
}

# The game's byte map reserves these slots for UI icons or uses Windows-1252 quotes.
UNICODE = {
    0x23: 0x2193,  # Down arrow
    0x24: 0x2713,  # Check mark
    0x91: 0x2018,
    0x92: 0x2019,
    0xFF: None,  # PlayStation triangle button artwork
}


def trace_glyph(mask):
    """Trace the light letter fill and convert its curves to TrueType outlines."""
    width, height = mask.size
    mask = mask.resize((width * TRACE_SCALE, height * TRACE_SCALE), Image.Resampling.BICUBIC)
    # Reduce pixel stair steps before fitting curves while keeping tight counters.
    mask = mask.filter(ImageFilter.GaussianBlur(0.35 * TRACE_SCALE))
    # Potrace expects black ink on white. The threshold lies between the dark edge and fill.
    paths = Bitmap(ImageChops.invert(mask), blacklevel=0.44).trace(turdsize=8)
    glyph_pen = TTGlyphPen(None)
    pen = Cu2QuPen(glyph_pen, max_err=1, reverse_direction=True)

    def transform(point):
        return (point.x / TRACE_SCALE * UNITS_PER_PIXEL,
                (BASELINE - point.y / TRACE_SCALE) * UNITS_PER_PIXEL)

    for path in paths:
        pen.moveTo(transform(path.start_point))
        for segment in path:
            if segment.is_corner:
                pen.lineTo(transform(segment.c))
                pen.lineTo(transform(segment.end_point))
            else:
                pen.curveTo(transform(segment.c1), transform(segment.c2), transform(segment.end_point))
        pen.closePath()
    glyph = glyph_pen.glyph()
    glyph.recalcBounds({})
    return glyph


def missing_glyph():
    """Draw an open box for characters the application cannot fall back for."""
    pen = TTGlyphPen(None)
    for points in (
        ((55, 0), (55, 530), (350, 530), (350, 0)),
        ((115, 60), (290, 60), (290, 470), (115, 470)),
    ):
        pen.moveTo(points[0])
        for point in points[1:]:
            pen.lineTo(point)
        pen.closePath()
    return pen.glyph()


def add_kerning(font, cmap):
    rules = []
    for pairs, adjustment in KERNING.items():
        value = round(adjustment * UNITS_PER_PIXEL)
        for left, right in pairs.split():
            rules.append(f"pos {cmap[ord(left)]} {cmap[ord(right)]} {value};")
    addOpenTypeFeaturesFromString(font, "feature kern { " + " ".join(rules) + " } kern;")


def main():
    atlas = Image.open(SOURCE.with_suffix(".png")).convert("RGBA")
    fill = ImageChops.multiply(atlas.convert("L"), atlas.getchannel("A"))
    data = SOURCE.with_suffix(".fnt").read_bytes()
    cmap = {0x20: "space", 0xA0: "space"}
    glyphs = {".notdef": missing_glyph(), "space": TTGlyphPen(None).glyph()}
    metrics = {".notdef": (405, 55), "space": (round(15 * UNITS_PER_PIXEL), 0)}

    for slot, index in enumerate(data[32:288]):
        codepoint = UNICODE.get(slot, slot)
        if index == 255 or codepoint is None:
            continue
        name = f"glyph{index:03}"
        cmap[codepoint] = name
        if name in glyphs:
            continue

        u0, v0, u1, v1 = struct.unpack_from("<4f", data, 288 + 20 * index)
        box = (round(u0 * atlas.width), round(v0 * atlas.height),
               round(u1 * atlas.width), round(v1 * atlas.height))
        mask = fill.crop(box)
        glyph = trace_glyph(mask)
        if not glyph.numberOfContours:
            raise ValueError(f"Empty glyph for U+{codepoint:04X}")
        glyphs[name] = glyph
        # Match the launcher's one-pixel overlap between atlas cells.
        metrics[name] = (round((mask.width - 1) * UNITS_PER_PIXEL), glyph.xMin)

    # Reuse the period for the centered separator used in UI labels.
    period = cmap[ord(".")]
    middle_dot = TTGlyphPen(glyphs)
    middle_dot.addComponent(period, (1, 0, 0, 1, 0, 230))
    cmap[ord("·")] = "periodcentered"
    glyphs["periodcentered"] = middle_dot.glyph()
    metrics["periodcentered"] = metrics[period]

    ascent = round(BASELINE * UNITS_PER_PIXEL)
    descent = ascent - UNITS_PER_EM
    font = FontBuilder(UNITS_PER_EM)
    font.setupGlyphOrder(list(glyphs))
    font.setupCharacterMap(cmap)
    font.setupGlyf(glyphs)
    font.setupHorizontalMetrics(metrics)
    font.setupHorizontalHeader(ascent=ascent, descent=descent)
    font.setupNameTable({
        "familyName": "Podrace Menu",
        "styleName": "Regular",
        "uniqueFontIdentifier": "PodraceMenu-Regular 1.1",
        "fullName": "Podrace Menu Regular",
        "psName": "PodraceMenu-Regular",
        "version": "Version 1.1",
        "copyright": "Letterforms from LEGO Star Wars: The Video Game, © LEGO and Lucasfilm.",
    })
    font.setupOS2(sTypoAscender=ascent, sTypoDescender=descent,
                  usWinAscent=ascent, usWinDescent=-descent, fsSelection=0xC0, version=4)
    font.setupPost()
    add_kerning(font.font, cmap)
    # Stable timestamps make regenerated assets comparable.
    font.font.recalcTimestamp = False
    font.font["head"].fontRevision = 1.1
    font.font["head"].created = font.font["head"].modified = 3786912000

    OUTPUT.mkdir(exist_ok=True)
    ttf = OUTPUT / "PodraceMenu-Regular.ttf"
    font.save(ttf)
    with TTFont(ttf, recalcTimestamp=False) as webfont:
        webfont.flavor = "woff2"
        webfont.save(ttf.with_suffix(".woff2"))


if __name__ == "__main__":
    main()
