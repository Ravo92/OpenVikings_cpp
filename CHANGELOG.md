# OpenVikings Remaster Changelog

## 2026-12-28 · 03:22 CET

The Windows version of 8th Wonder can now connect to Steam when the optional Steamworks runtime is installed.

- Launch from your Steam library or double-click the installed game to request Steam status and overlay support.
- Start with `-nosteam` to play without the integration. See the [setup guide](Readme-Advanced.md#optional-steamworks-support-for-8th-wonder).

## 2026-12-23 · 13:36 CET

You can now switch VSync on or off under **Options > Graphics** while playing.

- VSync is on by default. Turning it off can increase the frame rate but may cause screen tearing.
- Changes take effect immediately and are saved for the next launch.

## 2026-12-23 · 13:21 CET

You can now check your OpenVikings version from the main menu.

- The lower-left corner shows the remaster version, compile date and time. The original game's details remain on the right.

## 2026-12-13 · 22:38 CET

Cultures 2 now has an experimental native launcher for x86-64 Linux. It uses the original game data for local single-player play.

- Play campaigns and local Skirmish with a software-rendered world and interface.
- Switch between a resizable window and fullscreen with F11.
- Hear sound effects and synthesized DirectMusic scores and watch the original Bink movies.

## 2026-12-13 · 02:03 CET

OpenVikings now uses Direct3D 11 hardware rendering by default.

- The GPU draws terrain, sprites, the minimap and interface elements. You can choose Hardware or Software in Graphics settings.
- Switching between normal and zoomed-out views can reuse drawing buffers to reduce pauses.
- A click that advances the title screen starts the intro without skipping it while the button is held.
- Byzantine bakeries have more room to find a valid starting position in local Skirmish games.

## 2026-11-06 · 02:18 CET

Computer villages establish their essential workforce before assigning extra jobs.

### AI

- Computer players keep a builder, a farmer, a hunter or fisher, and collectors for available wood, clay and stone supplies.
- Carriers receive workers last. Existing carriers and surplus workers can take over missing essential jobs; warehouse carriers share the collection routes.
- The last farmer at a farm becomes a miller only after a qualified civilian has taken over that farm.

## 2026-11-01 · 14:43 CET

Woodcutters work more consistently at their chosen tree.

- Woodcutters keep their work target between axe swings, avoiding unnecessary failed attempts and repeated approaches. This applies to your villagers and computer opponents.

## 2026-10-31 · 10:52 CET

Skirmish player colors have clearer defaults.

- Your player defaults to blue when colors are freely selectable.
- The first hostile computer opponent defaults to red. Allied and neutral computers receive other available colors.
- Maps with fixed colors retain their configured player colors.

## 2026-10-31 · 09:53 CET

Treasure chest visuals now update reliably beside rocks.

- Fixed an original-game issue that left chests looking closed after collecting their reward when a nearby rock blocked their position.

## 2026-10-22 · 18:57 CEST

Computer villages manage construction and housing more effectively.

- Computer players give new homes priority after their first farm.
- Small computer villages use one builder, leaving more villagers available for gathering and production.
- Computer players use building materials already in their warehouses when planning construction.
- Villagers trapped inside construction sites can walk out.
- Cultures 2 movies no longer require `binkw32.dll`, and music no longer requires the separate `gedx8musicdrv.dll`.

## 2026-10-21 · 19:58 CEST

Computer opponents build more sustainable settlements and coordinate their armies.

- Computer players prioritize staffing existing workplaces, food production and housing before expanding or recruiting more soldiers.
- Computer villages limit farms, mills, bakeries, wells and beehives to two each and assign more workers to gathering raw materials.
- Computer families balance women and employed civilian workers to support population growth.
- Computer armies gather before attacking and aim for roughly 60% melee fighters and 40% archers. Easier difficulties have smaller armies.
- Destroyed computer warehouses leave their actual stored goods behind instead of a fixed food reward.
- Doubled hunters' search distance for live prey.
- Added civilization-specific headquarters for new Skirmish and multiplayer games: pyramids, castles, cathedrals and palaces.
- Added an archer appearance and an Arabian soundtrack for Egyptian settlements.
- Fixed an original artwork issue that left some Saracen woodcutters without heads while chopping.
- Felled trees blocked by rocks no longer remain permanently stuck.

## 2026-10-20 · 23:43 CEST

A new Skirmish menu makes games against computer opponents easier to set up.

- Separated story missions from Skirmish maps in the single-player menu.
- Added map previews, starting-position selection and difficulty selection to Skirmish setup.
- Added dropdowns for player type and civilization, plus a button to fill open positions with computer opponents.
- Improved menu readability with clearer map descriptions, previews and player lists.
- Computer opponents use their civilization's buildings and must gather, produce and transport their own supplies instead of receiving free resources.
- Added a multiplayer connection display showing each player's delay and connection stability.
- Added experimental Die Saga support, including its campaigns and user campaigns loaded from unpacked folders.

## 2026-10-19 · 23:56 CEST

More languages and another Cultures game are supported.

- Added Unicode support for names and messages, including multiplayer chat and the savegame editor. Available characters depend on installed Windows fonts; no new translations are included.
- Added experimental Cultures 2 support with its own menus, campaign map, animals, music and movies.

## 2026-10-18 · 18:45 CEST

New multiplayer connections and savegame tools expand how you can play.

- Added experimental LAN and direct-address multiplayer without DirectPlay. All players need the same OpenVikings version.
- Added a savegame editor for villager names, needs, health, equipment, experience and building inventories, with undo and redo.
- Added map export from saves, including terrain, buildings, villagers, animals, vehicles and signposts. Exported maps start a new game and do not retain mission progress or scripts.
- Music initialization no longer holds up menus and game startup.
- Automatic builder recruitment checks whether construction sites are reachable, reducing repeated assignments to inaccessible sites.

## 2026-10-17 · 03:35 CEST

Village life receives improvements to gathering and workshop presentation.

- Computer-controlled collectors leave gathered goods at their work flags for warehouse carriers and resume gathering when storage space becomes available.
- Improved Viking wooden-spearman sleep animations and the appearance of stone and marble in stonemason animations.
- Added the potter's oven fire during brick production and the baker's complete cake-making animation.

## 2026-10-16 · 20:48 CEST

Modern display options make the game more comfortable to play on current Windows PCs.

- Added borderless fullscreen and resizable windows, with Alt+Enter switching and mouse confinement.
- Menus, the interface, the cursor and loading screens scale with your resolution while preserving their proportions.
- Added a larger minimap and improved fullscreen movie presentation.
- Computer players take over other active human starting positions when you play multiplayer maps alone.
- Schools teach the selected skill instead of awarding experience for the pupil's previous job.
- Builders stop working on vehicles that another worker has already completed.
- Soldiers consider more valid targets within their weapon's permitted range.
