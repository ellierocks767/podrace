# Practice HUD

An example of `draw` and of memory. It shows the first player's position, speed over the ground in units a
second, and the fastest speed since the room began. That is Player 1, or Player 2 when they play alone. It
changes nothing in the game, so either player can have it on without the other.

## Evidence

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| The first player's object | `0x78b2b4` | read | A pointer to Player 1's, or Player 2's if only they have joined, or null between rooms. Its position is three floats at `+0x68`, with height in the middle. Podrace's own state check reads them too. |
