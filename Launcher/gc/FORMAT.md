# mod.gcm

What `modkit.py` makes from a GameCube mod's `mod.c`, and what the emulator loads. Numbers are big-endian.
Everything in it is untrusted: the emulator checks each offset, size and count before it uses it.

| Offset | Size | What it is |
| --- | --- | --- |
| 0x00 | 4 | `PGCM` |
| 0x04 | 4 | Format, 1 |
| 0x08 | 4 | `MOD_INTERFACE` that it was built for |
| 0x0c | 8 | The game, `GL5E4F` and two zero bytes |
| 0x14 | 4 | Size of the image, a multiple of 32 |
| 0x18 | 4 | Number of relocations |
| 0x1c | 4 | Where `const Mod mod` is in the image |
| 0x20 | 4 | Where `mod_api` is in the image, or 0xffffffff if the mod doesn't use it |
| 0x24 | 4 | Size of the whole file |
| 0x28 | 24 | Zero |
| 0x40 | | The image: code, constants and the `.modptr` pointers, linked as if it started at address 0 |
| after it | 8 each | The relocations, by rising offset |

A relocation is two words: `type << 24 | offset`, where the offset is into the image, and the target, also an
offset into the image. With `address` = where the image is loaded + target, it writes:

| Type | Writes |
| --- | --- |
| 1 | `address`, 4 bytes |
| 2 | The low 16 bits of `address`, 2 bytes |
| 3 | The high 16 bits, 2 bytes |
| 4 | The high 16 bits, plus 1 if bit 15 of `address` is set, 2 bytes |

Branches inside the image need none. The image calls the game by its address, and Podrace through `mod_api`.

The list of changes, the memory's size and the functions are read from `mod` in the relocated image: the
structures in [`mod.h`](mod.h), 4 bytes for each pointer. The memory isn't in the image. Podrace gives each mod
its own, zeroed, and puts its address in the `MOD_KEEP` pointer.

A mod has no variables of its own outside `.modptr`: `modkit.py` refuses `.data` and `.bss`.

The launcher names the mods of a run in a UTF-8 text file whose path is in `ORCA_GAME_MODS`. Each line is
`<id> <sha256 of mod.gcm, 64 lower-case hex digits> <absolute path of mod.gcm>`, ends in LF, and the lines are
sorted by id. The path is the rest of the line and can have spaces. Without the variable there are no mods.
