# Podrace Menu

Podrace Menu is a scalable version of the LEGO Star Wars menu lettering from
[the original atlas and glyph map](../../Tools/podrace/font-source). The letterforms
belong to LEGO and Lucasfilm and are outside Podrace's GPL license. See the
[launcher credits](../../Launcher/README.md#license).

Use [TrueType](../../Data/Sys/Orca/Fonts/PodraceMenu-Regular.ttf) in native UI and graphics tools, or
[WOFF2](PodraceMenu-Regular.woff2) on the web. Both files contain the same
single-color outlines. For the in-game look, draw light text with a dark
stroke. Use a fallback font for characters outside the atlas's coverage.

Regenerate both fonts and [the project icon](../icon.svg) from the repository root with Python and the `pillow`,
`fonttools`, `potracer`, and `brotli` packages installed.

```sh
python Tools/podrace/make-menu-font.py
```
