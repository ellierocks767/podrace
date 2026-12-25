# Test memory

For the sync, repair and replay checks: with this on, two games stay the same only if Podrace keeps a
mod's memory with everything else.

| Function | PC | Confidence | What it does |
| --- | --- | --- | --- |
| `NuRandInt` | `0x4c3a90` | partial, read | Steps the seed at `0x2c1b588` and returns it. |
