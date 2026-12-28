# 85 ms hitches of RohanTheoden: cause and proposal (not built)

Log: Old Brown Lands, 2026-12-15, 19:05:43 to 19:07. 9 updates, 84.7 ms on average, 85.9 ms at most,
33 to 58 logic steps apart.

## Cause (read from S's game.dat, .text CRC 93C6F754)

- Module vt 00C769EC is SpecialAbilityUpdate (update 0x854DF7). A special ability walks the hero to its target.
- 0x852D59 gives the AI a new order. Entering that state runs 0x74DADA, then 0x749344.
- 0x749344 first asks 0x6FB754 about the target. If that says no, it calls 0x745C6C(goal, unit).
- 0x745C6C goes back from the goal towards the unit in steps of 20 world units ([0xBDBC6C] = 20.0, step
  count = distance * 0.05 + 1, [0xC29938] = -0.05) and calls 0x6F5BB0 at each step until one is reachable.
- 0x6F5BB0(unit, from, to) is a quick "can it be reached" test: terrain layer of both points (0x680A75),
  their path cells (0x6EA076), then a compare of their zones. It is not a path search.
- 0x680A75 walks every bridge, samples the ground height, then walks the wall layers (0x6E89EE) and calls
  0x6EE600. It runs twice per test, and the `from` point is the same in every step of the loop.
- If no step succeeds, the order fails and the ability gives it again later.
- PfNbr is not involved: none of its hook sites is on this path. The ~30 % of samples at 0xF4BAxx are the
  fast floor() replacement, called by the height and cell code.

Not known: how many steps the loop made. 85 ms looks like too much for a distance inside the map, so the goal
may be far outside it. The log does not hold the goal. One counter at 0x745C6C would settle it.

## Proposal (game.dat layer, every player needs the same file)

1. Remember the layer of `from`. One entry in 0x6F5BB0: unit, the 3 coordinates, the layer, valid only within
   the same logic step and the same loop. Same result, about half the work. The workers' 0x67D5A0 uses the
   same test (about 11 % of all logic samples), so they may gain too if `from` repeats there (to be checked).
2. Skip steps whose point is outside the map in 0x745C6C. Only worth it if the counter shows a far goal. It
   must be proven that 0x6F5BB0 can never succeed there.
3. Remember a failed search: same unit, same goal cell, same unit cell, zones not rebuilt since: fail at once.
   It only helps if the unit stands still between two tries.

1 gives the same result by construction. 2 and 3 need that proof first. All must depend on simulation state
only (no clocks), or multiplayer goes out of sync.

## Expected gain (estimate)

1 alone: 85 ms to about 45 ms. With 2, if the goal is far outside: a few ms. That removes 9 hitches from this
53 minute game. The average frame rate does not change.

## Porters (the other "85 ms" entries)

- Porters placing a building (DozerAIUpdate 0x88CAF5, 12 to 64 ms) do no search. The time is the building's
  drawable being made: models loaded and cloned. FileKeep helps with the file part only.
- RohanWestfolder (79 to 86 ms): 42 of 49 samples in ZwClose, closing a file after loading a model. FileKeep
  moves that close to another thread.
