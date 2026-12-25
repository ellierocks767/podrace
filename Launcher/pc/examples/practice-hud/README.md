# Practice HUD

An example of `draw` and of memory. It shows Player 1's position, speed over the ground in units a second,
and the fastest speed since the room began. It changes nothing in the game, so either player can have it on
without the other.

## Evidence

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Player 1's object | `0x78b2b4` | read | A pointer, or null between rooms. Its position is three floats at `+0x68`, with height in the middle. Podrace's own state check reads them too. |
