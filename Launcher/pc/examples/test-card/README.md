# Test card

An example of replaced textures. The diner's floor becomes a chequerboard. There is no `mod.c`, since only
pictures change.

## Textures

`modkit.py textures DIRECTORY --only map_e --number` showed which ones the floor uses. Both new pictures
were made for this mod with a few lines of Pillow, and use nothing from the game.

| Texture | Where | The new one |
| --- | --- | --- |
| `64x64-1faab1576d8b2030` | The floor of the diner | Blue and grey squares, 128 by 128 |
| `64x64-b1f2422fcf828ffe` | The other tiles of the same floor | Red and brown squares, 128 by 128 |

The colours are dark because the game shows a reflection through this floor.
