// Screen reader support: speech through Tolk and spoken, controller-driven ImGui menus
// (docs/accessibility/README.md). With no screen reader and the setting on Auto, nothing here runs.
#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>

namespace recomp::access {

// Loads Tolk and looks for a screen reader. Call once, after the settings are loaded.
void init();
// Applies the setting to ImGui. Call after Aurora created the context, then once per frame.
void sync();
bool active();

// Safe from any thread: never waits for the screen reader. interrupt stops what is being said.
void say(const std::string& text, bool interrupt = true);
// Right stick press says Luigi's status, and repeats the last announcement where that does not apply.
// Left stick press opens the Go to menu (on release: it may be the start of pressing both). True when
// both sticks were pressed in: the control that opens and closes the options menu.
bool handleEvent(const SDL_Event& ev, bool goToAllowed = true);
// Both shoulder buttons pressed together turn every audio cue off or on (not saved). filterChord holds
// back the game's Z from a lone bumper for a few reads, since both Xbox bumpers are Z. From PADRead.
bool cuesMuted();
void filterChord(std::uint16_t& button);

// What to say for the item just drawn, instead of its label.
void itemSpeech(const std::string& text);
// The focused item's own text is about to change (a value in its label): says text instead, and the
// next frames do not read the whole item again. Render thread only.
void quietItemChange(const std::string& text);
// Said in front of the next focused item, in one announcement, so the item does not cut it off. Said
// alone if no item takes focus soon. Render thread only (the ImGui frame).
void beforeNextItem(const std::string& text);
// For a focused slider: -1 / +1 when the D-pad or left stick went left / right, else 0. Takes them
// from ImGui's navigation so they change the value.
int sliderKeys();

// Speaks the game's own text. Call once per frame while the game runs.
void pollGame();
bool gamePaused();  // the game's pause screen is running
// Rises each time the game goes back to the title or file screens: what was learnt in one game (rooms
// visited, hints said, walls opened) is cleared when it changes. Safe from any thread.
std::uint32_t runCount();
// While Luigi is free: says the next of health, total money and location. False anywhere else.
bool sayStatus();
bool inPlay();
int saidCount();  // lines spoken so far (test aids)  // Luigi is in the mansion's play: no menu, scene or conversation
// The white cane: hold the left shoulder button, the game pauses, the right stick feels round the room.
bool caneActive();
void caneFrame(bool allowed);  // each host frame; allowed: no F1 menu open
bool caneRelease();            // the left shoulder let go: true when it ended the cane (no hint repeat)
bool leftShoulderHeld(std::uint64_t& sinceMs);  // alone (no right shoulder), and since when (SDL ticks)
void luigiDown(std::uint32_t actor);  // his health was just set to 0
void ghostCaught(std::uint32_t type);  // a ghost of this type was caught: said with its name
void booCaught(int caught);           // a Boo was caught: caught is the count now, of 50
std::string ghostWord(std::uint32_t type);
int ghostsInRoom();  // ghosts still to catch in Luigi's room, -1 before it is counted
void requestHintRepeat();  // the left shoulder button: the room's hints that fit now, again  // what the capture speech calls this type
std::string plaqueName(int plaque);  // the gallery's plaques, 1 to 23: the ghost once caught
void galleryPlaque(int plaque);      // a plaque was opened: says the portrait
void listScreen(std::uint32_t screen);  // the Game Boy Horror's list screen, each update
std::string doorName(std::uint32_t room);  // "Foyer door", from the room behind it; empty off the mansion
// A door's lock, by the door number at door record +7: the game's door table (r13+0x2A4, 104 bytes
// a door; +0 key number, +0xC state, 0x400 locked) and Luigi's key bits ([Luigi+0x7F4]+4).
struct DoorLock {
    std::uint32_t state = 0;
    int key = -1;
    bool locked = false, held = false;
};
DoorLock doorLock(std::uint32_t door);
// The game has refused this door record (its "locked" message) since Luigi entered this map.
bool doorRefused(std::uint32_t record);
// Luigi has been in the room with this name index: the Game Boy Horror map's own record
// (0x803CDF50 + name index * 2, bit 0), saved with the game.
bool roomVisited(std::uint32_t nameIndex);
// Boos caught: the bits the game sets as each is caught ([Luigi +0x800] +4, 48 bits). -1 off the game.
int boosCaught();

// A menu closed on A or B: the game ignores those until they are released, or the press that closed
// the menu would also act in the game, such as opening the door Luigi stands at.
void swallowPadPress();

// The audio cues, in the order of the glossary in the options menu.
enum class Cue { Chest, Key, Heart, Treasure, Money, Door, Ghost, Banana, Toad, GhostAimed, Thrown, SceneStart, SceneEnd, DialogueEnd, Npc, GhostLit, GhostHooked, Boss, Holding, CanThrow, GhostHeart, Boo, Candle, Medal, Spirit, Horse, PlatformStep, PlatformRide, MarioItem, Count };
void playCue(Cue cue);
void noticeCue(Cue cue);  // the scene and dialogue cues, on their own channel
void noticeTick();        // once per frame: plays the next one waiting

// Object sounds, auto interact and walking. Call from PADRead: button and the stick may change.
void worldFrame(std::uint16_t& button, std::int8_t& stickX, std::int8_t& stickY, std::int8_t& substickX, std::int8_t& substickY, std::uint8_t& triggerLeft, std::uint8_t& triggerRight);
void noteStrategy(std::uint32_t strategy);  // an AI's state is changing: the mod keeps the bosses'
void aimThrow(std::uint32_t strategy);  // an object is leaving the nozzle: its strategy, before the game reads the direction
// A hit on Luigi (fn_800B9124), its data at hit: what the accessibility settings make of it. Miss: the
// attacker is told it missed; Landed: a harmless hit told it landed, with no reaction from Luigi.
enum class HitOutcome { Normal, Miss, Landed };
HitOutcome hitOutcome(std::uint32_t hit);
// A lit candle flame (PECandle) is about to update, where the vacuum blows flames out: true when the
// setting keeps it lit (not in the Parlor, whose puzzle is blowing them out).
bool keepCandleLit(std::uint32_t flame);
// A fight whose state changes go to last_run.log: bosses, portrait ghosts and Nana's yarn (170 to 172).
bool isFightType(std::uint32_t type);
void yarnSpilled();  // Nana's yarn has just left its basket for the floor
// Mr. Luggs' food strategy ran this frame (fn_8014BFB0): its servings count drives his fight's speech.
void noteLuggsFood(std::uint32_t strategy);
// Mr. Luggs' fireball touched Luigi (his main strategy): true when his volley keeps its count (setting on).
bool keepLuggsVolley(std::uint32_t strategy);
// A health change from fn_800B9680, called by callerLr: true when the settings cancel it.
bool damageCancelled(std::uint32_t lr, std::uint32_t callerLr);
void keyCollected(std::uint32_t room, std::uint32_t key);  // a key (its number, actor +0x88) just taken in this room: says what it opens
std::string bossStatus();  // "Chauncey, health 80" during a boss fight, else empty
void noteBooManager(std::uint32_t manager);  // the game's Boo manager, each time it updates
bool candlesUnlit();  // candles in Luigi's room wait for fire
bool hasElementMedal(std::uint32_t element);  // 2 fire, 3 water, 4 ice: Luigi has its medal
bool roomCleared(std::uint32_t nameIndex);  // the room by name index is lit (not in the blackout)
bool hasMedal(std::uint32_t element);  // 2 fire, 3 water, 4 ice
std::string roomWord(std::uint32_t nameIndex);  // a room's name by its name index; empty for a hallway
// A message to a ghost's AI: 2 the flashlight touches it, 9 the vacuum has hooked it.
void ghostMessage(std::uint32_t msg, std::uint32_t actor);  // actor: the ghost told, 0 unknown
// The game looked up a ghost type's stun length: a stun is starting. Guest thread: only notes it.
void noteLightBind(std::uint32_t type);
// Spilled coins and bills, from their update hooks: the grain, where it is, and the room word the
// game's own room lookup (fn_80017ADC) left at grain +0x58.
void noteMoney(std::uint32_t grain, float x, float y, float z, std::uint32_t room);
// The same hooks, a grain in play: keeps its timer from running out, by the setting.
void keepMoney(std::uint32_t grain);

}  // namespace recomp::access
