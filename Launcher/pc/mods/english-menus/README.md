# English menus

Shows the Japanese 1.0 PC release's menus, prompts, options, control setup, shop, level select, status
screen, chapter titles, and character names in English at draw time using the game's own font
(`jap_lego_font_01`). The developers' debug menu is already mostly English, and if the Baby menu mod is
also on, its custom pause label stays untouched. Story crawls, tutorial hint prose, credits, and legal
text are left untouched.

## How it stays look-only (`changes_game: false`)

The game loads `stuff\japanese.txt` in `0x493f10` into the main arena (`*0x7995c0`), stores 1252 pointers in
`0x3289a80`, and copies 58 of those pointers into globals in `0x77b27c..0x77b32c` and `0x779344..0x779374`.
All of those addresses sit inside the memory ranges that Podrace saves, rolls back, and sends during live
repair (`snapshot.c`). Modifying the loaded table or the arena allocator would shift arena allocations or
leave host-only pointers inside repaired state when only one player uses this mod.

Instead, this mod leaves the loaded string table, globals, and arena untouched and wraps only the three
draw-time text entry points:

- `0x4f29d0` (single-line text draw): translates before rendering.
- `0x4f2f00` (word-wrapped text draw): translates before word wrapping, so wrapped lines break cleanly on
  English spaces and pass through `0x4f29d0` as pure ASCII.
- `0x4f2950` (string-to-glyph decoder): catches the direct caller `0x494760` so Episode/Chapter headers on
  the level intro screen draw in English while story crawl paragraphs stay Japanese.

A line made of several labels, such as `Auto-Save: On`, is put together from the longest label at each
place. If anything Japanese is left over, the whole line stays as it was: hints and crawls mention many
labels (`上`, "Up", is also the first half of `上陸`, "landing"), and half a line in English helps no one.

The mod keeps nothing between draws (its one counter is back to 0 when a draw returns) and writes only to
local stack buffers. The stock
`jap_lego_font_01` QFont contains all ASCII letters (`A-Z`, `a-z`), digits (`0-9`), and punctuation
`! ' ( ) + , - . / : < = > ? @ \ _ %` (`$` is a checkmark, `#` is a down arrow, and accented letters such
as `é` are absent, so `Padme` is written without an accent).

### Japanese vs. English layout notes

- `0x493f9e` sets the global text scale `0x77acb4` to `1.25f` for Japanese (`1.0f` for English), matching
  `jap_lego_font_01`'s 48 px height to `lego_font_06B`'s 60 px (`48 * 1.25 = 60`).
- `0x45e13c` checks language `0xb` (Japanese) and puts the display-revert countdown digit before string
  `1216` (`"9"` + `table[1216]`) instead of after it, so `1216` is written `"s - Restore previous display"`.
- `0x4fcc52` passes `table[1246]` to `sprintf` with `slot + 1`, but `Japanese.txt` omits `%i`, so `1246`
  also omits `%i` (`"Autosave will use the Hard Disk"`).
- `0x453b63` uses string `1185` for the crawl-skip prompt (`"Press the ESC key"`), which was mislabelled
  as Player 1 in `Japanese.txt`.

## Evidence

Confidence is lsw1-decomp's for its match with the GameCube version. "Read" means the code was read in the
PC binary.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| String pointer table (`lbl_803DED88`) | `0x3289a80` | read | Array of 1252 (`0x4e4`) `const char *` pointers populated by `0x493f10` from `stuff\japanese.txt`. Read-only in this mod. |
| `fn_800E2944` | `0x493f10` | strong | Loads the language text file into `*0x7995c0`, encodes non-ASCII codepoints as `0x08 lo hi`, fills `0x3289a80`, and sets the Japanese text scale `0x77acb4` to `1.25f`. Context only; not patched. |
| `fn_8007AC80` | `0x4f29d0` | partial | `void (const char *text, float x, float y, float z, float sx, float sy, float sz, int align, int r, int g, int b, int a)`: single-line text draw. 24 callers take 48 bytes (12 args) off the stack; no register inputs. Starts with `b8 34 50 00 00` (`mov eax, 0x5034` for `_chkstk`). Writes last-drawn width/height to `0x334bb8c`/`0x334bb88` (read only by `0x47ed90` immediately after drawing the ASCII stud counter). |
| `fn_8007B298` | `0x4f2f00` | strong | `void (const char *text, float x, float y, float z, float sx, float sy, float sz, int align, int r, int g, int b, float max_w, int max_lines, void *unk, int unk2, int a)`: word-wrapped text draw. 22 callers take 64 bytes (16 args) off the stack; no register inputs. Starts with `b8 20 50 00 00` (`mov eax, 0x5020` for `_chkstk`). Calls `0x4f29d0` per wrapped line. |
| String-to-glyph decoder | `0x4f2950` | read | `void (const char *src, uint16_t *dst)`: converts a game-encoded string (`0x08 lo hi` or ASCII) into QFont glyph IDs via `0x5294a0`. Pure cdecl (2 stack args). Starts with `56 8b 74 24 08`; loop jumps to `0x4f2960`. Called only from `0x4f29d0`, `0x4f2f00`, `0x48e610`, and `0x494760`. |
| Level intro / crawl renderer | `0x494760` | read | Draws Episode/Chapter headers and crawl paragraphs directly via `0x4f2950`. Crawl duration is driven solely by the fixed timer at `0x2ee6310` against `0x648fec`, independent of text length. |

## What stays Japanese (and textures checked)

- **Story crawls** (`52` and `400..491`) and **in-level/shop tutorial hints** (`600..639`, `680..682`) are
  intentionally left untouched so only menu, prompt, level, chapter, and character labels are shipped.
- **Textures checked:** `Stuff/PC_Legal_Jap.nup`, `Levels/Titles/titles.nup`, `Levels/Status/status.nup`,
  `PC/configbackdrop.dds`, `Stuff/PC_bits.nup`, `Stuff/things.nup`, and `Levels/Map/Map_E/map_e.nup` all
  contain English art already (no Japanese text is baked into menu textures).
