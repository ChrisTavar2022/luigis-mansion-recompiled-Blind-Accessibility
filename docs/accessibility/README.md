# Blind accessibility

This fork makes Luigi's Mansion Recompiled playable with a screen reader. The method comes from the Accessibility Mod Template by Happy Starfish (CC BY 4.0). That template targets Unity games through MelonLoader; this port is native C++, so its rules apply here and its C# code is reference only.

Keep lists in everything under this folder: no pipe tables or layouts that depend on position.

## What is where

- `template/`: unmodified copies of the template files, for reference. Never edit them. `TEMPLATE_CLAUDE.md` and `TEMPLATE_README.md` were renamed so Claude Code does not load the template's setup interview as project instructions.
- `game-api.md`: this port's version of the template's game API notes: keys, hook points, game data. Only verified facts go in it.
- `project_status.md`: current milestone and next steps.

Left out of the copy: the German docs, `CLAUDE.de.md`, `scripts/` and `csproj.template`, which are duplicates or MelonLoader-only.

## Rules

From the template:

- Playability, not simplification: the game plays as it does for a sighted player. Never add a cheat or shortcut without asking the user first, and only when no other approach works.
- Never guess at game code. Check the symbols, decomp and docs first, and record findings in `game-api.md`.
- Never override keys the game or port uses, or keys screen reader users rely on.
- Keep announcements short and clear, and do not repeat them. Important events announce themselves, and the last announcement can be repeated.
- Separate input, text extraction, announcements and game state, with one handler per screen or feature.
- Every piece of text a menu shows must be a real, spoken label with its current value.
- All announcement text lives in one localization table, with English as the fallback.
- Handle missing data gracefully: log it and tell the player, do not fail silently.

Specific to this project:

- The game is played with a controller, and accessibility features are controller-driven too. Do not add keyboard controls for them. The port's existing keyboard bindings stay as they are.
- Accessibility turns on automatically when a screen reader is detected. The setting is Auto, On or Off, default Auto, and a player who chooses Off stays off.
- With no screen reader and the setting on Auto, the game must behave exactly as it does today.
- The first-run disc setup must work without sight, because it comes before everything else.
- Speech never runs on a guest thread. A guest thread that stays in a host call stalls the game (docs/RECOMPILER.md), so guest code only queues text and a separate thread speaks it.
- Hooks follow the port's rules: `tools/recomp/hooks.txt` plus `HLE(name)`, US first, with PAL added through `VA()`/`VOFF()` or gated by `port::usCodeFeature()`.
- Speech goes through Prism (`extern/prism`, loaded at run time; Tolk in `extern/tolk` is the fallback). The accessibility fork is Windows only (the user, 2026-12-01: no Linux or Mac version is planned); non-Windows builds compile without speech.
- Spoken menus read focused items and tooltips, not plain text: anything the player must know in a menu goes in a widget's label or tooltip.
- Test with a scratch APPDATA and `LM_CARD_DIR`, `LM_OFFSCREEN=1`, and an announcement log so runs can be checked without listening. The user's NVDA testing has the final word.
- Every automated run sets `LM_ACCESS=1` (runs silently) or `LM_ACCESS=0` (off), because on Auto a test would speak over the user's NVDA. Use `LM_ACCESS_LOG=<file>` to read announcements and `LM_VIRTUAL_PAD` for a scripted controller.

## Controls

These work in the options menu and on the setup screens:

- D-pad or left stick: move between items.
- D-pad or left stick left and right on a slider: change its value.
- A: press, toggle or open.
- B: close a list, or close the options menu.
- Right stick press: while Luigi is free, the next of health, total money and location, starting over after 5 seconds without a press. In menus, cutscenes and conversations it repeats the last announcement.
- Left stick press: open or close the Go to menu. It acts on release, because it may be the start of pressing both.
- Both sticks pressed in: open or close the options menu.
- Both shoulder buttons together, in play: turn every audio cue off, or back on. On an Xbox pad both bumpers are the game's Z, so a lone bumper's Z reaches the game a moment late.
- Left and right on a cue in Accessibility > Audio cues: that cue's own volume.

## How the spoken menus work

`src/recomp/access.cpp` needs no code per option. ImGui's gamepad navigation moves the focus, ImGui's log holds the text every widget draws, and the item hooks in `src/imgui_hooks/` mark where the focused item and its tooltip are in that log. Text with no control, such as notes between options, cannot take focus and is not read. Disabled options cannot take focus either.

## Accessibility tab

The options menu opens on an Accessibility tab with the mod's settings and an audio cue glossary. Pressing a glossary entry plays that cue.

## Go to menu

`src/recomp/access_nav.cpp`. The left stick opens a list of what is in Luigi's room, by category: doors, coins and money, hearts, keys, chests, treasure, Toads, furniture. D-pad left and right change category, up and down move through it, A chooses, B closes.

Luigi then walks there by himself. The route comes from a layout of the whole map, built once from its collision, `col.mp` on the disc, when the map starts: every floor over every spot, stairs included. It stays inside the room. Searches run on their own threads, so the game never waits for one. The walk replaces the stick input, so moving the stick takes control back. Doors, chests and Toads get an A press on arrival; furniture gets "At the chair" and no press. Chests and Toads are routed round. A chest walk tries each side of the chest in turn, its front first, facing it and pressing A, until a scene starts. Changing category says its name and position, such as "Doors, 1 of 3", with the first item. If something blocks him he marks that spot and plots again, up to six times. If nothing gets him close enough he goes to the closest spot and says so.

Furniture comes from the map's table `jmp/furnitureinfo`, read with the layout. `kModelWords` turns its model names into words, and anything not listed says "Furniture". A press of A in play says the piece Luigi faces. Furniture has no beacons, by the user's choice.

## Vibration guide and stairs

On a DualSense, Switch Pro or Switch 2 Pro controller, the controller says by vibration what Luigi is beside (`feelFrame` in `access_world.cpp`, from `nav::feel` and the door records): nothing in the open, steady and full against a wall, with a short break each time he moves on along it, pulses at a doorway, a double pulse at a locked door, and a fast tingle beside furniture, a chest, a Toad or a person. The hook and pull vibration go first. While the vacuum runs none of this plays: instead the coin, treasure or object it could pull in is felt, faint far off, strong as it comes in, nothing when the nozzle points away (`vacuumFeel`). Stepping onto stairs says which way is up and which down, by the left stick ("Stairs. Up north, down south."), on any controller. The vibration settings are in Accessibility > Vibration, the stairs line in General.

The pull guide on a DualSense (2026-12-04, the user: the better the angle, the stronger): `haptics::pull(lined, pan)`, lined 0 pulling straight at the ghost to 1 straight away; strength 0.06 + 0.94 x lined cubed, pitch 50 to 160 Hz, a slow rough throb far off that smooths to a solid hum within about 10 degrees, a double click (`Effect::Lock`) on lining up within about 12 degrees (again only after drifting past 18), and a lean of up to half toward the side to turn the stick. The Vibration tab ends with the Vibration key: each feel described, A plays it on the controller (`###vibkeyN` buttons; the pull sample sweeps from off to lined up). Scenario `vibkey`.

## Object sounds and auto interact

`src/recomp/access_world.cpp` scans for chests, keys, hearts, treasure, spilled money, doors, Toads, showing ghosts and banana peels on the floor in Luigi's room. The sounds and auto interact read only that list, and auto interact acts only on chests, keys and doors, so it cannot touch furniture or anything on walls. All are settings in the options menu's Accessibility tab: object sounds (which include banana peels) and ghost sounds default on, auto interact default off.

## Game Boy Horror

The map (Y, `pollGbhMap` in `access_game.cpp`) says the floor, Luigi's room and the visited rooms of the floor. Zoom only changes the picture and is not spoken. The search view (X, `searchView` in `access_world.cpp`) names what lies in the middle of the view, furniture and the object list, by left and right only, and says "look up" or "look down" when height is more than 17 degrees off. Pictures drawn on the screens carry no text, so all these words are built here.

## Difficulty settings

In the Accessibility tab, for screen reader players only. On by default: no damage from ghosts and bosses, no damage from thrown objects, dropped items do not vanish, health refills by itself. Off by default: no damage from hazards, from floors, and no lingering damage. The user asked for each, so the rule against cheats is met, and each can be turned off.

## State of a room

Advice follows the state of the room, read from the game, not from where the player should be by the guide. A room's lit bit (room objects at `0x804D8178`, 0x14C each, +6 bit 0x80) says it is cleared. A boss or portrait ghost's advice speaks only while it is there, and Boo advice only when the game's own records put a Boo in a cleared room.

## Audio cue choices

Each cue has its own setting in the Accessibility tab, under the Object sounds and Ghost sounds groups. A cue turned off is skipped when the nearest object is chosen, so the next nearest kind still sounds. The Go to menu is not affected.

## How the game's own text works

`src/recomp/access_game.cpp` runs once per frame and only reads game memory. Dialogue and choices are real text there. Title, file, Options and pause screens are pictures, so their words are written in that file and matched to the game's cursor values. Addresses and test routes are in `game-api.md`.

## How the template maps to this port

- MelonLoader and Harmony become recompiler hooks and `callOriginal`.
- The `decompiled/` folder becomes `decomp/`, `decomp/config/<ver>/symbols.txt`, `tools/recomp/addr2sym.py` and the docs in `docs/`. Most game code is not decompiled, so runtime tracing (`LM_TRACE`, `LM_WATCH`) matters more than it would in a Unity game.
- `dotnet build` becomes `tools/build.ps1`.
- `ScreenReader.cs` and `DebugLogger.cs` became `src/recomp/access.cpp`, with `LM_ACCESS_LOG` as the announcement log. `Handler.cs` became the `poll...` functions in `src/recomp/access_game.cpp`. A central `Loc` table is still to do; announcement text is English only for now.
- `Main.cs` lifecycle calls become the port's frame loop and SDL event handling.
- The Unity UI sections do not apply. The port's own menus use ImGui, which screen readers cannot see, and the game's own screens are drawn as pictures and text through J2D.

## Navigation premise

The camera faces close to one fixed direction, which makes navigation practical in a way a free camera like Untitled Goose Game's does not. Stick up can stay "north" on the player's mental map, so spoken directions and stereo audio cues can stay stable from room to room.

`src/recomp/ghost_lights.cpp` already assumes this in its test bot: "stick up = -z, right = +x". Before relying on it, measure the camera heading in every room and cutscene and list any exceptions in `game-api.md`, since stick input goes through a camera reference (Luigi +0x798).

## Build order

Done:

1. Speech core, Auto/On/Off detection and an announcement log.
2. Disc setup and the options menu, driven by controller.
3. Dialogue, choices, and the title, file, game Options and pause screens.

To do:

4. Object sounds, auto interact, and health and money speech: built, awaiting the user's play test.
5. Go to menu and pathfinding, Accessibility tab and audio cue glossary, locked door speech: built, awaiting the user's play test.
6. The rest of the game's screens: saved files, save prompt, game over, area clear, map. Room names.
7. Status on demand: health, money, ghosts, equipment.
8. Spoken room descriptions and furniture.
9. Ghost capture, then bosses.
10. Optional cutscene audio descriptions (`project_status.md`).
11. European game support: add the addresses to the version map.

## After every change

- Keep this folder and the repo's `CLAUDE.md` up to date as the work happens.
- Build, test silently, then launch the build for the user to play, with no test settings.
