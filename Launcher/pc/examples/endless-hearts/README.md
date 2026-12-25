# Endless hearts

An example of `MOD_BYTES`: the game can already do this, and one jump stops it. Bolts, sabers and
explosions still hurt a player, but take no hearts. Falling into a pit still counts as a death.

## Evidence

| Function or data | PC | Confidence | What it does |
| --- | --- | --- | --- |
| `ObjHitObj` | `0x42fff0` | strong | What happens when something hits an object. At `0x43021e`, for a player only, it reads a flag of the game's own, `0x76b032`. When that is set, it plays the hit and leaves without taking a heart. |
| The jump when the flag is off | `0x430226` | read | `je 0x43026a`, to where hearts are taken. As two `nop`s, the game always goes on as if the flag were set. |

Setting the flag from `step` would work too, but other places read it.
