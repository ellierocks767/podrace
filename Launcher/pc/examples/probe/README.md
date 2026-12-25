# Probe

An example of a mod for finding things out. Before each step it writes Player 1's buttons, height and upward
speed to the log. Passing the sync test shows that a mod is safe, not that it works, so run this with the
mod and without it, and compare. The guide says how. Change what it writes to suit, and don't merge a copy.

## Evidence

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| The first player's object | `0x78b2b4` | read | A pointer to Player 1's, or Player 2's if only they have joined, or null between rooms. Its height is a float at `+0x6c`, and its upward speed one at `+0x78`, which `ApplyGravity` changes. |
