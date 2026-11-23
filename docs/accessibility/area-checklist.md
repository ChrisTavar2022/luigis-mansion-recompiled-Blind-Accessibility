# Area checklist

What each area asks of the player, from IGN's walkthrough (Area 1 to 4 pages, read 2026-11-06), against what the mod gives a blind player. The user cleared Areas 1 and 2 blind on 2026-11-06. Areas 3 and 4 are built from the guides and the game's tables and are not yet played. Mark items done here as they are built, and tested when the user has played them.

Type names come from the character type table on the disc (`0x8033B590`, name at +0x18). Map tables (`jmp/enemyinfo`, `generatorinfo`, `objinfo`, `furnitureinfo`) were read from `Map/map2.szp` with `tools/jmp_dump.py`.

## Everywhere

- Search view targets: done 2026-11-06. With the search view up (X), "Search view aims for you" (on) turns it to the cheese, mouse hole, telescope, crystal ball, mirror or dog house in Luigi's room and says to press A. Tested on the Foyer mirror. The game does not open the search view while a ghost is near, so the others are untested.
- Mirrors: every mirror but the Mirror Room's warps to the Foyer with A in the search view (Super Mario Wiki). Said when the search view lands on one.
- Mini bosses (portrait ghosts): boss tone while far, Bosses in Go to. Done 2026-11-06. Melody too.
- Boo-sealed doors: element door actors `eldoor07` to `eldoor10` (arg0 the room behind: 42 Washroom, 59 Balcony). Not spoken as such yet: say how many Boos the door wants, and how many are caught. Open.
- Emblems (Tea Room, Cellar) that move Luigi between floor and ceiling: done 2026-11-18. Furniture `omark` (move 29), "Emblem" under Furniture in Go to; the walk says where the flip put him. Tea Room tested silently. Open: the Cellar's floor emblem at 3950,-390 is out of the route's reach.

## Area 1

Cleared blind by the user.

## Area 2

Cleared blind by the user. Added 2026-11-06: Bogmire hit speech, shadow pull, Mr. Luggs' food (Go to, lock, quarters), Kitchen burning door in Go to, Kitchen flying dishes and pots under the thrown damage setting.

## Area 3

- Courtyard, well, Bottom of the Well, Rec Room (punching bags, treadmill key): room hints exist. Treadmill notice untested.
- Second floor burning door to the Tea Room: `eldoor02`, at the top of the stairwell from the Rec Room's hallway door. In Go to under Elements; the stairwell says it is on fire and where water is (Courtyard spirit). Stairs route tested 2026-11-18.
- Biff Atlas: "Hit 1 of 3" from the game's counter, tested 2026-11-18.
- Tea Room: plates fly (types 140/141 `oufo1`/`oufo2`, under the thrown damage setting since 2026-11-18; 147 `ifly` is the Kitchen's), emblems to the ceiling and onto the table for the ice medal chest: done (above). Cheese at the back: search view aim.
- Sparks (types 70/71 `poo1`/`poo2`): named, with a warning not to vacuum them. Bowling balls (72/73 `ball1`/`ball2`) and the Purple Bomber's bomb (74 `bomb1`) carry the ghost flag but are now thrown objects (incoming cue, "Bowling ball", "Bomb"), shown only while visible, never pulled. Done 2026-11-22, not seen in play.
- Gold mouse in the second floor hallway: ghost flag, so ghost tone and "Gold Mouse".
- Astral Hall: Candles in Go to.
- Observatory: telescope (search view aim), meteor (type 228 `star`, generator star_41_1): open: add to the thrown list and the lock, so it can be thrown at the moon. Then the star on the winding path.
- Washroom 2: water above the toilet, Elements.
- Nana: yarn in the thrown list. 2026-11-22: "Yarn basket" in Go to (table o_tuku1, row 382; the basket itself is actor type 169 `okeito1`, put out by her fight), Nana the throw target like Slim, the ball pull leaves yarn still in the basket. Open: what knocks the basket over (vacuum and A did nothing in a teleported test, where her fight never began).
- Bathroom (Petunia): the bathtub (bath45) in Go to with a vacuum lock for its curtain, hint rewritten. Done 2026-11-22, untested in her fight.
- Twins' Room: mobile on the ceiling, then hide and seek: the twins are in two of five boxes (types 124 to 128 `ibox`, generator `gemini_box`), found by which ones shake under the vacuum. Done 2026-11-22: the boxes are "Toy box 1" to "5" in Go to under Furniture (vacuum lock), and the box in front of the running vacuum is said to shake ("A twin is inside") or not, once each, noted in the menu. The shake is read from the box moving or a twin (types 49/50) within 80 of it; logged as `[access] twin box`. Tested with spawned empty boxes ("does not shake"); the real hide and seek not reached in a test.
- Billiards Room: billiard balls in the thrown list; Slim's ball lock and steered throws (2026-11-21); hint rewritten without "look for his floating cue".
- Projection Room: the ghost tone now follows ghosts there while they are invisible (alpha 0, not hidden), as a sighted player follows their shadows. The projector is in Go to with "press A at it to start the film". Hint rewritten. Done 2026-11-22; the ghosts did not come out in a teleported test.
- Mirror Room (Area 2): its Mirror Ghosts are invisible in the room (alpha 0); the ghost tone follows them since 2026-11-22.
- Fortune-teller's Room: flash the crystal ball, search view on her (crystal ball by search view aim), then A five times. Hint exists.
- Safari Room: cheese (search view aim), animal heads, water ghosts, Garbage Can Ghosts (banana warnings).
- Boolossus: phases and lock built, unplayed.

## Area 4

- Blackout: Foyer and Wardrobe hints. Grimmly: mirror back turned, hint exists.
- Breaker Room: red switch, hint exists.
- Cellar: dirt piles (type 378 `kdust`): open: list them in Go to so they can be vacuumed. Emblem: open.
- Attic trunks, Clockwork Room clocks and soldiers' keys, Armory boxes and maces: hints exist.
- Roof: elevator door, chimney to climb with A. Open: chimney in Go to.
- Ceramics Studio: Jarvis in vases, ice from the frozen vase (Elements).
- Sealed Room: vacuum the mirror's cloth, then search view aim on the mirror (warps to the Foyer).
- Guest Room, Twins' sister Sue Pea, Pipe Room sewage, Cold Storage fires, Artist's Studio: hints exist.
- Secret Altar: 40 Boos. Bowser and King Boo: phases and lock built, unplayed.
