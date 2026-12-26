# Practice HUD

The counter goes up when you press A. Holding it counts once. Try it in the diner on both pads.

## Evidence

No game addresses. `step` reads the new presses from `ModStep` and keeps the counts in
`MOD_KEEP`. Each `draw` reads them and writes only to a local string.
