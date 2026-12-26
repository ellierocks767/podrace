Shows the direction and the buttons that each player holds, at the bottom left: Player 1's below, and Player 2's above
while that player is in the game. The letters are Jump, Attack, Special, Tag and Pause. It shows what the game got in the
step on screen, so it's right in replays and for the other player in a room too.

It changes nothing in the game, so each player chooses it alone.

## Evidence

"Read" means the decomp has no match there, so the code was read in the PC version.

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| Players | `0x78b294` | read | Player 1's object, then Player 2's, or null. Bit 0x80 of `+0x204` is set while the player is in the game. |
