# ForetoldRewards — POE2Fixer Plugin

Shows the foretold rewards of the Rite of the Nameless on the endgame atlas: for each map
that carries a ritual line, the rewards the rite can offer there, priced through the host's
price service, so you can plan which route to take before you run it.

## What It Does

- Reads the atlas through the host (`ctx->Atlas`: nodes, connections, selection) and
  computes each foretold reward from the line seed and the game's own reward pool, the
  way the game does.
- Plans routes by the game's own rules for the Rite line: each map next to the previous
  one, regular maps only (no unique maps, towers, citadels, hideouts, Conquerors sites
  or Recruitment Outposts), never a completed map, and only routes the game lets you
  finish. Maps you already picked in the game are kept: planning continues from them.
  A character's first Rite line, which the game limits to its quest maps, is not modelled.
- **Find best path** lists the 100 most valuable routes, best first.
- Lists the routes in its window with the reward of every map. The routes you select are
  drawn on the atlas with a reward label over each map.
- **Hover mode**: point at a map the Rite line offers and press **Ctrl+Alt** to lock it as
  the start (or, after picks in the game, as the next map) and plan from it. **Esc** drops
  the plan.
- Prices every reward with the host's price service (league and source are chosen in
  POEFixer Settings -> Prices).
- Map and biome filters: exact map names or `*substring*`, and per-biome toggles.
- A Performance tab with frame timings for troubleshooting.

## Settings

In the host Plugins settings tab: **Show window**, **Hover mode** and a **Debug overlay**
(with an option to show the coordinates of every map). **Show window** and **Hover mode**
are on by default and remembered, as are the window's own switches; closing the window with
its X keeps it closed until you tick **Show window** again. The debug overlay is off at every
start.

## Disclaimer

A plugin for POE2Fixer. Use at your own risk. Not affiliated with
Grinding Gear Games.
