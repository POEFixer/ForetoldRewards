# Changelog

## 1.1.2

- Built with the plugin SDK headers of POEFixer 438. Nothing changes in what the plugin does.

## 1.1.1

- Your settings are remembered: Show window, Hover mode, Live, the value currency and the update throttle no longer return to their defaults after a restart or an update.
- Routes and rewards follow your Atlas at once after you take or refund a passive that changes the Rite line.
- Selecting many routes no longer drops the frame rate, and Live search is lighter on the game.
- The window no longer stays on "Computing".
- The plugin says when routes stop at the edge of the loaded atlas.
- After switching to another character, maps no longer show the names of the old atlas.
- Search: "+" adds a reward whose name is part of a longer one already in the box, and a box of only spaces or commas is no search.
- "Debug overlay" no longer turns off hover and Ctrl+Alt.
- Your exclusion lists are never replaced by the defaults because another program had the file open.

## 1.1.0

- Path of Exile 2 patch 1.0.1: what the plugin takes from your Atlas (more maps on a line, the chance of a second reward, the unique rewards) is read from the new game version again. After the patch routes could be planned too short and with wrong rewards.
- The list of special map names, used while the game has not given a map's type yet, follows the patch in every language.

## 1.0.9

- Path of Exile 2 patch 1.0.0c: the list of special map names, used while the game has not given a map's type yet, follows the patch (Precipice is now called Forge).

## 1.0.8

- Routes follow the game's own rule for the Rite line in Path of Exile 2 1.0: a route only goes through regular maps. Recruitment Outposts, Conquerors sites, Precipice, unique maps, towers, citadels, gateways and other special maps were planned as steps the game would not let you select. The plugin now reads each map's type from the game and never plans them, in every game language.
- A map that has not loaded on the atlas yet is no longer planned as a step.
- When you have already picked maps in the game, a lock, Search or Find best path plans the rest of the line from your picks. Before, it planned a new full route from the map the game offers next: too long, sometimes back over a map you had picked, and with the wrong rewards. Routes that no longer start with your picks are dimmed, and a note asks you to plan again. After a pick, Ctrl+Alt locks the next map, and the window and the hover hint say so.
- Find best path lists the 100 most valuable routes, best first, instead of only the routes tied for the top value (usually one to three).
- A note tells when routes stop at the edge of the part of the atlas that is loaded, so you can zoom out and plan again.
- The number of maps on a route no longer stays at five when the line's first read came before the game had its data.
- The Performance tab shows whether the map types were read from the game.

## 1.0.7

- Path of Exile 2 1.0: the rewards are worked out from the new game version's data again (which rewards a line can offer, how many maps a path may span and the chance of a second reward).
- The three castle biomes of Path of Exile 2 1.0 (Karui Castle, Maraketh Castle, Ezomyte Castle) are named and can be excluded in the Exclusions tab; until now a castle map's biome was unknown and could not be excluded. Your saved biome exclusions are kept, and the castles start not excluded.

## 1.0.6

- Built with the current plugin SDK headers (desktop 396: the Well of Souls offers; desktop 395: merchant tab listings and item granted skills). Nothing changes in what the plugin does.

## 1.0.5

- Source notes only: how a second reward is kept apart from the first, as of game patch 0.5.5f. Nothing changes in use.

## 1.0.4

- Built with the current plugin SDK: a controller that is not XInput reports no port (-1) even when ready.

## 1.0.3

- Follows the program language (ten languages).
- The notes in the settings tabs (the lock hint, exclusions, prices and performance) wrap at the tab's edge instead of running past it.
- The reward search also matches the English reward names in every language, so the default "Mageblood" and searches typed in English find their chains in every program language (a search typed in another language finds them while that language is shown); the reward picker and its Browse list match the English names too.
- Searches, the reward picker and the chain filter ignore letter case in every alphabet (Cyrillic, accented letters), not only in English.
- The result order and colours of a search stay the same after the program language changes.
- A long search no longer ends in a broken character when it fills the search box.

## 1.0.2

- Works with the separate menu window (POEFixer 366): the host hands the plugin the right drawing context for its settings tab and for its overlay.
- The settings tab also sets its drawing context itself, so it draws in the right window with the menu in a separate window.
- Its window now has the POEFixer gear menu (POEFixer 366): lock it, take it out of the game onto any screen, reset its position or close it; its place and size are remembered separately in and out of the game.
- Pointing at the window out of the game, or at the POEFixer menu window lying over the atlas, no longer highlights or locks the map under it.
- Fixed: the chain list and the excluded-maps list no longer leave the window half-drawn when they are scrolled out of view.

## 1.0.1

- Rebuilt with the updated plugin SDK headers (POEFixer 365 adds optional calls for UI control names, stash objects and tabs, wider entity scans and the host automation flag). No change in what the plugin does.

## 1.0.0

- First versioned release.
