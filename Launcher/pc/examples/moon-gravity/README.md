# Moon gravity

An example of `MOD_WRAP`: every call to one of the game's functions goes through the mod first. It lets the
game pull a player down as usual, then gives back half of what that took from their upward speed. Everything
else falls as before.

## Evidence

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| `ApplyGravity` | `0x471f90` | strong | `void (object, const float *pull, float height, float rate, const float *ground)`: changes an object's upward speed for one step. `pull` replaces the character's own gravity when it isn't null, and `height`, when it isn't 0, makes the object hover that far above `ground`. Its callers show five arguments: each takes 20 bytes off the stack afterwards. |
| An object's upward speed | object `+0x78` | read | `ApplyGravity` adds gravity times the length of the step to it at `0x47244e`. |
| The players' objects | `0x78b2b4` and `0x78b2b8` | read | Pointers to those who have joined, or null. If only Player 2 has, theirs is in the first. Podrace's own state check uses them too. |
