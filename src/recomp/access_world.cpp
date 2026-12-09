// Screen reader support: object sounds and auto interact (docs/accessibility/README.md). USA game
// only for now. Runs from PADRead, once per game input read.
//
// One scanner lists the important objects: chests, keys, hearts, treasure, spilled money and doors.
// Both features use only that list, so auto interact cannot reach anything else, such as furniture.
//
// Object sounds repeat a short tone for the nearest item and the nearest door in Luigi's room. The
// repeat gets faster as Luigi gets closer, the stereo position is the object's place left or right
// of Luigi along the camera's axis, and an object behind him sounds lower. Ghosts that show get the
// same treatment on a third channel, with their own setting and a quicker repeat. Banana peels on
// the floor get a fourth, under the object sounds setting, with a clashing warning tone, and Toad a
// fifth, so that nothing nearer can hide him.
//
// The tones have their own audio streams on purpose. Starting the game's own sounds from here takes
// sounds from JAudio's fixed lists; in a busy moment (coins bouncing) the game's next start then
// finds a list empty and writes through a null pointer (fn_8018FF88), which crashed the game.
//
// Test aid: LM_ACCESS_WORLD_LOG=1 logs the targets.



#include "recomp/access.h"
#include "recomp/access_nav.h"

#include "port/install.h"
#include "port/settings.h"
#include "recomp/controls.h"
#include "recomp/guest_util.h"
#include "recomp/hle.h"
#include "recomp/runtime.h"
#include "recomp/haptics.h"
#include "recomp/binaural.h"

#include <dolphin/pad.h>
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace recomp::access {
namespace {
float canePan(float dx, float dz);  // left (-1) to right (1) of Luigi by the camera; with the scanner, below

constexpr u32 kActorSlots = 0x803D48A0, kActorSlotCount = 128;
constexpr u32 kFacing = 0xF48;  // Luigi's facing: float x, y, z
constexpr float kLevelBand = 0.38f, kPitchUp = 1.33f, kPitchDown = 0.75f;  // 22.5 degrees: eight directions, a fourth apart
constexpr float kAimCosine = 0.94f, kAimReach = 400.0f;  // about 20 degrees either side; MaxLightBindRange
constexpr u32 kActType = 0x3C, kActFlags = 0x40, kActPos = 0x44, kActRoom = 0xB4, kActAlpha = 0xE3;
constexpr u32 kActHidden = 0x6100;  // +0x40 bits the game's ghost draw pass skips
constexpr u32 kTypeBanana = 168, kTypeGhostHeart = 62;
constexpr u32 kTypeFireSpirit = 114, kTypeIceSpirit = 115, kTypeWaterSpirit = 116;
constexpr float kSpiritFloor = 500.0f;  // a spirit by position: this near Luigi's height (they float up to 320 above the floor)
constexpr float kFakeDoorWarn = 220.0f;
constexpr float kKeyTaken = 250.0f;
constexpr u32 kRoomTable = 0x804D8170;
constexpr u32 kRoomLights = 0x804D8178, kRoomLightSize = 0x14C, kRoomLightByte = 6, kRoomLightBit = 0x80;  // set when a room is cleared
constexpr u32 kTypeTable = 0x8033B590, kTypeSize = 0x1C, kTypeFlags = 0x08, kTypeFlagGhost = 8, kTypeCount = 0x29C8 / 0x1C;
constexpr u32 kCamera = 0x803A3820, kCamViewMtx = 0x18C;
constexpr u32 kEvent = 0x803D2D40, kEventCursor = 0x0C;
constexpr u32 kMenuOff = 0x804D8088;
constexpr u32 kTrainingMap = 3, kMansionMap = 2, kBowserMap = 9, kBogmireMap = 13;
constexpr float kThrownHeight = 200.0f;  // higher than this it is out of play for now: balls and horses wait up there
constexpr u32 kHealth = 0xFC, kHealthMost = 0xFFC;
constexpr int kRefillDelay = 150, kRefillStep = 30;  // input reads, about 30 a second
constexpr u32 kBoolossusMap = 11;
constexpr float kBossBounce = 120.0f;  // sum of Chauncey's recent rises and falls
constexpr u32 kNozzle = 0x7A4;
constexpr u32 kBooCount = 0x5B8, kBooRecords = 0x18, kBooRecordSize = 12, kBooMax = 120, kNoBooRoom = 0xFF;
constexpr u32 kCandleLit = 1, kCandleFlicker = 2, kCandleOut = 4;
constexpr u32 kParlor = 35;  // name index: its observer brings the ghosts when every candle is out (cond_type 10)
constexpr float kParlorPortrait = -2500.0f;  // z: the two stands by the portrait lie beyond this, and only they matter
constexpr float kStandGap = 160.0f, kCandleReach = 230.0f;
constexpr float kCandleAimReach = 120.0f;  // fire lit a stand from 119 away, but only one flame of another from 196 to 222
constexpr u32 kParticleMgr = 0x803D990C, kMgrGroup = 0xAB4, kGroupList = 0x2A0, kEmNext = 0x20C, kEmOwner = 0xC4;
constexpr int kShotMs = 3000;
constexpr float kShotReach = 900.0f, kShotStep = 45.0f;  // near this, it moves this far each read
constexpr float kLockShotReach = 5000.0f;  // with the lock on: the whole arena
constexpr float kMoonShotStep = 120.0f;  // a meteor thrown at the moon is carried this far each read
constexpr u32 kNozzleDir = 0x10FC;  // Luigi: where the nozzle points, while the vacuum runs; what a thrown object flies along
constexpr u32 kAiPlayer = 0x950, kAiActor = 0x808;  // an AI object: which player holds it, its actor
constexpr float kBossStop = 350.0f;  // Go to stops this far from a boss
constexpr u32 kLuigiElement = 0x1184, kElementFire = 2;  // Luigi +0x1184: 2 fire, 3 water, 4 ice
constexpr float kShiversStop = 220.0f;  // close enough for the fire to reach his candle: a guess, not measured
constexpr float kSpiritAimReach = 150.0f;  // stand off a spirit, to vacuum it from in front
constexpr float kPeelAimReach = 170.0f;   // stand off a banana peel (out of its slip reach), to vacuum it up
constexpr float kDoorSprayReach = 150.0f;  // from closer the nozzle has to tilt right up
constexpr float kDoorFireHeight = 100.0f;  // a burning door's flames, above its actor
constexpr float kBalconyWarn = 700.0f;  // the Balcony door's guard Boo is spoken from this far
constexpr float kLockCatch = 900.0f;  // a ball nearer than this comes before the boss
constexpr u64 kLockSayMs = 8000;
constexpr u32 kAiStrategy = 0x800;
constexpr float kBossHook = 350.0f;  // an open boss hooks from about here: 427 failed, 365 worked
constexpr int kLockRegrip = 40, kLockRegripOff = 5;  // reads between restarts of the vacuum, and reads off
constexpr int kBossTilt = 100;
constexpr float kChaunceyFrontX = 188.0f, kChaunceyFrontZ = 313.0f;  // from him, where hooks landed; he faces +z
constexpr int kLockIdle = 20;  // the left stick counts as left alone under this
constexpr int kLockGrab = 40;  // the player's own right stick past this takes over
constexpr int kLockStill = 20;  // reads of a full turn with no movement before trying the other stick
constexpr float kLockReach = 300.0f;  // from the nozzle
constexpr int kLockLost = 45;  // input reads with nothing in reach
constexpr u8 kTriggerPressed = 100;
constexpr float kThrowCosine = 0.94f, kThrowReach = 1200.0f;  // about 20 degrees either side
constexpr float kThrownNotice = 900.0f;  // what is thrown from further off is not news yet
constexpr u32 kBallRoom = 10, kRecRoom = 22, kNursery = 24, kNanasRoom = 46, kBilliardsRoom = 12, kObservatory = 41;  // name indices
constexpr u32 kTypeMeteor = 228, kTypeMarioStar = 189;
constexpr float kStarReach = 1500.0f;  // Mario's star counts from this close: only the path of light comes this near
constexpr float kPullRight = 0.8f;  // the pull guide: the stick within about 35 degrees of straight away from the ghost
constexpr u32 kTypeBoo = 222, kTypeBigBoo = 214;  // telesa, and bmtelesa (Boolossus' Boos)
constexpr u32 kFishedGhost = 0x11A0;  // Luigi: the ghost on the vacuum, which drags him
constexpr u32 kGhostHealth = 0xFC;   // a ghost's or boss's health, s16: the number the game shows over it on the vacuum
constexpr u32 kGrainTimer = 0x48, kHeartLife = 0x1AC;
constexpr s32 kKeepTimer = 300;  // game frames: above where an item starts to fade
constexpr u32 kSearchView = 0x804D8160;  // byte: the Game Boy Horror's search view is up
constexpr u32 kWindowState = 0x803CF4C8;  // + slot * 4: a message window
constexpr float kFocusCone = 0.10f;  // radians off the middle of the view, about 6 degrees
constexpr float kFocusHeightWeight = 0.05f;
constexpr float kFocusTilt = 0.30f;  // radians of height off the view before it is said, about 17 degrees
constexpr int kFocusSettle = 6;  // input reads on one object before it is named, so a sweep stays quiet
constexpr u32 kCurMap = 0x804D80C8, kMapTable = 0x802FF218, kMapDoors = 0x18;
constexpr u32 kDoorSize = 0x1C, kDoorX = 0x08, kDoorY = 0x0C, kDoorZ = 0x10, kDoorRoomA = 0x1A, kDoorRoomB = 0x1B;
constexpr u32 kDoorMax = 128, kAuditRooms = 74;
constexpr u32 kDoorId = 7, kNoDoor = 0xFF;  // an open boundary between two zones, as at the top of the Foyer stairs

enum class Kind { Chest, Key, Heart, Treasure, Money, Door, Ghost, Banana, Toad, GhostAimed, Thrown, SceneStart, SceneEnd, DialogueEnd, Npc, GhostLit, GhostHooked, Boss, Holding, CanThrow, GhostHeart, Boo, Candle, Medal, Spirit, Horse, PlatformStep, PlatformRide, MarioItem };  // as access::Cue

bool kindOf(u32 type, Kind& k) {
    if (type == 122 || (type >= 373 && type <= 377)) k = Kind::Chest;
    else if (type >= 86 && type <= 91) k = Kind::Key;
    else if (type == 205 || type == 206) k = Kind::Heart;
    else if (type >= 194 && type <= 203) k = Kind::Treasure;  // pearls, gems, diamonds, gold
    else if (type == 42 || type == 43) k = Kind::Toad;
    else if (type >= 39 && type <= 41) k = Kind::Npc;  // the professor: lohakase, dhakase, dhakase2
    else if (type >= 188 && type <= 192) k = Kind::MarioItem;  // mcap, mstar, mglove, mshoes, mletter
    else return false;
    return true;
}

// What ghosts and bosses throw, or what the player throws back. By the type table's names: 65 babyball
// and 68 bball (Chauncey), 66 and 67 his rocking horses, 69 telball, 149 and 150 books, 155 car, 156
// plane, 157 bone, 158 to 161 billiard balls, 167 wind-up toy, 170 to 172 yarn, 211 and 212 Bogmire's
// shadows, 215 and 216 icicles, 219 ice, 231 Bowser's bomb.
bool isThrown(u32 type) {
    switch (type) {
    case 65: case 66: case 67: case 68: case 69: case 72: case 73: case 74: case 149: case 150: case 155: case 156: case 157:
    case 158: case 159: case 160: case 161: case 167: case 170: case 171: case 172: case 211: case 212: case 215: case 216: case 219: case 228: case 231:
        return true;
    default:
        return false;
    }
}

const char* thrownWord(u32 type) {
    switch (type) {
    case 66: case 67: return "Rocking horse";
    case 149: case 150: return "Book";
    case 155: return "Toy car";
    case 156: return "Toy plane";
    case 157: return "Bone";
    case 158: case 159: case 160: case 161: return "Billiard ball";
    case 72: case 73: return "Bowling ball";
    case 74: return "Bomb";
    case 167: return "Wind-up toy";
    case 170: case 171: case 172: return "Yarn ball";
    case 211: case 212: return "Shadow";
    case 215: case 216: return "Icicle";
    case 219: return "Ice";
    case 228: return "Meteor";  // the Observatory's shining meteor, thrown at the moon
    case 231: return "Spiked bomb";
    default: return "Ball";
    }
}

const char* marioWord(u32 type) {
    switch (type) {
    case 188: return "Mario's hat";
    case 189: return "Mario's star";
    case 190: return "Mario's glove";
    case 191: return "Mario's shoe";
    default: return "Mario's letter";
    }
}

const char* bossWord(u32 type) {
    switch (type) {
    case 63: case 64: return "Chauncey";
    case 213: return "Bogmire";
    case 174: return "Mr. Luggs' food";  // not a boss: the vacuum lock aims at it
    case 220: return "Boolossus";
    case 221: return "King Boo";
    default: return "Bowser";
    }
}

// The bosses' own bodies: 63 Chauncey in the Nursery, 64 Chauncey on his bed, 213 Bogmire, 220 Boolossus, 221 King Boo, 229 and 230 the Bowser suit.
bool isBoss(u32 type) { return type == 63 || type == 64 || type == 213 || type == 220 || type == 221 || type == 229 || type == 230; }

// 72 and 73 (ball1, ball2, the Bowling Ghost's balls) and 74 (bomb1, the Purple Bomber's bomb) carry the
// ghost flag, but they are thrown at Luigi: the incoming cue and their own words, not the ghost tone.
bool isGhost(u32 type) {
    if (type == 72 || type == 73 || type == 74) return false;
    return type < kTypeCount && (rd16(kTypeTable + type * kTypeSize + kTypeFlags) & kTypeFlagGhost);
}

// The type table's own name (+0x18) starts with prefix: "eldoor" for the doors an element unblocks.
bool typeNamed(u32 type, const char* prefix) {
    if (type >= kTypeCount) return false;
    const u32 p = rd32(kTypeTable + type * kTypeSize + 0x18);
    return gu::inMem1(p) && std::strncmp(reinterpret_cast<const char*>(hostp(p)), prefix, std::strlen(prefix)) == 0;
}
constexpr u32 kMirrorRoom = 4, kFoyerName = 2;  // name indices
constexpr u32 kTypeFireDoor1 = 264, kTypeFireDoor2 = 265;  // eldoor01, eldoor02
constexpr u32 kFireDoorBurning = 0x10000;  // +0x40: set on the Kitchen's in a new game, clear on the Foyer's sealed door
constexpr u32 kTypeSpark1 = 70, kTypeSpark2 = 71;  // poo1, poo2
constexpr u32 kTypeSeed = 235, kTypeKareki = 238;  // the Boneyard's sprout: seed, blossom, nut, kareki (withered)
constexpr u32 kElementWater = 3;
constexpr float kSprayReach = 600.0f, kSprayFacing = 0.15f, kSprayPush = 100.0f;  // within, radians off before it sprays, stick push
constexpr float kSpraySweep = 0.3f;  // radians either side of a locked spray target, swept over 1.6 s
constexpr int kSprayTurnReads = 45;  // at most this long turning before the spray goes anyway
constexpr u32 kElementIce = 4;
constexpr float kAimLeave = 200.0f;     // an aim lock holds while Luigi stays this close to where it began
constexpr float kNozzleHeight = 100.0f; // the nozzle above his feet, for the tilt
constexpr float kAimTurnClose = 50.0f;  // nearer, a push cannot turn him to it
constexpr int kAimFaceReads = 80;       // at most this long turning to it on arrival
bool sLockOtherStick = false;  // the stick that turns Luigi, as the boss lock learned it
constexpr u32 kTypeWaiter = 56, kTypeLuggs = 44, kTypeBiff = 54;
constexpr u32 kCourtyard = 23, kFlagWellOpen = 27;  // event 19, down the well, waits on flag 27 (jmp/eventinfo)
constexpr float kWellX = 1573.0f, kWellZ = -5896.0f;
std::atomic<int> sGhostsHere{-1};  // ghosts still to catch in Luigi's room, -1 none counted

// A ghost that counts toward clearing a room: not a Boo, mouse, Speedy Spirit, bat, boss, Luigi's
// own parts or something thrown.
bool roomGhost(u32 type) {
    if (type < 11 || !isGhost(type) || isThrown(type) || isBoss(type)) return false;
    if (type == 75 || type == 214 || (type >= 220 && type <= 222) || (type >= 274 && type <= 276)) return false;  // Boos
    if ((type >= 104 && type <= 113) || (type >= 239 && type <= 263)) return false;  // mice, bats, Speedy Spirits
    if ((type >= 177 && type <= 185) || type == 228 || type == 38) return false;  // Mario and the suits, the meteor, Melody (her quiz)
    if (type == kTypeSpark1 || type == kTypeSpark2) return false;  // they burst, they are not caught
    return true;
}
constexpr u32 kTypeFood = 174;  // tabemono: Mr. Luggs' heap of food, its health (+0xFC) falls as it is vacuumed
constexpr u32 kDiningRoom = 9;  // name index
constexpr u32 kActHealth = 0xFC;
constexpr float kFoodLock = 900.0f;    // the vacuum turns to the food from this close
constexpr float kFoodStop = 260.0f;    // Go to stops this far from it: across the table
constexpr float kFoodFront = 250.0f;   // the food lock stands Luigi this far straight out from it (the candelabras stay off to the sides)
constexpr float kFoodSpot = 40.0f;     // close enough to that spot
// Mr. Luggs' fight: the vacuum is held off with a lit candelabra this close and within about 60 degrees
// of where Luigi faces, or very close whichever way. Measured (2026-12-01): flames went out with Luigi
// facing them from 277 to 714 away, at cos 0.43 to 1.00 (the nozzle turns a little from his body).
constexpr float kCandleGuardReach = 780.0f;
const char* sGuardState = "not run";  // the candle guard's last decision, for the log
constexpr float kCandleGuardCos = 0.38f;
constexpr float kCandleGuardClose = 220.0f;
constexpr float kShadowPull = 650.0f;  // a shadow this near, in front of the running vacuum, drifts to it
constexpr float kShadowStep = 9.0f;    // units per input read
constexpr float kShadowCone = 0.5f;    // cosine: about 60 degrees either side
// Balls and other things to throw drift into the running vacuum the same way, a little slower: the
// user lost the Nursery's ball off the nozzle and could not find it again.
constexpr float kObjectPull = 400.0f, kObjectStep = 7.0f;
u64 sBossHitAt = 0;
u32 sHookedGhost = 0;  // the ghost or boss the vacuum last hooked (message 9), its actor
u32 sFullMap = ~0u;    // the map and room the ghosts' full health was noted in

// The portrait ghosts, the mansion's mini bosses, by the names ghostWord gives their types. Bosses,
// Shivers and Melody have their own handling.
bool isPortraitGhost(u32 type) {
    static std::map<u32, bool> sKnown;
    const auto it = sKnown.find(type);
    if (it != sKnown.end()) return it->second;
    static const char* const kNames[] = {"Neville", "Lydia", "Chauncey", "Mr. Luggs", "Melody Pianissima", "The Floating Whirlindas", "Madame Clairvoya", "Spooky",
                                         "Biff Atlas", "Nana", "Miss Petunia", "Slim Bankshot", "Henry and Orville", "Uncle Grimmly", "Jarvis",
                                         "Vincent Van Gore", "Sue Pea", "Clockwork Soldier", "Sir Weston"};
    const std::string name = ghostWord(type);
    bool yes = false;
    for (const char* n : kNames)
        if (name == n) yes = true;
    sKnown[type] = yes;
    return yes;
}  // when "Shadow hit Bogmire" was said, so the stun line does not repeat it

struct Vec {
    float x, y, z;
};
struct Target {
    Kind kind;
    Vec pos;
    u32 id;  // actor address, or door number + 1 in the high half
    u32 leadsTo = 0;  // a door: the room on its other side
    u32 type = 0;     // thrown things and bosses: the actor type
    bool open = false;  // a door record with no door: the edge of a zone, nothing to press
};

// The moon the Observatory's meteor is thrown at: where Mario's star waits in the halved moon afterwards
// (characterinfo mstar, room 41). The moon is part of the sky model, so it has no actor of its own.
constexpr Vec kMoon{5000.0f, 650.0f, -4900.0f};  // the moon: the point the meteor's hit sequence plays at (0x80385F98, filled at run time)
constexpr u32 kFlagMoonBroken = 50;  // set as the meteor's hit on the moon plays out
constexpr u64 kMeteorHoldMs = 10000;  // the moon lock holds this long after the meteor was last seen
float rdf(u32 a) { return gu::rdf(a); }
Vec rdVec(u32 a) { return {rdf(a), rdf(a + 4), rdf(a + 8)}; }
float flatDistance(const Vec& a, const Vec& b) { return std::hypot(a.x - b.x, a.z - b.z); }

// Spilled coins and bills are not actors: their update hooks report them here, by grain. Each is kept
// for a moment, since a scan can fall between two game frames and find the list empty.
struct Grain {
    Vec pos;
    u32 room;  // the game's room word for it: the room number in the top byte
    u64 at;    // SDL ticks when last reported
};
std::mutex sMoneyM;
std::map<u32, Grain> sMoney;
constexpr u64 kMoneyKeepMs = 300;
constexpr float kMoneyNear = 350.0f, kMoneyNearY = 150.0f;  // this close, it counts whatever the room says

// The room table (0x30 per room): int min x, y, z at +8 and max at +0x14. box: min x, min z, max x, max z.
bool roomBox(u32 room, float box[4]) {
    const u32 rooms = rd32(kRoomTable);
    if (!gu::inMem1(rooms)) return false;
    const u32 b = rooms + room * 0x30;
    const s32 minX = s32(rd32(b + 0x08)), minZ = s32(rd32(b + 0x10)), maxX = s32(rd32(b + 0x14)), maxZ = s32(rd32(b + 0x1C));
    if (maxX <= minX || maxZ <= minZ) return false;
    box[0] = float(minX);
    box[1] = float(minZ);
    box[2] = float(maxX);
    box[3] = float(maxZ);
    return true;
}

bool sHeartNow = false;  // a ghost is showing its heart
u32 sHeartEpisode = 0;   // counts each time a heart comes into view
std::vector<std::pair<u32, Vec>> sHearts;  // each one showing
u32 sFakeDoorNear = 0;  // types 225 to 227: they fall on Luigi if opened
bool sBabyWaits = false;  // the Nursery's ball is here: Chauncey has not been dealt with

// The element medals: game flags as fn_800D27E0 gives them for the medal items, and the rooms the
// treasure table puts them in (elffst, elwfst, elifst), by name index.
constexpr struct {
    u32 element, flag, room;
    const char* word;
} kMedals[] = {{2, 43, 4, "Fire"}, {3, 44, 8, "Water"}, {4, 45, 47, "Ice"}};
bool flagOn(u32 flag) { return (rd8(kEvent + 0x659 + flag / 8) >> (flag % 8)) & 1; }
const u32 kMedalChest = 0x4D45;  // Target::type of a chest that holds a medal

constexpr u32 kMapRoomBits = 0x803CDF50;  // + name index * 2, u16: bit 0 Luigi has been in the room (access::roomVisited)
// Rooms Luigi has stood in, this run.
std::set<u32> sBeenIn;
void noteRoom(u32 room) {
    static u32 sRun = 0;
    if (runCount() != sRun) {  // a new game has visited nothing
        sRun = runCount();
        sBeenIn.clear();
    }
    sBeenIn.insert(rd32(kCurMap) << 8 | room);
}
bool beenIn(u32 room) { return sBeenIn.count(rd32(kCurMap) << 8 | room) != 0; }

constexpr u32 kTypeMelody = 38;  // pianist
constexpr float kSeatSlack = 60.0f;
constexpr u32 kTypeShivers = 14, kShiversHall = 17, kButlersRoom = 0;  // room number; name index
constexpr u32 kProjectionRoom = 13, kMirrorRoomName = 4;  // name indices
constexpr u32 kShiversFlag = 35;  // "resident butler placed", event 08's lab talk once flag 73 is on
bool sShiversHere = false;
// The user's rule: nothing about Shivers until his part of the game, once Luigi has been in the
// Butler's Room, or been in the Laundry Room (whose door leads to it) and left it. Until then no
// speech, no ghost tone, no Go to entry. Name indices.
constexpr u32 kLaundryRoom = 5;
bool shiversRelevant() {
    const u32 luigi = rd32(kActorSlots), rooms = rd32(kRoomTable);
    const u32 here = gu::inMem1(luigi) && gu::inMem1(rooms) ? rd8(rooms + (rd32(luigi + kActRoom) >> 24) * 0x30 + 3) : ~0u;
    return roomVisited(kButlersRoom) || (roomVisited(kLaundryRoom) && here != kLaundryRoom);
}
u32 sShiversRoom = 0, sShiversId = 0;
Vec sShiversPos{};

std::vector<Target> scan(u32 luigi) {
    std::vector<Target> out;
    const u32 room = rd32(luigi + kActRoom) >> 24;
    const u32 roomTable = rd32(kRoomTable);
    // Rooms whose ghosts cannot be seen in the room itself: the Projection Room's (a sighted player follows
    // their shadows on the screen) and the Mirror Room's (they show only in the mirror).
    const u32 roomName = gu::inMem1(roomTable) ? rd8(roomTable + room * 0x30 + 3) : ~0u;
    const bool unseenGhosts = rd32(kCurMap) == kMansionMap && (roomName == kProjectionRoom || roomName == kMirrorRoomName);
    const float luigiY = rdf(luigi + kActPos + 4);
    float here[4];
    const bool hasBox = roomBox(room, here);
    sBabyWaits = false;
    sHeartNow = false;
    sHearts.clear();
    sFakeDoorNear = 0;
    sShiversHere = false;
    // With LM_ACCESS_WORLD_LOG: every actor of a room Luigi walks into, once, with its name and state.
    static const bool sRoomLog = std::getenv("LM_ACCESS_WORLD_LOG") != nullptr;
    static u32 sLoggedRoom = ~0u;
    static std::set<u32> sLoggedActors;
    if (room != sLoggedRoom) sLoggedActors.clear();
    sLoggedRoom = room;
    for (u32 i = 1; i < kActorSlotCount; i++) {
        const u32 a = rd32(kActorSlots + 4 * i);
        if (!gu::inMem1(a)) continue;
        const u32 type = rd32(a + kActType);
        // Outside the mansion, thrown things and the professor need not carry Luigi's room.
        const Vec p = rdVec(a + kActPos);
        if (sRoomLog && (rd32(a + kActRoom) >> 24 == room || flatDistance(p, rdVec(luigi + kActPos)) < 1500.0f) && sLoggedActors.insert(a).second)
            std::printf("[world] room %u actor type %u %s, its room %u, at %.0f,%.0f,%.0f flags %08X alpha %u ghost %d\n", room, type, ghostWord(type).c_str(), rd32(a + kActRoom) >> 24, p.x, p.y, p.z, rd32(a + kActFlags), rd8(a + kActAlpha), isGhost(type));
        // Wherever he is, once out of the park and placed by the story: flag 35, set in the lab talk after
        // the Boos are let out. His actor can stand outside the park before that, which spoke too early.
        if (type == kTypeShivers && p.x > -20000.0f && flagOn(kShiversFlag) && shiversRelevant()) {
            sShiversHere = true;
            sShiversRoom = rd32(a + kActRoom) >> 24;
            if (sShiversId != a) log("[access] Shivers is out at %.0f,%.0f,%.0f, room %u", p.x, p.y, p.z, rd32(a + kActRoom) >> 24);
            sShiversId = a;
            sShiversPos = p;
        }
        // A stunned ghost's heart (made by fn_800C0B18). It carries no room of its own.
        if (type == kTypeGhostHeart) {
            if (p.x > -20000.0f && !(rd32(a + kActFlags) & kActHidden)) {
                sHeartNow = true;
                sHearts.push_back({a, p});
            }
            continue;
        }
        // In the mansion a thrown thing counts by where it is: Chauncey's balls are not in the Nursery's list.
        const bool inBox = hasBox && p.x >= here[0] && p.z >= here[1] && p.x <= here[2] && p.z <= here[3];
        // Element spirits too: a generator's room is the room's name index (the Tea Room hallway's fire
        // spirit is filed under 43, the Astral Hall's number), so its actor's room word can name another
        // room. Inside Luigi's room and on his floor counts (the user could not find that spirit).
        const bool spirit = type >= kTypeFireSpirit && type <= kTypeWaterSpirit;
        const bool anyRoom = rd32(kCurMap) != kMansionMap ? isThrown(type) || isBoss(type) || (type >= 39 && type <= 41)
                                                          : (isThrown(type) || (spirit && std::abs(p.y - luigiY) < kSpiritFloor)) && inBox;
        if (type == 68 && inBox) sBabyWaits = true;  // his ball waits in the Nursery; he comes when the horse rocks
        if (rd32(a + kActRoom) >> 24 != room && !anyRoom) continue;
        if (p.x < -20000.0f) continue;  // parked: not in play
        // A peel in a ghost's hand is not on the floor yet: only one near Luigi's height counts.
        if (type >= 225 && type <= 227 && !(rd32(a + kActFlags) & kActHidden) && flatDistance(p, rdVec(luigi + kActPos)) < kFakeDoorWarn) sFakeDoorNear = a;
        if (type == kTypeBanana) {
            if (!(rd32(a + kActFlags) & kActHidden) && std::abs(p.y - luigiY) < 60.0f) out.push_back({Kind::Banana, p, a});
            continue;
        }
        if (isThrown(type)) {
            const bool shown = (type < 72 || type > 74) || rd8(a + kActAlpha) != 0;  // bowling balls and bombs show as ghosts do
            if (!(rd32(a + kActFlags) & kActHidden) && shown && p.y - luigiY < kThrownHeight) out.push_back({Kind::Thrown, p, a, 0, type});
            continue;
        }
        if (isBoss(type)) {  // the Bowser suit has no ghost alpha
            if (!(rd32(a + kActFlags) & kActHidden) && (rd8(a + kActAlpha) != 0 || type == 229 || type == 230)) out.push_back({Kind::Boss, p, a, 0, type});
            continue;
        }
        Kind k;
        // A spirit is no use without its medal, and has its own beacon with one. They have no ghost flag.
        if (type >= kTypeFireSpirit && type <= kTypeWaterSpirit) {
            const u32 element = type == kTypeFireSpirit ? 2 : type == kTypeIceSpirit ? 4 : 3;
            if (!(rd32(a + kActFlags) & kActHidden) && hasMedal(element)) out.push_back({Kind::Spirit, p, a, 0, type});
            continue;
        }
        // A ghost counts only while it shows: not hidden in furniture, not faded out.
        // Melody sits at the piano, unseen until every instrument has played. Seen and still in her seat,
        // she is someone to talk to: the person beacon, and People in Go to, where A starts her quiz.
        // Off her seat she is a ghost again.
        if (type == kTypeMelody) {
            static u32 sMelody = 0;
            static Vec sSeat{};
            if (a != sMelody) {
                sMelody = a;
                sSeat = p;
            }
            // Test aid LM_ACCESS_TEST_MELODY=1 shows her without the instruments.
            static const bool sTestShow = std::getenv("LM_ACCESS_TEST_MELODY") != nullptr;
            if (sTestShow) wr8(a + kActAlpha, 255);
            const bool seen = rd8(a + kActAlpha) != 0 && !(rd32(a + kActFlags) & kActHidden);
            if (!seen) sSeat = p;  // unseen, she is in her seat
            static u32 sN = 0;
            if (sRoomLog && sN++ % 60 == 0) std::printf("[world] Melody: alpha %u flags %08X at %.0f,%.0f,%.0f, %.0f from her seat\n", rd8(a + kActAlpha), rd32(a + kActFlags), p.x, p.y, p.z, flatDistance(p, sSeat));
            if (seen && flatDistance(p, sSeat) < kSeatSlack) {
                out.push_back({Kind::Npc, p, a, 0, type});
                continue;
            }
        }
        // Test aid LM_ACCESS_TEST_CHEST_YAW=<hex>: turns every chest to that heading (+0x88, 0x10000 a
        // turn), and with LM_ACCESS_WORLD_LOG logs each chest's heading and Luigi's flags.
        if (type == 122 || (type >= 373 && type <= 377)) {
            static const char* sYaw = std::getenv("LM_ACCESS_TEST_CHEST_YAW");
            if (sYaw) {
                const u16 v = u16(std::strtoul(sYaw, nullptr, 16));
                wr16(a + 0x88, v);
                wr16(a + 0x8A, v);
            }
            // Which of its words change, to find its open state.
            static std::map<u32, std::vector<u32>> sWords;
            if (sRoomLog) {
                std::vector<u32>& w = sWords[a];
                std::string changed;
                for (u32 o = 0; o < 0x400; o += 4) {
                    const u32 v = rd32(a + o);
                    if (w.size() == 0x100 && w[o / 4] != v && o != 0x44 && o != 0x48 && o != 0x4C) {
                        char b[40];
                        std::snprintf(b, sizeof b, " +%X %08X>%08X", o, w[o / 4], v);
                        changed += b;
                    }
                    if (w.size() < 0x100) w.push_back(v);
                    else w[o / 4] = v;
                }
                if (!changed.empty() && changed.size() < 600) std::printf("[world] chest %08X changed:%s\n", a, changed.c_str());
            }
            static u32 sN = 0;
            if (sRoomLog && sN++ % 30 == 0) std::printf("[world] chest %08X at %.0f,%.0f,%.0f heading %04X %04X, Luigi at %.0f,%.0f flags %08X\n", a, p.x, p.y, p.z, rd16(a + 0x88), rd16(a + 0x8A), rdf(luigi + kActPos), rdf(luigi + kActPos + 8), rd32(luigi + kActFlags));
        }
        // Shivers fades as he paces, and the player has to follow him down a long hall: his tone stays on.
        if (type == kTypeShivers && !shiversRelevant()) continue;  // not his part of the game yet
        // In those rooms a ghost's tone stays on while it is see-through.
        if (isGhost(type) && !(rd32(a + kActFlags) & kActHidden) && (rd8(a + kActAlpha) != 0 || type == kTypeShivers || unseenGhosts)) {
            out.push_back({Kind::Ghost, p, a, 0, type});
        } else if (kindOf(type, k)) {
            // Mario's star waits in the sky beyond the Observatory until the moon is broken: only an item
            // the game shows counts.
            // Its flags and alpha are the same before the moon breaks, and it stands about 2400 beyond the
            // Observatory's east wall: it counts once Luigi is out on the path of light, or anywhere once the
            // moon is broken (flag 50), so Go to can take him out along the path.
            const bool farStar = type == kTypeMarioStar && !flagOn(kFlagMoonBroken) && flatDistance(p, rdVec(luigi + kActPos)) > kStarReach;
            if (k == Kind::MarioItem && ((rd32(a + kActFlags) & kActHidden) || farStar)) {
                static std::set<u32> sLogged;
                if (sRoomLog && sLogged.insert(a).second) std::printf("[world] Mario's item type %u hidden at %.0f,%.0f,%.0f\n", type, p.x, p.y, p.z);
                continue;
            }
            if (k == Kind::MarioItem && sRoomLog) {
                static std::set<u32> sLogged;
                if (sLogged.insert(a).second) std::printf("[world] Mario's item type %u shown at %.0f,%.0f,%.0f, flags %08X alpha %u\n", type, p.x, p.y, p.z, rd32(a + kActFlags), rd8(a + kActAlpha));
            }
            out.push_back({k, p, a, 0, k == Kind::MarioItem ? type : 0});
            if (k == Kind::Chest && rd32(kCurMap) == kMansionMap) {
                const u32 rooms = rd32(kRoomTable);
                const u32 index = gu::inMem1(rooms) ? rd8(rooms + room * 0x30 + 3) : ~0u;
                for (const auto& m : kMedals)
                    if (m.room == index && !flagOn(m.flag)) out.back().type = kMedalChest;
            }
        }
    }
    {
        std::lock_guard lk(sMoneyM);
        // Spilled money counts when the game puts it in Luigi's room, when it lies inside his room's box,
        // or when it is right by him. The box alone missed coins in play (the user: in front of the door
        // to the left of the Parlor), as rooms are not all rectangles.
        float box[4];
        const bool known = roomBox(room, box);
        const Vec me = rdVec(luigi + kActPos);
        const u64 now = SDL_GetTicks();
        for (auto it = sMoney.begin(); it != sMoney.end();) {
            const Grain& g = it->second;
            if (now - g.at > kMoneyKeepMs) {
                it = sMoney.erase(it);
                continue;
            }
            const Vec& p = g.pos;
            const bool inRoom = (g.room >> 24) == room && g.room != 0xFFFFFFFFu;
            const bool inBox = known && p.x >= box[0] && p.z >= box[1] && p.x <= box[2] && p.z <= box[3] && std::abs(p.y - luigiY) < 400.0f;
            const bool near = flatDistance(p, me) < kMoneyNear && std::abs(p.y - luigiY) < kMoneyNearY;
            if (inRoom || inBox || near) out.push_back({Kind::Money, p, 0});
            static u64 sMoneyLogAt = 0;
            if (sRoomLog && now - sMoneyLogAt > 2000) {
                sMoneyLogAt = now;
                std::printf("[world] money at %.0f,%.0f,%.0f: game room %u, Luigi's %u, in room %d box %d near %d\n", p.x, p.y, p.z, g.room >> 24, room, inRoom, inBox, near);
            }
            ++it;
        }
    }
    const u32 map = rd32(kMapTable + 4 * rd32(kCurMap));
    const u32 doors = gu::inMem1(map) ? rd32(map + kMapDoors) : 0;
    if (gu::inMem1(doors)) {
        for (u32 i = 0; i < kDoorMax; i++) {
            const u32 d = doors + i * kDoorSize;
            if (rd8(d) == 0) break;
            const Vec p{float(s32(rd32(d + kDoorX))), float(s32(rd32(d + kDoorY))), float(s32(rd32(d + kDoorZ)))};
            const u32 a = rd8(d + kDoorRoomA), b = rd8(d + kDoorRoomB);
            if (a == room || b == room) out.push_back({Kind::Door, p, (i + 1) << 16, a == room ? b : a, 0, rd8(d + kDoorId) == kNoDoor});
        }
    }
    return out;
}

// The Game Boy Horror's search view: says what is in the middle of the view as the player looks
// around. The game names something only when A is pressed, and that text is spoken as dialogue.
// With the search view up, turns it to what the room's search view is for (nav::searchSpot), and says
// to press A once it is there. The stick's sense in the search view is learned: if a push makes the
// error grow, that axis is turned round. Moving the stick takes over for a while.
// Returns the word it has just said, so the focus speech does not say it again.
std::string searchAim(s8& stickX, s8& stickY, const float eye[3], const float dir[3], float flat, float pitch, bool fresh, u32 nameIndex) {
    static int sYield = 0, sSignX = 1, sSignY = 1, sCheckX = 0, sCheckY = 0;
    static float sErrX = 0.0f, sErrY = 0.0f;
    static std::string sDone;
    if (fresh) {
        sYield = 0;
        sDone.clear();
        sCheckX = sCheckY = 0;
    }
    if (!port::settings().accessibility.searchAim) return {};
    if (std::abs(int(stickX)) > kLockGrab || std::abs(int(stickY)) > kLockGrab) {
        sYield = 90;
        return {};
    }
    if (sYield > 0) {
        sYield--;
        return {};
    }
    float spot[3];
    std::string word;
    if (!nav::searchSpot(spot, word)) return {};
    const float dx = spot[0] - eye[0], dz = spot[2] - eye[2], dist = std::max(std::hypot(dx, dz), 1.0f);
    const float cross = (dir[0] * dz - dir[2] * dx) / (flat * dist), ahead = (dir[0] * dx + dir[2] * dz) / (flat * dist);
    const float yaw = ahead < 0.0f ? (cross < 0.0f ? -3.0f : 3.0f) : std::asin(std::clamp(cross, -1.0f, 1.0f));
    const float up = std::atan2(spot[1] - eye[1], dist) - pitch;
    const bool there = std::abs(yaw) < 0.06f && std::abs(up) < 0.10f;
    if (there) {
        if (sDone != word) {
            sDone = word;
            // A mirror seen in the search view warps Luigi to the Foyer, all but the Mirror Room's
            // (Super Mario Wiki, Game Boy Horror).
            const bool mirror = word.rfind("Mirror", 0) == 0;
            say(!mirror ? word + ". Press A."
                : nameIndex == kMirrorRoom ? word + ". This one does not take you anywhere: it shows the ghosts here."
                : nameIndex == kFoyerName ? word + ". Mirrors in other rooms bring you back here, to the Foyer, when you press A at them."
                                          : word + ". Press A to go through it, back to the Foyer.");
            return word;
        }
        return {};
    }
    if (sDone == word) sDone.clear();
    // A push that made it worse, held for a while, means that axis runs the other way here.
    if (std::abs(yaw) >= 0.06f) {
        if (sCheckX == 0) sErrX = std::abs(yaw);
        if (++sCheckX == 20) {
            if (std::abs(yaw) > sErrX + 0.02f) sSignX = -sSignX;
            sCheckX = 0;
        }
        stickX = s8(std::clamp(yaw * 300.0f * float(sSignX), -90.0f, 90.0f));
    }
    if (std::abs(up) >= 0.10f) {
        if (sCheckY == 0) sErrY = std::abs(up);
        if (++sCheckY == 20) {
            if (std::abs(up) > sErrY + 0.02f) sSignY = -sSignY;
            sCheckY = 0;
        }
        stickY = s8(std::clamp(up * 300.0f * float(sSignY), -90.0f, 90.0f));
    }
    return {};
}

void searchView(u32 luigi, s8& stickX, s8& stickY) {
    static bool sOn = false;
    static std::string sSaid, sSeen;
    static int sSeenFor = 0;
    bool fresh = false;
    if (rd8(kSearchView) == 0) {
        if (sOn) say("Search view closed");
        sOn = false;
        return;
    }
    if (!sOn) {
        sOn = true;
        fresh = true;
        sSaid.clear();
        sSeen.clear();
        say("Search view. The stick looks around, A searches, B returns.");
    }
    for (u32 slot = 0; slot < 4; slot++)
        if (rd32(kWindowState + slot * 4) != 0) return;  // the answer is being read out
    // The view matrix's rows are the camera's axes: it looks down minus the third, and the eye is
    // minus the fourth column turned back by them.
    float m[3][4];
    for (u32 r = 0; r < 3; r++)
        for (u32 k = 0; k < 4; k++) m[r][k] = rdf(kCamera + kCamViewMtx + r * 16 + k * 4);
    const float dir[3] = {-m[2][0], -m[2][1], -m[2][2]};
    float eye[3];
    for (int k = 0; k < 3; k++) eye[k] = -(m[0][k] * m[0][3] + m[1][k] * m[1][3] + m[2][k] * m[2][3]);
    // Left and right decide what is in focus, since the view starts tilted down and height is hard to
    // judge without seeing. Height is then said in words, so the player can tilt to it before A.
    const float flat = std::max(std::hypot(dir[0], dir[2]), 1e-3f);
    const float pitch = std::atan2(dir[1], flat);
    const u32 rooms = rd32(kRoomTable), room = rd32(luigi + kActRoom) >> 24;
    const std::string aimed = searchAim(stickX, stickY, eye, dir, flat, pitch, fresh, gu::inMem1(rooms) ? rd8(rooms + room * 0x30 + 3) : room);
    if (!aimed.empty()) sSaid = sSeen = aimed;
    float angle = kFocusCone + kFocusHeightWeight, height = 0.0f;
    std::string word = nav::aimedFurniture(eye, dir, angle, height, kFocusHeightWeight);
    for (const Target& t : scan(luigi)) {
        const char* name = t.kind == Kind::Ghost ? "Ghost" : t.kind == Kind::Chest ? "Chest" : t.kind == Kind::Key ? "Key" : t.kind == Kind::Heart ? "Heart"
                         : t.kind == Kind::Treasure ? "Treasure" : t.kind == Kind::MarioItem ? marioWord(t.type) : t.kind == Kind::Toad ? "Toad" : t.kind == Kind::Banana ? "Banana peel" : t.kind == Kind::Door ? "Door" : t.kind == Kind::Thrown ? thrownWord(t.type) : t.kind == Kind::Boss ? bossWord(t.type) : t.kind == Kind::Npc ? (t.type == kTypeMelody ? "Melody Pianissima" : "Professor") : nullptr;
        if (!name) continue;
        const float dx = t.pos.x - eye[0], dz = t.pos.z - eye[2], dist = std::max(std::hypot(dx, dz), 1.0f);
        const float ahead = (dx * dir[0] + dz * dir[2]) / (dist * flat);
        if (ahead <= 0.0f) continue;
        const float up = std::atan2(t.pos.y - eye[1], dist);
        // A wider target than furniture. Of two in line, such as doors one above the other, the one
        // nearer the tilt of the view.
        const float off = std::acos(std::min(ahead, 1.0f)) - std::atan(80.0f / dist) + kFocusHeightWeight * std::abs(up - pitch);
        if (off >= angle) continue;
        angle = off;
        height = up;
        const std::string door = t.kind == Kind::Door ? doorName(t.leadsTo) : std::string();
        word = door.empty() ? name : door;
    }
    if (!word.empty()) {
        const float tilt = height - pitch;
        if (tilt > kFocusTilt) word += ", look up";
        else if (tilt < -kFocusTilt) word += ", look down";
    }
    static const bool sLog = std::getenv("LM_ACCESS_WORLD_LOG") != nullptr;
    if (sLog) {
        static u32 sN = 0;
        if (sN++ % 30 == 0) std::printf("[world] search view eye %.0f,%.0f,%.0f look %.2f,%.2f,%.2f: %s\n", eye[0], eye[1], eye[2], dir[0], dir[1], dir[2], word.c_str());
    }
    if (word != sSeen) {
        sSeen = word;
        sSeenFor = 0;
    }
    if (++sSeenFor < kFocusSettle || word == sSaid) return;
    sSaid = word;  // nothing in the middle stays silent, and a return to the same thing is named again
    if (!word.empty()) say(word);
}

// Health comes back a point at a time, some while after the last hurt, at input reads. Written
// directly: the setter fn_800B9488 plays a reaction, and needs a guest call. The speech for a
// single point is held back in pollStatus.
void refillHealth(u32 luigi) {
    static s32 sLast = 0;
    static int sWait = kRefillDelay;
    const s32 health = s16(rd16(luigi + kHealth)), most = s16(rd16(luigi + kHealthMost));
    const bool hurt = health < sLast;
    sLast = health;
    if (!port::settings().accessibility.healthRefill || health <= 0 || most <= 0 || most > 999 || health >= most || hurt) {
        sWait = kRefillDelay;
        return;
    }
    if (--sWait > 0) return;
    sWait = kRefillStep;
    wr16(luigi + kHealth, u32(health + 1));
    sLast = health + 1;
    if (health + 1 == most) say("Health full", false);
}

// Moving floors, from the map's furniture table (map 2): the Ball Room's two spinning floors (rows 267
// and 268, "yuka", move 30, no size given) and the Rec Room's treadmill (row 106, "o_run1", move 42,
// 160 by 210). Being on one is judged by where Luigi stands, not by his movement: the player steers
// on both, which hid the old "carried while the stick rests" test. A step sound and a line on and
// off, and a soft clack while he is on it.
// Their places from the table: the reader in access_nav.cpp skips rows of no size, as the floors are.
constexpr float kSpinFloors[][2] = {{2230.0f, -2060.0f}, {3470.0f, -2060.0f}}, kTreadmill[2] = {1757.0f, -4943.0f};
constexpr float kSpinFloorRadius = 380.0f;  // a guess: the table gives no size for the floors
constexpr float kTreadmillHalfX = 80.0f + 25.0f, kTreadmillHalfZ = 105.0f + 25.0f;
constexpr int kRideBeat = 24;  // input reads between clacks
struct Channel;
Channel& platformChannel();
bool playTone(Channel& ch, Kind kind, float pan, float pitch);
bool playTone(Channel& ch, Kind kind, const binaural::Dir& dir, float pitch);
bool cueOn(Kind k);

void noticePlatform(const Vec& l, u32 nameIndex) {
    static const char* sOn = nullptr;
    static int sBeat = 0;
    const char* which = nullptr;
    if (rd32(kCurMap) == kMansionMap && nameIndex == kBallRoom) {
        for (const auto& at : kSpinFloors)
            if (std::hypot(l.x - at[0], l.z - at[1]) < kSpinFloorRadius) which = "the spinning floor";
    } else if (rd32(kCurMap) == kMansionMap && nameIndex == kRecRoom) {
        if (std::abs(l.x - kTreadmill[0]) < kTreadmillHalfX && std::abs(l.z - kTreadmill[1]) < kTreadmillHalfZ) which = "the treadmill";
    }
    const bool sound = cueOn(Kind::PlatformStep);
    if (which != sOn) {
        const char* was = sOn;
        sOn = which;
        sBeat = kRideBeat;
        if (sound) playTone(platformChannel(), Kind::PlatformStep, 0.0f, which ? 1.25f : 0.8f);
        if (port::settings().accessibility.announcePlatforms) say(which ? std::string("On ") + which : std::string("Off ") + was, false);
        log("[access] %s %s", which ? "on" : "off", which ? which : was);
        return;
    }
    if (which && sound && --sBeat <= 0) {
        sBeat = kRideBeat;
        playTone(platformChannel(), Kind::PlatformRide, 0.0f, 1.0f);
    }
}

// A heart's life runs down at +0x1AC (fn_800D1704), and it goes at 0.
void keepHearts() {
    if (!port::settings().accessibility.itemsStay) return;
    for (u32 i = 1; i < kActorSlotCount; i++) {
        const u32 a = rd32(kActorSlots + 4 * i);
        if (!gu::inMem1(a)) continue;
        const u32 type = rd32(a + kActType);
        if (type != 205 && type != 206) continue;
        const s32 left = s32(rd32(a + kHeartLife));
        if (left > 0 && left < kKeepTimer) wr32(a + kHeartLife, u32(kKeepTimer));
    }
}

// What is going on in a boss fight, from what the game shows: health, whether the boss can be seen,
// what is being thrown, and the Boos left. The numbers are the game's own.
std::mutex sBossM;
std::string sBossLine;
std::atomic<bool> sBossNear{false};

}  // namespace
bool bossOpen(const Target* boss);  // defined below, outside this namespace
namespace {

// One fight, one boss: Bowser's suit (229 head, 230 body) and King Boo (221) who comes out of it count as
// the same fight. Chauncey is 63 in the Nursery and 64 on his bed, two different scenes.
u32 bossFamily(u32 type) { return type == 229 || type == 230 || type == 221 ? 230u : type; }

// The boss the lock, the Go to menu and the speech follow: one that can be vacuumed now first, then the
// suit's body over its head (they swap as the nearer), then the nearest. King Boo is listed only while
// he shows, which is when he is out of the suit, and then he is the one to catch.
const Target* pickBoss(const std::vector<Target>& targets, const Vec& l) {
    const Target* best = nullptr;
    int bestRank = -1;
    for (const Target& t : targets) {
        if (t.kind != Kind::Boss) continue;
        const int rank = bossOpen(&t) ? 3 : t.type == 221 ? 2 : t.type == 229 ? 0 : 1;
        if (rank > bestRank || (rank == bestRank && flatDistance(t.pos, l) < flatDistance(best->pos, l))) {
            best = &t;
            bestRank = rank;
        }
    }
    return best;
}

void bossSpeech(const std::vector<Target>& targets, const Vec& l, bool cleared) {
    static const bool sLogPhases = std::getenv("LM_ACCESS_WORLD_LOG") != nullptr;
    using ms = std::chrono::milliseconds;
    using clk = std::chrono::steady_clock;
    static u32 sType = 0;
    static s32 sTop = 0, sStep = 0;
    static bool sSeen = false, sLowSaid = false;
    static clk::time_point sLastSeen{}, sLastBoos{};
    static int sBoos = -1, sBoosSaid = -1;
    const auto now = clk::now();
    static u32 sNamed = 0;  // the bodies of this fight already named: 1 the suit, 2 King Boo
    const Target* boss = pickBoss(targets, l);
    int boos = 0;
    for (const Target& t : targets)
        if (t.kind == Kind::Ghost && t.pos.y > -500.0f && (rd32(t.id + kActType) == 222 || rd32(t.id + kActType) == 214)) boos++;
    if (boss) {
        const char* name = bossWord(boss->type);
        const bool suit = boss->type == 229 || boss->type == 230;
        const s32 hp = suit ? 0 : s16(rd16(boss->id + 0xFC));
        const u32 body = boss->type == 221 ? 2u : 1u;
        if (bossFamily(boss->type) != sType) {
            sType = bossFamily(boss->type);
            sTop = hp;
            sStep = 4;
            sSeen = true;
            sLowSaid = false;
            sNamed = body;
            say(hp <= 0 ? std::string(name) : std::string(name) + ", health " + std::to_string(hp));  // the suit and Boolossus show none
        } else if (!(sNamed & body)) {
            // King Boo out of the suit for the first time in this fight: his health starts the quarters.
            sNamed |= body;
            sSeen = true;
            if (hp > 0 && sTop <= 0) {
                sTop = hp;
                sStep = 4;
            }
            say(hp <= 0 ? std::string(name) : std::string(name) + ", health " + std::to_string(hp));
        } else if (!sSeen) {
            sSeen = true;
            say(std::string(name) + " is back");
        }
        sLastSeen = now;
        // A quarter of its health at a time.
        const s32 step = sTop > 0 ? (hp * 4 + sTop - 1) / sTop : 0;
        if (hp > 0 && step < sStep) {
            sStep = step;
            const u32 luigi = rd32(kActorSlots);
            const bool fished = gu::inMem1(luigi) && rd32(luigi + kFishedGhost) == boss->id && port::settings().accessibility.ghostHealth;
            if (!fished) say(std::string(name) + ", health " + std::to_string(hp), false);
        }
        if (boss->type == 221 && hp > 0 && hp < 200 && !sLowSaid) {
            sLowSaid = true;
            say("King Boo is weak. Bowser's head will go back on the wrong way round, and the suit will run wild.", false);
        }
        std::lock_guard lk(sBossM);
        sBossLine = hp <= 0 ? std::string(name) : std::string(name) + ", health " + std::to_string(hp);
        sBossNear = true;
    } else if (sSeen && now - sLastSeen > ms(1500)) {
        sSeen = false;
        say(std::string(bossWord(sType)) + " has vanished");
    }
    // In the mansion a boss that is gone from the room is gone: no phases go on being read out.
    if (!boss && sType != 0 && rd32(kCurMap) == kMansionMap && now - sLastSeen > ms(1500)) {
        sType = 0;
        std::lock_guard lk(sBossM);
        sBossLine.clear();
        sBossNear = false;
    }
    if (sType != 0 && now - sLastSeen > ms(30000)) {
        sType = 0;
        std::lock_guard lk(sBossM);
        sBossLine.clear();
        sBossNear = false;
    }
    // Small Boos, in the Boolossus fight: only once the count holds still.
    if (rd32(kCurMap) == kBoolossusMap) {
        if (boos != sBoos) {
            sBoos = boos;
            sLastBoos = now;
        } else if (boos != sBoosSaid && boos > 0 && now - sLastBoos > ms(800)) {
            sBoosSaid = boos;
            say(std::to_string(boos) + (boos == 1 ? " Boo left" : " Boos left"), false);
        }
    }
    // The Nursery before the fight: the guides' first step, once each visit.
    static bool sWakeSaid = false;
    if (sBabyWaits && !cleared && !boss && !sWakeSaid) {
        sWakeSaid = true;
        say("This is Chauncey's room. Vacuum the rocking horse to wake him. It is in the Go to menu, under Furniture.", false);
    }
    if (!sBabyWaits) sWakeSaid = false;
    // The phase of the fight, from what is in play. Each boss's phases are from the guides listed in
    // docs/accessibility/boss-notes.md; the game does not name them.
    if (sType == 0) return;
    int horses = 0, balls = 0, bombs = 0, shadows = 0;
    bool kingBoo = false;
    for (const Target& t : targets) {
        if (t.kind == Kind::Boss && t.type == 221) kingBoo = true;
        if (t.kind != Kind::Thrown) continue;
        if (t.type == 66 || t.type == 67) horses++;
        else if (t.type == 65 || t.type == 68) balls++;
        else if (t.type == 231) bombs++;
        else if (t.type == 211 || t.type == 212) shadows++;
    }
    // He floats high above the bed at rest, so his height says nothing: rising and falling does.
    static float sBossY = 0.0f, sBounce = 0.0f;
    if (boss) {
        sBounce = sBounce * 0.9f + std::abs(boss->pos.y - sBossY);
        sBossY = boss->pos.y;
    }
    const float bounce = sBounce;
    // Bouncing balls and passing horses go in and out of reach, so a phase outlasts its last sighting.
    // The ball that stays is the one that has lain alone for a while.
    static clk::time_point sLastHorse{}, sLastBall{}, sBallSince{};
    static u32 sBallId = 0;
    if (horses > 0) sLastHorse = now;
    if (balls > 0) sLastBall = now;
    u32 ball = 0;
    for (const Target& t : targets)
        if (t.kind == Kind::Thrown && (t.type == 65 || t.type == 68)) ball = t.id;
    if (balls != 1 || ball != sBallId) {
        sBallId = balls == 1 ? ball : 0;
        sBallSince = now;
    }
    const char* phase = "";
    switch (sType) {
    case 63:  // Chauncey in the Nursery: dodge what he throws, then throw a ball back
        if (balls > 0) phase = "Chauncey is throwing balls. Dodge them, then vacuum one and throw it at him.";
        break;
    case 64:  // Chauncey: horses, balls until one stays, then he jumps about
        if (bounce > kBossBounce) phase = "Chauncey is jumping. Keep moving so he cannot land on you.";
        else if (now - sLastHorse < ms(3000)) phase = "Rocking horses are charging. Dodge to the side.";
        else if (balls == 1 && now - sBallSince > ms(3000)) phase = "One ball is left. Vacuum it, then throw it at Chauncey.";
        else if (now - sLastBall < ms(3000)) phase = "Balls are bouncing. Keep clear of them.";
        break;
    case 213:  // Bogmire
        if (shadows > 0) phase = "Shadow coming. Vacuum it until it is big, then throw it at Bogmire.";
        break;
    case 220:  // Boolossus: pulled onto a horn, split, frozen, re-formed
        phase = boos > 0 ? "Boolossus has split. Freeze the small Boos with ice, then vacuum them."
                         : "Pull Boolossus onto the horn of an ice statue to split it.";
        break;
    case 221:  // King Boo out of the suit
    case 230:  // Bowser
        if (kingBoo) phase = "Bowser's head is off and King Boo is out. Vacuum him.";
        else if (bombs > 0) phase = "Spiked bomb. Vacuum it, then throw it into Bowser's mouth when he inhales.";
        break;
    default: break;
    }
    static std::string sPhase, sPhaseSaid;
    static clk::time_point sPhaseSince{};
    if (phase != sPhase) {
        sPhase = phase;
        sPhaseSince = now;
        if (sLogPhases) std::printf("[world] phase: %s (horses %d, balls %d, bombs %d, shadows %d, boos %d, boss height %.0f, bounce %.0f)\n", phase, horses, balls, bombs, shadows, boos, boss ? boss->pos.y - l.y : -1.0f, bounce);
    }
    // A phase must hold a moment: things pass in and out of play.
    if (*phase && sPhaseSaid != phase && now - sPhaseSince > ms(900)) {
        sPhaseSaid = phase;
        say(phase, false);
    }
}

// The game's candles: objects behind particle emitters (docs/RENDERING.md, "World lights follow the
// game's flames"). +0x10 state: 1 lit, 2 flickering, 3 being blown, 4 out until fire, 5 out until the
// room's light comes on.
struct Candle {
    u32 id;
    Vec pos;
    u32 state, room;
};
std::vector<Candle> candles() {
    std::vector<Candle> out;
    const u32 group = rd32(kParticleMgr + kMgrGroup);
    const u32 sentinel = gu::inMem1(group) ? rd32(group + kGroupList) : 0;
    u32 n = 0;
    for (u32 e = gu::inMem1(sentinel) ? rd32(sentinel + kEmNext) : 0; gu::inMem1(e) && e != sentinel && n < 512; e = rd32(e + kEmNext), n++) {
        const u32 owner = rd32(e + kEmOwner);
        if (!gu::inMem1(owner) || rd32(owner + 0x30) != e) continue;
        out.push_back({owner, rdVec(owner + 0x14), rd8(owner + 0x10), rd32(owner + 0x20) >> 24});
    }
    return out;
}

std::atomic<bool> sCandlesOut{false};
std::atomic<u32> sCandlesRoom{~0u};  // the room sCandlesOut is for, by room number

// One stand's flames, by how close they are: fire lights them one at a time. key: its first flame.
struct Stand {
    u32 key;
    Vec pos;
    int flames = 0, out = 0, lit = 0;
};
std::vector<Stand> candleStands(u32 room) {
    std::vector<Stand> out;
    // Test aid LM_ACCESS_TEST_LIGHT=<input reads>: lights one flame of Luigi's room that often.
    static const int sTestEvery = [] {
        const char* v = std::getenv("LM_ACCESS_TEST_LIGHT");
        return v ? std::atoi(v) : 0;
    }();
    static int sTestWait = 0;
    bool testLight = sTestEvery > 0 && ++sTestWait >= sTestEvery;
    // Test aid LM_ACCESS_TEST_SNUFF=<input reads>: puts out one flame of Luigi's room that often.
    static const int sSnuffEvery = [] {
        const char* v = std::getenv("LM_ACCESS_TEST_SNUFF");
        return v ? std::atoi(v) : 0;
    }();
    static int sSnuffWait = 0;
    bool testSnuff = sSnuffEvery > 0 && ++sSnuffWait >= sSnuffEvery;
    // Test aid LM_ACCESS_CANDLE_WATCH=1 (with LM_TRACE=ring): logs every store to a flame's state, with the
    // game functions that made it (what puts a candle out).
    static const bool sWatch = std::getenv("LM_ACCESS_CANDLE_WATCH") != nullptr;
    for (const Candle& c : candles()) {
        if (c.room != room) continue;
        if (sWatch) watchByte(c.id + 0x10);
        if (testSnuff && c.state == kCandleLit && c.pos.z < kParlorPortrait) {
            wr8(c.id + 0x10, kCandleOut);
            testSnuff = false;
            sSnuffWait = 0;
        }
        if (testLight && c.state == kCandleOut) {
            wr8(c.id + 0x10, 1);
            testLight = false;
            sTestWait = 0;
        }
        Stand* found = nullptr;
        for (Stand& s : out)
            if (flatDistance(s.pos, c.pos) < kStandGap && std::abs(s.pos.y - c.pos.y) < kStandGap) found = &s;
        if (!found) {
            out.push_back({c.id, c.pos});
            found = &out.back();
        }
        found->key = std::min(found->key, c.id);
        found->flames++;
        // Its middle, by the running average of its flames.
        found->pos.x += (c.pos.x - found->pos.x) / float(found->flames);
        found->pos.z += (c.pos.z - found->pos.z) / float(found->flames);
        found->out += c.state == kCandleOut;
        found->lit += c.state == kCandleLit || c.state == kCandleFlicker;
    }
    return out;
}

// What lighting all of a room's candles does, by name index, from the guides.
const char* candleResult(u32 nameIndex) {
    switch (nameIndex) {
    case 4: return "The seal is broken. The door to the Fortune-teller's Room is open.";
    case 3: return "A key appears on top of the brass column beside the booth.";
    case 27: case 40: return "Ghosts are coming.";
    default: return "";
    }
}

// Says when a stand has taken the flame and needs no more. Only what Luigi lights counts: a room's
// candles coming on with its lights are never in state 4. True when a stand has just finished.
bool watchCandles(u32 room, u32 nameIndex, const std::vector<Stand>& stands) {
    bool done = false;
    static std::map<u32, int> sOut;
    static std::set<u32> sLit;
    static u32 sRoom = ~0u;
    if (room != sRoom) {
        sRoom = room;
        sOut.clear();
        sLit.clear();
    }
    sCandlesRoom = room;
    // The Parlor runs the other way: its candles start lit, and the vacuum puts them out.
    if (nameIndex == kParlor) {
        sCandlesOut = false;
        static std::map<u32, int> sWasLit;
        static u32 sLitRoom = ~0u;
        if (room != sLitRoom) {
            sLitRoom = room;
            sWasLit.clear();
        }
        int still = 0;
        for (const Stand& s : stands) still += s.lit > 0 && s.pos.z < kParlorPortrait;
        for (const Stand& s : stands) {
            if (s.pos.z >= kParlorPortrait) continue;
            const auto was = sWasLit.find(s.key);
            if (was != sWasLit.end() && was->second > 0 && s.lit == 0) {
                log("[access] candle stand at %.0f,%.0f is out", s.pos.x, s.pos.z);
                done = true;
                if (still > 0) say("One candle stand left.", false);  // the last one starts a scene, which speaks for itself
            }
            sWasLit[s.key] = s.lit;
        }
        return done;
    }
    int left = 0;
    for (const Stand& s : stands) left += s.out > 0;
    sCandlesOut = left > 0;
    for (const Stand& s : stands) {
        const auto was = sOut.find(s.key);
        const int before = was == sOut.end() ? s.out : was->second;
        sOut[s.key] = s.out;
        if (s.out == before) continue;
        log("[access] candle stand at %.0f,%.0f: %d of %d out", s.pos.x, s.pos.z, s.out, s.flames);
        if (s.out == 0) {
            sLit.insert(s.key);
            done = true;
            if (left > 0) say("Candle stand lit. It needs no more fire. " + std::to_string(left) + " more to light.", false);
            else say(std::string("All the candles are lit. ") + candleResult(nameIndex), false);
        } else if (s.out < before) {
            say("Flame lit. " + std::to_string(s.out) + " more on this stand.", false);
        } else if (before == 0 && sLit.count(s.key)) {
            sLit.erase(s.key);
            say("A candle stand has gone out. It needs fire again.", false);
        }
    }
    return done;
}

std::atomic<u32> sBooManager{0};

bool blackout() { return rd32(kCurMap) == kMansionMap && ((rd8(kEvent + 0x659 + 61 / 8) >> (61 % 8)) & 1); }

// Whether a room counts as lit, by name index. The room table is in room number order.
bool nameLit(u32 nameIndex) {
    const u32 rooms = rd32(kRoomTable), lights = rd32(kRoomLights);
    if (!gu::inMem1(rooms) || !gu::inMem1(lights) || blackout()) return false;
    for (u32 i = 0; i < 74; i++)
        if (rd8(rooms + i * 0x30 + 3) == nameIndex) return (rd8(lights + i * kRoomLightSize + kRoomLightByte) & kRoomLightBit) != 0;
    return false;
}

// The Boo in Luigi's room. The game's manager holds one record per Boo: +0 the room's name index,
// +2 the furniture table row it hides in, -1 for none, +4 must be 0 to hide, +6 its health, +8 its
// body once out. Every Boo has a row from the start, dark room or not, but only fn_800C4240 puts one
// in play, and only while the room is lit (fn_80018D78: cleared, and no blackout). So lit gates all
// of it. True and spot filled while one is hidden here. The manager exists once the Boos are let out.
bool watchBoosIn(u32 nameIndex, bool lit, Target& spot);
// The Boo hiding in Luigi's room, and its furniture row for the Go to menu (nav::setBooRow).
bool watchBoos(u32 nameIndex, bool lit, Target& spot) {
    const bool hiding = watchBoosIn(nameIndex, lit, spot);
    nav::setBooRow(hiding && gu::inMem1(spot.id) ? u32(s16(rd16(spot.id + 2))) : ~0u);
    return hiding;
}

// What is on the player's vacuum, from the game's own pairing table, for every kind of ghost alike:
// the hook manager (character manager r13+0xC90, its +0x24) keeps 6 pairs of 0x168 bytes at its
// start, each +0 in use, +0x14 the player, +0x18 what that player has hooked (fn_800829FC). Luigi
// +0x11A0 is set from the same manager. Regular ghosts also get message 9 when hooked; Boos never
// do (their thoughts do not run fn_800C0364), so the hook buzz, pull guide and health went silent
// on them. 0 when nothing is hooked.
constexpr u32 kCharManager = 0x804D8BF0, kHookPairs = 6, kHookPairSize = 0x168;
u32 hookedBy(u32 player) {
    const u32 cm = rd32(kCharManager);
    if (!gu::inMem1(cm) || !gu::inMem1(player)) return 0;
    const u32 hm = rd32(cm + 0x24);
    if (!gu::inMem1(hm)) return 0;
    for (u32 i = 0; i < kHookPairs; i++) {
        const u32 p = hm + i * kHookPairSize;
        if (rd8(p) == 0) continue;
        const u32 a = rd32(p + 0x14), b = rd32(p + 0x18);
        if (a == player && gu::inMem1(b)) return b;
        if (b == player && gu::inMem1(a)) return a;
    }
    return 0;
}

// The health the hook manager keeps for what is on the vacuum: its records (+0x990, 0x1C each) go with
// the hooked actors at +0xA50 (fn_80083C08), and +0 is the number fn_800C0364 copies to a ghost's
// +0xFC. -1 when the actor has no record.
s32 hookRecordHealth(u32 actor) {
    const u32 cm = rd32(kCharManager);
    if (!gu::inMem1(cm) || !gu::inMem1(actor)) return -1;
    const u32 hm = rd32(cm + 0x24);
    if (!gu::inMem1(hm)) return -1;
    for (u32 i = 0; i < kHookPairs; i++)
        if (rd32(hm + 0xA50 + 4 * i) == actor) return s16(rd16(hm + 0x990 + 0x1C * i));
    return -1;
}

// A Boo's health by its actor, once it is out: the manager's record whose body (+8, a thought, its
// actor at +0x808) is that actor. -1 when it is not a Boo the manager knows.
s32 booHealth(u32 actor) {
    const u32 manager = sBooManager;
    if (!gu::inMem1(manager) || !gu::inMem1(actor)) return -1;
    const u32 count = rd32(manager + kBooCount);
    if (count == 0 || count > kBooMax) return -1;
    for (u32 i = 0; i < count; i++) {
        const u32 r = manager + kBooRecords + i * kBooRecordSize, body = rd32(r + 8);
        if (gu::inMem1(body) && rd32(body + 0x808) == actor) return s16(rd16(r + 6));
    }
    return -1;
}

bool watchBoosIn(u32 nameIndex, bool lit, Target& spot) {
    static u32 sRoom = ~0u, sFollowing = 0, sFollowRoom = ~0u;  // the Boo that came out, and the room it came out in
    static bool sSaid = false, sOut = false, sTaught = false;
    if (nameIndex != sRoom) {
        sRoom = nameIndex;
        sSaid = sOut = false;
    }
    const u32 manager = sBooManager;
    // A Boo followed in another map, another game, or caught: its record no longer says where it went.
    static u32 sManager = 0, sRun = 0;
    if (manager != sManager || runCount() != sRun) sFollowing = 0;
    sManager = manager;
    sRun = runCount();
    if (sFollowing != 0 && s16(rd16(sFollowing + 6)) <= 0) sFollowing = 0;
    if (!gu::inMem1(manager)) return false;
    const u32 count = rd32(manager + kBooCount);
    if (count == 0 || count > kBooMax) return false;
    if (sFollowing != 0) {  // it came out, and its record has moved to another room: Luigi walking away is not that
        const u32 now = rd8(sFollowing);
        if (now != sFollowRoom) {
            const std::string where = now == kNoBooRoom ? std::string() : roomWord(now);
            if (!where.empty()) say("The Boo has fled to the " + where + (nameLit(now) ? ". Follow it." : ". That room is still dark, so the Boo cannot be found there until its ghosts are cleared."), false);
            sFollowing = 0;
        }
    }
    // Test aid LM_ACCESS_BOO_DUMP=1: every Boo still free, with its room (name index), every 20 seconds.
    if (std::getenv("LM_ACCESS_BOO_DUMP")) {
        static u64 sDumpAt = 0;
        if (SDL_GetTicks() - sDumpAt > 20000) {
            sDumpAt = SDL_GetTicks();
            for (u32 i = 0; i < count; i++) {
                const u32 r = manager + kBooRecords + i * kBooRecordSize;
                if (rd8(r) != kNoBooRoom && s16(rd16(r + 6)) > 0)
                    std::printf("[boo] record %u: room %u (lit %d), row %d, wait %d, health %d, body %08X\n", i, rd8(r), int(nameLit(rd8(r))), s16(rd16(r + 2)), s8(rd8(r + 4)), s16(rd16(r + 6)), rd32(r + 8));
            }
        }
    }
    u32 record = 0;
    for (u32 i = 0; i < count && !record; i++) {
        const u32 r = manager + kBooRecords + i * kBooRecordSize;
        if (rd8(r) == nameIndex && s16(rd16(r + 6)) > 0) record = r;
    }
    if (!record) return false;
    static const bool sBooLog = std::getenv("LM_ACCESS_WORLD_LOG") != nullptr;
    if (sBooLog) {
        static u32 sN = 0;
        if (sN++ % 300 == 0) std::printf("[world] Boo record room %u: row %d, wait %d, health %d, body %08X, lit %d\n", nameIndex, s16(rd16(record + 2)), s8(rd8(record + 4)), s16(rd16(record + 6)), rd32(record + 8), lit);
    }
    const s32 row = s16(rd16(record + 2));
    if (rd32(record + 8) != 0) {
        if (!sOut) {
            sOut = true;
            sFollowing = record;
            sFollowRoom = nameIndex;
            say("The Boo is out. Vacuum it now, no flashlight needed. If it gets away, it flees to another room.");
        }
        return false;
    }
    if (row < 0 || !lit || s8(rd8(record + 4)) != 0) return false;
    if (!sSaid) {
        sSaid = true;
        const std::string health = std::to_string(s16(rd16(record + 6)));
        if (sTaught) say("A Boo is hiding here, health " + health + ".", false);
        else say("A Boo is hiding in the furniture here, health " + health + ". Follow the Boo tone to the piece it is in, then press A at it or shake it with the vacuum. When the Boo comes out, vacuum it at once. The room is lit, so no flashlight is needed.", false);
        sTaught = true;
        log("[access] a Boo hides in row %d of room %u", row, nameIndex);
    }
    float at[3];
    if (!nav::furnitureRow(u32(row), at)) return false;
    spot = {Kind::Boo, {at[0], at[1], at[2]}, record};
    return true;
}

// Shivers from appear flag 35 until the Butler's Room is lit. He paces the north hallway and needs
// fire on his candle, so the player has to be told where he is and where he runs. Heard once a run,
// and again each time he changes where he is.
void shiversSpeech(u32 room) {
    static bool sTold = false, sToldHere = false, sRan = false;
    static u32 sRun = 0;
    if (runCount() != sRun) {
        sRun = runCount();
        sTold = sToldHere = sRan = false;
    }
    if (rd32(kCurMap) != kMansionMap || !sShiversHere || nameLit(kButlersRoom)) return;
    if (!sTold) {
        sTold = true;
        say("Shivers the butler is out. He paces the north hallway on the first floor with a candle.", false);
    }
    if (room == kShiversHall && sShiversRoom == kShiversHall && !sToldHere) {
        sToldHere = true;
        say("Shivers paces this hallway. Follow the ghost tone until it rises, then hold the right stick up and spray fire at his candle with the left trigger.", false);
    }
    const bool ran = sShiversRoom != kShiversHall;
    if (ran != sRan) {
        sRan = ran;
        say(ran ? "Shivers is running from the fire. Go to the Butler's Room and wait for him." : "Shivers is back in the north hallway.", false);
    }
}

// Test aid LM_ACCESS_NAV_AUDIT=1: once per map, tries the routes between every room's doors.
// Test aid LM_ACCESS_ROOM_TOUR=<reads per room>[,<first room>]: puts Luigi on open floor in each room of
// the mansion in turn (near the room box's middle, at its floor), and before moving on logs the room he
// is in, what the Go to menu lists there (bosses by name) and how many lines were spoken: a regression
// check that every room is announced, gets its hints and its Go to list.
constexpr u32 kSecretAltarRoom = 73;  // room number
void roomTour(u32 luigi, const Vec& l) {
    static const int sEvery = [] {
        const char* v = std::getenv("LM_ACCESS_ROOM_TOUR");
        return v ? std::max(std::atoi(v), 60) : 0;
    }();
    if (!sEvery || rd32(kCurMap) != kMansionMap) return;
    static u32 sRoom = [] {
        const char* v = std::getenv("LM_ACCESS_ROOM_TOUR");
        const char* c = v ? std::strchr(v, ',') : nullptr;
        return c ? u32(std::atoi(c + 1)) : 0u;
    }();
    static int sReads = 0, sSaidAt = 0;
    static bool sPlaced = false, sDone = false;
    struct Spot {
        float x, y, z;
    };
    static std::vector<Spot> sSpots;  // where Luigi can stand in this room, tried in turn
    static size_t sSpot = 0;
    if (sDone) return;
    const u32 rooms = rd32(kRoomTable);
    if (!gu::inMem1(rooms)) return;
    const auto place = [&](const Spot& p) {
        gu::wrf(luigi + kActPos, p.x);
        gu::wrf(luigi + kActPos + 4, p.y + 5.0f);
        gu::wrf(luigi + kActPos + 8, p.z);
        // From the third spot on, his room number too: the game finds the room by a flat box, so the
        // upper Washroom and Bathroom read as the ones below them, and a jump into a closed side room
        // (the Graveyard, the lower Washroom) left him in the room he came from. Players walk in through
        // doors; what the tour checks is the mod's speech and lists for each room.
        if (sSpot >= 2 || (sSpot > 0 && sSpot + 1 == sSpots.size())) wr32(luigi + kActRoom, (rd32(luigi + kActRoom) & 0x00FFFFFFu) | (sRoom << 24));
        log("[tour] room %u: Luigi put at %.0f,%.0f,%.0f (spot %zu of %zu)", sRoom, p.x, p.y, p.z, sSpot + 1, sSpots.size());
        sPlaced = true;
        sReads = 0;
    };
    if (!sPlaced) {
        // Not before the map's layout is built (a second or so after it loads): Luigi's own spot is
        // open floor once it is.
        float here;
        static int sWaited = 0;
        static bool sReady = false;
        if (!sReady) {
            if (!nav::floorAt(l.x, l.z, l.y, here) || ++sWaited < sEvery) return;
            sReady = true;
        }
        // The next room with a box and open floor in it.
        for (; sRoom < kAuditRooms; sRoom++) {
            float box[4];
            if (!roomBox(sRoom, box)) continue;
            // The Secret Altar starts King Boo's scene, which takes Luigi to the roof for Bowser: the end
            // of the tour (the `bowser` regression scenario starts there instead).
            if (sRoom == kSecretAltarRoom) {
                log("[tour] room %u: skipped (King Boo's scene takes Luigi to the roof)", sRoom);
                continue;
            }
            // Where to look: round the box's middle at each floor its doors give (a door's record stands
            // 150 above its floor, an open passage's 275) and at the box's floor, then just inside each
            // door. Near a shared wall the room boxes overlap and the game keeps the room Luigi was in,
            // so a spot that leaves him in another room is followed by the next (checked after 40 reads).
            struct Origin {
                float x, z, y;
            };
            std::vector<Origin> origins, doorSpots;
            const float cx = (box[0] + box[2]) * 0.5f, cz = (box[1] + box[3]) * 0.5f;
            {
                const u32 map = rd32(kMapTable + 4 * rd32(kCurMap));
                const u32 doors = gu::inMem1(map) ? rd32(map + kMapDoors) : 0;
                for (u32 i = 0; gu::inMem1(doors) && i < kDoorMax; i++) {
                    const u32 d = doors + i * kDoorSize;
                    if (rd8(d) == 0) break;
                    if (rd8(d + kDoorRoomA) != sRoom && rd8(d + kDoorRoomB) != sRoom) continue;
                    const float x = float(s32(rd32(d + kDoorX))), y = float(s32(rd32(d + kDoorY))), z = float(s32(rd32(d + kDoorZ)));
                    const float tx = cx - x, tz = cz - z, tl = std::max(std::hypot(tx, tz), 1.0f);
                    doorSpots.push_back({x + tx / tl * 150.0f, z + tz / tl * 150.0f, y - (rd8(d + kDoorId) == kNoDoor ? 275.0f : 150.0f)});
                }
            }
            for (const Origin& d : doorSpots) origins.push_back({cx, cz, d.y});
            origins.push_back({cx, cz, float(s32(rd32(rooms + sRoom * 0x30 + 0x0C)))});
            origins.insert(origins.end(), doorSpots.begin(), doorSpots.end());
            sSpots.clear();
            sSpot = 0;
            for (const Origin& o : origins) {
                bool found = false;
                for (int ring = 0; ring < 20 && !found; ring++)
                    for (int k = 0; k < std::max(1, ring * 8) && !found; k++) {
                        const float a = float(k) / float(std::max(1, ring * 8)) * 6.2831853f;
                        const float x = o.x + std::cos(a) * float(ring) * 30.0f, z = o.z + std::sin(a) * float(ring) * 30.0f;
                        if (x < box[0] + 40 || x > box[2] - 40 || z < box[1] + 40 || z > box[3] - 40) continue;
                        float y;
                        if (nav::floorAt(x, z, o.y, y) && std::abs(y - o.y) < 60.0f) {
                            found = true;
                            sSpots.push_back({x, y, z});
                        }
                    }
            }
            if (sSpots.empty()) {
                log("[tour] room %u: no open floor found in its box", sRoom);
                continue;
            }
            place(sSpots[0]);
            sSaidAt = saidCount();
            return;
        }
        sDone = true;
        log("[tour] done");
        return;
    }
    ++sReads;
    const u32 in = rd32(luigi + kActRoom) >> 24;
    if (sReads == 40 && in != sRoom && sSpot + 1 < sSpots.size()) {
        sSpot++;
        place(sSpots[sSpot]);
        return;
    }
    if (sReads < sEvery) return;
    // The Go to menu's list for the room, as the cane gets it (its Hidden items left out).
    nav::CaneView view;
    nav::caneView(view);
    std::string bosses;
    for (const nav::CaneThing& t : view.things)
        if (t.category == nav::Category::Bosses) bosses += (bosses.empty() ? "" : ", ") + t.label;
    const u32 nameIndex = rd8(rooms + in * 0x30 + 3);
    const std::string word = roomWord(nameIndex);
    log("[tour] room %u result: in room %u (%s)%s, %zu things in Go to, %d lines said%s%s", sRoom, in, word.empty() ? "hallway" : word.c_str(),
        in == sRoom ? "" : ", NOT THE ROOM", view.things.size(), saidCount() - sSaidAt, bosses.empty() ? "" : ", bosses: ", bosses.c_str());
    sPlaced = false;
    sRoom++;
}

void auditRooms() {
    static const bool sOn = std::getenv("LM_ACCESS_NAV_AUDIT") != nullptr;
    static u32 sDone = ~0u;
    if (!sOn || rd32(kCurMap) == sDone) return;
    sDone = rd32(kCurMap);
    const u32 map = rd32(kMapTable + 4 * sDone);
    const u32 doors = gu::inMem1(map) ? rd32(map + kMapDoors) : 0;
    std::vector<nav::AuditRoom> rooms;
    for (u32 room = 0; room < kAuditRooms; room++) {
        float box[4];
        if (!roomBox(room, box)) continue;
        nav::AuditRoom r{room, box[0], box[1], box[2], box[3], {}};
        for (u32 i = 0; gu::inMem1(doors) && i < kDoorMax; i++) {
            const u32 d = doors + i * kDoorSize;
            if (rd8(d) == 0) break;
            const u32 a = rd8(d + kDoorRoomA), b = rd8(d + kDoorRoomB);
            if (a == room || b == room) r.doors.push_back({float(s32(rd32(d + kDoorX))), float(s32(rd32(d + kDoorY))), float(s32(rd32(d + kDoorZ))), a == room ? b : a});
        }
        rooms.push_back(std::move(r));
    }
    nav::audit(int(sDone), std::move(rooms));
}

// Test aid LM_ACCESS_DOOR_DUMP=<frames>: every that many frames, logs each door record with its lock
// state and whether Luigi holds its key (doorLock).
void dumpDoors() {
    static const int sEvery = std::getenv("LM_ACCESS_DOOR_DUMP") ? std::atoi(std::getenv("LM_ACCESS_DOOR_DUMP")) : 0;
    static int sCount = 0;
    if (sEvery <= 0 || ++sCount % sEvery != 0) return;
    const u32 map = rd32(kMapTable + 4 * rd32(kCurMap));
    const u32 doors = gu::inMem1(map) ? rd32(map + kMapDoors) : 0;
    for (u32 i = 0; gu::inMem1(doors) && i < kDoorMax; i++) {
        const u32 d = doors + i * kDoorSize;
        if (rd8(d) == 0) break;
        const DoorLock lock = doorLock(rd8(d + kDoorId));
        std::printf("[doors] record %u door %u: rooms %u (%s) and %u (%s) at %d,%d,%d, state %08X, key %d%s\n", i, rd8(d + kDoorId), rd8(d + kDoorRoomA),
                    doorName(rd8(d + kDoorRoomA)).c_str(), rd8(d + kDoorRoomB), doorName(rd8(d + kDoorRoomB)).c_str(), s32(rd32(d + kDoorX)), s32(rd32(d + kDoorY)),
                    s32(rd32(d + kDoorZ)), lock.state, lock.key, lock.held ? ", held" : "");
    }
    std::string pairs;  // what a key unlocks: two door numbers per key (fn_8001B0C8)
    for (u32 k = 0; k < 80; k++) pairs += std::to_string(k) + ":" + std::to_string(rd8(0x803A47B0 + k * 2)) + "/" + std::to_string(rd8(0x803A47B0 + k * 2 + 1)) + " ";
    std::printf("[doors] key pairs %s\n", pairs.c_str());
    std::string saved;  // the saved lock bits by key (fn_80037E40 sets, fn_80037E7C clears)
    for (u32 k = 0; k < 80; k++)
        if (rd32(0x803CDEB0 + (k >> 5) * 4) & (0x80000000u >> (k & 31))) saved += std::to_string(k) + " ";
    std::printf("[doors] saved locks %s\n", saved.c_str());
    std::string bits;
    for (u32 r = 0; r < kAuditRooms; r++) bits += std::to_string(r) + ":" + std::to_string(rd16(kMapRoomBits + r * 2)) + " ";
    std::printf("[doors] map words %s\n", bits.c_str());
    std::fflush(stdout);
}

// Guest memory for one sound: the game reads the position while it plays and keeps its handle.
// A channel's pulses play on its own stream, so an item and a door can sound together.
struct Channel {
    int wait = 0;
    SDL_AudioStream* stream = nullptr;
};
Channel sItem, sDoor, sGhost, sBanana, sToad, sThrown, sNotice, sNpc, sCombat, sBoss, sBoo, sMedal, sSpirit, sHorse, sPlatform, sMario;
Channel& platformChannel() { return sPlatform; }
u32 sPlayed = 0;
std::mutex sNoticeM;  // the queue is filled from the input thread too (candles)
std::vector<Kind> sNoticeWaiting;
std::atomic<bool> sSwallowPress{false};
std::atomic<u64> sHookedAt{0};  // when the vacuum last hooked a ghost (message 9), 0 once let go

constexpr int kToneRate = 48000;
constexpr int kEarDelay = 31;  // samples at kToneRate: 0.65 ms, the most a sound reaches one ear before the other

// Recorded cues, in place of tones (tools/access/make_sounds.py, Kenney's CC0 sounds): a creaking
// door for doors, the same creak slowed for Chauncey's rocking horses, a bouncing ball for thrown
// objects. Mono at kToneRate.
#include "recomp/access_sounds.inc"
struct Sample {
    const std::int16_t* data;
    size_t frames;
};
Sample sampleFor(Kind k) {
    switch (k) {
    case Kind::Door: return {kDoorKick, std::size(kDoorKick)};
    case Kind::Horse: return {kHorseCreak, std::size(kHorseCreak)};
    case Kind::Chest: return {kChestLatch, std::size(kChestLatch)};
    case Kind::Heart: return {kHeartBong, std::size(kHeartBong)};
    case Kind::Treasure: return {kTreasureChips, std::size(kTreasureChips)};
    case Kind::Ghost: return {kGhostWobble, std::size(kGhostWobble)};
    case Kind::GhostAimed: return {kGhostAimedRise, std::size(kGhostAimedRise)};
    case Kind::Banana: return {kBananaBuzz, std::size(kBananaBuzz)};
    case Kind::Toad: return {kToadChime, std::size(kToadChime)};
    case Kind::Npc: return {kNpcQuestion, std::size(kNpcQuestion)};
    case Kind::Boss: return {kBossBell, std::size(kBossBell)};
    case Kind::Boo: return {kBooShimmer, std::size(kBooShimmer)};
    case Kind::Spirit: return {kSpiritRise, std::size(kSpiritRise)};
    case Kind::Medal: return {kMedalTone, std::size(kMedalTone)};
    case Kind::MarioItem: return {kMarioPowerUp, std::size(kMarioPowerUp)};
    case Kind::Candle: return {kCandleFlame, std::size(kCandleFlame)};
    case Kind::GhostLit: return {kGhostLitZap, std::size(kGhostLitZap)};
    case Kind::GhostHooked: return {kGhostHookedZip, std::size(kGhostHookedZip)};
    case Kind::Holding: return {kHoldingSelect, std::size(kHoldingSelect)};
    case Kind::CanThrow: return {kCanThrowPluck, std::size(kCanThrowPluck)};
    case Kind::GhostHeart: return {kGhostHeartGlass, std::size(kGhostHeartGlass)};
    case Kind::SceneStart: return {kSceneStartOpen, std::size(kSceneStartOpen)};
    case Kind::SceneEnd: return {kSceneEndClose, std::size(kSceneEndClose)};
    case Kind::DialogueEnd: return {kDialogueEndPluck, std::size(kDialogueEndPluck)};
    case Kind::Thrown: return {kBallBounce, std::size(kBallBounce)};
    case Kind::Key: return {kKeyTink, std::size(kKeyTink)};
    case Kind::Money: return {kCoinTink, std::size(kCoinTink)};
    case Kind::PlatformStep: return {kPlatformStep, std::size(kPlatformStep)};
    case Kind::PlatformRide: return {kPlatformRide, std::size(kPlatformRide)};
    default: return {nullptr, 0};
    }
}

// One tone per kind: frequency, a second tone that follows it (0 none) and the length in ms.
struct Tone {
    float freq, second;
    int ms;
};
Tone toneFor(Kind k) {
    switch (k) {
    case Kind::Chest: return {523.0f, 784.0f, 150};
    case Kind::Key: return {1568.0f, 2093.0f, 110};
    case Kind::Heart: return {392.0f, 330.0f, 170};
    case Kind::Treasure: return {1319.0f, 0.0f, 90};
    case Kind::Money: return {988.0f, 0.0f, 60};
    case Kind::Ghost: return {311.0f, 233.0f, 110};
    case Kind::GhostAimed: return {622.0f, 932.0f, 110};  // bright and rising: the light is on it
    case Kind::Banana: return {1480.0f, 1397.0f, 90};  // a clash: something to avoid
    case Kind::Toad: return {659.0f, 988.0f, 140};
    case Kind::Thrown: return {466.0f, 932.0f, 80};
    case Kind::Npc: return {554.0f, 415.0f, 170};
    case Kind::GhostLit: return {880.0f, 1175.0f, 90};
    case Kind::GhostHooked: return {294.0f, 587.0f, 180};
    case Kind::Boss: return {147.0f, 220.0f, 170};
    case Kind::Holding: return {1047.0f, 1319.0f, 90};
    case Kind::CanThrow: return {1760.0f, 2349.0f, 70};
    case Kind::GhostHeart: return {1175.0f, 1568.0f, 130};
    case Kind::Boo: return {740.0f, 831.0f, 120};
    case Kind::Medal: return {988.0f, 1480.0f, 170};
    case Kind::MarioItem: return {784.0f, 1568.0f, 240};  // an octave jump
    case Kind::Spirit: return {622.0f, 466.0f, 140};
    case Kind::Candle: return {587.0f, 880.0f, 200};
    case Kind::Horse: return {131.0f, 165.0f, 220};
    case Kind::SceneStart: return {220.0f, 330.0f, 260};
    case Kind::SceneEnd: return {330.0f, 220.0f, 260};
    case Kind::DialogueEnd: return {587.0f, 0.0f, 120};
    default: return {196.0f, 0.0f, 110};  // door
    }
}

// Where a sound sits: binaural.h (3-D on headphones since 2026-12-01; before, left and right only).

// pan: -1 left to 1 right, in front (ears). pitch scales the tone. False while the last tone still plays.
bool playTone(Channel& ch, Kind kind, float pan, float pitch) { return playTone(ch, kind, binaural::fromPan(pan), pitch); }

// The same from any direction round Luigi, in 3-D on headphones (binaural.h, 2026-12-01).
bool playTone(Channel& ch, Kind kind, const binaural::Dir& dir, float pitch) {
    if (!ch.stream) {
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kToneRate};
        ch.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!ch.stream) return true;
        SDL_ResumeAudioStreamDevice(ch.stream);
    }
    if (SDL_GetAudioStreamQueued(ch.stream) > 1024) return false;  // the resampler keeps a small tail
    if (cuesMuted()) return true;  // both shoulder buttons: as if played, so the beats keep time
    const auto& a = port::settings().accessibility;
    const int level = int(kind) < int(std::size(a.cueLevel)) ? std::clamp(a.cueLevel[int(kind)], 0, 200) : 100;
    const float volume = 0.3f * port::settings().audio.masterVolume * float(a.cueVolume) / 100.0f * float(level) / 100.0f;
    if (volume <= 0.0f) return true;
    std::vector<float> mono;
    // A recording plays faster for higher and slower for lower, as the tones shift their pitch.
    if (const Sample smp = sampleFor(kind); smp.data) {
        const size_t frames = size_t(float(smp.frames - 1) / pitch);
        mono.resize(frames);
        const float gain = volume * 1.6f / 32768.0f;  // a recording's energy is spread: lift it to the tones' level
        for (size_t i = 0; i < frames; i++) {
            const float at = float(i) * pitch;
            const size_t j = size_t(at);
            const float f = at - float(j);
            mono[i] = (float(smp.data[j]) * (1.0f - f) + float(smp.data[std::min(j + 1, smp.frames - 1)]) * f) * gain;
        }
    } else {
        const Tone tone = toneFor(kind);
        const int frames = kToneRate * tone.ms / 1000;
        mono.resize(size_t(frames));
        float phase = 0.0f;
        for (int i = 0; i < frames; i++) {
            const float t = float(i) / float(frames);
            const float freq = (tone.second > 0.0f && t >= 0.5f ? tone.second : tone.freq) * pitch;
            phase += 6.2831853f * freq / float(kToneRate);
            const float envelope = std::min(t * 20.0f, 1.0f) * (1.0f - t);
            mono[size_t(i)] = std::sin(phase) * envelope * volume;
        }
    }
    std::vector<float> out;
    binaural::render(mono.data(), mono.size(), dir, 1.0f, out);
    SDL_PutAudioStreamData(ch.stream, out.data(), int(out.size() * sizeof(float)));
    sPlayed++;
    return true;
}
bool cueOn(Kind k) {
    const auto& a = port::settings().accessibility;
    switch (k) {
    case Kind::Chest: return a.cueChest;
    case Kind::Key: return a.cueKey;
    case Kind::Heart: return a.cueHeart;
    case Kind::Treasure: return a.cueTreasure;
    case Kind::Money: return a.cueMoney;
    case Kind::Door: return a.cueDoor;
    case Kind::Ghost: return a.cueGhost;
    case Kind::GhostAimed: return a.cueGhostAimed;
    case Kind::Banana: return a.cueBanana;
    case Kind::Toad: return a.cueToad;
    case Kind::Thrown: return a.cueThrown;
    case Kind::Npc: return a.cueNpc;
    case Kind::GhostLit: return a.cueGhostLit;
    case Kind::GhostHooked: return a.cueGhostHooked;
    case Kind::Boss: return a.cueBoss;
    case Kind::Holding: return a.cueHolding;
    case Kind::CanThrow: return a.cueCanThrow;
    case Kind::GhostHeart: return a.cueGhostHeart;
    case Kind::Boo: return a.cueBoo;
    case Kind::Medal: return a.cueMedal;
    case Kind::MarioItem: return a.cueMarioItem;
    case Kind::Spirit: return a.cueSpirit;
    case Kind::Horse: return a.cueHorse;
    case Kind::PlatformStep:
    case Kind::PlatformRide: return a.cuePlatform;
    case Kind::Candle: return a.cueCandle;
    case Kind::SceneStart: return a.cueSceneStart;
    case Kind::SceneEnd: return a.cueSceneEnd;
    case Kind::DialogueEnd: return a.cueDialogueEnd;
    }
    return true;
}

// What the vacuum is locked on to: it stays quiet until let go. What was thrown, for a few moments.
u32 sHeldId = 0, sShotId = 0;
std::chrono::steady_clock::time_point sShotAt{};

// Easier boss hits: an object just thrown, once near the boss, goes straight to it. The game's own
// collision then does the rest, so a hit counts as any other. The boss's height no longer matters.
// The boss the lock works on, nearest first; kept for the moment a throw leaves the nozzle.
Vec sLockBoss{};
bool sLockBossSet = false;

void steerShot(const Target* boss, const std::vector<Target>& targets) {
    if (sShotId == 0) return;
    if (!port::settings().accessibility.easierBossHits || std::chrono::steady_clock::now() - sShotAt > std::chrono::milliseconds(kShotMs)) {
        sShotId = 0;
        return;
    }
    if (!boss) return;
    // The shot by its actor: a thrown meteor drops out of the room's list (the scan's height limit), and
    // was steered for one read only.
    bool listed = false;
    for (const Target& t : targets) listed |= t.id == sShotId;
    if (!listed && (!gu::inMem1(sShotId) || boss->type != kTypeMeteor)) return;
    const Vec at = rdVec(sShotId + kActPos);
    const float dx = boss->pos.x - at.x, dy = boss->pos.y - at.y, dz = boss->pos.z - at.z;
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (d > (port::settings().accessibility.bossLock ? kLockShotReach : kShotReach) || d < 1.0f) return;
    const float step = std::min(boss->type == kTypeMeteor ? kMoonShotStep : kShotStep, d) / d;
    wr32(sShotId + kActPos, std::bit_cast<u32>(at.x + dx * step));
    wr32(sShotId + kActPos + 4, std::bit_cast<u32>(at.y + dy * step));
    wr32(sShotId + kActPos + 8, std::bit_cast<u32>(at.z + dz * step));
    static u32 sLogged = 0, sReads = 0;
    sReads++;
    if (sLogged != sShotId || (boss->type == kTypeMeteor && sReads % 10 == 0)) {
        sLogged = sShotId;
        log("[access] steering a shot at the %s, %.0f away", boss->type == kTypeMeteor ? "moon" : "boss", d);
    }
}

// Keeps the vacuum running for the player. No value in the game says a ball is held, so this does not
// ask: pressing the right trigger with a thrown object in reach locks the vacuum on, until the left
// trigger. The game lets the right trigger win over the left, so it must let go at once for the throw.
void holdObject(u32 luigi, const Vec& l, const Target* boss, const std::vector<Target>& targets, bool noLock, u16& button, u8& triggerLeft, u8& triggerRight) {
    const auto& a = port::settings().accessibility;
    static bool sLocked = false;
    static int sAway = 0, sPulse = 0;
    static u32 sType = 0;
    const u32 nozzle = rd32(luigi + kNozzle);
    if (!a.holdObjects || !gu::inMem1(nozzle)) {
        sLocked = false;
        sHeldId = 0;
        return;
    }
    const Vec n = rdVec(nozzle + kActPos);
    float nearest = 1e30f;
    u32 type = 0, id = 0;
    for (const Target& t : targets) {
        if (t.kind != Kind::Thrown || t.type == 66 || t.type == 67) continue;  // horses cannot be held
        const float d = std::sqrt((t.pos.x - n.x) * (t.pos.x - n.x) + (t.pos.y - n.y) * (t.pos.y - n.y) + (t.pos.z - n.z) * (t.pos.z - n.z));
        if (d < nearest) {
            nearest = d;
            type = t.type;
            id = t.id;
        }
    }
    const bool right = (button & PAD_TRIGGER_R) != 0 || triggerRight > kTriggerPressed;
    const bool left = (button & PAD_TRIGGER_L) != 0 || triggerLeft > kTriggerPressed;
    static const bool sLog = std::getenv("LM_ACCESS_WORLD_LOG") != nullptr;
    if (!sLocked) {
        if (!right || nearest > kLockReach || left) return;
        if (noLock) return;
        sLocked = true;
        sAway = 0;
        sType = type;
        sHeldId = id;
        if (a.cueHolding) playTone(sCombat, Kind::Holding, 0.0f, 1.0f);
        if (!boss) say(std::string(thrownWord(type)) + " in reach. Vacuum locked on. Left trigger throws.");
        log("[access] vacuum locked on, %s at %.0f (actor %08X)", thrownWord(type), nearest, id);
    }
    if (left) {
        sLocked = false;
        if (rd32(luigi + 0x10EC) != 0) {  // only what is truly on the nozzle counts as a shot
            sShotId = sHeldId;
            sShotAt = std::chrono::steady_clock::now();
        }
        sHeldId = 0;
        button &= u16(~PAD_TRIGGER_R);
        triggerRight = 0;
        if (sLog) std::printf("[world] vacuum let go for the throw\n");
        return;
    }
    // What it had is gone, or was thrown some other way. While the game shows something on the
    // nozzle it is held, wherever the scan places it: aimed up at a boss, a ball can sit above the
    // height the scan counts, and the lock used to let go of it there.
    const bool onNozzle = rd32(luigi + 0x10EC) != 0 || rd32(luigi + 0x10F0) != 0 || rd32(luigi + 0x10F4) != 0 || rd32(luigi + 0x10F8) != 0;
    sAway = nearest > kLockReach && !onNozzle ? sAway + 1 : 0;
    if (sAway > kLockLost) {
        sLocked = false;
        sHeldId = 0;
        say("Vacuum released");
        return;
    }
    button |= PAD_TRIGGER_R;
    triggerRight = 255;
    // Ready to throw: the boss is ahead, about as near as a shot needs.
    if (!boss || !a.cueCanThrow) return;
    // The nozzle, not Luigi's body: it is what the throw follows.
    const float fx = rdf(luigi + kNozzleDir), fz = rdf(luigi + kNozzleDir + 8), facing = std::hypot(fx, fz);
    const float dx = boss->pos.x - l.x, dz = boss->pos.z - l.z, dist = std::max(std::hypot(dx, dz), 1.0f);
    if (facing < 1e-3f || (fx * dx + fz * dz) / (facing * dist) < kThrowCosine || (dist > kThrowReach && !a.bossLock)) return;
    if (sPulse > 0) {
        sPulse--;
        return;
    }
    sPulse = 8;
    playTone(sCombat, Kind::CanThrow, 0.0f, 1.0f);
}

// Luigi can stop 113 from a chest's centre and 95 from a door's: they are solid.
constexpr float kThrownReach = 130.0f;  // the vacuum reaches this far
constexpr float kDoorPress = 105.0f, kChestPress = 125.0f, kToadPress = 110.0f;
constexpr float kSolidReach = 140.0f;  // silent from here: Luigi has arrived
constexpr int kMaxAutoPresses = 3;  // per object: an opened chest stays where it is
bool solid(Kind k) { return k == Kind::Chest || k == Kind::Door || k == Kind::Toad || k == Kind::Npc; }
std::map<u32, int> sAutoPresses;

// Objects Luigi got to: silent while he stays near them. A chest stays silent until he changes room,
// since an opened chest stays where it is and nothing in it shows it open. Anything else sounds again
// once he walks kRearm away: the user found doors and items he had only passed silent for the rest of
// the visit, until he left the room and came back.
std::set<u32> sReached;
bool sLuggsWaitersSeen = false;  // Mr. Luggs' waiters have shown in this visit (his fight's speech)
bool sLuggsAngry = false;  // he has been angry (fireballs) in this visit
std::atomic<u64> sLuggsSeenAt{0};
// His food's strategy (fn_8014BFB0's object, noted each frame it runs) and when it last ran: +0x1E0 the
// servings left before he gets angry (3, counted down as the vacuum drains each; waiters who reach him
// with more food set it back to 3), +0x1C8 drained of this serving.
std::atomic<u32> sLuggsFood{0};
std::atomic<u64> sLuggsFoodAt{0};
// Servings left on his plate, or -1 when his food's strategy has not run this last second.
int luggsServings() {
    const u32 s = sLuggsFood.load();
    if (!gu::inMem1(s) || SDL_GetTicks() - sLuggsFoodAt.load() > 1000) return -1;
    return s32(rd32(s + 0x1E0));
}  // SDL ticks when Mr. Luggs was last seen in Luigi's room, uncleared (his fireballs)
constexpr float kRearm = 300.0f;
u32 sLastRoom = ~0u;
bool sAHeld = false;  // the player's A, before a walk adds its own presses

bool playFor(Channel& ch, const Target& t, const Vec& luigi) {
    // The camera's right axis (first row of its view matrix) and forward on the floor.
    const Vec right{rdf(kCamera + kCamViewMtx), rdf(kCamera + kCamViewMtx + 4), rdf(kCamera + kCamViewMtx + 8)};
    const float dx = t.pos.x - luigi.x, dz = t.pos.z - luigi.z;
    const float side = dx * right.x + dz * right.z;
    const float ahead = dx * right.z - dz * right.x;  // stick up is forward
    const float dist = std::max(std::hypot(dx, dz), 1.0f);
    // Three pitches: level for straight left or right, higher for up and its diagonals, lower for down.
    const float pitch = ahead > dist * kLevelBand ? kPitchUp : ahead < -dist * kLevelBand ? kPitchDown : 1.0f;
    // Left and right by the true angle off the line ahead, the same for an object behind as in front
    // (the pitch says which): it used to be the sine times 1.4, full left or right from 45 degrees on,
    // which put everything at the sides in one place.
    // In 3-D (2026-12-01): behind is now heard behind, and up and down as height; the pitch stays, as
    // the user learned it.
    return playTone(ch, t.kind, binaural::fromOffset(side, ahead, t.pos.y - luigi.y), pitch);
}

void pulse(Channel& ch, const Target* t, const Vec& luigi, int fastest, int slowest) {
    if (!t) {
        ch.wait = 0;
        return;
    }
    const int wait = std::clamp(int(flatDistance(t->pos, luigi) / 25.0f), fastest, slowest);
    ch.wait = std::min(ch.wait, wait);  // something rushing closer must not wait out a slow beat
    if (ch.wait > 0) {
        ch.wait--;
        return;
    }
    if (!playFor(ch, *t, luigi)) return;  // try again on the next read, or close sounds slower than far
    ch.wait = wait;
}

// A short A press, then a pause, so the game sees separate presses.
void pressA(u16& button, u32 id) {
    static int sTimer = 0;
    if (sTimer == 0) {
        if (sAutoPresses[id] >= kMaxAutoPresses) return;
        sAutoPresses[id]++;
        sTimer = 24;
    }
    if (sTimer-- > 20) button |= PAD_BUTTON_A;
}

}  // namespace

void swallowPadPress() { sSwallowPress = true; }

// The gallery's portraits, in plaque order, matched to the pictures in /Nakamura/up/obaNNgp1.mdl. The
// titles are the English game's. The descriptions are of those pictures.
namespace {
constexpr u32 kPlaqueGhost = 0x80389A74;  // + plaque * 4: the ghost's number in the record below
constexpr u32 kPortraitGrades = 0x803CFA84;  // two bits per ghost, as fn_800555EC reads them: 0 not caught
constexpr const char* kFrames[] = {"", "Bronze frame", "Silver frame", "Gold frame"};
constexpr struct {
    const char* name;
    const char* title;
    const char* picture;
} kPortraits[] = {
    {"Neville", "the Bookish Father", "A gaunt blue-grey man with a tall orange quiff and a big orange moustache, mouth open, in a blue patterned robe, against purple."},
    {"Lydia", "the Mirror-Gazing Mother", "A blue-skinned woman with short curly blonde hair and a red robe, combing her hair, against dark gold."},
    {"Nana", "the Scarf-Knitting Granny", "A stooped old woman with her hair in a round bun, a bell-shaped figure, all in brown like an old photograph."},
    {"Chauncey", "the Spoiled Baby", "A huge round blue baby with a green tuft of hair and a blue ring at his mouth, crawling over a green and yellow blanket."},
    {"Melody Pianissima", "the Beautiful Pianist", "A slim pale woman with long blonde hair and a dark red gown, her hands raised as if over the keys, against cream."},
    {"Miss Petunia", "the Bathing Beauty", "A very large round pink woman speckled with foam and flowers, against speckled red and white."},
    {"Madame Clairvoya", "the Freaky Fortune-Teller", "A woman in a purple turban with a veil over her lower face and gold earrings, in a red robe, against yellow fading to black."},
    {"Shivers", "the Wandering Butler", "A thin grey butler with a bald head in a black tailcoat, holding up a lit candle, against purple fading to black."},
    {"Sue Pea", "the Dozing Girl", "A girl with long black and yellow striped pigtails and green eyes, shown upside down in bold flat colours, against purple."},
    {"The Floating Whirlindas", "the Dancing Couple", "A tall man in a red jacket holding a woman with curly yellow hair in a sparkling green gown, in vivid unreal colours, against purple and orange."},
    {"Mr. Luggs", "the Glutton", "An enormous round purple-faced man with thick lips and a white bib over a red robe, a knife and fork raised, against dark yellow."},
    {"Jarvis", "the Jar Collector", "A bright pink ghost with a small worried face, rising like smoke out of a little white jar, against dark purple cloud."},
    {"Spooky", "the Hungry Guard Dog", "A fat lilac bulldog with a huge open red mouth and white fangs, against green fading to black."},
    {"Henry and Orville", "the Twin Brothers", "Two identical blond boys with ghostly tails, in purple and red waistcoats, side by side, against green fading to purple."},
    {"Clockwork Soldiers", "the Toy Platoon", "Three wooden toy soldiers in tall black hats and bright jackets, standing in a row, against dark blue."},
    {"Biff Atlas", "the Bodybuilder", "A muscular blond man in a red vest, gold belt and purple trousers, thrusting a fist forward, against green."},
    {"Slim Bankshot", "the Lonely Poolshark", "A thin pale man in a purple cap and black waistcoat, leaning forward along a pool cue, against orange."},
    {"Sir Weston", "the Chilly Climber", "A climber in a brown fur-trimmed coat with a red pack, leaning into a blizzard, half lost in grey and white snow."},
    {"Bogmire", "the Cemetery Shadow", "A tall pointed purple shadow with yellow eyes and a screaming mouth, melting into a pool at its base, against dark blue."},
    {"Uncle Grimmly", "Hermit of the Darkness", "A bald long-faced old man with pale eyes, in a brown suit and purple tie with a red flower, against gold fading to black."},
    {"Vincent Van Gore", "the Starving Artist", "A thin blue painter with a red beret and green jacket, holding up a brush and palette, against blue."},
    {"Boolossus", "the Jumbo Ghost", "A vast white Boo seen from the side, eyes closed and long red tongue hanging out, against dark blue."},
    {"King Boo and Bowser", "the Dastardly Duo", "Bowser, red-haired and spike-collared, reaching forward with flames behind him, and King Boo in his crown floating over his shoulder."},
};

int portraitGrade(int plaque) {
    const int ghost = s32(rd32(kPlaqueGhost + u32(plaque) * 4)) - 1;
    if (ghost < 0 || ghost >= 23) return 0;
    return (rd8(kPortraitGrades + u32(ghost / 4)) >> (ghost % 4 * 2)) & 3;
}
}  // namespace

// The list screen (fn_8005232C, object at r13+0x6E0): +1 what shows, 0 the Item page, 1 the Ghost page,
// 2 a ghost's profile, +2 the cursor on the Ghost page, +0 nonzero opens every tile. Tiles in order:
// the game's table at 0x8033804C holds each one's actor type, and a bit by type in the bytes at
// [Luigi +0x86C] +4 says it was caught. These are the plaques of the same ghosts. King Boo has no tile.
constexpr struct {
    u32 type;
    int plaque;
} kTiles[] = {{46, 1}, {47, 2}, {64, 4}, {210, 10}, {14, 8}, {38, 5}, {186, 7}, {44, 11}, {120, 13}, {213, 19}, {54, 16}, {45, 6}, {48, 3}, {55, 17}, {49, 14}, {220, 22}, {37, 12}, {173, 9}, {53, 21}, {187, 20}, {57, 15}, {217, 18}};

namespace {
bool tileCaught(u32 screen, u32 type) {
    if (rd8(screen) != 0) return true;
    const u32 luigi = rd32(kActorSlots);
    const u32 record = gu::inMem1(luigi) ? rd32(luigi + 0x86C) : 0;
    const u32 bits = gu::inMem1(record) ? rd32(record + 4) : 0;
    return gu::inMem1(bits) && ((rd8(bits + type / 8) >> (type % 8)) & 1) != 0;
}

std::string treasureList() {
    static const char* const kTreasure[] = {"coins", "bills", "gold bars", "sapphires", "emeralds", "rubies", "diamonds", "pink diamonds", "gold diamonds", "small pearls", "medium pearls", "large pearls"};
    const u32 luigi = rd32(kActorSlots);
    if (!gu::inMem1(luigi)) return "";
    std::string out;
    for (u32 i = 0; i < std::size(kTreasure); i++) {
        const s32 n = s32(rd32(luigi + 0x12F4 + i * 4));
        if (n > 0) out += (out.empty() ? "" : ", ") + std::to_string(n) + " " + kTreasure[i];
    }
    return out.empty() ? "No treasure yet." : out + ".";
}
}  // namespace

void listScreen(u32 screen) {
    if (!active() || port::usCodeFeature() != port::Avail::Yes || !gu::inMem1(screen)) return;
    static u64 sLast = 0;
    static int sShown = -1, sCursor = -1;
    const u64 now = SDL_GetTicks();
    const bool fresh = now - sLast > 500;
    sLast = now;
    const int shown = rd8(screen + 1), cursor = rd8(screen + 2);
    if (!fresh && shown == sShown && cursor == sCursor) return;
    const bool newPage = fresh || shown != sShown;
    sShown = shown;
    sCursor = cursor;
    const std::string open = fresh ? "Game Boy Horror list. The left stick moves, A checks, B or Z goes back. " : "";
    if (shown == 0) {
        say(open + "Items. " + treasureList() + " Right for ghosts.");
    } else if ((shown == 1 || shown == 2) && cursor < int(std::size(kTiles))) {
        const auto& tile = kTiles[size_t(cursor)];
        const auto& p = kPortraits[size_t(tile.plaque - 1)];
        const bool caught = tileCaught(screen, tile.type);
        const std::string where = std::to_string(cursor + 1) + " of " + std::to_string(std::size(kTiles));
        if (shown == 2) say(std::string(p.name) + ", " + p.title + ". " + p.picture);
        else say(open + (newPage ? "Ghosts. " : "") + (caught ? std::string(p.name) + ", caught, " : std::string("Not caught yet, ")) + where);
    }
    log("[access] list screen: shows %d, cursor %d", shown, cursor);
}

std::string plaqueName(int plaque) {
    if (plaque < 1 || plaque > int(std::size(kPortraits)) || port::usCodeFeature() != port::Avail::Yes) return "Portrait";
    return portraitGrade(plaque) ? kPortraits[plaque - 1].name : "Blank canvas";
}

void galleryPlaque(int plaque) {
    if (!active() || plaque < 1 || plaque > int(std::size(kPortraits)) || port::usCodeFeature() != port::Avail::Yes) return;
    const int grade = portraitGrade(plaque);
    const auto& p = kPortraits[plaque - 1];
    log("[access] plaque %d, grade %d", plaque, grade);
    say(grade ? std::string(p.name) + ", " + p.title + ". " + kFrames[grade] + ". " + p.picture : std::string("A blank canvas. This ghost is not caught yet."));
}

// fn_800B9680's callers, USA: each kind of damage that is not a hit. The floor is named in
// docs/HIDDEN_MANSION.md. The 15 point one matches Bowser's inhale in the guides.
bool damageCancelled(u32 lr, u32 callerLr) {
    if (!active() || port::usCodeFeature() != port::Avail::Yes || lr != 0x800B96A8u) return false;
    const auto& a = port::settings().accessibility;
    const auto in = [&](u32 fn, u32 size) { return callerLr >= fn && callerLr < fn + size; };
    if (std::getenv("LM_ACCESS_WORLD_LOG")) std::printf("[world] damage called from %08X\n", callerLr);
    const bool cancel = in(0x800B41E0u, 0x5D0) ? a.noFloorDamage
                      : in(0x800B47B0u, 0x4F8) || in(0x800B4F2Cu, 0x1E4) ? a.noLingeringDamage
                      : in(0x800B5110u, 0x214) ? a.noGhostDamage : false;
    if (cancel) log("[access] damage from %08X cancelled", callerLr);
    return cancel;
}

void noteLuggsFood(u32 strategy) {
    sLuggsFood = strategy;
    sLuggsFoodAt = SDL_GetTicks();
}

bool isFightType(u32 type) { return isBoss(type) || isPortraitGhost(type) || (type >= 170 && type <= 172); }

void yarnSpilled() {
    static u64 sAt = 0;  // the three balls spill together: one line
    if (!active() || SDL_GetTicks() - sAt < 5000) return;
    sAt = SDL_GetTicks();
    log("[access] Nana's yarn spilled");
    if (port::settings().accessibility.roomHints) say("The yarn spilled onto the floor. Yarn balls are under Thrown in Go to: hold the right trigger near one to pull it in, then the left trigger throws it at Nana.", false);
}

bool keepCandleLit(u32 flame) {
    if (!active() || port::usCodeFeature() != port::Avail::Yes || !port::settings().accessibility.candlesStayLit || !gu::inMem1(flame)) return false;
    const u32 room = rd32(flame + 0x20) >> 24, rooms = rd32(kRoomTable);
    const u32 nameIndex = gu::inMem1(rooms) ? rd8(rooms + room * 0x30 + 3) : ~0u;
    return nameIndex != kParlor;
}

HitOutcome hitOutcome(u32 hit) {
    if (!active() || port::usCodeFeature() != port::Avail::Yes || !gu::inMem1(hit)) return HitOutcome::Normal;
    const s32 id = s32(rd32(hit + 0x14));
    // Bogmire's shadows, and it seems Bowser's flames and spiked balls, name no attacker.
    if (id < 0 && (rd32(kCurMap) == kBowserMap || rd32(kCurMap) == kBogmireMap) && port::settings().accessibility.noThrownDamage) {
        static u32 sCount = 0;
        if (sCount++ % 200 == 0) log("[access] hit from a boss arena, damage %d, cancelled, %u so far", s32(rd32(hit + 0x18)), sCount);
        return HitOutcome::Miss;
    }
    // Mr. Luggs' fireballs name no attacker either. Cancelled as a miss, he spat again at once and never
    // tired: 224 cancelled hits in one test, his states 3 and 5 in turn for ten minutes (2026-12-02).
    // A boss's attack, so under "No damage from ghosts and bosses", and absorbed: he is told it landed,
    // Luigi takes no damage and has no reaction.
    if (id < 0 && rd32(kCurMap) == kMansionMap && SDL_GetTicks() - sLuggsSeenAt.load() < 2000 && port::settings().accessibility.noGhostDamage) {
        static u32 sCount = 0;
        if (sCount++ % 50 == 0) log("[access] Mr. Luggs' fireball, damage %d, absorbed, %u so far", s32(rd32(hit + 0x18)), sCount);
        return HitOutcome::Landed;
    }
    const u32 attacker = id >= 0 && u32(id) < kActorSlotCount ? rd32(kActorSlots + 4 * u32(id)) : 0;
    const u32 type = gu::inMem1(attacker) ? rd32(attacker + kActType) : ~0u;
    const auto& a = port::settings().accessibility;
    // + the Kitchen's flying dishes (ifly 147) and pots (inabe 148), the Tea Room's flying saucers
    // (oufo1/oufo2 140/141, seen hitting for 5), and the other flying objects with the same type
    // flags: okami1 (139, paper), ikuma1 (129, toy bear), piero1/piero2 (151/152, clowns).
    // Bogmire's shadows are ghosts by flag, and count as thrown (above).
    const bool thrown = isThrown(type) || type == 147 || type == 148 || type == 140 || type == 141 || type == 139 ||
                        type == 129 || type == 151 || type == 152;
    // A hit that does no damage is never turned into a miss: a cancelled hit returns to the attacker as
    // a miss (Luigi's message 2 answers 0), and an attack that never lands is tried again and again.
    // Nana's (type 48) and her yarn's (170 to 172) hits do 0 damage, kind 3; cancelled, she never went
    // on to the part of her fight where yarn can hit her (the user's play, 2026-11-26). Let through,
    // they knocked Luigi about each time he touched a ball in her room (the user, 2026-12-01). So with
    // the setting on, a harmless hit is absorbed: the attacker is told it landed (1), and Luigi's
    // reaction never runs.
    const bool harmless = s32(rd32(hit + 0x18)) <= 0;
    const bool settingOn = thrown ? a.noThrownDamage : isBoss(type) || isGhost(type) ? a.noGhostDamage : a.noHazardDamage;
    const bool cancel = settingOn && !harmless;
    const bool absorb = settingOn && harmless;
    // In last_run.log: which attacks come from which type, for the bosses not played in testing.
    // A cancelled hit lands again every frame while Luigi stays in contact.
    static s32 sLastType = -2;
    static std::chrono::steady_clock::time_point sLastHit{};
    const auto hitNow = std::chrono::steady_clock::now();
    if (s32(type) != sLastType || hitNow - sLastHit > std::chrono::seconds(2))
        log("[access] hit from type %d, damage %d, kind %d%s", s32(type), s32(rd32(hit + 0x18)), s32(rd32(hit + 0x20)), cancel ? ", cancelled" : absorb ? ", absorbed" : "");
    sLastType = s32(type);
    sLastHit = hitNow;
    return cancel ? HitOutcome::Miss : absorb ? HitOutcome::Landed : HitOutcome::Normal;
}

void playCue(Cue cue) { playTone(sItem, Kind(int(cue)), 0.0f, 1.0f); }

// Two can fall due together, and a channel plays one tone at a time: the later one waits its turn.
void noticeCue(Cue cue) {
    if (!cueOn(Kind(int(cue)))) return;
    std::lock_guard lk(sNoticeM);
    sNoticeWaiting.push_back(Kind(int(cue)));
}

void noticeTick() {
    std::lock_guard lk(sNoticeM);
    if (sNoticeWaiting.empty() || !playTone(sNotice, sNoticeWaiting.front(), 0.0f, 1.0f)) return;
    if (std::getenv("LM_ACCESS_WORLD_LOG")) std::printf("[world] notice cue %d\n", int(sNoticeWaiting.front()));
    sNoticeWaiting.erase(sNoticeWaiting.begin());
}

int ghostsInRoom() { return sGhostsHere; }

std::string bossStatus() {
    std::lock_guard lk(sBossM);
    return sBossLine;
}

// The vacuum hooked a ghost, a Boo or a boss: a buzz (then light ones while it holds, worldFrame),
// the hooked tone, and for a boss "Hooked. Pull away." From message 9, or from the game's pairing
// table (hookedBy) for what gets no message 9, such as Boos.
void hookFeedback(u32 actor) {
    const auto& set = port::settings().accessibility;
    float hookPan = 0.0f;  // the side the ghost is on
    if (const u32 luigi = rd32(kActorSlots); gu::inMem1(actor) && gu::inMem1(luigi)) {
        const Vec g = rdVec(actor + kActPos), me = rdVec(luigi + kActPos);
        hookPan = canePan(g.x - me.x, g.z - me.z) * 0.7f;
    }
    const std::string buzz = !set.hookRumble ? std::string("hook vibration off") : controls::accessHaptics() ? (controls::accessEffect(int(haptics::Effect::Hook), 1.0f, hookPan, 0, 0, 0), std::string("ok as DualSense haptics")) : controls::accessPulse(450);
    sHookedAt = SDL_GetTicks();
    sHookedGhost = actor;
    log("[access] ghost hooked: type %u, vibration %s", gu::inMem1(actor) ? rd32(actor + kActType) : 0u, buzz.c_str());
    if (!set.ghostSounds || !cueOn(Kind::GhostHooked)) return;
    playTone(sCombat, Kind::GhostHooked, 0.0f, 1.0f);
    if (sBossNear && set.bossSpeech) say("Hooked. Pull away.");
}

void ghostMessage(u32 msg, u32 actor) {
    // What a boss is told, so a report from a fight can be read back: 2 and 21 come every frame.
    // 1, 2, 12, 20, 26, 27 and 28 run all the time; the rest mark something happening.
    // 21 also comes every frame: without it, and with a repeat logged at most every 2 seconds, a long
    // fight does not fill last_run.log.
    if (sBossNear && msg != 1 && msg != 2 && msg != 12 && msg != 20 && msg != 21 && msg != 26 && msg != 27 && msg != 28) {
        static u32 sLastMsg = ~0u;
        static u64 sLastAt = 0;
        const u64 at = SDL_GetTicks();
        if (msg != sLastMsg || at - sLastAt > 2000) log("[access] a ghost near the boss got message %u", msg);
        sLastMsg = msg;
        sLastAt = at;
    }
    // The vacuum hooked a ghost or a Boo: a buzz, then light ones while it holds (worldFrame).
    if (msg == 9 && active() && port::usCodeFeature() == port::Avail::Yes) {
        hookFeedback(actor);
        if (std::getenv("LM_ACCESS_WORLD_LOG")) std::printf("[world] ghost message %u\n", msg);
        return;
    }
    // A portrait ghost's light stun: the light touching it while its heart shows (the game's stun length
    // lookup is not called for every one of them, e.g. Slim Bankshot). Once per heart showing.
    if (msg == 2 && active() && sHeartNow && gu::inMem1(actor) && port::usCodeFeature() == port::Avail::Yes) {
        const u32 type = rd32(actor + kActType);
        static std::map<u32, u32> sEpisodeSaid;
        if (isPortraitGhost(type) && sEpisodeSaid[type] != sHeartEpisode) {
            sEpisodeSaid[type] = sHeartEpisode;
            noteLightBind(type);
        }
    }
    if (msg != 2 || !active() || !port::settings().accessibility.ghostSounds || port::usCodeFeature() != port::Avail::Yes) return;
    // The beam message comes every frame the light touches: a repeat at most this often.
    static u64 sLastLit = 0;
    const u64 now = SDL_GetTicks();
    if (msg == 2 && now - sLastLit < 350) return;
    if (msg == 2) sLastLit = now;
    const Kind kind = msg == 2 ? Kind::GhostLit : Kind::GhostHooked;
    if (!cueOn(kind)) return;
    playTone(sCombat, kind, 0.0f, 1.0f);
    if (msg == 9 && sBossNear && port::settings().accessibility.bossSpeech) say("Hooked. Pull away.");
    if (std::getenv("LM_ACCESS_WORLD_LOG")) std::printf("[world] ghost message %u\n", msg);
}

// Stuns from the game's stun length lookup, for every ghost, including those whose heart the scan
// does not see. Repeats of one type within half a second are one stun.
std::mutex sStunM;
std::vector<u32> sStunTypes;
void noteLightBind(u32 type) {
    if (!active()) return;
    // Per type: two ghosts stunned together call it in turn every frame.
    std::lock_guard lk(sStunM);
    static std::map<u32, u64> sLastAt;
    const u64 now = SDL_GetTicks();
    const auto it = sLastAt.find(type);
    const bool repeat = it != sLastAt.end() && now - it->second < 500;
    sLastAt[type] = now;
    if (repeat) return;
    if (sStunTypes.size() < 16) sStunTypes.push_back(type);
}

void keepMoney(u32 grain) {
    if (!active() || !port::settings().accessibility.itemsStay || port::usCodeFeature() != port::Avail::Yes) return;
    const s32 left = s16(rd16(grain + kGrainTimer));
    if (left > 0 && left < kKeepTimer) wr16(grain + kGrainTimer, u32(kKeepTimer));
}

void noteMoney(u32 grain, float x, float y, float z, u32 room) {
    if (!active()) return;
    std::lock_guard lk(sMoneyM);
    if (sMoney.size() < 512 || sMoney.count(grain)) sMoney[grain] = {{x, y, z}, room, SDL_GetTicks()};
}

// With the vacuum on in a boss fight, turns the nozzle for the player: at the boss with a ball held or
// its heart out, otherwise at the nearest ball. The nozzle is what counts, not Luigi's body: the right
// stick turns it ahead of him, which the old facing test never saw. The stick that turns him depends on
// the control style, and no value for that was found, so the lock watches: if a full turn moves
// nothing it tries the other stick.
// Which AI object runs each boss: actors hold no pointer back to it, but every state change names it.
std::map<u32, u32> sBossThoughts;
u32 thoughtOf(u32 actor) {
    const auto it = sBossThoughts.find(actor);
    return it != sBossThoughts.end() && rd32(it->second + kAiActor) == actor ? it->second : 0;
}

// True while the boss can be vacuumed: its AI's own state, from the boss test bot in coop_test.cpp.
// This outlasts the heart by far.
bool bossOpen(const Target* boss) {
    if (!boss) return false;
    const u32 thought = thoughtOf(boss->id);
    const u32 strategy = thought ? rd32(thought + kAiStrategy) : 0;
    if (!gu::inMem1(strategy)) return false;
    const u32 state = rd16(strategy + 0xE);
    switch (boss->type) {
    case 64: return state == 0xC;
    case 213: return state == 5;
    case 220: return state == 7;
    case 221: return state >= 1 && state <= 3;
    default: return false;
    }
}

// Spraying water near a plant, the sprout or a burning door (the user: watering plants blind). Neither
// stick turns Luigi while he sprays, and the nozzle's direction is not kept then (0,0,1 in a test), so
// the turn comes first: on the left trigger, the spray waits while a light push of the left stick turns
// him to the nearest one, then goes. Moving the left stick yourself takes over.
void sprayAim(u32 luigi, const Vec& l, const std::vector<Vec>& spots, u16& button, u8& triggerLeft, s8& stickX, s8& stickY, s8& substickY) {
    static int sTurnReads = 0;
    static bool sSaid = false;
    const bool pressed = (button & PAD_TRIGGER_L) || triggerLeft > kTriggerPressed;
    if (!pressed) {
        sTurnReads = 0;
        sSaid = false;
        return;
    }
    if (!port::settings().accessibility.sprayAim || rd32(luigi + kLuigiElement) != kElementWater) return;
    if (std::abs(int(stickX)) + std::abs(int(stickY)) > kLockIdle) return;  // the player steers
    float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8);
    const float facing = std::hypot(fx, fz);
    if (facing < 1e-3f) return;
    fx /= facing;
    fz /= facing;
    const Vec* best = nullptr;
    float bestD = kSprayReach;
    for (const Vec& s : spots) {
        const float d = std::hypot(s.x - l.x, s.z - l.z);
        if (d < bestD) {
            bestD = d;
            best = &s;
        }
    }
    if (!best) return;
    const float dx = best->x - l.x, dz = best->z - l.z, dist = std::max(std::hypot(dx, dz), 1.0f);
    const float off = std::acos(std::clamp((fx * dx + fz * dz) / dist, -1.0f, 1.0f));
    substickY = s8(std::clamp((best->y - l.y - 100.0f) / dist * 500.0f, -127.0f, 127.0f));
    if (off > kSprayFacing && sTurnReads < kSprayTurnReads) {
        sTurnReads++;
        button &= u16(~PAD_TRIGGER_L);
        triggerLeft = 0;
        const Vec camRight{rdf(kCamera + kCamViewMtx), 0.0f, rdf(kCamera + kCamViewMtx + 8)};
        const float way = kSprayPush / dist;
        stickX = s8(std::clamp((dx * camRight.x + dz * camRight.z) * way, -127.0f, 127.0f));
        stickY = s8(std::clamp((dx * camRight.z - dz * camRight.x) * way, -127.0f, 127.0f));
    } else {
        sTurnReads = kSprayTurnReads;  // once facing it, the spray runs and he stays put
        if (!sSaid) {
            sSaid = true;
            log("[access] water aim: facing it, %.2f off, %.0f away", off, dist);
        }
    }
    static u64 sLogAt = 0;
    if (std::getenv("LM_ACCESS_WORLD_LOG") && SDL_GetTicks() - sLogAt > 500) {
        sLogAt = SDL_GetTicks();
        std::printf("[world] spray aim: target %.0f,%.0f,%.0f, %.0f away, %.2f off, turn reads %d\n", best->x, best->y, best->z, dist, off, sTurnReads);
    }
}

// Turns Luigi in place to face a point: his heading (+0x88 and +0x8A, u16, a turn is 0x10000; the same convention
// as a chest's, sin/cos of it the facing) and his facing vector (+0xF48), as the co-op code sets them.
// A stick push turned him by walking him, and in the Sidestep style walked him off his spot (the user).
void faceToward(u32 luigi, const Vec& l, const Vec& at) {
    const float dx = at.x - l.x, dz = at.z - l.z, len = std::hypot(dx, dz);
    if (len < 1.0f) return;
    const float turn = std::atan2(dx, dz);  // 0 along +z
    const u16 heading = u16(s32(std::lround(turn * (65536.0f / 6.2831853f))) & 0xFFFF);
    wr16(luigi + 0x88, heading);  // both halves hold it; the game restores one from the other
    wr16(luigi + 0x8A, heading);
    gu::wrf(luigi + kFacing, dx / len);
    gu::wrf(luigi + kFacing + 4, 0.0f);
    gu::wrf(luigi + kFacing + 8, dz / len);
}

// Turns Luigi toward a lock's target (unit dx, dz) from his real facing (unit fx, fz) with the sticks,
// as the boss lock does: while the vacuum or an element runs the game turns him only by the right stick
// (Standard style), and a heading written into him was ignored there (Mr. Luggs' candelabras and banana
// peels, 2026-11-26). sweep: radians the aim swings either side over 1.6 s (a spray is waved, as a
// player waves it: aimed dead at a flame's recorded point it lit nothing). When a full turn moves
// nothing for a while, the other stick is tried.
void steerLock(float fx, float fz, float dx, float dz, float sweep, s8& stickX, s8& substickX) {
    const float a = sweep * std::sin(float(SDL_GetTicks() % 1600) / 1600.0f * 6.2831853f);
    const float c = std::cos(a), sn = std::sin(a);
    const float tx = dx * c - dz * sn, tz = dx * sn + dz * c;
    const float dot = fx * tx + fz * tz, cross = fx * tz - fz * tx;
    const float turn = dot < 0.0f ? (cross < 0.0f ? -127.0f : 127.0f) : std::clamp(cross * 400.0f, -127.0f, 127.0f);
    static bool sOther = false;
    static int sStill = 0;
    static float sBearing = 0.0f;
    const float bearing = std::atan2(fz, fx);
    float moved = std::abs(bearing - sBearing);
    if (moved > 3.14159265f) moved = 6.2831853f - moved;
    sBearing = bearing;
    sStill = std::abs(turn) > 60.0f && moved < 0.004f ? sStill + 1 : 0;
    if (sStill > kLockStill) {
        sStill = 0;
        sOther = !sOther;
        log("[access] aim lock: no turn, trying the %s stick", sOther ? "left" : "right");
    }
    if (sOther) stickX = s8(turn);
    else substickX = s8(turn);
}

// A Go to walk that ended at something worked from a distance (candles, burning doors, plants, the
// rocking horse, the fridge...; nav::Aim): Luigi turns to face it, "Locked on" says so and which
// trigger works it, and while he stays there that trigger keeps him turned to it with the nozzle
// tilted to its height. True while a lock is held, so the plain water aim stays out of it.
bool aimFrame(u32 luigi, const Vec& l, u16& button, u8& triggerLeft, u8& triggerRight, s8& stickX, s8& stickY, s8& substickX, s8& substickY) {
    if (!port::settings().accessibility.aimLock) return false;
    const nav::AimLock lock = nav::aimLock();
    static u32 sSerial = 0;
    static bool sFaced = false;
    static int sFaceReads = 0, sTurnReads = 0;
    if (!lock.on) return false;
    if (lock.serial != sSerial) {
        sSerial = lock.serial;
        sFaced = false;
        sFaceReads = 0;
    }
    if (std::hypot(l.x - lock.standX, l.z - lock.standZ) > kAimLeave) {
        nav::clearAim();
        return false;
    }
    float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8);
    const float facing = std::hypot(fx, fz);
    if (facing < 1e-3f) return true;
    fx /= facing;
    fz /= facing;
    // A candle stand: its flames stand apart, so the aim goes to the nearest one still out.
    Vec at{lock.x, lock.y, lock.z};
    // An element spirit drifts: followed while it is there.
    if (lock.id && lock.name.find("spirit") != std::string::npos && gu::inMem1(lock.id) && rdf(lock.id + kActPos) > -20000.0f) at = rdVec(lock.id + kActPos);
    if (lock.with == nav::Aim::Fire || (lock.with == nav::Aim::Vacuum && lock.name.find("candle") != std::string::npos)) {
        const u32 state = lock.with == nav::Aim::Fire ? kCandleOut : kCandleLit;
        float best = 1e9f;
        for (const Candle& c : candles())
            if (c.state == state && flatDistance(c.pos, Vec{lock.x, 0.0f, lock.z}) < kStandGap && flatDistance(c.pos, l) < best) {
                best = flatDistance(c.pos, l);
                at = c.pos;
            }
    }
    const float dx = at.x - l.x, dz = at.z - l.z, dist = std::max(std::hypot(dx, dz), 1.0f);
    const float off = std::acos(std::clamp((fx * dx + fz * dz) / dist, -1.0f, 1.0f));
    const float cross = (fx * dz - fz * dx) / dist;
    s8 tilt = s8(std::clamp((at.y - l.y - kNozzleHeight) / dist * 500.0f, -127.0f, 127.0f));
    // Test aid LM_TEST_SPRAY_TILT=<n>: the tilt used for a spray at something more than 150 away.
    if (const char* v = std::getenv("LM_TEST_SPRAY_TILT"); v && dist > 150.0f && lock.with != nav::Aim::Vacuum) tilt = s8(std::atoi(v));
    const Vec camRight{rdf(kCamera + kCamViewMtx), 0.0f, rdf(kCamera + kCamViewMtx + 8)};
    auto push = [&] {  // a light push of the left stick turns him toward it
        const float way = kSprayPush / dist;
        stickX = s8(std::clamp((dx * camRight.x + dz * camRight.z) * way, -127.0f, 127.0f));
        stickY = s8(std::clamp((dx * camRight.z - dz * camRight.x) * way, -127.0f, 127.0f));
    };
    const bool yours = std::abs(int(stickX)) + std::abs(int(stickY)) > kLockIdle;
    const u32 element = rd32(luigi + kLuigiElement);
    const u32 want = lock.with == nav::Aim::Fire ? kElementFire : lock.with == nav::Aim::Water ? kElementWater : lock.with == nav::Aim::Ice ? kElementIce : 0;
    if (!sFaced) {
        if (!yours) faceToward(luigi, l, at);  // turned in place at once, no walking
        sFaced = true;
        const char* trigger = lock.with == nav::Aim::Vacuum ? "Hold the right trigger to vacuum it."
                              : element == want ? (want == kElementFire ? "Hold the left trigger to spray fire." : want == kElementWater ? "Hold the left trigger to spray water." : "Hold the left trigger to spray ice.")
                              : want == kElementFire ? "It needs fire, and you have none now."
                              : want == kElementWater ? "It needs water, and you have none now."
                                                      : "It needs ice, and you have none now.";
        std::string name = lock.name;
        if (!name.empty()) name[0] = char(std::tolower(static_cast<unsigned char>(name[0])));
        say("Locked on the " + name + ". " + trigger);
        log("[access] locked on %s, %.2f off after %d reads, %.0f away, %.0f up", lock.name.c_str(), off, sFaceReads, dist, lock.y - l.y);
        return true;
    }
    if (yours) return true;  // the player steers; the lock stays for the next press
    // Test aid LM_ACCESS_TEST_AIM_HOLD=<reads>: once locked on, holds the lock's trigger that long.
    if (const char* v = std::getenv("LM_ACCESS_TEST_AIM_HOLD")) {
        static u32 sHeldFor = 0;
        static int sHeld = 0;
        if (sHeldFor != lock.serial) {
            sHeldFor = lock.serial;
            sHeld = 0;
        }
        if (sHeld++ < std::atoi(v)) {
            if (lock.with == nav::Aim::Vacuum) {
                button |= PAD_TRIGGER_R;
                triggerRight = 255;
            } else {
                button |= PAD_TRIGGER_L;
                triggerLeft = 255;
            }
        }
    }
    if (lock.with == nav::Aim::Vacuum) {
        if (!(button & PAD_TRIGGER_R) && triggerRight <= kTriggerPressed) return true;
        // While the vacuum runs he is turned to it with the sticks (the written heading did not always
        // take: a banana peel stayed behind him), and the right stick tilts the nozzle to its height.
        faceToward(luigi, l, at);
        steerLock(fx, fz, dx / dist, dz / dist, 0.0f, stickX, substickX);
        substickY = tilt;
        static u64 sVacLogAt = 0;
        if (std::getenv("LM_ACCESS_WORLD_LOG") && SDL_GetTicks() - sVacLogAt > 500) {
            sVacLogAt = SDL_GetTicks();
            std::printf("[world] aim lock %s (vacuum): luigi %.0f,%.0f,%.0f, %.2f off, %.0f away, tilt %d\n", lock.name.c_str(), l.x, l.y, l.z, off, dist, tilt);
        }
        return true;
    }
    const bool left = (button & PAD_TRIGGER_L) || triggerLeft > kTriggerPressed;
    if (!left) {
        sTurnReads = 0;
        return true;
    }
    if (element != want) return true;
    // While he sprays he is turned to it with the right stick, as the boss lock does: in the spray the
    // game turns him only by the stick, and a heading written into him is ignored (Mr. Luggs'
    // candelabras: he stayed 74 degrees off and every flame was missed, 2026-11-26). The right stick
    // also tilts the nozzle to its height.
    // The stream is swept a little either side of it, as a player waves it: aimed dead at a flame's
    // recorded point it lit nothing, while a turn sweeping across it did.
    steerLock(fx, fz, dx / dist, dz / dist, kSpraySweep, stickX, substickX);
    substickY = tilt;
    static u64 sLogAt = 0;
    if (std::getenv("LM_ACCESS_WORLD_LOG") && SDL_GetTicks() - sLogAt > 500) {
        sLogAt = SDL_GetTicks();
        std::printf("[world] aim lock %s (spray): luigi %.0f,%.0f,%.0f, %.2f off, %.0f away, tilt %d, at %.0f,%.0f,%.0f, facing %.2f,%.2f, heading %04X/%04X\n",
                    lock.name.c_str(), l.x, l.y, l.z, off, dist, tilt, at.x, at.y, at.z, fx, fz, rd16(luigi + 0x88), rd16(luigi + 0x8A));
    }
    return true;
}

// Bogmire's shadows dodge about, and must be held in the suction until they grow: with the vacuum
// running, the nearest one in front of Luigi drifts toward the nozzle (the user: "a little easier").
// The Twins' hide and seek: five toy boxes (types 124 to 128, ibox01 to 05, put out by the twins'
// generator gemini_box) stand about the room, and the two that hold Henry and Orville (types 49 and
// 50, boy and boy2) shake when vacuumed. A sighted player sees the shake; here the boxes are in Go to
// (Furniture, locked on for the vacuum), and the box in front of the running vacuum is said to shake,
// or not, once each. The shake is read two ways, logged so a play report shows which one held: the
// box moving under the vacuum, or a twin within reach of it.
constexpr u32 kTypeBoxFirst = 124, kTypeBoxLast = 128, kTypeTwin1 = 49, kTypeTwin2 = 50, kTwinsRoom = 25;  // name index
constexpr float kBoxReach = 450.0f, kBoxCone = 0.9f, kTwinInBox = 80.0f;  // the box in front of the vacuum; a twin this near is in it
void twinBoxes(u32 luigi, const Vec& l, u16 button, u8 triggerRight, std::vector<nav::Object>& objects) {
    struct Box {
        u32 actor, type;
        Vec pos;
    };
    std::vector<Box> boxes;
    std::vector<Vec> twins;
    for (u32 i = 1; i < kActorSlotCount; i++) {
        const u32 a = rd32(kActorSlots + 4 * i);
        if (!gu::inMem1(a)) continue;
        const u32 type = rd32(a + kActType);
        if (type >= kTypeBoxFirst && type <= kTypeBoxLast) boxes.push_back({a, type, rdVec(a + kActPos)});
        else if (type == kTypeTwin1 || type == kTypeTwin2) twins.push_back(rdVec(a + kActPos));
    }
    static std::map<u32, Vec> sLast;     // each box's place and turn last read
    static std::map<u32, int> sWorked;   // reads the vacuum has run at it
    static std::map<u32, bool> sMoved;   // it moved while vacuumed
    static std::set<u32> sSaid;
    static u32 sRun = ~0u;
    if (boxes.empty() || runCount() != sRun) {  // the game is over, or another one: start again
        sLast.clear();
        sWorked.clear();
        sMoved.clear();
        sSaid.clear();
        sRun = runCount();
        if (boxes.empty()) return;
    }
    std::sort(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.type < b.type; });
    for (const Box& b : boxes) {
        nav::Object o{nav::Category::Furniture, b.pos.x, l.y, b.pos.z, b.actor, kSpiritAimReach, "Toy box " + std::to_string(b.type - kTypeBoxFirst + 1)};
        o.aim = nav::Aim::Vacuum;
        o.aimY = b.pos.y + 40.0f;
        if (sSaid.count(b.actor)) o.note = sMoved[b.actor] ? "it shook" : "tried, it did not shake";
        objects.push_back(o);
    }
    const bool vacuum = (button & PAD_TRIGGER_R) || triggerRight > kTriggerPressed;
    float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8);
    const float facing = std::hypot(fx, fz);
    const Box* front = nullptr;
    float best = kBoxReach;
    if (vacuum && facing > 1e-3f && rd32(luigi + kFishedGhost) == 0) {
        fx /= facing;
        fz /= facing;
        for (const Box& b : boxes) {
            const float dx = b.pos.x - l.x, dz = b.pos.z - l.z, d = std::max(std::hypot(dx, dz), 1.0f);
            if (d < best && (fx * dx + fz * dz) / d > kBoxCone) {
                best = d;
                front = &b;
            }
        }
    }
    for (const Box& b : boxes) {
        const auto it = sLast.find(b.actor);
        const bool moved = it != sLast.end() && (std::abs(it->second.x - b.pos.x) + std::abs(it->second.y - b.pos.y) + std::abs(it->second.z - b.pos.z) > 1.0f);
        sLast[b.actor] = b.pos;
        if (&b != front) continue;
        int& worked = sWorked[b.actor];
        worked++;
        bool twinNear = false;
        for (const Vec& t : twins)
            if (flatDistance(t, b.pos) < kTwinInBox) twinNear = true;
        if (moved && worked > 3) sMoved[b.actor] = true;
        if (sSaid.count(b.actor)) continue;
        const std::string name = "Toy box " + std::to_string(b.type - kTypeBoxFirst + 1);
        if (sMoved[b.actor] || (twinNear && worked > 15)) {
            sMoved[b.actor] = true;
            sSaid.insert(b.actor);
            say(name + " shakes. A twin is inside: keep vacuuming it.", false);
            log("[access] twin box %u shakes: moved %d, twin near %d", b.type, int(moved), int(twinNear));
        } else if (worked > 60) {
            sSaid.insert(b.actor);
            say(name + " does not shake. Try another box.", false);
            log("[access] twin box %u still after %d reads, twin near %d", b.type, worked, int(twinNear));
        }
    }
}

void pullShadow(u32 luigi, const Vec& l, const std::vector<Target>& targets, u16 button, u8 triggerRight) {
    if (!port::settings().accessibility.shadowPull || rd32(kCurMap) != kBogmireMap) return;
    if (!(button & PAD_TRIGGER_R) && triggerRight <= kTriggerPressed) return;
    if (rd32(luigi + kFishedGhost) != 0) return;  // Bogmire hooked
    if (rd32(luigi + 0x10EC) != 0 || rd32(luigi + 0x10F0) != 0 || rd32(luigi + 0x10F4) != 0 || rd32(luigi + 0x10F8) != 0) return;  // one is on
    float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8);
    const float facing = std::hypot(fx, fz);
    if (facing < 1e-3f) return;
    fx /= facing;
    fz /= facing;
    const Target* best = nullptr;
    float bestD = kShadowPull;
    for (const Target& t : targets) {
        if (t.kind != Kind::Thrown || (t.type != 211 && t.type != 212)) continue;
        const float dx = t.pos.x - l.x, dz = t.pos.z - l.z, d = std::max(std::hypot(dx, dz), 1.0f);
        if (d < bestD && (fx * dx + fz * dz) / d > kShadowCone) {
            bestD = d;
            best = &t;
        }
    }
    if (!best) return;
    // Toward a point just past the nozzle.
    const float tx = l.x + fx * 110.0f, tz = l.z + fz * 110.0f;
    const float dx = tx - best->pos.x, dz = tz - best->pos.z, d = std::hypot(dx, dz);
    if (d < 20.0f) return;
    const float step = std::min(kShadowStep, d);
    gu::wrf(best->id + kActPos, best->pos.x + dx / d * step);
    gu::wrf(best->id + kActPos + 8, best->pos.z + dz / d * step);
    static u64 sLogAt = 0;
    if (std::getenv("LM_ACCESS_WORLD_LOG") && SDL_GetTicks() - sLogAt > 500) {
        sLogAt = SDL_GetTicks();
        std::printf("[world] shadow pull: type %u at %.0f from Luigi\n", best->type, bestD);
    }
}

// A ball or other thing to throw, in front of the running vacuum with nothing on it, drifts toward the
// nozzle so the game's own suction takes it. Where throwing is the way to win: boss fights, Nana's yarn,
// Slim's billiard balls. Horses cannot be held, and Bogmire's shadows have their own pull.
void pullObject(u32 luigi, const Vec& l, const std::vector<Target>& targets, u16 button, u8 triggerRight) {
    if (!port::settings().accessibility.pullObjects) return;
    if (!(button & PAD_TRIGGER_R) && triggerRight <= kTriggerPressed) return;
    if (rd32(luigi + kFishedGhost) != 0) return;  // a ghost or boss hooked
    if (rd32(luigi + 0x10EC) != 0 || rd32(luigi + 0x10F0) != 0 || rd32(luigi + 0x10F4) != 0 || rd32(luigi + 0x10F8) != 0) return;  // one is on
    const u32 nozzle = rd32(luigi + kNozzle);
    if (!gu::inMem1(nozzle)) return;
    float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8);
    const float facing = std::hypot(fx, fz);
    if (facing < 1e-3f) return;
    fx /= facing;
    fz /= facing;
    const Target* best = nullptr;
    float bestD = kObjectPull;
    for (const Target& t : targets) {
        // Not horses (cannot be held), Bogmire's shadows (their own pull), icicles and ice (they hurt).
        if (t.kind != Kind::Thrown || t.type == 66 || t.type == 67 || t.type == 74 || t.type == 211 || t.type == 212 || t.type == 215 || t.type == 216 || t.type == 219) continue;
        // Nana's yarn still in its basket on the table (about 170 above the floor): dragged from there it
        // only floated at the basket's height, out of the game's suction. It must be knocked down first.
        if (t.type >= 170 && t.type <= 172 && t.pos.y - l.y > 100.0f) continue;
        const float dx = t.pos.x - l.x, dz = t.pos.z - l.z, d = std::max(std::hypot(dx, dz), 1.0f);
        if (d < bestD && (fx * dx + fz * dz) / d > kShadowCone) {
            bestD = d;
            best = &t;
        }
    }
    if (!best) return;
    const Vec n = rdVec(nozzle + kActPos);
    const float dx = n.x - best->pos.x, dz = n.z - best->pos.z, d = std::hypot(dx, dz);
    if (d < 20.0f) return;
    const float step = std::min(kObjectStep, d);
    gu::wrf(best->id + kActPos, best->pos.x + dx / d * step);
    gu::wrf(best->id + kActPos + 8, best->pos.z + dz / d * step);
    static u64 sLogAt = 0;
    if (std::getenv("LM_ACCESS_WORLD_LOG") && SDL_GetTicks() - sLogAt > 500) {
        sLogAt = SDL_GetTicks();
        std::printf("[world] object pull: type %u at %.0f from Luigi\n", best->type, bestD);
    }
}

void lockAim(u32 luigi, const Vec& l, const Target* boss, bool open, const std::vector<Target>& targets, u16& button, u8& triggerRight, s8& stickX, s8& stickY, s8& substickX, s8& substickY) {
    static bool sOn = false;
    bool& sOtherStick = sLockOtherStick;
    static int sStill = 0;
    static float sBearing = 0.0f;
    const bool right = (button & PAD_TRIGGER_R) != 0 || triggerRight > kTriggerPressed;
    static const bool sBot = std::getenv("LM_BOSS_DRIVE") != nullptr;  // the test bot's right stick is not a player taking over
    const bool yours = !sBot && (std::abs(int(substickX)) > kLockGrab || std::abs(int(substickY)) > kLockGrab);
    if (!port::settings().accessibility.bossLock || !boss || !right || yours || rd32(luigi + kFishedGhost) != 0) {
        sOn = false;
        return;
    }
    const bool onBall = rd32(luigi + 0x10EC) != 0 || rd32(luigi + 0x10F0) != 0 || rd32(luigi + 0x10F4) != 0 || rd32(luigi + 0x10F8) != 0;
    const Target* aim = boss;
    if (!onBall && !open && !sHeartNow) {
        float nearest = kLockCatch;
        for (const Target& t : targets) {
            if (t.kind != Kind::Thrown || t.type == 66 || t.type == 67) continue;  // horses cannot be held
            const float d = flatDistance(t.pos, l);
            if (d < nearest) {
                nearest = d;
                aim = &t;
            }
        }
    }
    // The nozzle's value is only kept fresh with something on it. Until then his body shows the aim.
    const u32 pointing = onBall ? kNozzleDir : kFacing;
    float fx = rdf(luigi + pointing), fz = rdf(luigi + pointing + 8);
    const float ny = rdf(luigi + pointing + 4), facing = std::hypot(fx, fz);
    if (facing < 1e-3f) return;
    fx /= facing;
    fz /= facing;
    const float dx = aim->pos.x - l.x, dz = aim->pos.z - l.z, dist = std::max(std::hypot(dx, dz), 1.0f);
    const float dot = (fx * dx + fz * dz) / dist, cross = (fx * dz - fz * dx) / dist;
    const float turn = dot < 0.0f ? (cross < 0.0f ? -127.0f : 127.0f) : std::clamp(cross * 400.0f, -127.0f, 127.0f);
    // An open boss hooks only from close by, and not from right under it. With the vacuum held and the
    // left stick left alone, Luigi walks into the distance that works.
    const bool idle = std::abs(int(stickX)) + std::abs(int(stickY)) < kLockIdle;
    // Chauncey hooked only from his front: from his side the same distance and aim did nothing.
    const bool front = boss->type == 64;
    const float standX = front ? aim->pos.x + (l.x < aim->pos.x ? -kChaunceyFrontX : kChaunceyFrontX) : l.x, standZ = front ? aim->pos.z + kChaunceyFrontZ : l.z;
    const float toX = front ? standX - l.x : dx, toZ = front ? standZ - l.z : dz, far = std::max(std::hypot(toX, toZ), 1.0f);
    if (open && aim == boss && idle && (front ? far > 25.0f : dist > kBossHook + 20.0f || dist < kBossHook - 90.0f)) {
        const Vec camRight{rdf(kCamera + kCamViewMtx), 0.0f, rdf(kCamera + kCamViewMtx + 8)};
        const float way = (front || dist > kBossHook ? 90.0f : -90.0f) / far;
        stickX = s8(std::clamp((toX * camRight.x + toZ * camRight.z) * way, -127.0f, 127.0f));
        stickY = s8(std::clamp((toX * camRight.z - toZ * camRight.x) * way, -127.0f, 127.0f));
    }
    // Mr. Luggs' food sits mid-table between his two candelabras, and the vacuum blows candle flames out:
    // vacuumed from beside a candelabra (where the candle walks end), the lit one went out and his
    // fight went back to the candles (a test, 2026-11-26). With the left stick idle the vacuum stops
    // while Luigi walks to the spot straight in front of the food, and runs again there.
    // Not needed while "Lit candles stay lit" keeps them burning: then it only stopped the vacuum and said
    // its line again each time Luigi drifted off the spot (about 20 times in one test, 2026-12-02).
    if (aim->type == kTypeFood && idle && !port::settings().accessibility.candlesStayLit) {
        const float sx = aim->pos.x, sz = aim->pos.z + (l.z > aim->pos.z ? kFoodFront : -kFoodFront);
        const float tx = sx - l.x, tz = sz - l.z, td = std::hypot(tx, tz);
        static bool sSaidStep = false;
        static u32 sSaidAt = 0;
        if (td > kFoodSpot) {
            const Vec camRight{rdf(kCamera + kCamViewMtx), 0.0f, rdf(kCamera + kCamViewMtx + 8)};
            const float way = 90.0f / td;
            stickX = s8(std::clamp((tx * camRight.x + tz * camRight.z) * way, -127.0f, 127.0f));
            stickY = s8(std::clamp((tx * camRight.z - tz * camRight.x) * way, -127.0f, 127.0f));
            button &= u16(~PAD_TRIGGER_R);
            triggerRight = 0;
            if (!sSaidStep && (sSaidAt == 0 || SDL_GetTicks() - sSaidAt > 15000)) {
                sSaidStep = true;
                sSaidAt = u32(SDL_GetTicks());
                say("Stepping to the middle of the table, so the vacuum does not blow out the candles.", false);
            }
            return;
        }
        sSaidStep = false;
    }
    // Every hook seen came as the vacuum started, never long after: while parked in place it starts again.
    static int sParked = 0;
    sParked = open && aim == boss && !onBall && dist < kBossHook + 150.0f ? (sParked + 1) % kLockRegrip : 0;
    if (sParked > kLockRegrip - kLockRegripOff) {
        button &= u16(~PAD_TRIGGER_R);
        triggerRight = 0;
    }
    if (sOtherStick && idle) stickX = s8(turn);
    else substickX = s8(turn);
    // How far up the stick tilts the nozzle, not how fast: full tilt goes over an open boss's body, 100 is what hooks.
    substickY = aim == boss && open ? s8(kBossTilt) : onBall ? s8(0) : s8(std::clamp((aim->pos.y - l.y - 100.0f) / dist * 500.0f, -127.0f, 127.0f));
    const float bearing = std::atan2(fz, fx);
    float moved = std::abs(bearing - sBearing);
    if (moved > 3.14159265f) moved = 6.2831853f - moved;
    sBearing = bearing;
    sStill = std::abs(turn) > 60.0f && moved < 0.004f ? sStill + 1 : 0;
    if (sStill > kLockStill) {
        sStill = 0;
        sOtherStick = !sOtherStick;
        log("[access] lock: no turn, trying the %s stick", sOtherStick ? "left" : "right");
    }
    // Said on a change of what it follows, and never so often that it talks over the fight.
    static u64 sSaidAt = 0;
    static u32 sSaidType = 0;
    const u64 now = SDL_GetTicks();
    if (!sOn && aim->kind == Kind::Boss && (aim->type != sSaidType || now - sSaidAt > kLockSayMs)) {
        sSaidAt = now;
        sSaidType = aim->type;
        say("Locked on " + std::string(aim->kind == Kind::Boss ? bossWord(aim->type) : thrownWord(aim->type)), false);
    }
    sOn = true;
    static const bool sLog = std::getenv("LM_ACCESS_WORLD_LOG") != nullptr;
    static u32 sN = 0;
    if (sLog && sN++ % 15 == 0) std::printf("[world] lock on type %u: dist %.0f, dot %.2f, on ball %d, slots %08X %08X, flags %u %u, y %.2f, c %d,%d, stick %d\n", aim->type, dist, dot, onBall, rd32(luigi + 0x10EC), rd32(luigi + 0x10F0), rd8(luigi + 0x10E9), rd8(luigi + 0x10EA), ny, substickX, substickY, stickX);
}

// A way on the floor said as a stick direction: stick up is north (the camera's frame, as the left
// stick moves Luigi).
const char* stickWord(float wx, float wz) {
    const Vec right{rdf(kCamera + kCamViewMtx), 0.0f, rdf(kCamera + kCamViewMtx + 8)};
    const Vec fwd{right.z, 0.0f, -right.x};
    const float sx = wx * right.x + wz * right.z, sy = wx * fwd.x + wz * fwd.z;
    static const char* const kWords[] = {"north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west"};
    const float a = std::atan2(sx, sy);  // 0 up, clockwise
    const int k = (int(std::lround(a / 0.785398f)) % 8 + 8) % 8;
    return kWords[k];
}

// The vibration guide, the user's design (2026-11-26), on DualSense, Switch Pro and Switch 2 Pro controllers: nothing in
// the open; steady and full against a wall, with a short break each time Luigi moves on along it;
// pulses beside a doorway; a double pulse beside a locked door; a fast tingle beside something to use
// (furniture, a chest, a Toad, a person). The hook and pull vibration go first.
// And the stairs line: stepping onto stairs says which way is up and which down.
constexpr float kFeelDoor = 130.0f;      // Luigi stops about 95 from a door's middle
constexpr float kFeelFurniture = 60.0f;  // his middle from a piece's edge
constexpr float kFeelSolid = 150.0f;     // chests, Toads, people: he stops about 113 from a chest
constexpr float kFeelMoveTap = 60.0f;    // moving this far along a wall gives a break
constexpr float kFeelDoorHigh = 300.0f;  // doors stand 150 or 275 above their floor
enum class Feeling { None, Wall, Use, Doorway, Locked };
constexpr float kWallTurnCos = 0.707f;   // the wall's direction turned 45 degrees or more: another wall
constexpr u64 kWallTurnHoldMs = 120;     // and held this long
constexpr u64 kWallTapMs = 230;          // the double tap, then a short rest
constexpr float kVacuumFeelReach = 500.0f;   // from Luigi, flat
constexpr float kVacuumFeelHigh = 300.0f;    // above or below him
constexpr float kVacuumFeelCone = 0.766f;    // cos 40 degrees off his front: outside it, nothing

// The vacuum guide, the user's design (2026-11-26): while the vacuum runs, the coin, money, treasure,
// heart, key or object it could pull in is felt, faint far off and strong as it is about to come in;
// nothing when the nozzle points away from all of them. The strongest one in front counts. The
// motors are held while the vacuum runs, so the game's own vacuum rumble does not blur it.
void vacuumFeel(u32 luigi, const Vec& l, const std::vector<Target>& targets) {
    const Vec f = rdVec(luigi + kFacing);
    const float flen = std::hypot(f.x, f.z);
    float best = 0.0f, bestPan = 0.0f;
    if (flen > 1e-3f)
        for (const Target& t : targets) {
            if (t.kind != Kind::Money && t.kind != Kind::Treasure && t.kind != Kind::Thrown && t.kind != Kind::Heart && t.kind != Kind::Key && t.kind != Kind::MarioItem) continue;
            const float d = flatDistance(t.pos, l);
            if (d > kVacuumFeelReach || std::abs(t.pos.y - l.y) > kVacuumFeelHigh) continue;
            const float along = d < 1.0f ? 1.0f : ((t.pos.x - l.x) * f.x + (t.pos.z - l.z) * f.z) / (d * flen);
            if (along < kVacuumFeelCone) continue;
            const float aim = (along - kVacuumFeelCone) / (1.0f - kVacuumFeelCone);  // 0 at the cone's edge, 1 straight ahead
            const float near = 1.0f - d / kVacuumFeelReach;
            const float score = std::pow(near, 1.5f) * (0.4f + 0.6f * aim);
            if (score > best) {
                best = score;
                bestPan = canePan(t.pos.x - l.x, t.pos.z - l.z);  // turn toward the stronger side
            }
        }
    // Never fainter than 0.2 while something is there: weaker, a DualSense's motors barely turn.
    const float s = best > 0.0f ? 0.2f + 0.8f * best : 0.0f;
    if (s > 0.0f) controls::accessFeel(int(haptics::Texture::Vacuum), s, 60, bestPan, s, s * s);
    static int sLogReads = 0;
    if ((std::getenv("LM_ACCESS_WORLD_LOG") || std::getenv("LM_ACCESS_FEEL_LOG")) && ++sLogReads >= 15) {
        sLogReads = 0;
        std::printf("[feel] vacuum %.2f at %.0f,%.0f,%.0f\n", s, l.x, l.y, l.z);
    }
}

void feelFrame(u32 luigi, const Vec& l, u32 nameIndex, const std::vector<Target>& targets, bool vacuuming) {
    const auto& set = port::settings().accessibility;
    const nav::Feel f = nav::feel(l.x, l.y, l.z, nameIndex);
    // Stairs, for every controller.
    {
        static bool sOn = false;
        static u64 sOffAt = 0, sWordAt = 0;
        static std::string sSaid, sPending;
        const u64 now = SDL_GetTicks();
        if (f.known && f.stairs) {
            const std::string line = std::string("Stairs. Up ") + stickWord(f.upX, f.upZ) + ", down " + stickWord(f.downX, f.downZ) + ".";
            if (!sOn) {  // stepped on: say it at once, unless it is the same stairs just left
                if (set.stairsSpeech && (line != sSaid || now - sOffAt > 3000)) say(line);
                sSaid = sPending = line;
                sWordAt = now;
            } else if (line != sPending) {  // a landing turns the stairs: said once it holds a second
                sPending = line;
                sWordAt = now;
            } else if (line != sSaid && now - sWordAt > 1000) {
                if (set.stairsSpeech) say(line);
                sSaid = line;
            }
            sOn = true;
        } else if (sOn) {
            sOn = false;
            sOffAt = now;
        }
    }
    if (sHookedAt != 0 || !controls::hapticPad()) return;  // the hook and pull vibration go first
    // While the vacuum runs (the right trigger, or the lock holding it), no wall or door vibration:
    // the vacuum guide instead, while nothing is on the nozzle.
    if (vacuuming) {
        if (set.vacuumRumble && rd32(luigi + 0x10EC) == 0) vacuumFeel(luigi, l, targets);
        return;
    }
    if (!set.navRumble || !f.known) return;
    Feeling feeling = f.wall ? Feeling::Wall : Feeling::None;
    // Which side each feeling lies on, for a DualSense's two actuators (the user, 2026-12-02: left and right).
    float usePan = 0.0f, doorPan = 0.0f, useBest = 1e30f, doorBest = 1e30f;
    if (f.furnitureEdge < kFeelFurniture) {
        feeling = Feeling::Use;
        usePan = canePan(f.furnitureX, f.furnitureZ);
        useBest = f.furnitureEdge;
    }
    const u32 map = rd32(kMapTable + 4 * rd32(kCurMap));
    const u32 doors = gu::inMem1(map) ? rd32(map + kMapDoors) : 0;
    for (const Target& t : targets) {
        const float d = flatDistance(t.pos, l);
        if ((t.kind == Kind::Chest || t.kind == Kind::Toad || t.kind == Kind::Npc) && d < kFeelSolid && feeling <= Feeling::Use) {
            feeling = Feeling::Use;
            if (d < useBest) useBest = d, usePan = canePan(t.pos.x - l.x, t.pos.z - l.z);
        }
        if (t.kind != Kind::Door || d > kFeelDoor || std::abs(t.pos.y - l.y) > kFeelDoorHigh) continue;
        if (d < doorBest) doorBest = d, doorPan = canePan(t.pos.x - l.x, t.pos.z - l.z);
        bool locked = false;
        // Felt as locked only once the game has refused the door (in a loaded save the table's lock bits
        // can be set on doors that open), while it is still locked and Luigi has no key for it.
        const u32 record = (t.id >> 16) - 1;
        if (!t.open && gu::inMem1(doors) && doorRefused(record)) {
            const DoorLock lock = doorLock(rd8(doors + record * kDoorSize + kDoorId));
            locked = lock.locked && !lock.held;
        }
        feeling = std::max(feeling, locked ? Feeling::Locked : Feeling::Doorway);
    }
    // Moving along a wall: a break of about 80 ms each time he has gone on a little.
    static Vec sTapFrom{};
    static int sGap = 0;
    if (feeling != Feeling::Wall) sTapFrom = l;
    else if (flatDistance(l, sTapFrom) > kFeelMoveTap) {
        sTapFrom = l;
        sGap = 3;  // input reads, about 33 ms each: the first is the break's start
    }
    static Feeling sWas = Feeling::None;
    static u64 sSince = 0;
    const u64 now = SDL_GetTicks();
    static int sLogReads = 0;
    const bool feelLog = std::getenv("LM_ACCESS_WORLD_LOG") || std::getenv("LM_ACCESS_FEEL_LOG");
    // A different wall (the user's request, 2026-11-26): a quick double tap when the wall he follows
    // turns (a corner, where the east-west wall meets the north-south one) or ends while he walks
    // along it. Stepping straight away from a wall gives none.
    {
        static bool sHaveDir = false, sAlong = false;
        static float sDirX = 0, sDirZ = 0;
        static u64 sTurnSince = 0, sOffSince = 0;
        static Vec sLast = l;
        const float mx = l.x - sLast.x, mz = l.z - sLast.z, moved = std::hypot(mx, mz);
        sLast = l;
        bool tap = false;
        const bool onWall = feeling == Feeling::Wall && (f.wallX != 0.0f || f.wallZ != 0.0f);
        if (onWall) {
            sOffSince = 0;
            if (!sHaveDir) {
                sHaveDir = true;
                sDirX = f.wallX;
                sDirZ = f.wallZ;
                sTurnSince = 0;
            } else if (sDirX * f.wallX + sDirZ * f.wallZ < kWallTurnCos) {
                if (!sTurnSince) sTurnSince = now;
                if (now - sTurnSince >= kWallTurnHoldMs) {  // held: not a bump on the same wall
                    tap = true;
                    sDirX = f.wallX;
                    sDirZ = f.wallZ;
                    sTurnSince = 0;
                }
            } else {
                sTurnSince = 0;
                // Follow a gently curving wall.
                const float nx = sDirX * 0.8f + f.wallX * 0.2f, nz = sDirZ * 0.8f + f.wallZ * 0.2f, n = std::hypot(nx, nz);
                if (n > 1e-3f) sDirX = nx / n, sDirZ = nz / n;
            }
            // Walking along it (not into it or away from it): an end of the wall then counts.
            if (moved > 1.0f) sAlong = std::abs(mx * sDirX + mz * sDirZ) / moved < 0.5f;
        } else if (sHaveDir) {
            if (!sOffSince) sOffSince = now;
            // The wall ended under him while he walked on along it; a doorway says itself.
            if (feeling == Feeling::None && sAlong && moved > 1.0f && std::abs(mx * sDirX + mz * sDirZ) / moved < 0.5f) {
                tap = true;
                sHaveDir = false;
            } else if (now - sOffSince > 400) {
                sHaveDir = false;
            }
            sAlong = false;
        }
        static u64 sTapAt = 0;
        if (tap) {
            sTapAt = now;
            if (feelLog) std::printf("[feel] wall change at %.0f,%.0f,%.0f\n", l.x, l.y, l.z);
            if (controls::accessHaptics()) {
                haptics::stop();
                // On the side of the wall he is leaving or meeting.
                controls::accessEffect(int(haptics::Effect::DoubleTap), 1.0f, canePan(sDirX, sDirZ) * 0.8f, 0, 0, 0);
            }
        }
        if (sTapAt && now - sTapAt < kWallTapMs) {  // 50 on, 60 off, 50 on, 70 off; then as before
            const u64 p = now - sTapAt;
            const bool on = p < 50 || (p >= 110 && p < 160);
            if (!controls::accessHaptics()) controls::accessRumble(on ? 1.0f : 0.0f, on ? 1.0f : 0.0f, 35);
            sWas = feeling;
            return;
        }
    }
    if (feeling != sWas) sSince = now;
    if (feelLog && (feeling != sWas || ++sLogReads >= 30)) {
        sLogReads = 0;
        std::printf("[feel] %d at %.0f,%.0f,%.0f (furniture %.0f, wall %d)\n", int(feeling), l.x, l.y, l.z, f.furnitureEdge, int(f.wall));
    }
    const bool changed = feeling != sWas;
    sWas = feeling;
    const u64 t = now - sSince;
    // A DualSense with audio haptics (haptics.h): each feeling its own texture, the wall placed left or
    // right by the side it is on. Otherwise the two motors, as before.
    const bool hx = controls::accessHaptics();
    float wallPan = 0.0f;
    if (f.wallX != 0.0f || f.wallZ != 0.0f) {
        const float rx = rdf(kCamera + kCamViewMtx), rz = rdf(kCamera + kCamViewMtx + 8), rl = std::max(std::hypot(rx, rz), 1e-3f);
        wallPan = std::clamp((f.wallX * rx + f.wallZ * rz) / rl * 0.8f, -0.8f, 0.8f);
    }
    static u64 sBeatAt = 0;
    static int sBeats = 0;
    switch (feeling) {
    case Feeling::None: return;  // the last call runs out by itself
    case Feeling::Wall:
        if (sGap > 0) {
            sGap--;
            if (sGap >= 1) {
                if (hx) haptics::stop();
                else controls::accessRumble(0.0f, 0.0f, 40);
            }
            return;
        }
        controls::accessFeel(int(haptics::Texture::Wall), 1.0f, 70, wallPan, 1.0f, 1.0f);
        return;
    case Feeling::Use: {  // a fast tingle on the light motor
        static bool sFlip = false;
        sFlip = !sFlip;
        if (hx) controls::accessFeel(int(haptics::Texture::Use), 0.8f, 60, usePan * 0.85f, 0.0f, 0.0f);
        else controls::accessRumble(0.0f, sFlip ? 0.8f : 0.0f, 30);
        return;
    }
    case Feeling::Doorway: {  // pulses: 150 on, 200 off
        if (hx) {  // a soft rounded pulse every 350 ms
            if (changed || now - sBeatAt >= 350) {
                sBeatAt = now;
                haptics::stop();
                controls::accessEffect(int(haptics::Effect::Pulse), 0.9f, doorPan * 0.85f, 0.0f, 0.0f, 0);
            }
            return;
        }
        const bool on = t % 350 < 150;
        controls::accessRumble(on ? 0.85f : 0.0f, on ? 0.85f : 0.0f, 40);
        return;
    }
    case Feeling::Locked: {  // a double pulse: 70 on, 80 off, 70 on, 430 off
        if (hx) {  // two heavy knocks every 650 ms
            if (changed || now - sBeatAt >= 650) {
                sBeatAt = now;
                sBeats = 1;
                haptics::stop();
                controls::accessEffect(int(haptics::Effect::Thump), 0.9f, doorPan * 0.85f, 0.0f, 0.0f, 0);
            } else if (sBeats == 1 && now - sBeatAt >= 150) {
                sBeats = 2;
                controls::accessEffect(int(haptics::Effect::Thump), 0.9f, doorPan * 0.85f, 0.0f, 0.0f, 0);
            }
            return;
        }
        const u64 p = t % 650;
        const bool on = p < 70 || (p >= 150 && p < 220);
        controls::accessRumble(on ? 1.0f : 0.0f, on ? 0.6f : 0.0f, 40);
        return;
    }
    }
}

// Mr. Luggs' fireballs (2026-12-02). His strategy holds one fireball at +0x174: position +0x00, step
// +0x18, state +0xB4 (1 flying). A fireball that touches Luigi (fn_8014809C, a collision test, not the
// damage) makes him start that volley over with no progress (fn_8014B208 zeroes +0x155), so he tires
// only after a whole volley is dodged; a player who stands still is shot at for ever (what the user and
// every test met). Each fireball beats from where it is, and once it is on its way the side to step to
// is said: away from its line, on the side Luigi already leans to.
// Test aid LM_ACCESS_TEST_DODGE=1: the left stick follows that word for 20 reads, as a player would.
std::atomic<u32> sLuggsStrategy{0};
Channel sFireball;

// fn_8014B208's object is his main strategy (the one noteStrategy keeps), not an actor.
bool keepLuggsVolley(u32 strategy) {
    return active() && port::usCodeFeature() == port::Avail::Yes && port::settings().accessibility.luggsVolleyKept && gu::inMem1(strategy) &&
           strategy == sLuggsStrategy.load();
}
// The nozzle's tilt (the user, 2026-12-02: "vacuum pointing down, vacuum pointing up"): while the
// vacuum or an element runs, the game writes where the nozzle points (Luigi +0x10FC); its height part
// says up, level or down. Said once the tilt has held a third of a second, with a margin either side
// so it does not flicker at the edge. Test aid LM_ACCESS_TILT_LOG=1 logs the height part on change.
void nozzleTilt(u32 luigi, bool running) {
    static int sSaid = 0, sPending = 0, sHeld = 0;  // -1 down, 0 level, 1 up
    if (!running || !port::settings().accessibility.nozzleTilt) {
        sSaid = sPending = sHeld = 0;  // a new run starts level: only a tilt is news
        return;
    }
    const float x = rdf(luigi + kNozzleDir), y = rdf(luigi + kNozzleDir + 4), z = rdf(luigi + kNozzleDir + 8);
    const float len = std::sqrt(x * x + y * y + z * z);
    if (len < 0.5f) return;
    const float up = y / len;  // sine of the tilt
    static float sLogged = 2.0f;
    if (std::getenv("LM_ACCESS_TILT_LOG") && std::fabs(up - sLogged) > 0.05f) {
        sLogged = up;
        log("[access] nozzle tilt %.2f", up);
    }
    // About 17 degrees either way to leave level, back under about 11 to return.
    int now = up > 0.3f ? 1 : up < -0.3f ? -1 : 0;
    if (now == 0 && sSaid != 0 && std::fabs(up) > 0.2f) now = sSaid;
    if (now != sPending) {
        sPending = now;
        sHeld = 0;
    }
    if (now == sSaid || ++sHeld < 10) return;
    sSaid = now;
    say(now > 0 ? "Vacuum pointing up" : now < 0 ? "Vacuum pointing down" : "Vacuum level", false);
}

void luggsFireball(u32 luigi, const Vec& l, bool here, s8& stickX, s8& stickY, u16& button, u8& triggerRight) {
    static u32 sLastFlying = 0;
    static int sDodge = 0;
    static float sDodgeX = 0.0f, sDodgeY = 0.0f;
    static u32 sCount = 0;
    const u32 st = sLuggsStrategy.load();
    if (!here || !gu::inMem1(st) || !gu::inMem1(luigi)) {
        sLastFlying = 0;
        sDodge = 0;
        return;
    }
    static const bool sTestDodge = std::getenv("LM_ACCESS_TEST_DODGE") != nullptr;
    if (sDodge > 0) {
        sDodge--;
        if (sTestDodge) {
            stickX = s8(std::lround(sDodgeX * 110.0f));
            stickY = s8(std::lround(sDodgeY * 110.0f));
        }
    }
    // Test aid (LM_ACCESS_TEST_DODGE): from his tired state (13) on until he is back in state 3, walk
    // up to him facing him (the light is on while the vacuum is off), then hold the vacuum.
    if (sTestDodge) {
        static u32 sChaseWas = 0;
        static u64 sChaseAt = 0;
        const u32 state = rd16(st + 0xE);
        const u32 thought = rd32(st + 4), actor = gu::inMem1(thought) ? rd32(thought + kAiActor) : 0;
        if (state != sChaseWas) {
            log("[access] Mr. Luggs test: state %u -> %u", sChaseWas, state);
            sChaseWas = state;
            sChaseAt = SDL_GetTicks();
        }
        // Between fireballs, keep 750 to 1000 from him (the advice in his angry line): at 500 to 750 a
        // test never dodged a whole volley of five, from about 1200 it did.
        if (gu::inMem1(actor) && (state == 3 || state == 5) && sDodge == 0) {
            const Vec g = rdVec(actor + kActPos);
            const Vec right{rdf(kCamera + kCamViewMtx), rdf(kCamera + kCamViewMtx + 4), rdf(kCamera + kCamViewMtx + 8)};
            const float dx = g.x - l.x, dz = g.z - l.z, d = std::max(std::hypot(dx, dz), 1.0f);
            const float sx = (dx * right.x + dz * right.z) / d, sy = (dx * right.z - dz * right.x) / d;
            const float speed = d < 750.0f ? -90.0f : d > 1000.0f ? 90.0f : 0.0f;
            if (speed != 0.0f) stickX = s8(std::lround(sx * speed)), stickY = s8(std::lround(sy * speed));
        }
        if (gu::inMem1(actor) && state != 1 && state != 2 && state != 3 && state != 4 && state != 5) {
            const Vec g = rdVec(actor + kActPos);
            const Vec right{rdf(kCamera + kCamViewMtx), rdf(kCamera + kCamViewMtx + 4), rdf(kCamera + kCamViewMtx + 8)};
            const float dx = g.x - l.x, dz = g.z - l.z, d = std::max(std::hypot(dx, dz), 1.0f);
            const float sx = (dx * right.x + dz * right.z) / d, sy = (dx * right.z - dz * right.x) / d;
            // Tired (13): walk up facing him. Flashed or on the nozzle (6, 7, 10 in a test): pull away.
            const bool pull = state == 6 || state == 7 || state == 10;
            // Tired: the light stunned him from 7 tiles in a test, while up at the table (4.4 away)
            // it did not: turn to him (a small push turns Luigi) and walk only from far off.
            // A heading written into him did not hold while he stood (a test faced away at cos -0.91 for a
            // whole tired spell): a gentle push toward him turns him, as a player would.
            const float speed = pull ? -120.0f : d > 700.0f ? 110.0f : d > 500.0f ? 50.0f : 0.0f;
            stickX = s8(std::lround(sx * speed));
            stickY = s8(std::lround(sy * speed));
            sDodge = 0;
            // The vacuum once he is no longer just tired (stunned or on the nozzle), or late in it.
            if (pull) {  // the vacuum puts the light out: only once he is stunned
                button |= PAD_TRIGGER_R;
                triggerRight = 0xFF;
            }
            static u64 sLogAt = 0;
            if (SDL_GetTicks() - sLogAt > 500) {
                sLogAt = SDL_GetTicks();
                log("[access] Mr. Luggs test: state %u for %llu ms, %.0f away, facing him at cos %.2f", state, (unsigned long long)(SDL_GetTicks() - sChaseAt), d,
                    (rdf(luigi + kFacing) * dx + rdf(luigi + kFacing + 8) * dz) / d);
            }
        }
    }
    const u32 ball = st + 0x174;
    const bool flying = rd32(ball + 0xB4) == 1;
    if (!flying) {
        sLastFlying = 0;
        return;
    }
    const Vec f = rdVec(ball);
    const float vx = rdf(ball + 0x18), vz = rdf(ball + 0x20);
    const float speed = std::hypot(vx, vz);
    const Vec right{rdf(kCamera + kCamViewMtx), rdf(kCamera + kCamViewMtx + 4), rdf(kCamera + kCamViewMtx + 8)};
    const float dx = f.x - l.x, dz = f.z - l.z, dist = std::max(std::hypot(dx, dz), 1.0f);
    // The beat: faster as it comes nearer, from where it is.
    if (port::settings().accessibility.cueThrown) {
        const Target t{Kind::Thrown, f, ball, 0, 0};
        pulse(sFireball, &t, l, 2, 10);
    }
    // Once per fireball: wait until it moves, so its line is known.
    const u32 key = u32(sCount);
    if (sLastFlying == 0 && speed > 0.5f) {
        sLastFlying = key + 1;
        sCount++;
        // Unit normal to its path, pointing to the side Luigi is on (away from the line).
        float px = -vz / speed, pz = vx / speed;
        const float off = (l.x - f.x) * px + (l.z - f.z) * pz;
        if (off < 0.0f) px = -px, pz = -pz;
        // Aimed straight at him, either side does: the one with open floor (in a test the same side was
        // said every time while Luigi stood against the table, and every fireball hit). Open: no wall
        // or furniture within 60 to 240 of him that way.
        auto open = [&](float sx, float sz) {
            int n = 0;
            for (float d = 60.0f; d <= 240.0f; d += 60.0f) {
                float y;
                n += nav::floorAt(l.x + sx * d, l.z + sz * d, l.y, y) && !nav::floorClosed(l.x + sx * d, l.z + sz * d, l.y);
            }
            return n;
        };
        const int here = open(px, pz), there = open(-px, -pz);
        if (there > here && (std::fabs(off) < 60.0f || here < 2)) px = -px, pz = -pz;
        // As the stick sees it: x along the camera's right axis, y ahead.
        const float sx = px * right.x + pz * right.z, sy = px * right.z - pz * right.x, sl = std::max(std::hypot(sx, sy), 1e-3f);
        sDodgeX = sx / sl;
        sDodgeY = sy / sl;
        sDodge = 20;
        const char* word = std::fabs(sDodgeX) >= std::fabs(sDodgeY) ? (sDodgeX < 0.0f ? "left" : "right") : (sDodgeY > 0.0f ? "forward" : "back");
        if (port::settings().accessibility.bossSpeech) say(std::string("Fireball, go ") + word, true);
        log("[access] Mr. Luggs: fireball %u, %.0f away, line off by %.0f, dodge %s (stick %.2f,%.2f), open %d of 4 that way, %d the other", sCount, dist, std::fabs(off), word, sDodgeX, sDodgeY,
            open(px, pz), open(-px, -pz));
    }
}

void worldFrame(std::uint16_t& button, std::int8_t& stickX, std::int8_t& stickY, std::int8_t& substickX, std::int8_t& substickY, std::uint8_t& triggerLeft, std::uint8_t& triggerRight) {
    const auto& set = port::settings().accessibility;
    if (!active()) return;
    if (sSwallowPress) {
        if (button & (PAD_BUTTON_A | PAD_BUTTON_B)) {
            button &= u16(~(PAD_BUTTON_A | PAD_BUTTON_B));
            if (std::getenv("LM_ACCESS_WORLD_LOG")) std::printf("[world] held press kept from the game\n");
        }
        else sSwallowPress = false;
    }
    filterChord(button);
    if (port::usCodeFeature() != port::Avail::Yes) return;
    const u32 luigi = rd32(kActorSlots);
    // Test aid LM_ACCESS_HEADING_LOG=1: Luigi's heading candidates against his facing, twice a second.
    if (std::getenv("LM_ACCESS_HEADING_LOG") && gu::inMem1(luigi)) {
        static u64 sAt = 0;
        if (SDL_GetTicks() - sAt > 500) {
            sAt = SDL_GetTicks();
            const float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8);
            std::string words;
            for (u32 o = 0x80; o < 0x98; o += 2) words += " " + std::to_string(rd16(luigi + o));
            std::printf("[heading] facing %.2f,%.2f (angle %u) stick %d,%d c %d,%d +0x80..:%s\n", fx, fz, u32(std::lround(std::atan2(fx, fz) * 65536.0f / 6.2831853f)) & 0xFFFF, stickX, stickY, substickX, substickY, words.c_str());
        }
    }
    // Ghost catches, said as the game's capture list (Luigi +0x11EC count, +0x11F0 types) grows. Message
    // 21 came too late for this with portrait ghosts (Slim was never said), and carries no type. A new
    // game, a loaded file or Luigi's actor changing (a map load) starts over; a jump of more than three
    // at once is the list being filled in, not catches. Boos are said from their own bits
    // (gameplay_hooks.cpp, booCaught).
    {
        constexpr u32 kCaughtCount = 0x11EC, kCaughtTypes = 0x11F0, kCaughtMax = 64;
        static u32 sSeen = 0, sRunSeen = ~0u, sLuigiSeen = 0;
        const u32 count = rd32(luigi + kCaughtCount);
        if (count <= kCaughtMax) {
            if (runCount() != sRunSeen || luigi != sLuigiSeen || count < sSeen) {
                sRunSeen = runCount();
                sLuigiSeen = luigi;
            } else if (count > sSeen && count - sSeen <= 3) {
                for (u32 i = sSeen; i < count; i++) {
                    const u32 type = rd32(luigi + kCaughtTypes + i * 4);
                    if (type != kTypeBoo && type != kTypeBigBoo) ghostCaught(type);
                }
            }
            sSeen = count;
        }
    }
    if (!gu::inMem1(luigi)) {
        nav::cancel("no Luigi");
        return;
    }
    keepHearts();
    searchView(luigi, stickX, stickY);
    // The training room is one long event script, with Luigi free through it.
    const bool scripted = rd32(kCurMap) != kTrainingMap && (rd32(kEvent + kEventCursor) != 0 || rd32(kMenuOff) != 0);
    if (scripted || gamePaused()) {  // Luigi is not free to move
        nav::cancel("event or pause");
        return;
    }

    refillHealth(luigi);
    const u32 room = rd32(luigi + kActRoom) >> 24;
    noteRoom(room);
    if (room != sLastRoom) {
        sLastRoom = room;
        sReached.clear();
        sAutoPresses.clear();
    }
    const Vec l = rdVec(luigi + kActPos);
    const u32 roomTable = rd32(kRoomTable);
    const u32 nameIndex = gu::inMem1(roomTable) ? rd8(roomTable + room * 0x30 + 3) : room;
    const u32 lights = rd32(kRoomLights);
    // Test aid LM_ACCESS_TEST_CLEAR=1: every room Luigi enters counts as cleared. =r<number>: only that
    // room number (r43, the Astral Hall, before the Observatory's telescope).
    static const char* sClearSpec = std::getenv("LM_ACCESS_TEST_CLEAR");
    static const bool sTestClear = sClearSpec != nullptr && (sClearSpec[0] != 'r' || u32(std::atoi(sClearSpec + 1)) == ~0u);
    static const u32 sClearOnly = sClearSpec != nullptr && sClearSpec[0] == 'r' ? u32(std::atoi(sClearSpec + 1)) : ~0u;
    if (sClearOnly != ~0u && gu::inMem1(lights)) wr8(lights + sClearOnly * kRoomLightSize + kRoomLightByte, rd8(lights + sClearOnly * kRoomLightSize + kRoomLightByte) | kRoomLightBit);
    if (sTestClear && gu::inMem1(lights)) wr8(lights + room * kRoomLightSize + kRoomLightByte, rd8(lights + room * kRoomLightSize + kRoomLightByte) | kRoomLightBit);
    const bool cleared = gu::inMem1(lights) && (rd8(lights + room * kRoomLightSize + kRoomLightByte) & kRoomLightBit) != 0;
    const Target* item = nullptr;
    const Target* door = nullptr;
    const Target* ghost = nullptr;
    const Target* banana = nullptr;
    const Target* toad = nullptr;
    const Target* thrown = nullptr;
    const Target* horse = nullptr;
    const Target* npc = nullptr;
    const Target* bossTarget = nullptr;
    const Target* miniBoss = nullptr;  // the nearest portrait ghost showing in the room
    const Target* medal = nullptr;
    const Target* mario = nullptr;  // one of Mario's items, its own beacon
    const Target* spirit = nullptr;
    const std::vector<Target> targets = scan(luigi);
    for (const Target& t : targets) {
        const float dist = flatDistance(t.pos, l);
        // The chest with a medal keeps its own beacon until the medal is taken.
        if (t.kind == Kind::Chest && t.type == kMedalChest) {
            if (set.cueMedal && (!medal || dist < flatDistance(medal->pos, l))) medal = &t;
            continue;
        }
        if (t.kind == Kind::Spirit) {
            if (set.cueSpirit && (!spirit || dist < flatDistance(spirit->pos, l))) spirit = &t;
            continue;
        }
        // A Spark bursts in the vacuum: a warning, and no ghost tone to lead Luigi to it.
        if (t.kind == Kind::Ghost && (t.type == kTypeSpark1 || t.type == kTypeSpark2)) {
            static u64 sSparkAt = 0;
            if (dist < 500.0f && (sSparkAt == 0 || SDL_GetTicks() - sSparkAt > 60000) && (sSparkAt = SDL_GetTicks())) say("Spark nearby. Do not vacuum it: spray it with water or fire, or keep away until it bursts.", false);
            continue;
        }
        if (t.kind == Kind::MarioItem) {
            if (set.cueMarioItem && (!mario || dist < flatDistance(mario->pos, l))) mario = &t;
            continue;
        }
        if (t.kind != Kind::Ghost && !cueOn(t.kind)) continue;  // the ghost's own cue is chosen below
        if (t.kind == Kind::Thrown && t.id == sHeldId) continue;  // in the vacuum: no need to find it
        // Chauncey's rocking horses have their own beacon: they come at Luigi and cannot be caught.
        if (t.kind == Kind::Thrown && (t.type == 66 || t.type == 67)) {
            if (cueOn(Kind::Horse) && (!horse || dist < flatDistance(horse->pos, l))) horse = &t;
            continue;
        }
        if (t.kind != Kind::Ghost && t.kind != Kind::Banana && t.kind != Kind::Thrown && t.kind != Kind::Boss) {
            if (t.id && dist < (solid(t.kind) ? kSolidReach : 70.0f)) sReached.insert(t.id);
            else if (t.id && t.kind != Kind::Chest && dist > kRearm) sReached.erase(t.id);
            if (t.id && sReached.count(t.id)) continue;
        }
        // A portrait ghost has the boss tone while it is far, so it can be found among the others.
        // Melody in her seat too: the user counts her a mini boss, not a person.
        if ((t.kind == Kind::Ghost && isPortraitGhost(t.type)) || (t.kind == Kind::Npc && t.type == kTypeMelody)) {
            if (!miniBoss || dist < flatDistance(miniBoss->pos, l)) miniBoss = &t;
            continue;
        }
        const Target*& best = t.kind == Kind::Door ? door : t.kind == Kind::Ghost ? ghost : t.kind == Kind::Banana ? banana : t.kind == Kind::Toad ? toad : t.kind == Kind::Thrown ? thrown : t.kind == Kind::Npc ? npc : t.kind == Kind::Boss ? bossTarget : item;
        if (!best || dist < flatDistance(best->pos, l)) best = &t;
    }
    // Near enough to fight, a portrait ghost goes back to the ghost tone, which tells the aim.
    Target miniTone{};
    bool miniFar = false;
    if (miniBoss) {
        if (flatDistance(miniBoss->pos, l) < kAimReach && miniBoss->kind == Kind::Ghost) {
            if (!ghost || flatDistance(miniBoss->pos, l) < flatDistance(ghost->pos, l)) ghost = miniBoss;
        } else if (cueOn(Kind::Boss)) {
            miniTone = *miniBoss;
            miniTone.kind = Kind::Boss;
            miniFar = true;
        }
    }
    // One of Mario's items has come out: said once each, with its own sound. Madame Clairvoya wants all five.
    {
        static std::set<u32> sMarioSaid;
        for (const Target& t : targets)
            if (t.kind == Kind::MarioItem && sMarioSaid.insert(t.id).second) {
                if (set.cueMarioItem) playTone(sMario, Kind::MarioItem, 0.0f, 1.0f);
                say(std::string(marioWord(t.type)) + " is here. Walk into it or vacuum it to take it. It is in Go to under Treasure.", false);
            }
    }
    // The boss, whatever its cue is set to: the walk and the lock do not depend on hearing it.
    const Target* lockBoss = pickBoss(targets, l);
    sLockBossSet = lockBoss != nullptr;
    const bool open = bossOpen(lockBoss);
    {
        // The boss that was open, by name: in Bowser's fight the pick moves back to the suit when King
        // Boo closes, and it is King Boo who has recovered.
        static bool sWasOpen = false;
        static u32 sOpenType = 0;
        if (open && !sWasOpen) log("[access] the boss can be vacuumed");
        // Bogmire opens only when a thrown shadow hits him: the moment to vacuum (the user asked for it).
        if (open && !sWasOpen && lockBoss->type == 213 && set.bossSpeech) {
            say("Shadow hit Bogmire. Vacuum him now.");
            sBossHitAt = SDL_GetTicks();
        }
        if (sWasOpen && !open && rd32(luigi + kFishedGhost) == 0 && sOpenType != 0) say(std::string(bossWord(sOpenType)) + " has recovered.", false);
        if (open) sOpenType = lockBoss->type;
        sWasOpen = open;
    }
    if (lockBoss) sLockBoss = lockBoss->pos;
    // What the Go to menu offers, and the walk in progress.
    std::vector<nav::Object> objects;
    if (lockBoss) objects.push_back({nav::Category::Bosses, lockBoss->pos.x, l.y, lockBoss->pos.z, lockBoss->id, kBossStop, bossWord(lockBoss->type)});  // it may be in the air: the walk is on the floor
    else if (miniBoss && miniBoss->kind == Kind::Ghost) objects.push_back({nav::Category::Bosses, miniBoss->pos.x, l.y, miniBoss->pos.z, miniBoss->id, kBossStop, ghostWord(miniBoss->type)});
    if (lockBoss || (miniBoss && miniBoss->kind == Kind::Ghost)) objects.back().height = (lockBoss ? lockBoss : miniBoss)->pos.y;  // which way to tilt the vacuum
    // Shivers, in Bosses while he paces Luigi's hallway: the walk follows him, and says what to do there.
    if (!lockBoss && sShiversHere && sShiversRoom == room && rd32(kCurMap) == kMansionMap && !nameLit(kButlersRoom)) {
        nav::Object o{nav::Category::Bosses, sShiversPos.x, l.y, sShiversPos.z, sShiversId, kShiversStop, "Shivers"};
        o.arrive = rd32(luigi + kLuigiElement) == kElementFire
                       ? "Turn until the aim tone rises, then hold the right stick up and spray fire at his candle with the left trigger."
                       : "He needs fire on his candle, and you have no fire now.";
        objects.push_back(o);
    }
    const std::vector<Stand> stands = candleStands(room);
    if (watchCandles(room, nameIndex, stands)) noticeCue(Cue::Candle);  // the notice channel is played from the render thread
    for (const Stand& s : stands)
        if (nameIndex == kParlor ? !cleared && s.lit > 0 && s.pos.z < kParlorPortrait : s.out > 0) {
            objects.push_back({nav::Category::Candles, s.pos.x, l.y, s.pos.z, s.key, kCandleAimReach, nameIndex == kParlor ? "Lit candle stand" : "Unlit candle stand"});  // the flames are high up; the walk is on the floor
            objects.back().aim = nameIndex == kParlor ? nav::Aim::Vacuum : nav::Aim::Fire;  // the Parlor's are vacuumed out
            objects.back().aimY = s.pos.y;  // the flames
        }
    if (rd32(kCurMap) == kMansionMap && nameIndex == kTwinsRoom) twinBoxes(luigi, l, button, triggerRight, objects);
    for (const Target& t : targets) {
        if (t.kind == Kind::Spirit) {
            objects.push_back({nav::Category::Elements, t.pos.x, l.y, t.pos.z, t.id, kSpiritAimReach, t.type == kTypeFireSpirit ? "Fire spirit" : t.type == kTypeIceSpirit ? "Ice spirit" : "Water spirit"});
            objects.back().aim = nav::Aim::Vacuum;  // vacuumed up for its element
            objects.back().aimY = t.pos.y;
            continue;
        }
        // Banana peels: vacuumed up, they are gone. Listed so they can be found (the Dining Room's hint
        // says to vacuum them first, and in a test Luigi slipped on one at Mr. Luggs' table and the
        // candelabra he had lit went out); the walk stops short of the peel and the lock aims the vacuum.
        if (t.kind == Kind::Banana) {
            objects.push_back({nav::Category::Thrown, t.pos.x, l.y, t.pos.z, t.id, kPeelAimReach, "Banana peel"});
            objects.back().aim = nav::Aim::Vacuum;
            objects.back().aimY = t.pos.y;
            continue;
        }
        nav::Category category;
        switch (t.kind) {
        case Kind::Door: category = nav::Category::Doors; break;
        case Kind::Money: category = nav::Category::Money; break;
        case Kind::Heart: category = nav::Category::Hearts; break;
        case Kind::Key: category = nav::Category::Keys; break;
        case Kind::Chest: category = nav::Category::Chests; break;
        case Kind::Treasure: category = nav::Category::Treasure; break;
        case Kind::MarioItem: category = nav::Category::Treasure; break;
        case Kind::Toad: category = nav::Category::Toads; break;
        case Kind::Npc: category = t.type == kTypeMelody ? nav::Category::Bosses : nav::Category::People; break;
        case Kind::Thrown: category = nav::Category::Thrown; break;
        default: continue;
        }
        // Nana's yarn still in its basket (about 170 above the floor) cannot be vacuumed from there: the
        // basket is the way (A tips it over), so the balls are listed once they are on the floor.
        if (t.kind == Kind::Thrown && t.type >= 170 && t.type <= 172 && t.pos.y - l.y > 100.0f) continue;
        if (t.kind == Kind::Door && t.open && nameIndex == kCourtyard && doorName(t.leadsTo).find("Well") != std::string::npos) continue;  // the Well entry climbs down
        std::string note = t.kind == Kind::Door && beenIn(t.leadsTo) ? "visited" : "";
        // Doors the Boos seal (eldoor09 and eldoor10 stand at them): with too few Boos caught, a Boo sends
        // Luigi back to the Foyer from the Balcony's. Said until he has been through (guides: 20 and 40).
        if (t.kind == Kind::Door && !t.open && note.empty()) {
            const std::string behind = doorName(t.leadsTo);
            const int want = behind == "Balcony door" ? 20 : behind == "Secret Altar door" ? 40 : 0;
            const int boos = boosCaught();
            if (want && boos < want)
                note = "sealed by the Boos until you have caught " + std::to_string(want) + (boos >= 0 ? ", you have " + std::to_string(boos) : "");
        }
        std::string name = t.kind == Kind::MarioItem ? std::string(marioWord(t.type)) : t.kind == Kind::Chest && t.type == kMedalChest ? "Element medal chest" : t.kind == Kind::Door ? doorName(t.leadsTo) : t.kind == Kind::Npc ? (t.type == kTypeMelody ? "Melody Pianissima" : "Professor") : t.kind == Kind::Thrown ? thrownWord(t.type) : std::string();
        if (t.open) name = name.size() > 5 ? "Way to " + name.substr(0, name.size() - 5) : "Way through";  // "Hallway door"
        objects.push_back({category, t.pos.x, t.pos.y, t.pos.z, t.id, t.open ? 0.0f : t.kind == Kind::Door ? kDoorPress : t.kind == Kind::Chest ? kChestPress : t.kind == Kind::Toad || t.kind == Kind::Npc ? kToadPress : t.kind == Kind::Thrown ? kThrownReach : 0.0f, name, t.open, note});
        if (t.kind == Kind::Thrown) objects.back().height = t.pos.y;  // vacuumed: which way to tilt
        // A chest's front, from its heading (+0x88, 0x10000 a turn), so Go to tries that side first.
        if (t.kind == Kind::Chest && t.id) {
            const float turn = float(rd16(t.id + 0x88)) * (6.2831853f / 65536.0f);
            objects.back().frontX = std::sin(turn);
            objects.back().frontZ = std::cos(turn);
        }
    }
    float box[4] = {-1e9f, -1e9f, 1e9f, 1e9f};
    roomBox(room, box);
    // Mr. Luggs' food and the doors an element unblocks (the Kitchen's burning door to the Boneyard):
    // neither is in the scan's lists. In the Go to menu, and the food takes the vacuum lock.
    Target food{};
    bool foodHere = false;
    s32 foodLeft = 0;
    if (rd32(kCurMap) == kMansionMap) {
        for (u32 i = 1; i < kActorSlotCount; i++) {
            const u32 a = rd32(kActorSlots + 4 * i);
            if (!gu::inMem1(a)) continue;
            const u32 type = rd32(a + kActType);
            // eldoor01 the Kitchen's door to the Boneyard, eldoor02 the Tea Room's. The other eldoors are the
            // Boo-sealed doors (their arg0 is the room behind: 42 Washroom, 59 Balcony), not fire.
            if (type != kTypeFood && type != kTypeFireDoor1 && type != kTypeFireDoor2) continue;
            const Vec p = rdVec(a + kActPos);
            static std::set<u32> sLogged;
            if (std::getenv("LM_ACCESS_WORLD_LOG") && sLogged.insert(a).second)
                std::printf("[world] %s type %u at %.0f,%.0f, its room %u, flags %08X health %d; Luigi's room %u box %.0f,%.0f to %.0f,%.0f\n", type == kTypeFood ? "food" : "element door", type, p.x, p.z,
                            rd32(a + kActRoom) >> 24, rd32(a + kActFlags), s16(rd16(a + kActHealth)), room, box[0], box[1], box[2], box[3]);
            if (p.x < -20000.0f || p.x < box[0] || p.z < box[1] || p.x > box[2] || p.z > box[3]) continue;
            if (type == kTypeFood) {
                foodLeft = s16(rd16(a + kActHealth));
                // An empty-looking plate still has servings to drain (2026-12-02: the user stopped
                // there and his fight never started), so it stays in Go to and on the lock until he is angry.
                const int servings = luggsServings();
                if (cleared || sLuggsAngry || (foodLeft <= 0 && servings <= 0)) continue;
                food = {Kind::Boss, p, a, 0, kTypeFood};
                foodHere = true;
                nav::Object o{nav::Category::Bosses, p.x, l.y, p.z, a, kFoodStop, "Mr. Luggs' food"};
                o.arrive = "Hold the right trigger to vacuum it. The nozzle turns to it.";
                o.height = p.y;
                objects.push_back(o);
                continue;
            }
            if (!(rd32(a + kActFlags) & kFireDoorBurning) || std::abs(rdf(a + kActPos + 4) - l.y) > 300.0f) continue;
            // Named by the door it blocks: the nearest door record.
            std::string name = "Burning door";
            float nearest = 400.0f;
            for (const Target& t : targets)
                if (t.kind == Kind::Door && flatDistance(t.pos, p) < nearest) {
                    nearest = flatDistance(t.pos, p);
                    const std::string door = doorName(t.leadsTo);
                    name = door.size() > 5 && door.compare(door.size() - 5, 5, " door") == 0 ? "Burning door to the " + door.substr(0, door.size() - 5) : "Burning door";
                }
            const u32 element = rd32(luigi + kLuigiElement);
            nav::Object o{nav::Category::Elements, p.x, l.y, p.z, a, kDoorSprayReach, name};
            o.aim = nav::Aim::Water;
            o.aimY = p.y + kDoorFireHeight;
            o.arrive = element == 3 ? "Face the door and spray water at it with the left trigger until the fire is out."
                                    : "The fire needs water. Take water from the sink: after the water medal it is under Elements.";
            objects.push_back(o);
        }
    }
    // The Boneyard's sprout, in Go to (the user: help with watering). Its four stages (seed, blossom,
    // nut, withered) all stand there as actors at once, so which one shows is not known: one entry.
    bool sprout = false;
    Vec sproutPos{};
    if (rd32(kCurMap) == kMansionMap) {
        for (u32 i = 1; i < kActorSlotCount && !sprout; i++) {
            const u32 a = rd32(kActorSlots + 4 * i);
            if (!gu::inMem1(a) || rd32(a + kActRoom) >> 24 != room) continue;
            const u32 type = rd32(a + kActType);
            if (type < kTypeSeed || type > kTypeKareki) continue;
            const Vec p = rdVec(a + kActPos);
            if (p.x < -20000.0f || (rd32(a + kActFlags) & kActHidden)) continue;
            sprout = true;
            sproutPos = {p.x, p.y + 40.0f, p.z};
            const bool water = rd32(luigi + kLuigiElement) == kElementWater;
            nav::Object o{nav::Category::Furniture, p.x, l.y, p.z, 0, 160.0f, "Sprout"};
            o.aim = nav::Aim::Water;
            o.aimY = p.y + 40.0f;
            o.arrive = water ? "Spray water at it with the left trigger: the nozzle turns to it. Water it again after each boss." : "It needs water: the faucet beside it is the water source.";
            objects.push_back(o);
        }
    }
    // The food's health in quarters, and the moment it is gone, which starts his fireballs.
    {
        static s32 sFoodStep = 4;
        static bool sFoodSeen = false;
        if (nameIndex == kDiningRoom && !cleared && foodLeft > 0) {
            const s32 step = (foodLeft * 4 + 99) / 100;
            if (sFoodSeen && step < sFoodStep) say("Food " + std::to_string(foodLeft) + " percent left", false);
            if (sFoodSeen && step > sFoodStep) say("More food. Catch the waiters so they cannot bring it.", false);
            sFoodStep = step;
            sFoodSeen = true;
        } else if (nameIndex == kDiningRoom && !cleared && sFoodSeen && foodLeft <= 0) {
            sFoodSeen = false;  // the fight's own line says what comes next
            sFoodStep = 4;
        } else if (nameIndex != kDiningRoom) {
            sFoodSeen = false;
            sFoodStep = 4;
        }
        // Waiters who reach him set his servings back to 3 (seen in a test, 2026-12-02).
        static int sServingsWas = -1;
        const int servings = nameIndex == kDiningRoom && !cleared && !sLuggsAngry ? luggsServings() : -1;
        if (servings == 3 && sServingsWas > 0 && sServingsWas < 3) say("The waiters brought more food: his plate starts over.", false);
        if (servings >= 0 && servings != sServingsWas) log("[access] Mr. Luggs: servings left %d", servings);
        // What the vacuum does to his plate (the user, 2026-12-02: no word whether vacuuming the food did
        // anything): each serving gone, half of one gone, and a vacuum held near it that drains nothing.
        if (servings >= 0 && servings < sServingsWas && servings > 0)
            say(std::string(servings == 2 ? "A serving gone: two left" : "Another serving gone: one left") + ". Keep vacuuming.", true);
        static int sHalfSaid = -1;
        static float sDrainWas = 0.0f;
        static u64 sDrainAt = 0, sHeldSince = 0;
        const u32 fs = sLuggsFood.load();
        if (servings > 0 && gu::inMem1(fs)) {
            const float drained = rdf(fs + 0x1C8), size = rdf(fs + (servings == 3 ? 0x1D4 : 0x1CC));
            if (servings != sHalfSaid && size > 10.0f && drained >= size * 0.5f) {
                sHalfSaid = servings;
                say("Half a serving gone", false);
            }
            const u64 now = SDL_GetTicks();
            const bool vacuum = (button & PAD_TRIGGER_R) || triggerRight > kTriggerPressed;
            if (drained > sDrainWas + 0.01f || drained < sDrainWas - 0.01f || !vacuum || !foodHere) sDrainAt = now;
            if (!vacuum) sHeldSince = 0;
            else if (!sHeldSince) sHeldSince = now;
            sDrainWas = drained;
            static u64 sMissSaid = 0;
            if (vacuum && foodHere && now - sDrainAt > 2500 && now - sMissSaid > 8000) {
                sMissSaid = now;
                say("The vacuum is not reaching his plate. Stand close in front of the table and point the vacuum at the food: Mr. Luggs' food, under Bosses in Go to.", false);
            }
        }
        if (servings != sServingsWas && servings == 3) sHalfSaid = -1;
        sServingsWas = servings;
    }
    // Ghosts left in a dark room, hidden ones too, said as the count falls (the user asked how many
    // the Courtyard's well waits on).
    {
        int here = 0;
        for (u32 i = 1; i < kActorSlotCount; i++) {
            const u32 a = rd32(kActorSlots + 4 * i);
            if (!gu::inMem1(a) || rd32(a + kActRoom) >> 24 != room || rdf(a + kActPos) < -20000.0f) continue;
            if (roomGhost(rd32(a + kActType))) here++;  // hidden ones too: their health is 0 until they come out
        }
        static u32 sCountRoom = ~0u;
        static int sLast = -1;
        if (room != sCountRoom || cleared) {
            sCountRoom = room;
            sLast = cleared ? -1 : here;
        } else if (here < sLast) {
            sLast = here;
            if (here > 0) say(std::to_string(here) + (here == 1 ? " ghost left in this room" : " ghosts left in this room"), false);
        } else if (here > sLast) {
            sLast = here;
        }
        sGhostsHere = cleared ? 0 : here;
    }
    // The Courtyard's well: in Go to, and open once flag 27 is set.
    if (nameIndex == kCourtyard && rd32(kCurMap) == kMansionMap) {
        nav::Object o{nav::Category::Furniture, kWellX, l.y, kWellZ, 0, 130.0f, "Well"};
        const int left = sGhostsHere;
        o.arrive = flagOn(kFlagWellOpen) ? "Press A to climb down into it."
                   : left > 0         ? "It stays shut until the ghosts here are caught: " + std::to_string(left) + " left."
                                      : "It is shut for now.";
        objects.push_back(o);
    }
    // Biff Atlas: his AI state, logged on each change, to find where a punching bag's hit shows.
    for (const Target& t : targets)
        if (t.kind == Kind::Ghost && t.type == kTypeBiff) {
            const u32 thought = thoughtOf(t.id);
            const u32 strategy = thought ? rd32(thought + kAiStrategy) : 0;
            static u32 sState = ~0u;
            static s32 sHp = -1;
            const u32 state = gu::inMem1(strategy) ? rd16(strategy + 0xE) : 0xFFFF;
            const s32 hp = s16(rd16(t.id + kActHealth));
            // Punching bag hits: his strategy (vtable 0x8036C350) counts them in the byte at +0x1C4, and
            // he falls with his heart out when it reaches the byte at 0x804D4C61 (3). fn_8010E9CC.
            constexpr u32 kBiffStrategy = 0x8036C350, kBiffHits = 0x1C4, kBiffHitsNeeded = 0x804D4C61;
            static u32 sBiff = 0, sHits = 0;
            if (gu::inMem1(strategy) && rd32(strategy) == kBiffStrategy) {
                const u32 hits = rd8(strategy + kBiffHits), needed = rd8(kBiffHitsNeeded);
                if (t.id != sBiff) sBiff = t.id;
                else if (hits > sHits && set.bossSpeech && needed > 0)
                    say(hits >= needed ? "Hit " + std::to_string(hits) + " of " + std::to_string(needed) + ", he is down."
                                       : "Hit " + std::to_string(hits) + " of " + std::to_string(needed) + ". Get clear, he swings at you.",
                        false);
                sHits = hits;
            }
            if (state != sState || hp != sHp) log("[access] Biff Atlas state %X health %d at %.0f,%.0f,%.0f", state, hp, t.pos.x, t.pos.y, t.pos.z);
            // Test aid LM_ACCESS_BIFF_HITS=<n>: his hit count starts at n.
            if (const char* v = std::getenv("LM_ACCESS_BIFF_HITS"); v && state == 2 && sState != 2 && gu::inMem1(strategy)) wr8(strategy + 0x1C4, u8(std::atoi(v)));
            sState = state;
            sHp = hp;
        }
    // Mr. Luggs' fight, step by step (the user: no word of what to do at any point). From what is in
    // play: candles out, waiters showing (they are faded out until he eats), food left, then his temper.
    int waiters = 0;
    const Target* luggs = nullptr;
    for (const Target& t : targets)
        if (t.kind == Kind::Ghost && t.type == kTypeWaiter) waiters++;
        else if (t.kind == Kind::Ghost && t.type == kTypeLuggs) luggs = &t;
    int candlesOut = 0;
    for (const Stand& s : stands) candlesOut += s.out > 0;
    if (nameIndex != kDiningRoom || cleared) sLuggsWaitersSeen = sLuggsAngry = false;
    else if (waiters > 0) sLuggsWaitersSeen = true;
    if (nameIndex == kDiningRoom && !cleared && luggs) sLuggsSeenAt = SDL_GetTicks();
    luggsFireball(luigi, l, nameIndex == kDiningRoom && !cleared && luggs, stickX, stickY, button, triggerRight);
    nozzleTilt(luigi, (button & (PAD_TRIGGER_R | PAD_TRIGGER_L)) || triggerRight > kTriggerPressed);
    if (nameIndex == kDiningRoom && !cleared && set.bossSpeech) {
        const bool fire = rd32(luigi + kLuigiElement) == kElementFire;
        std::string phase;
        if (candlesOut > 0)
            phase = std::string("Mr. Luggs is waiting for his dinner. Light the candelabras on each side of him with fire, using the left trigger. They are under Candles in Go to.") +
                    (fire ? ""
                     : hasMedal(kElementFire) ? " You have no fire now: vacuum a torch at either end of the room to draw out a fire spirit, then vacuum the spirit. The torches are under Elements in Go to, as Fire spirit source."
                                              : " Fire needs the fire medal, from the chest in the Mirror Room. Then the torches at each end of this room give fire spirits.");
        else if (const int servings = luggsServings(); servings > 0 && servings < 3 && !sLuggsAngry)
            // The game's count (fn_8014BFB0): his plate looks empty after the first serving, but the
            // vacuum keeps draining it; at 0 he gets angry. Waiters who reach him start it over.
            phase = std::string("Keep the vacuum on his plate, even though it looks empty: ") + (servings == 1 ? "one more serving" : "two more servings") +
                    " and he gets angry." + (waiters > 0 ? " A waiter is coming with more food, which starts his plate over: keep vacuuming fast." : "");
        else if (waiters > 0)
            phase = waiters == 1 ? "A waiter is bringing his food. Flash it and vacuum it." : "Two waiters are bringing his food. Flash and vacuum them first, so the food stops coming.";
        else if (foodLeft > 0)
            // Before any waiter has shown, they are not "gone": he is eating (the candles were said as
            // the waiters' going in a test, 2026-11-26).
            // No word on the waiters: whether they were seen could not be told reliably (it said "the
            // waiters are gone" when none had come, 2026-11-26).
            phase = "Vacuum his food: stand in front of the table and hold the right trigger, and the nozzle turns to it. It is under Bosses in Go to.";
        else if (luggs)
            // An empty plate is not the end of his meal: in tests waiters came with more after it
            // (2026-12-01), so this says both what comes and what ends it.
            phase = "Vacuum his plate: stand in front of the table and hold the right trigger. It is under Bosses in Go to.";
        // His temper, from his strategy's state (2026-12-02): 4 angry, 3 aiming and 5 spitting fireballs.
        if (const u32 st = sLuggsStrategy.load(); luggs && gu::inMem1(st)) {
            const u32 state = rd16(st + 0xE);
            // Once angry he stays so (the plate line came back between volleys in a test). State 13 (0xD)
            // follows his last volley (volleys done reaching the limit, 5): tired for about 120 frames
            // (4 s) with his heart out, then back to state 3 for a volley of five if he was not caught.
            static u32 sTiredWas = 0;
            if (state == 3 || state == 4 || state == 5 || state == 13) sLuggsAngry = true;
            if (state == 13 && sTiredWas != 13) {
                // Where he is, by the camera as the stick goes, in the scanner's 100-unit tiles: he is
                // out only about 4 s, and in tests Luigi had dodged 1300 away.
                const Vec right{rdf(kCamera + kCamViewMtx), rdf(kCamera + kCamViewMtx + 4), rdf(kCamera + kCamViewMtx + 8)};
                const float dx = luggs->pos.x - l.x, dz = luggs->pos.z - l.z;
                const float side = dx * right.x + dz * right.z, ahead = dx * right.z - dz * right.x;
                const int tiles = std::max(1, int(std::lround(std::hypot(dx, dz) / 100.0f)));
                const char* way = std::fabs(side) > std::fabs(ahead) ? (side < 0.0f ? "left" : "right") : (ahead > 0.0f ? "ahead" : "behind");
                say(std::string("He is tired and his heart shows, ") + std::to_string(tiles) + (tiles == 1 ? " tile " : " tiles ") + way +
                        ". Tilt the left stick toward him to face him, keep the light on him, then hold the right trigger to vacuum him.", true);
                log("[access] Mr. Luggs: tired, heart out");
            } else if (state == 6 && sTiredWas != 6)
                say("Mr. Luggs stunned. Hold the right trigger to vacuum him, and pull away from him.", true);
            else if (sTiredWas == 13 && state == 3)
                say("He got his breath back. Dodge one more volley of five and he tires again.", false);
            sTiredWas = state;
            if (sLuggsAngry)
                phase = std::string("He is angry and spits fireballs. Each one beats from where it is, and you hear which way to step. ") + (set.luggsVolleyKept ? "Five volleys and he tires, even if some touch you. " : "One that touches you starts his volley over: dodge a whole volley and he tires. ") +
                        "Stay 8 to 10 tiles from his table: closer, they come too fast to step aside. When he tires, face him from there with the light on.";
            if (state == 13) phase.clear();
            // Close to him a fireball hits as it leaves his mouth (a test stood 290 to 340 away and was
            // hit 20 times running, no fireball seen in flight).
            if (state == 3 || state == 5) {
                static u64 sCloseAt = 0;
                if (flatDistance(luggs->pos, l) < 400.0f && SDL_GetTicks() - sCloseAt > 6000) {
                    sCloseAt = SDL_GetTicks();
                    say("Too close to Mr. Luggs: back away from his table, so his fireballs give you time to step aside.", false);
                }
            }
            // Test aid LM_ACCESS_TEST_LUGGS_ANGRY=<s>: that long after his plate is empty and in state 1
            // or 2, his next state is set to 4 (angry; setNextState writes +0xC), for tests of the
            // fireballs when the test bot does not catch the waiters.
            if (const char* v = std::getenv("LM_ACCESS_TEST_LUGGS_ANGRY")) {
                static u64 sEmptySince = 0;
                if (foodLeft > 0 || (state != 1 && state != 2)) sEmptySince = 0;
                else if (!sEmptySince) sEmptySince = SDL_GetTicks();
                else if (SDL_GetTicks() - sEmptySince > u64(std::atoi(v)) * 1000) {
                    wr16(st + 0xC, 4);
                    sEmptySince = 0;
                    log("[access] Mr. Luggs: test aid made him angry");
                }
            }
            static u32 sStateWas = ~0u;
            if (state != sStateWas) log("[access] Mr. Luggs: state %u, volley left %u, volleys done %u", state, rd8(st + 0x155), rd8(st + 0x16A));
            sStateWas = state;
        }
        static std::string sPhase, sSaid;
        static u64 sSince = 0;
        const u64 now = SDL_GetTicks();
        if (phase != sPhase) {
            sPhase = phase;
            sSince = now;
        }
        if (!phase.empty() && phase != sSaid && now - sSince > 900) {
            sSaid = phase;
            say(phase, false);
            log("[access] Mr. Luggs: %s (candles out %d, waiters %d, food %d)", phase.c_str(), candlesOut, waiters, foodLeft);
        }
        // What puts a flame out, for the log: where Luigi stood and faced, and whether the vacuum ran
        // (the game's vacuum blows candle flames out through a collision check, fn_8008B670, 2026-12-01).
        {
            static std::map<u32, int> sOutWas;
            const bool vacuum = (button & PAD_TRIGGER_R) || triggerRight > kTriggerPressed;
            const float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8), fl = std::max(std::hypot(fx, fz), 1e-3f);
            for (const Stand& st : stands) {
                auto it = sOutWas.find(st.key);
                if (it != sOutWas.end() && st.out > it->second) {
                    const float dx = st.pos.x - l.x, dz = st.pos.z - l.z, d = std::max(std::hypot(dx, dz), 1.0f);
                    log("[access] Mr. Luggs: a flame went out at %.0f,%.0f; Luigi %.0f away, facing it at cos %.2f, vacuum %s (guard: %s)", st.pos.x, st.pos.z, d,
                        (dx * fx + dz * fz) / (d * fl), vacuum ? "on" : "off", sGuardState);
                }
                sOutWas[st.key] = st.out;
            }
        }
        // His health by quarters, once he can be caught.
        static s32 sStep = 4;
        if (luggs) {
            const s32 hp = s16(rd16(luggs->id + kActHealth));
            const s32 step = (hp * 4 + 99) / 100;
            if (hp > 0 && step < sStep) say("Mr. Luggs, health " + std::to_string(hp), false);
            sStep = hp > 0 ? step : 4;
        }
    }
    auditRooms();
    dumpDoors();
    const u32 rooms = rd32(kRoomTable);
    nav::publish(objects, l.x, l.y, l.z, rd32(kCurMap), room, gu::inMem1(rooms) ? rd8(rooms + room * 0x30 + 3) : room, box[0], box[1], box[2], box[3]);
    roomTour(luigi, l);
    {
        std::vector<std::array<float, 3>> peels;
        for (const Target& t : targets)
            if (t.kind == Kind::Banana) peels.push_back({t.pos.x, t.pos.y, t.pos.z});
        nav::setHazards(std::move(peels));
    }
    const bool wasPressed = sAHeld;
    sAHeld = (button & PAD_BUTTON_A) != 0;
    if (sAHeld && !wasPressed) {
        nav::pressedA(l.x, l.z, rdf(luigi + kFacing), rdf(luigi + kFacing + 8), !cleared);
        for (const Target& t : targets)
            if (t.kind == Kind::Chest && flatDistance(t.pos, l) < kChestPress) nav::noteVisited(t.id);
    }
    const bool walking = nav::drive(rdf(kCamera + kCamViewMtx), rdf(kCamera + kCamViewMtx + 8), button, stickX, stickY);

    static const bool sLog = std::getenv("LM_ACCESS_WORLD_LOG") != nullptr;
    if (sLog) {
        static u32 sN = 0;
        if (sN++ % 60 == 0)
            std::printf("[world] medal %.0f, spirit %.0f, horse %.0f, cues muted %d\n", medal ? flatDistance(medal->pos, l) : -1.0f, spirit ? flatDistance(spirit->pos, l) : -1.0f, horse ? flatDistance(horse->pos, l) : -1.0f, int(cuesMuted())),
            std::printf("[world] luigi %.0f,%.0f,%.0f room %u: %zu targets, item %.0f, door %.0f, ghost %.0f, banana %.0f, thrown %.0f, npc %.0f, boss %.0f, tones %u\n", l.x, l.y, l.z, room,
                        targets.size(), item ? flatDistance(item->pos, l) : -1.0f, door ? flatDistance(door->pos, l) : -1.0f, ghost ? flatDistance(ghost->pos, l) : -1.0f, banana ? flatDistance(banana->pos, l) : -1.0f, thrown ? flatDistance(thrown->pos, l) : -1.0f, npc ? flatDistance(npc->pos, l) : -1.0f, bossTarget ? flatDistance(bossTarget->pos, l) : -1.0f, sPlayed);
    }
    if (set.objectSounds) {
        pulse(sItem, item, l, 8, 45);
        pulse(sDoor, door, l, 8, 45);
        pulse(sToad, toad, l, 8, 45);
        pulse(sNpc, npc, l, 8, 45);
        pulse(sBanana, banana, l, 5, 30);  // a hazard: stays on however close Luigi gets
        Target medalTone, spiritTone;
        if (medal) (medalTone = *medal).kind = Kind::Medal;
        if (spirit) spiritTone = *spirit;
        pulse(sMedal, medal ? &medalTone : nullptr, l, 6, 40);
        pulse(sSpirit, spirit ? &spiritTone : nullptr, l, 4, 30);  // they drift
        pulse(sMario, mario, l, 6, 40);
    }
    // A key that goes from beside Luigi is one he took: nothing else removes them.
    {
        static u32 sKey = 0, sKeyRoom = ~0u;
        // Which key it was: the bit that turns on among Luigi's key bits ([[Luigi+0x7F4]+4], key / 8,
        // bit key % 8; fn_800AEEA8 sets it), seen shortly before or after the key goes.
        constexpr u32 kKeyHolder = 0x7F4, kKeyBits = 4, kKeyBytes = 10, kKeyMatchReads = 90;
        static u8 sBits[kKeyBytes] = {};
        static bool sBitsKnown = false;
        static u32 sNewKey = ~0u, sRun = ~0u, sMapSeen = ~0u;
        static int sNewKeyAge = 1 << 20, sWaitKey = 0;
        const u32 holder = rd32(luigi + kKeyHolder);
        const u32 bits = gu::inMem1(holder) ? rd32(holder + kKeyBits) : 0;
        if (runCount() != sRun || rd32(kCurMap) != sMapSeen) sBitsKnown = false;  // a new game or a loaded file: not a pickup
        sRun = runCount();
        sMapSeen = rd32(kCurMap);
        sNewKeyAge++;
        if (gu::inMem1(bits)) {
            // A pickup adds one key. Several at once is the record being filled in (a load), not a pickup.
            u32 gainedKey = ~0u, gainedCount = 0;
            for (u32 i = 0; i < kKeyBytes; i++) {
                const u8 now = rd8(bits + i), gained = u8(now & ~sBits[i]);
                for (u32 b = 0; b < 8; b++)
                    if (gained & (1u << b)) {
                        gainedKey = i * 8 + b;
                        gainedCount++;
                    }
                sBits[i] = now;
            }
            if (sBitsKnown && gainedCount == 1) {
                sNewKey = gainedKey;
                sNewKeyAge = 0;
            }
            sBitsKnown = true;
        }
        const auto sayKey = [&](u32 key) {
            const u32 rooms = rd32(kRoomTable);
            keyCollected(gu::inMem1(rooms) ? rd8(rooms + sKeyRoom * 0x30 + 3) : sKeyRoom, key);
            log("[access] key %d taken in room %u", key == ~0u ? -1 : int(key), sKeyRoom);
            sNewKeyAge = 1 << 20;
        };
        u32 near = 0;
        for (const Target& t : targets)
            if (t.kind == Kind::Key && flatDistance(t.pos, l) < kKeyTaken) near = t.id;
        bool here = false;
        for (const Target& t : targets) here |= t.kind == Kind::Key && t.id == sKey;
        if (sWaitKey > 0) {  // the key went before its bit turned on
            if (sNewKeyAge == 0) {
                sWaitKey = 0;
                sayKey(sNewKey);
            } else if (--sWaitKey == 0) sayKey(~0u);
        }
        if (sKey != 0 && !here && room == sKeyRoom) {
            if (sNewKeyAge < kKeyMatchReads) sayKey(sNewKey);
            else sWaitKey = kKeyMatchReads;
        }
        sKey = near;
        sKeyRoom = room;
    }
    noticePlatform(l, nameIndex);
    // A fake door looks like any other, and hurts.
    static u32 sFakeSaid = 0;
    if (sFakeDoorNear && sFakeDoorNear != sFakeSaid) say("Fake door here. Do not open it.", false);
    if (sFakeDoorNear) sFakeSaid = sFakeDoorNear;
    // The heart on a ghost: the moment it can be vacuumed, repeated while it stays.
    static bool sHeartWas = false;
    static int sHeartBeat = 0;
    if (sHeartNow && !sHeartWas) {
        sHeartEpisode++;
        log("[access] a ghost's heart shows at %llu ms", static_cast<unsigned long long>(SDL_GetTicks()));
        sHeartBeat = 0;
    }
    // One line per stunned ghost, whichever way it was seen first: the same name within 2 seconds is
    // the same stun.
    static std::map<std::string, u64> sStunSaid;
    const auto sayStunned = [&](const std::string& name, bool interrupt) {
        const u64 now = SDL_GetTicks();
        auto it = sStunSaid.find(name);
        if (it != sStunSaid.end() && now - it->second < 2000) return;
        if (name == "Bogmire" && now - sBossHitAt < 3000) return;  // "Shadow hit Bogmire" said it
        sStunSaid[name] = now;
        say(name + " stunned. Vacuum now.", interrupt);
    };
    {
        std::vector<u32> types;
        {
            std::lock_guard lk(sStunM);
            types.swap(sStunTypes);
        }
        for (const u32 type : types) {
            log("[access] stun starts, type %u", type);
            // Mr. Luggs: his fight says "stunned" from his own state 6; this came 20 times in a test for
            // light on him that only made him angry again (state 13 -> 4).
            if (type == kTypeLuggs) continue;
            if (set.cueGhostHeart && (isGhost(type) || isBoss(type))) sayStunned(isBoss(type) ? bossWord(type) : ghostWord(type), false);
        }
    }
    // Each stunned ghost by name, once: its heart hangs over it, so the nearest ghost to that is it.
    {
        static std::set<u32> sStunned;
        std::set<u32> now;
        bool first = true;
        for (const auto& [id, at] : sHearts) {
            now.insert(id);
            if (sStunned.count(id) || !set.cueGhostHeart) continue;
            const Target* who = nullptr;
            for (const Target& t : targets)
                if ((t.kind == Kind::Ghost || t.kind == Kind::Boss) && (!who || flatDistance(t.pos, at) < flatDistance(who->pos, at))) who = &t;
            // Mr. Luggs' heart shows while he is tired, before any flash: his fight says that itself, and
            // "stunned" once the flash lands (state 6).
            if (who && who->kind == Kind::Ghost && who->type == kTypeLuggs) continue;
            const std::string name = !who ? "Ghost" : who->kind == Kind::Boss ? bossWord(who->type) : ghostWord(who->type);
            // A portrait ghost's heart shows when its weak moment comes (Neville's yawn, Mr. Luggs tired),
            // before any flash: that is the moment to flash it, not yet to vacuum (2026-12-04, the fight
            // narration round). The light stun says "stunned" itself (getEnemyLightBindFrame).
            if (who && who->kind == Kind::Ghost && isPortraitGhost(who->type)) {
                const u64 now = SDL_GetTicks();
                auto it = sStunSaid.find(name);
                if (it == sStunSaid.end() || now - it->second > 2000) say(name + "'s heart shows. Flash now.", first);
                first = false;
                continue;
            }
            sayStunned(name, first);
            first = false;
        }
        sStunned = std::move(now);
    }
    if (!sHeartNow && sHeartWas) log("[access] the heart has gone at %llu ms", static_cast<unsigned long long>(SDL_GetTicks()));
    sHeartWas = sHeartNow;
    if ((sHeartNow || open) && set.cueGhostHeart && --sHeartBeat <= 0) {
        playTone(sCombat, Kind::GhostHeart, 0.0f, 1.0f);
        sHeartBeat = 12;
    }
    if (set.bossSpeech) bossSpeech(targets, l, cleared);
    if (set.roomHints) shiversSpeech(room);
    // The Balcony's door: with fewer than 20 Boos caught, a Boo there holds Luigi and sends him back
    // to the Foyer, and nothing on screen says why (guides; seen in a silent test). Once a run, as he
    // comes near it.
    if (set.roomHints) {
        static bool sWarned = false;
        static u32 sWarnRun = 0;
        if (runCount() != sWarnRun) {
            sWarnRun = runCount();
            sWarned = false;
        }
        const int boos = boosCaught();
        for (const Target& t : targets)
            if (!sWarned && t.kind == Kind::Door && boos >= 0 && boos < 20 && !beenIn(t.leadsTo) && flatDistance(t.pos, l) < kBalconyWarn &&
                doorName(t.leadsTo) == "Balcony door") {
                sWarned = true;
                say("The Balcony door ahead is guarded by a Boo. Until you have caught 20 Boos, it sends you back to the Foyer. You have " +
                        std::to_string(boos) + ".",
                    false);
            }
    }
    {
        static const bool sDoorLog = std::getenv("LM_ACCESS_SHIVERS_LOG") != nullptr;
        static u32 sDone = ~0u;
        if (sDoorLog && room != sDone) {
            sDone = room;
            for (const Target& t : targets)
                if (t.kind == Kind::Door) std::printf("[doors] room %u index %u: door at %.0f,%.0f,%.0f leads to %u (%s), map bits %u\n", room, nameIndex, t.pos.x, t.pos.y, t.pos.z, t.leadsTo, doorName(t.leadsTo).c_str(), rd16(kMapRoomBits + t.leadsTo * 2));
            for (const Stand& s : stands) std::printf("[doors] candle stand at %.0f,%.0f: %d flames, %d lit, %d out\n", s.pos.x, s.pos.z, s.flames, s.lit, s.out);
        }
    }
    // Test aid LM_ACCESS_TEST_THROW=<reads>: presses the left trigger once a ball has been on the nozzle that long.
    {
        static const int sTestThrow = std::getenv("LM_ACCESS_TEST_THROW") ? std::atoi(std::getenv("LM_ACCESS_TEST_THROW")) : 0;
        static int sHeldReads = 0;
        const bool held = rd32(luigi + 0x10EC) != 0;
        sHeldReads = held ? sHeldReads + 1 : 0;
        if (sTestThrow > 0 && sHeldReads > sTestThrow) {
            button |= PAD_TRIGGER_L;
            triggerLeft = 255;
        }
    }
    // While a ghost is on the vacuum (Luigi +0x11A0 set after its hook message): the pull guide, as in
    // the later Luigi's Mansion games. The way to pull is straight away from the ghost. The left stick's
    // direction on the floor (the camera's frame, as the stick moves Luigi) is compared with it: the
    // closer, the stronger the rumble, full and steady when it points away, so sweeping the stick
    // round finds the spot. With the stick at rest, a light tap every half second says something is
    // still hooked. Without the guide, the old light buzz every second and a half.
    {
        static int sBuzz = 0;
        const bool fishing = rd32(luigi + kFishedGhost) != 0;
        // What gets no message 9 (Boos): the pairing table names it. A few reads of grace, so a
        // regular ghost's message 9, which may come a frame after the table, is not doubled.
        {
            static int sUnsaid = 0;
            static u32 sLogged = 0;
            const u32 paired = fishing ? hookedBy(luigi) : 0;
            if (paired != sLogged) {
                if (paired != 0) log("[access] vacuum pair: type %u (message 9 named %s)", rd32(paired + kActType), paired == sHookedGhost && sHookedAt != 0 ? "it" : "another or none");
                sLogged = paired;
            }
            if (paired != 0 && (sHookedAt == 0 || paired != sHookedGhost)) {
                if (++sUnsaid >= 3) {
                    sUnsaid = 0;
                    hookFeedback(paired);
                }
            } else {
                sUnsaid = 0;
            }
        }
        const bool holding = fishing || rd32(luigi + 0x10EC) != 0;
        const u32 ghost = sHookedGhost;
        if (sHookedAt != 0 && fishing && set.pullRumble && gu::inMem1(ghost) && SDL_GetTicks() - sHookedAt > 400) {  // inside the 450 ms hook buzz: no gap for the game's rumble
            const Vec g = rdVec(ghost + kActPos);
            const float ax = l.x - g.x, az = l.z - g.z, alen = std::hypot(ax, az);
            const float sx = float(stickX) / 100.0f, sy = float(stickY) / 100.0f, push = std::min(std::hypot(sx, sy), 1.0f);
            const Vec right{rdf(kCamera + kCamViewMtx), 0.0f, rdf(kCamera + kCamViewMtx + 8)};
            const Vec fwd{right.z, 0.0f, -right.x};  // stick up, on the floor
            const float wx = right.x * sx + fwd.x * sy, wz = right.z * sx + fwd.z * sy, wlen = std::hypot(wx, wz);
            static int sTap = 0;
            if (push < 0.3f || alen < 1.0f || wlen < 1e-3f) {
                if (++sTap >= 15) {  // the stick at rest: a light tap
                    sTap = 0;
                    controls::accessEffect(int(haptics::Effect::Tap), 0.6f, 0.0f, 0.35f, 0.0f, 60);
                }
            } else {
                sTap = 0;
                const float along = std::clamp((wx * ax + wz * az) / (wlen * alen), -1.0f, 1.0f);  // 1 straight away, -1 toward it
                // The harder, the nearer to perfectly lined up (the user's choice): the angle off the
                // pull, 0 to 180 degrees, sets the strength on a curve that changes most near 0, so the
                // last few degrees are felt (about 0.81 at 10 degrees off, 0.52 at 30, 0.14 at 90).
                // The heavy motor carries it; the light one joins only near the line, as its edge.
                const float off = std::acos(along) / 3.14159265f;  // 0 lined up, 1 straight at the ghost
                // Never under 0.3: weaker than that, a DualSense's motors barely turn (the user felt
                // nothing while a Boo pulled, 2026-11-26).
                const float strength = 0.3f + 0.7f * std::pow(1.0f - off, 4.0f);
                // On a DualSense the pull leans to the side the stick should turn toward (clockwise is
                // right), centred once it is lined up: the stick (screen) against the way away from the ghost.
                const float ix = ax * right.x + az * right.z, iy = ax * fwd.x + az * fwd.z;
                const float turn = ix * sy - iy * sx;  // > 0: the way to pull lies clockwise of the stick
                // A lean, not a swap: the strength is what says how good the angle is (the user, 2026-12-04).
                const float pullPan = (turn > 0.0f ? 1.0f : -1.0f) * std::min(off * 3.0f, 1.0f) * 0.5f;
                if (controls::accessHaptics()) {
                    // DualSense (the user, 2026-12-04: "the better the angle you're pulling back on the ghost the
                    // stronger the vibration"): strength from the angle alone, from a faint rough throb pulling
                    // at the ghost to a strong smooth hum straight away, and a double click on lining up
                    // (within about 12 degrees; again only after drifting past about 18).
                    const float lined = 1.0f - off;
                    controls::accessPull(lined, pullPan, 80);
                    static bool sLinedUp = false;
                    if (!sLinedUp && lined > 0.933f) {
                        sLinedUp = true;
                        controls::accessEffect(int(haptics::Effect::Lock), 1.0f, 0.0f, 0, 0, 0);
                    } else if (sLinedUp && lined < 0.9f) {
                        sLinedUp = false;
                    }
                } else {
                    controls::accessFeel(int(haptics::Texture::Pull), strength, 80, pullPan, strength, strength * strength * strength);
                }
                const bool right = along > kPullRight;
                static bool sWasRight = false;
                if (right != sWasRight && std::getenv("LM_ACCESS_WORLD_LOG")) std::printf("[world] pull guide: %s (%.2f, strength %.2f)\n", right ? "near the line" : "off", along, strength);
                sWasRight = right;
            }
        } else if (sHookedAt != 0 && holding && set.hookRumble) {
            if (--sBuzz <= 0) {
                if (SDL_GetTicks() - sHookedAt > 1000) controls::accessEffect(int(haptics::Effect::Pulse), 0.8f, 0.0f, 1.0f, 1.0f, 90);
                sBuzz = 45;
            }
        } else {
            sBuzz = 45;
            if (!holding && SDL_GetTicks() - sHookedAt > 1500) sHookedAt = 0;
        }
    }
    feelFrame(luigi, l, nameIndex, targets, (button & PAD_TRIGGER_R) != 0 || triggerRight > kTriggerPressed);
    // The health of a ghost or boss on the vacuum (+0xFC of the ghost the hook message named), by
    // quarters, the user's choice: "Slim Bankshot, 100 percent" when it is hooked, then "75 percent",
    // "50 percent" and "25 percent" as it falls. The whole is its health when first hooked, kept per
    // ghost in the room, so a ghost that breaks free and is hooked again goes on from where it was.
    {
        static u32 sFished = 0;
        static std::map<u32, s32> sFull;  // a ghost's health when first hooked, by actor
        static int sQuarter = 4;
        const bool holding = rd32(luigi + kFishedGhost) != 0;
        const u32 fished = holding && sHookedAt != 0 ? sHookedGhost : 0;
        if ((rd32(kCurMap) << 8 | room) != sFullMap) {  // actors are reused: a new room starts over
            sFull.clear();
            sFullMap = rd32(kCurMap) << 8 | room;
        }
        if (!set.ghostHealth || !gu::inMem1(fished)) {
            sFished = 0;
        } else {
            // Boos keep their health in the Boo manager's record, not at +0xFC (which reads 0 on them);
            // failing that, the hook manager's record for it, which the game copies to +0xFC.
            const s32 booHp = booHealth(fished);
            s32 hp = booHp >= 0 ? booHp : s16(rd16(fished + kGhostHealth));
            if (hp <= 0) hp = std::max(hp, hookRecordHealth(fished));
            // The game writes +0xFC just after the hook message: a 0 in the first frames is not its
            // health yet. Wait for a real number (it used to latch 0 and stay silent, type 34).
            if (fished != sFished && hp <= 0) {
                static u64 sWaitAt = 0;
                static u32 sWaitFor = 0;
                static bool sWaitLogged = false;
                if (sWaitFor != fished) {
                    sWaitFor = fished;
                    sWaitAt = SDL_GetTicks();
                    sWaitLogged = false;
                }
                if (!sWaitLogged && SDL_GetTicks() - sWaitAt > 1500) {
                    sWaitLogged = true;
                    log("[access] hooked type %u reads no health (Boo record %d)", rd32(fished + kActType), booHp);
                }
                goto healthDone;
            }
            {
            s32& full = sFull.emplace(fished, std::max(hp, 1)).first->second;
            full = std::max(full, hp);  // healed, or another ghost in a reused actor
            const int quarter = std::clamp(int((hp * 4 + full - 1) / full), 0, 4);  // 4 at full, 3 at 75 percent or below...
            if (fished != sFished) {
                sFished = fished;
                sQuarter = quarter;
                // Named, so the numbers are not taken for Luigi's own "Health" lines.
                const u32 type = rd32(fished + kActType);
                const std::string who = isBoss(type) ? std::string(bossWord(type)) : ghostWord(type);
                if (hp > 0) say(who + ", " + std::to_string(quarter * 25) + " percent", false);
                log("[access] hooked type %u, health %d of %d", type, hp, full);
            } else if (hp > 0 && quarter < sQuarter) {
                sQuarter = quarter;
                say(std::to_string(quarter * 25) + " percent");
            }
            }
        }
    healthDone:;
    }
    // The Observatory: while the meteor is about, the moon is what the lock, the throw and its steering
    // aim at. A meteor on the nozzle can drop out of the room's list, so the lock holds for a while after
    // it was last seen: before, the throw found no target and went where the nozzle happened to point.
    static u64 sMeteorSeen = 0;
    if (rd32(kCurMap) == kMansionMap && nameIndex == kObservatory && !lockBoss)
        for (const Target& t : targets)
            if (t.kind == Kind::Thrown && t.type == kTypeMeteor) sMeteorSeen = SDL_GetTicks();
    // Flag 50: the moon is broken (the meteor's hit sequence, fn_80182900 -> fn_80037750, sets it). Then
    // the lock is done, and it is said once.
    const bool moonBroken = flagOn(kFlagMoonBroken);
    static bool sMoonWas = true;
    if (rd32(kCurMap) == kMansionMap && nameIndex == kObservatory && moonBroken && !sMoonWas) {
        say("The meteor hit the moon. Mario's star waits at the end of the path of light.", false);
        log("[access] the moon is broken (flag 50)");
    }
    sMoonWas = moonBroken;  // starts true: a game loaded with the moon already broken says nothing
    const bool moonLock = rd32(kCurMap) == kMansionMap && nameIndex == kObservatory && !lockBoss && !moonBroken && sMeteorSeen != 0 &&
                          (SDL_GetTicks() - sMeteorSeen < kMeteorHoldMs || rd32(luigi + 0x10EC) != 0);
    const Target moon{Kind::Thrown, kMoon, 0, 0, kTypeMeteor};  // type: steerShot carries the meteor itself
    if (moonLock) {
        sLockBoss = kMoon;
        sLockBossSet = true;
        static u32 sSaidRun = ~0u;
        if (sSaidRun != runCount() && set.bossLock) {
            sSaidRun = runCount();
            say("The meteor is in Go to under Thrown. Hold the right trigger: the vacuum turns to it. Once you hold it, the left trigger throws it at the moon.", false);
            if (std::getenv("LM_ACCESS_WORLD_LOG"))
                std::printf("[world] moon point 80385F98: %.1f,%.1f,%.1f / %.1f,%.1f,%.1f\n", rdf(0x80385F98), rdf(0x80385F9C), rdf(0x80385FA0), rdf(0x80385FA4), rdf(0x80385FA8), rdf(0x80385FAC));
        }
    }
    // Slim Bankshot: the balls he plays are vacuumed and thrown back at him, and a hit stuns him. He is
    // a portrait ghost, not a boss, so here he is what the ball lock, the throw and its steering aim at.
    // Nana is fought the same way with her yarn balls (the user asked for her aim too).
    const Target* slim = nullptr;
    if (rd32(kCurMap) == kMansionMap && (nameIndex == kBilliardsRoom || nameIndex == kNanasRoom) && !lockBoss && !cleared)
        for (const Target& t : targets)
            if (t.kind == Kind::Ghost && ghostWord(t.type) == (nameIndex == kNanasRoom ? "Nana" : "Slim Bankshot")) slim = &t;
    if (slim) {
        sLockBoss = slim->pos;
        sLockBossSet = true;
    }
    const Target* throwAt = lockBoss ? lockBoss : slim ? slim : moonLock ? &moon : nullptr;
    if (std::getenv("LM_ACCESS_SLIM_LOG") && (nameIndex == kBilliardsRoom || nameIndex == kNanasRoom)) {  // test aid: the fight's positions twice a second
        static u64 sAt = 0;
        if (SDL_GetTicks() - sAt > 500) {
            sAt = SDL_GetTicks();
            std::string balls;
            for (const Target& t : targets)
                if (t.kind == Kind::Thrown) balls += " " + std::to_string(t.type) + "@" + std::to_string(int(t.pos.x)) + "," + std::to_string(int(t.pos.y)) + "," + std::to_string(int(t.pos.z));
            std::printf("[slim] luigi %.0f,%.0f,%.0f R %u%s nozzle %08X slim %s cleared %d balls:%s\n", l.x, l.y, l.z, triggerRight, (button & PAD_TRIGGER_R) ? "b" : "", rd32(luigi + 0x10EC),
                        slim ? (std::to_string(int(slim->pos.x)) + "," + std::to_string(int(slim->pos.y)) + "," + std::to_string(int(slim->pos.z)) + " health " + std::to_string(s16(rd16(slim->id + 0xFC)))).c_str() : "none", int(cleared), balls.c_str());
        }
    }
    // The moment something is truly on the nozzle, which the game's own slots show. A drop with the
    // left trigger up is logged with what the vacuum and Luigi were doing, to find why it fell.
    {
        static bool sWasOn = false;
        const bool on = rd32(luigi + 0x10EC) != 0;
        static u64 sLeftAt = 0;  // a throw leaves the nozzle a frame or two after the left trigger
        if ((button & PAD_TRIGGER_L) || triggerLeft > kTriggerPressed) sLeftAt = SDL_GetTicks();
        if (sWasOn && !on && SDL_GetTicks() - sLeftAt > 1000)
            log("[access] held object dropped: right trigger %u%s, luigi flags %08X, health %d", triggerRight, (button & PAD_TRIGGER_R) ? " (button)" : "",
                rd32(luigi + kActFlags), int(s16(rd16(luigi + kHealth))));
        if (on && !sWasOn && throwAt) say("Got it. Left trigger throws at " + (lockBoss ? std::string(bossWord(lockBoss->type)) : slim ? ghostWord(slim->type) : std::string("the moon")) + ".");
        sWasOn = on;
    }
    // Only where throwing back is the way to win: boss fights, Nana's yarn and Slim's billiard balls
    // (the user: Neville's books do not need it). The Nursery's ball needs no lock until Chauncey is
    // up and fighting.
    const bool throwRoom = rd32(kCurMap) == kMansionMap && (moonLock || ((nameIndex == kNanasRoom || nameIndex == kBilliardsRoom) && !cleared));
    holdObject(luigi, l, throwAt, targets, !lockBoss && !throwRoom, button, triggerLeft, triggerRight);
    steerShot(throwAt, targets);
    // Mr. Luggs' food takes the same nozzle lock as a boss, while the vacuum runs near it.
    const bool foodLock = !lockBoss && foodHere && waiters == 0 && candlesOut == 0 && flatDistance(food.pos, l) < kFoodLock;  // only once he eats and the waiters are caught
    if (!walking) lockAim(luigi, l, moonLock ? &moon : foodLock ? &food : throwAt, open && !foodLock, foodLock ? std::vector<Target>{} : targets, button, triggerRight, stickX, stickY, substickX, substickY);
    pullShadow(luigi, l, targets, button, triggerRight);
    if (lockBoss || throwRoom) pullObject(luigi, l, targets, button, triggerRight);
    {
        std::vector<Vec> spots;
        for (const auto& s : nav::waterSpots()) spots.push_back({s[0], s[1], s[2]});
        for (const nav::Object& o : objects)
            if (o.category == nav::Category::Elements && o.name.rfind("Burning door", 0) == 0) spots.push_back({o.x, l.y + 100.0f, o.z});
        if (sprout) spots.push_back(sproutPos);
        const bool locked = !walking && aimFrame(luigi, l, button, triggerLeft, triggerRight, stickX, stickY, substickX, substickY);
        if (!walking && !locked) sprayAim(luigi, l, spots, button, triggerLeft, stickX, stickY, substickY);
    }
    // Mr. Luggs' candelabras (the user, 2026-12-01: his fight never went on). The vacuum blows lit candle
    // flames out, and then his fight goes back to the candles, which cannot be seen coming. With the
    // setting on, the vacuum is held off while a lit candelabra is within its reach, with nothing on the
    // nozzle: a thump and a buzz when it stops, and a word on which side (at most every 4 seconds).
    if (nameIndex == kDiningRoom && !cleared && set.candleGuard && !set.candlesStayLit && rd32(kCurMap) == kMansionMap) {
        const bool vacuum = (button & PAD_TRIGGER_R) || triggerRight > kTriggerPressed;
        const bool onNozzle = rd32(luigi + 0x10EC) != 0 || rd32(luigi + 0x10F0) != 0 || rd32(luigi + 0x10F4) != 0 || rd32(luigi + 0x10F8) != 0;
        const float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8), fl = std::hypot(fx, fz);
        const Stand* near = nullptr;
        // At the food's spot, facing the food (the food lock), the candelabras stay lit: tested, the food
        // emptied there with both lit.
        bool atFoodSpot = false;
        if (foodHere) {
            const float sz = food.pos.z + (l.z > food.pos.z ? kFoodFront : -kFoodFront);
            const float dx = food.pos.x - l.x, dz = food.pos.z - l.z, d = std::max(std::hypot(dx, dz), 1.0f);
            atFoodSpot = std::hypot(food.pos.x - l.x, sz - l.z) < kFoodSpot * 2.0f && fl > 1e-3f && (dx * fx + dz * fz) / (d * fl) > 0.9f;
        }
        if (vacuum && !onNozzle && !atFoodSpot && fl > 1e-3f)
            for (const Stand& st : stands) {
                // Burning: any flame not out (a lit flame here spends most of its time in state 3,
                // which st.lit does not count).
                if (st.out >= st.flames) continue;
                const float dx = st.pos.x - l.x, dz = st.pos.z - l.z, d = std::max(std::hypot(dx, dz), 1.0f);
                const float cosA = (dx * fx + dz * fz) / (d * fl);
                if (d < kCandleGuardClose || (d < kCandleGuardReach && cosA > kCandleGuardCos)) {
                    near = &st;
                    break;
                }
            }
        static bool sHeld = false;
        static u64 sSaidAt = 0;
        sGuardState = !vacuum ? "vacuum off" : onNozzle ? "something on the nozzle" : atFoodSpot ? "at the food" : near ? "held" : "nothing near";
        if (near) {
            button &= u16(~PAD_TRIGGER_R);
            triggerRight = 0;
            if (!sHeld) {
                const float rx = rdf(kCamera + kCamViewMtx), rz = rdf(kCamera + kCamViewMtx + 8);
                const float side = (near->pos.x - l.x) * rx + (near->pos.z - l.z) * rz;
                const float pan = side < 0.0f ? -0.7f : 0.7f;
                playTone(sItem, Kind::Candle, binaural::fromOffset(side, (near->pos.x - l.x) * rz - (near->pos.z - l.z) * rx, 0.0f), 1.0f);
                controls::accessEffect(int(haptics::Effect::Thump), 1.0f, pan, 1.0f, 1.0f, 120);
                if (SDL_GetTicks() - sSaidAt > 4000) {
                    sSaidAt = SDL_GetTicks();
                    say(std::string("Vacuum held: a lit candelabra is ") + (side < 0.0f ? "to the left" : "to the right") + ". Turn away from it.", false);
                }
                log("[access] Mr. Luggs: vacuum held off near the lit candelabra at %.0f,%.0f", near->pos.x, near->pos.z);
            }
        }
        sHeld = near != nullptr;
    }
    if (rd32(kCurMap) != kMansionMap) sBooManager = 0;  // it goes with the map
    {
        static Target sBooSpot;
        const bool hiding = watchBoos(nameIndex, cleared && !blackout(), sBooSpot);
        if (set.objectSounds && set.cueBoo) pulse(sBoo, hiding ? &sBooSpot : nullptr, l, 4, 30);
    }
    if (set.ghostSounds) {  // they move: keep up with them
        Target aimed;
        if (ghost) {
            const float fx = rdf(luigi + kFacing), fz = rdf(luigi + kFacing + 8), facing = std::hypot(fx, fz);
            const float dx = ghost->pos.x - l.x, dz = ghost->pos.z - l.z, dist = std::max(std::hypot(dx, dz), 1.0f);
            aimed = *ghost;
            if (facing > 1e-3f && (fx * dx + fz * dz) / (facing * dist) > kAimCosine && dist < kAimReach) aimed.kind = Kind::GhostAimed;
            if (sLog) {
                static u32 sReads = 0;
                if (sReads++ % 15 == 0)
                    std::printf("[world] ghost at %llu ms: dist %.0f, cos %.2f, %s, tones %u\n", static_cast<unsigned long long>(SDL_GetTicks()), dist, (fx * dx + fz * dz) / std::max(facing * dist, 1e-3f),
                                aimed.kind == Kind::GhostAimed ? "aimed" : "not aimed", sPlayed);
            }
        }
        pulse(sGhost, ghost && cueOn(aimed.kind) ? &aimed : nullptr, l, 3, 30);
        // The fastest cue: these come at Luigi. Silent while something is on the nozzle: that is the
        // object he holds, not one coming at him (the user).
        const bool onNozzle = rd32(luigi + 0x10EC) != 0 || rd32(luigi + 0x10F0) != 0 || rd32(luigi + 0x10F4) != 0 || rd32(luigi + 0x10F8) != 0;
        pulse(sThrown, onNozzle ? nullptr : thrown, l, 2, 20);
        Target horseTone;
        if (horse) (horseTone = *horse).kind = Kind::Horse;
        pulse(sHorse, horse ? &horseTone : nullptr, l, 2, 20);
        pulse(sBoss, bossTarget ? bossTarget : miniFar ? &miniTone : nullptr, l, 3, 25);
    }
    if (!set.autoInteract || walking) return;
    // Chests and keys open with A when close. A door only when Luigi walks at it, so walking past
    // one never leaves the room. Everything else is collected by touching it.
    u32 press = 0;
    for (const Target& t : targets) {
        const float dist = flatDistance(t.pos, l);
        if ((t.kind == Kind::Chest && dist < kChestPress) || (t.kind == Kind::Key && dist < 60.0f)) press = t.id;
        if (t.kind == Kind::Door && !t.open && dist < kDoorPress && (stickX != 0 || stickY != 0)) {
            const Vec right{rdf(kCamera + kCamViewMtx), 0.0f, rdf(kCamera + kCamViewMtx + 8)};
            const Vec fwd{right.z, 0.0f, -right.x};  // stick up, on the floor
            const float sx = float(stickX), sy = float(stickY), len = std::hypot(sx, sy);
            const Vec go{(right.x * sx + fwd.x * sy) / len, 0.0f, (right.z * sx + fwd.z * sy) / len};
            const float dot = ((t.pos.x - l.x) * go.x + (t.pos.z - l.z) * go.z) / std::max(dist, 1.0f);
            if (dot > 0.7f) press = t.id;
        }
    }
    if (press) {
        pressA(button, press);
        if (sLog) std::printf("[world] auto interact, luigi %.0f,%.0f room %u\n", l.x, l.z, room);
    }
}

// An object is leaving the nozzle: it flies along the direction the game is about to read, so that is
// pointed at the boss, height and all. The throw then needs no aim, and the steering follows a boss
// who moves. The game writes the nozzle's direction afresh next frame.
void noteStrategy(u32 strategy) {
    if (!active() || !gu::inMem1(strategy)) return;
    const u32 thought = rd32(strategy + 4);
    const u32 actor = gu::inMem1(thought) ? rd32(thought + kAiActor) : 0;
    // His fireballs: his main strategy only (thought +0x800); the hook's own strategy changes state too.
    if (gu::inMem1(actor) && rd32(actor + kActType) == kTypeLuggs && rd32(thought + 0x800) == strategy) sLuggsStrategy = strategy;
    if (!gu::inMem1(actor) || (!isBoss(rd32(actor + kActType)) && rd32(actor + kActType) != kTypeBiff)) return;  // Biff: his state is logged
    if (sBossThoughts.size() > 16) sBossThoughts.clear();
    sBossThoughts[actor] = thought;
}

void aimThrow(u32 strategy) {
    if (std::getenv("LM_ACCESS_WORLD_LOG")) std::printf("[world] object leaving the nozzle, strategy %08X, boss known %d\n", strategy, sLockBossSet);
    if (!active() || !port::settings().accessibility.bossLock || !sLockBossSet || port::usCodeFeature() != port::Avail::Yes) return;
    const u32 luigi = rd32(kActorSlots);
    const u32 thought = gu::inMem1(strategy) ? rd32(strategy + 4) : 0;
    const u32 ball = gu::inMem1(thought) ? rd32(thought + kAiActor) : 0;
    if (!gu::inMem1(luigi) || !gu::inMem1(ball) || rd32(thought + kAiPlayer) != 0) return;
    const Vec from = rdVec(ball + kActPos);
    const float dx = sLockBoss.x - from.x, dy = sLockBoss.y - from.y, dz = sLockBoss.z - from.z;
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (d < 1.0f) return;
    wr32(luigi + kNozzleDir, std::bit_cast<u32>(dx / d));
    wr32(luigi + kNozzleDir + 4, std::bit_cast<u32>(dy / d));
    wr32(luigi + kNozzleDir + 8, std::bit_cast<u32>(dz / d));
    sShotId = ball;
    sShotAt = std::chrono::steady_clock::now();
    log("[access] throw locked on the boss, %.0f away, type %u", d, rd32(ball + kActType));
}

bool hasMedal(u32 element) {
    for (const auto& m : kMedals)
        if (m.element == element) return flagOn(m.flag);
    return false;
}

// Only for the room Luigi is in now: the flag is worked out on the input thread, and may still be
// the last room's just after he walks through a door.
bool candlesUnlit() {
    const u32 luigi = rd32(kActorSlots);
    return sCandlesOut && gu::inMem1(luigi) && sCandlesRoom == rd32(luigi + kActRoom) >> 24;
}
bool roomCleared(std::uint32_t nameIndex) { return nameLit(nameIndex); }
bool hasElementMedal(std::uint32_t element) { return hasMedal(element); }
void noteBooManager(std::uint32_t manager) { sBooManager = manager; }

// ---- The scanner (the user's design, 2026-11-26; "white cane" until 2026-12-01) -------------------
// Hold the left shoulder button: the game pauses (menu::isOpen counts it), and the right stick slides a
// finger over the floor of Luigi's room, starting at Luigi, like a mouse. Its border is the room, or in
// a hallway what the camera shows (the user, 2026-12-01). Walls stop it with a thump and a knock felt
// in the controller; furniture does not: the finger passes over it. The floor is a grid of tiles
// (kCaneTile): each new tile is a soft tick on bare floor, or, over something the Go to menu lists in the
// room (its Hidden items left out), its cue and its name again; the first touch of furniture also says
// its size in tiles ("Table, 3 by 2 tiles": across, then deep). When the finger rests, where in the room
// it is. Runs on the host thread. (In the code it is still the cane.)
namespace {
constexpr u64 kCaneHoldMs = 300;        // the left shoulder held this long starts it; a tap repeats the hint
constexpr float kCaneSpeed = 450.0f;    // units a second at full tilt
constexpr float kCaneDead = 0.2f;       // stick dead zone
constexpr float kCaneStep = 8.0f;       // the floor is checked this often along a move
constexpr float kCaneTouch = 45.0f;     // a thing is touched within this of its middle, or of furniture's edge
constexpr float kCaneDoorTouch = 100.0f;  // a door, in the wall
constexpr float kCaneFurnitureTouch = 75.0f;  // furniture, from its edge
constexpr float kCaneBigFurniture = 3000.0f;  // half sizes multiplied: about 110 by 110 and up is a landmark
constexpr float kCaneBigSide = 40.0f;         // and at least 80 across each way
constexpr float kCaneEdgeProbe = 14.0f;     // the floor's edge is felt this close to the cursor
constexpr float kCaneScrapeEvery = 30.0f;   // a scrape each time the cursor slides this far along an edge
constexpr u64 kCaneTapMs = 230;             // the double tap at a corner or an edge's end
constexpr float kCaneCornerCos = 0.8f;      // the edge's direction turned more than this (37 degrees): a corner
constexpr u64 kCaneRestMs = 700;        // resting this long says where in the room it is
constexpr float kCaneTile = 100.0f;     // the scanner's grid: a tile's side (Luigi is about 90 across)
constexpr float kCaneOverFurniture = 70.0f;  // the finger passes over furniture and this far round it (the layout closes cells there)
constexpr float kCaneBumpAgain = 20.0f;
constexpr float kCaneDoorFirst = 75.0f;  // a door this close is said before furniture under the finger  // after a bump, the finger must move this far before the next one

struct Cane {
    bool on = false;
    bool released = false;  // ended by letting go (handleEvent asks caneRelease)
    float x = 0, y = 0, z = 0;
    float tickX = 0, tickZ = 0;
    int touching = -1;
    std::string touchLabel;
    u64 lastFrame = 0, movedAt = 0;
    bool restSaid = true;
    nav::CaneView view;
    u64 viewAt = 0;
    // Wall edges (the user: feel along the borders of walls): which way the edge lies, how far the
    // cursor has slid along it since the last scrape, and the double tap at a corner or an end.
    bool atEdge = false, haveEdgeDir = false;
    float edgeX = 0, edgeZ = 0, scraped = 0;
    int edgeTurnFrames = 0;
    u64 tapAt = 0;
    bool flickArmed = true;  // the left stick back near the middle: the next flick counts
    bool hallway = false;    // no room name: the border is what the camera shows
    int tileX = 0, tileZ = 0;
    bool bumped = false;     // pressed against a wall or the border: one thump until it leaves it
    float bumpDirX = 0, bumpDirZ = 0;  // which way the finger was going when it bumped
    bool cornerBump = false; // this frame, sliding along a wall, the finger ran into another: a corner
    bool overSpace = false;  // over open space (a drop), not floor
    float bumpX = 0, bumpZ = 0;
} sCane;
std::mutex sCaneM;
Channel sCaneChannel, sCaneThing, sCaneScrape, sCaneThump;

// A thump (the user, 2026-12-01: bumping a wall in the scanner): a low thud with a soft knock on top,
// 130 ms, placed left or right of Luigi.
void caneThump(const binaural::Dir& dir, float gain) {
    Channel& ch = sCaneThump;
    if (!ch.stream) {
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kToneRate};
        ch.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!ch.stream) return;
        SDL_ResumeAudioStreamDevice(ch.stream);
    }
    if (SDL_GetAudioStreamQueued(ch.stream) > 8192 || cuesMuted()) return;
    const auto& a = port::settings().accessibility;
    const float volume = 0.6f * gain * port::settings().audio.masterVolume * float(a.cueVolume) / 100.0f;
    if (volume <= 0.0f) return;
    const int frames = kToneRate * 130 / 1000;
    std::vector<float> mono(static_cast<size_t>(frames));
    static u32 sSeed = 777;
    float lp = 0.0f, phase = 0.0f;
    for (int i = 0; i < frames; i++) {
        const float t = float(i) / float(kToneRate);
        const float f = 95.0f - 35.0f * std::min(t / 0.13f, 1.0f);  // the thud drops in pitch
        phase += 6.2831853f * f / float(kToneRate);
        sSeed = sSeed * 1664525u + 1013904223u;
        lp += (float(s32(sSeed)) / 2147483648.0f - lp) * 0.08f;
        const float body = std::sin(phase) * std::exp(-t * 30.0f) * std::min(t * 900.0f, 1.0f);
        const float knock = lp * std::exp(-t * 120.0f) * 1.6f;
        mono[size_t(i)] = (body + knock) * volume;
    }
    std::vector<float> out;
    binaural::render(mono.data(), mono.size(), dir, 1.0f, out);
    SDL_PutAudioStreamData(ch.stream, out.data(), int(out.size() * sizeof(float)));
}

// What the camera shows (the scanner's border in a hallway): the point in front of the camera and within
// its picture, from its view matrix and the field of view at camera +0x90 (degrees, the original 4:3
// picture; widescreen.cpp).
bool caneInFrame(float x, float y, float z) {
    float m[3][4];
    for (u32 r = 0; r < 3; r++)
        for (u32 k = 0; k < 4; k++) m[r][k] = rdf(kCamera + kCamViewMtx + r * 16 + k * 4);
    const float vx = m[0][0] * x + m[0][1] * y + m[0][2] * z + m[0][3];
    const float vy = m[1][0] * x + m[1][1] * y + m[1][2] * z + m[1][3];
    const float vz = m[2][0] * x + m[2][1] * y + m[2][2] * z + m[2][3];
    if (-vz < 50.0f) return false;
    float fovY = rdf(kCamera + 0x90);
    if (!(fovY > 5.0f && fovY < 150.0f)) fovY = 45.0f;
    const float ty = std::tan(fovY * 0.5f * 3.14159265f / 180.0f) * -vz;
    return std::abs(vy) <= ty && std::abs(vx) <= ty * (4.0f / 3.0f);
}

// The finger passes over furniture (the user, 2026-12-01): its footprint and the closed cells round it.
bool caneOverFurniture(float x, float z) {
    for (const nav::CaneThing& t : sCane.view.things)
        if (t.halfX > 0.0f && std::abs(t.y - sCane.y) < 250.0f && std::abs(x - t.x) <= t.halfX + kCaneOverFurniture &&
            std::abs(z - t.z) <= t.halfZ + kCaneOverFurniture)
            return true;
    return false;
}

// Where the finger may go. 0: floor or furniture; 1: a wall; 2: the border (the room's box, or the
// camera's picture in a hallway); 3: open space over a drop (the user, 2026-12-01: "white space" gets
// its own sound), where the finger may go too, at the level it was on.
int caneOpen(float x, float z, float& y) {
    const float* r = sCane.view.room;
    if (x < r[0] || x > r[2] || z < r[1] || z > r[3]) return 2;
    if (sCane.hallway && !caneInFrame(x, sCane.y, z)) return 2;
    if (nav::floorAt(x, z, sCane.y, y)) return 0;
    if (nav::floorClosed(x, z, sCane.y) && caneOverFurniture(x, z)) {  // never into a wall itself
        y = sCane.y;
        return 0;
    }
    if (nav::floorBelow(x, z, sCane.y)) {
        y = sCane.y;
        return 3;
    }
    return 1;
}

// Open space under the finger: a soft hollow breath, 90 ms (band noise round 300 Hz over a faint low
// hum), not a tick.
void caneSpace(const binaural::Dir& dir) {
    Channel& ch = sCaneChannel;
    if (!ch.stream) {
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kToneRate};
        ch.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!ch.stream) return;
        SDL_ResumeAudioStreamDevice(ch.stream);
    }
    if (SDL_GetAudioStreamQueued(ch.stream) > 8192 || cuesMuted()) return;
    const auto& a = port::settings().accessibility;
    const float volume = 0.35f * port::settings().audio.masterVolume * float(a.cueVolume) / 100.0f;
    if (volume <= 0.0f) return;
    const int frames = kToneRate * 90 / 1000;
    std::vector<float> mono(static_cast<size_t>(frames));
    static u32 sSeed = 4242;
    float lp = 0.0f, lp2 = 0.0f, phase = 0.0f;
    for (int i = 0; i < frames; i++) {
        const float t = float(i) / float(frames);
        sSeed = sSeed * 1664525u + 1013904223u;
        const float n = float(s32(sSeed)) / 2147483648.0f;
        lp += (n - lp) * 0.06f;  // a band round 300 Hz: low-passed, the lowest taken off
        lp2 += (lp - lp2) * 0.012f;
        phase += 6.2831853f * 110.0f / float(kToneRate);
        const float env = std::sin(3.14159265f * t);  // swells and fades: a breath
        mono[size_t(i)] = ((lp - lp2) * 3.0f + std::sin(phase) * 0.12f) * env * volume;
    }
    std::vector<float> out;
    binaural::render(mono.data(), mono.size(), dir, 1.0f, out);
    SDL_PutAudioStreamData(ch.stream, out.data(), int(out.size() * sizeof(float)));
}

// The border (the room's box, or the camera's picture in a hallway): a light glassy chime rising a
// fourth, 110 ms, not the wall's thump.
void caneBorder(const binaural::Dir& dir) {
    Channel& ch = sCaneThump;
    if (!ch.stream) {
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kToneRate};
        ch.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!ch.stream) return;
        SDL_ResumeAudioStreamDevice(ch.stream);
    }
    if (SDL_GetAudioStreamQueued(ch.stream) > 8192 || cuesMuted()) return;
    const auto& a = port::settings().accessibility;
    const float volume = 0.22f * port::settings().audio.masterVolume * float(a.cueVolume) / 100.0f;
    if (volume <= 0.0f) return;
    const int frames = kToneRate * 110 / 1000;
    std::vector<float> mono(static_cast<size_t>(frames));
    float phase = 0.0f;
    for (int i = 0; i < frames; i++) {
        const float t = float(i) / float(kToneRate);
        const float f = t < 0.045f ? 1175.0f : 1568.0f;  // D6 then G6
        phase += 6.2831853f * f / float(kToneRate);
        const float local = t < 0.045f ? t : t - 0.045f;
        const float env = std::min(local * 400.0f, 1.0f) * std::exp(-local * 35.0f);
        mono[size_t(i)] = (std::sin(phase) + 0.3f * std::sin(phase * 2.0f)) * env * volume;
    }
    std::vector<float> out;
    binaural::render(mono.data(), mono.size(), dir, 1.0f, out);
    SDL_PutAudioStreamData(ch.stream, out.data(), int(out.size() * sizeof(float)));
}

// A furniture piece's size in tiles, across and deep by the camera (the user's "3 by 2 units").
std::string caneSize(const nav::CaneThing& t) {
    if (t.halfX <= 0.0f) return std::string();
    const float rx = std::abs(rdf(kCamera + kCamViewMtx)), rz = std::abs(rdf(kCamera + kCamViewMtx + 8));
    const float across = rx >= rz ? t.halfX : t.halfZ, deep = rx >= rz ? t.halfZ : t.halfX;
    const int a = std::max(1, int(std::lround(across * 2.0f / kCaneTile))), d = std::max(1, int(std::lround(deep * 2.0f / kCaneTile)));
    return std::to_string(a) + " by " + std::to_string(d) + (a * d == 1 ? " tile" : " tiles");
}

// The camera's right and forward on the floor: stick up is forward, as everywhere else.
void caneFrameAxes(float& rx, float& rz, float& fx, float& fz) {
    rx = rdf(kCamera + kCamViewMtx);
    rz = rdf(kCamera + kCamViewMtx + 8);
    const float n = std::hypot(rx, rz);
    if (n < 1e-4f) {
        rx = 1.0f;
        rz = 0.0f;
    } else {
        rx /= n;
        rz /= n;
    }
    fx = rz;
    fz = -rx;
}

// Where something is from Luigi, in 3-D, by the camera's frame (stick up is ahead).
binaural::Dir caneDir(float dx, float dz) {
    float rx, rz, fx, fz;
    caneFrameAxes(rx, rz, fx, fz);
    return binaural::fromOffset(dx * rx + dz * rz, dx * fx + dz * fz, 0.0f);
}

// Left or right of Luigi by the true angle, for the controller's two sides.
float canePan(float dx, float dz) {
    float rx, rz, fx, fz;
    caneFrameAxes(rx, rz, fx, fz);
    const float side = dx * rx + dz * rz, ahead = dx * fx + dz * fz;
    if (std::hypot(side, ahead) < 1.0f) return 0.0f;
    return std::atan2(side, std::abs(ahead)) / 1.5707963f;
}

// A soft wooden tick, 25 ms.
void caneTick(const binaural::Dir& dir, float pitch) {
    Channel& ch = sCaneChannel;
    if (!ch.stream) {
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kToneRate};
        ch.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!ch.stream) return;
        SDL_ResumeAudioStreamDevice(ch.stream);
    }
    if (SDL_GetAudioStreamQueued(ch.stream) > 4096 || cuesMuted()) return;
    const auto& a = port::settings().accessibility;
    const float volume = 0.25f * port::settings().audio.masterVolume * float(a.cueVolume) / 100.0f;
    if (volume <= 0.0f) return;
    const int frames = kToneRate * 25 / 1000;
    std::vector<float> mono(static_cast<size_t>(frames));
    float phase = 0.0f;
    const float freq = 900.0f * pitch;
    for (int i = 0; i < frames; i++) {
        const float t = float(i) / float(frames);
        phase += 6.2831853f * freq / float(kToneRate);
        const float env = std::min(t * 40.0f, 1.0f) * std::exp(-t * 6.0f);
        mono[size_t(i)] = (std::sin(phase) * 0.7f + std::sin(phase * 2.01f) * 0.3f) * env * volume;
    }
    std::vector<float> out;
    binaural::render(mono.data(), mono.size(), dir, 1.0f, out);
    SDL_PutAudioStreamData(ch.stream, out.data(), int(out.size() * sizeof(float)));
}

// A soft scrape along a wall's edge, 45 ms of filtered noise.
void caneScrape(const binaural::Dir& dir) {
    Channel& ch = sCaneScrape;
    if (!ch.stream) {
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, kToneRate};
        ch.stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!ch.stream) return;
        SDL_ResumeAudioStreamDevice(ch.stream);
    }
    if (SDL_GetAudioStreamQueued(ch.stream) > 8192 || cuesMuted()) return;
    const auto& a = port::settings().accessibility;
    const float volume = 0.35f * port::settings().audio.masterVolume * float(a.cueVolume) / 100.0f;
    if (volume <= 0.0f) return;
    const int frames = kToneRate * 45 / 1000;
    std::vector<float> mono(static_cast<size_t>(frames));
    static u32 sSeed = 12345;
    float lp = 0.0f, lp2 = 0.0f;
    for (int i = 0; i < frames; i++) {
        const float t = float(i) / float(frames);
        sSeed = sSeed * 1664525u + 1013904223u;
        const float n = float(s32(sSeed)) / 2147483648.0f;
        lp += (n - lp) * 0.25f;  // a band of noise: low-passed, then the lowest taken off
        lp2 += (lp - lp2) * 0.03f;
        const float env = std::min(t * 8.0f, 1.0f) * (1.0f - t);
        mono[size_t(i)] = (lp - lp2) * env * volume * 2.5f;
    }
    std::vector<float> out;
    binaural::render(mono.data(), mono.size(), dir, 1.0f, out);
    SDL_PutAudioStreamData(ch.stream, out.data(), int(out.size() * sizeof(float)));
}

// Landmarks for a left stick flick (the user's choice: exits and big things).
bool caneLandmark(const nav::CaneThing& t) {
    switch (t.category) {
    case nav::Category::Doors:
    case nav::Category::Chests:
    case nav::Category::Bosses:
    case nav::Category::People:
    case nav::Category::Toads: return true;
    case nav::Category::Furniture:
    case nav::Category::Portraits:
    case nav::Category::Instruments:  // beds, tables, wardrobes: large both ways (a poster is flat)
        return t.halfX * t.halfZ >= kCaneBigFurniture && std::min(t.halfX, t.halfZ) >= kCaneBigSide;
    default: return false;
    }
}

const char* caneWayWord(float sx, float sy) {
    static const char* const kWords[] = {"North", "North-east", "East", "South-east", "South", "South-west", "West", "North-west"};
    const float a = std::atan2(sx, sy);  // 0 up, clockwise
    return kWords[(int(std::lround(a / 0.785398f)) % 8 + 8) % 8];
}

// A flick of the left stick: up to three landmarks within 45 degrees of it, the whole room deep, from
// the cursor, nearest first (the user's choice).
void caneFlick(float sx, float sy) {
    float rx, rz, fx, fz;
    caneFrameAxes(rx, rz, fx, fz);
    float wx = rx * sx + fx * sy, wz = rz * sx + fz * sy;
    const float wl = std::hypot(wx, wz);
    if (wl < 1e-3f) return;
    wx /= wl;
    wz /= wl;
    struct Hit {
        float d;
        const nav::CaneThing* t;
    };
    std::vector<Hit> hits;
    for (const nav::CaneThing& t : sCane.view.things) {
        if (!caneLandmark(t)) continue;
        const float dx = t.x - sCane.x, dz = t.z - sCane.z, d = std::hypot(dx, dz);
        if (d < 1.0f || (dx * wx + dz * wz) / d < 0.707f) continue;
        hits.push_back({d, &t});
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.d < b.d; });
    const char* way = caneWayWord(sx, sy);
    std::string text = way;
    if (hits.empty()) {
        text = std::string("Nothing ") + char(std::tolower(way[0])) + (way + 1);
    } else {
        text += ": ";
        for (size_t i = 0; i < hits.size() && i < 3; i++) {
            const nav::CaneThing& t = *hits[i].t;
            const float up = t.y - sCane.y;
            text += (i ? "; " : "") + t.label + (hits[i].d < 250.0f ? ", near" : hits[i].d > 700.0f ? ", far" : "") +
                    (up > 250.0f ? ", upstairs" : up < -250.0f ? ", downstairs" : "");
        }
    }
    say(text);
    log("[access] cane flick %s: %s", way, text.c_str());
}

bool caneKind(nav::Category c, Kind& k) {
    switch (c) {
    case nav::Category::Bosses: k = Kind::Boss; return true;
    case nav::Category::Doors: k = Kind::Door; return true;
    case nav::Category::Money: k = Kind::Money; return true;
    case nav::Category::Hearts: k = Kind::Heart; return true;
    case nav::Category::Keys: k = Kind::Key; return true;
    case nav::Category::Chests: k = Kind::Chest; return true;
    case nav::Category::Treasure: k = Kind::Treasure; return true;
    case nav::Category::Toads: k = Kind::Toad; return true;
    case nav::Category::People: k = Kind::Npc; return true;
    case nav::Category::Thrown: k = Kind::Thrown; return true;
    case nav::Category::Candles: k = Kind::Candle; return true;
    case nav::Category::Elements: k = Kind::Spirit; return true;
    default: return false;  // furniture, portraits, instruments: a low knock
    }
}

// Where in the room the cursor is, by the view: left, middle or right, toward the back or the front.
std::string caneWhere() {
    const float* r = sCane.view.room;
    const float cx = (r[0] + r[2]) * 0.5f, cz = (r[1] + r[3]) * 0.5f;
    const float hx = std::max((r[2] - r[0]) * 0.5f, 1.0f), hz = std::max((r[3] - r[1]) * 0.5f, 1.0f);
    float rx, rz, fx, fz;
    caneFrameAxes(rx, rz, fx, fz);
    const float dx = sCane.x - cx, dz = sCane.z - cz;
    const float u = (dx * rx + dz * rz) / (std::abs(hx * rx) + std::abs(hz * rz));
    const float v = (dx * fx + dz * fz) / (std::abs(hx * fx) + std::abs(hz * fz));
    const char* side = u < -0.33f ? "Left side" : u > 0.33f ? "Right side" : nullptr;
    const char* depth = v > 0.33f ? "toward the back" : v < -0.33f ? "toward the front" : nullptr;
    std::string text = side ? side : "";
    if (depth) text += text.empty() ? std::string(depth == std::string("toward the back") ? "Toward the back" : "Toward the front") : std::string(", ") + depth;
    if (text.empty()) text = "Middle of the room";
    const float lx = sCane.x - sCane.view.luigi[0], lz = sCane.z - sCane.view.luigi[2];
    if (std::hypot(lx, lz) < 60.0f) text += ", at Luigi";
    return text;
}

void caneStart() {
    sCane = Cane{};
    if (!nav::caneView(sCane.view)) return;
    sCane.on = true;
    sCane.x = sCane.view.luigi[0];
    sCane.y = sCane.view.luigi[1];
    sCane.z = sCane.view.luigi[2];
    float fy;
    if (nav::floorAt(sCane.x, sCane.z, sCane.y, fy)) sCane.y = fy;
    sCane.tickX = sCane.x;
    sCane.tickZ = sCane.z;
    sCane.lastFrame = sCane.movedAt = sCane.viewAt = SDL_GetTicks();
    sCane.hallway = roomWord(sCane.view.nameIndex).empty();
    sCane.tileX = int(std::floor(sCane.x / kCaneTile));
    sCane.tileZ = int(std::floor(sCane.z / kCaneTile));
    say("Scanner");
    log("[access] cane on at %.0f,%.0f,%.0f, %zu things in the room (box %.0f,%.0f to %.0f,%.0f)%s", sCane.x, sCane.y, sCane.z, sCane.view.things.size(),
        sCane.view.room[0], sCane.view.room[1], sCane.view.room[2], sCane.view.room[3], sCane.hallway ? ", a hallway: the camera's view is the border" : "");
    if (std::getenv("LM_ACCESS_WORLD_LOG"))
        for (const nav::CaneThing& t : sCane.view.things)
            log("[access]   cane can find %s at %.0f,%.0f,%.0f (half size %.0f by %.0f)", t.label.c_str(), t.x, t.y, t.z, t.halfX, t.halfZ);
}

void caneStop(const char* why) {
    if (!sCane.on) return;
    sCane.on = false;
    log("[access] cane off (%s)", why);
}
}  // namespace

bool caneActive() {
    std::lock_guard lk(sCaneM);
    return sCane.on;
}

bool caneRelease() {
    std::lock_guard lk(sCaneM);
    if (!sCane.on) return false;
    caneStop("left shoulder let go");
    return true;
}

void caneFrame(bool allowed) {
    std::lock_guard lk(sCaneM);
    const auto& set = port::settings().accessibility;
    std::uint64_t since = 0;
    const bool held = leftShoulderHeld(since);
    if (!sCane.on) {
        if (!active() || !set.whiteCane || !allowed || !held || SDL_GetTicks() - since < kCaneHoldMs || nav::menuOpen() || !inPlay() ||
            rd32(kCurMap) != kMansionMap)
            return;
        caneStart();
        if (!sCane.on) return;
    }
    if (!held || !allowed || nav::menuOpen() || !active()) {
        caneStop(!held ? "left shoulder let go" : "a menu opened");
        return;
    }
    const u64 now = SDL_GetTicks();
    // Test aid LM_CANE_DT=<seconds>: a fixed step per host frame, so a scripted virtual pad (timed in
    // frames) moves the cursor the same way whatever the frame rate.
    static const float sFixedDt = std::getenv("LM_CANE_DT") ? std::strtof(std::getenv("LM_CANE_DT"), nullptr) : 0.0f;
    const float dt = sFixedDt > 0.0f ? sFixedDt : std::min(float(now - sCane.lastFrame) / 1000.0f, 0.1f);
    sCane.lastFrame = now;
    // Things can come and go (money spilled): the list again every half second. The game is held, so
    // little changes.
    if (now - sCane.viewAt > 500) {
        const size_t before = sCane.view.things.size();
        nav::caneView(sCane.view);
        sCane.viewAt = now;
        if (sCane.view.things.size() != before && std::getenv("LM_ACCESS_WORLD_LOG"))
            for (const nav::CaneThing& t : sCane.view.things)
                log("[access]   cane can find %s at %.0f,%.0f,%.0f (half size %.0f by %.0f)", t.label.c_str(), t.x, t.y, t.z, t.halfX, t.halfZ);
    }
    // Move: the stick past its dead zone, finer near the middle.
    float sx = 0, sy = 0;
    controls::rightStick(sx, sy);
    const float mag = std::min(std::hypot(sx, sy), 1.0f);
    bool moved = false;
    float startX = sCane.x, startZ = sCane.z;
    if (mag > kCaneDead) {
        float rx, rz, fx, fz;
        caneFrameAxes(rx, rz, fx, fz);
        const float k = std::pow((mag - kCaneDead) / (1.0f - kCaneDead), 1.5f) * kCaneSpeed * dt / mag;
        float mx = (rx * sx + fx * sy) * k, mz = (rz * sx + fz * sy) * k;
        startX = sCane.x;
        startZ = sCane.z;
        const auto fits = [&](float x, float z, float& y) {
            const int o = caneOpen(x, z, y);
            return o == 0 || o == 3;
        };
        // Step along the move; at a wall slide along it, or stop. The first step that a wall or the
        // border refuses is a bump: a thump, and a knock felt in the controller (the user, 2026-12-01).
        float left = std::hypot(mx, mz);
        while (left > 0.01f) {
            const float step = std::min(left, kCaneStep), f = step / std::hypot(mx, mz);
            const float px = mx * f, pz = mz * f;
            float y;
            int ahead = caneOpen(sCane.x + px, sCane.z + pz, y);
            if (ahead == 3) ahead = 0;  // open space: the finger goes on over it
            // A bump: the first refusal, or one in a clearly new direction (another wall: a corner).
            const float sl0 = std::max(std::hypot(px, pz), 1e-3f);
            const bool newWay = sCane.bumped && (px * sCane.bumpDirX + pz * sCane.bumpDirZ) / sl0 < 0.5f;
            if (ahead != 0 && (!sCane.bumped || newWay)) {
                sCane.bumped = true;
                sCane.bumpDirX = px / sl0;
                sCane.bumpDirZ = pz / sl0;
                // Sliding along a wall into another one: a corner (the finger stops there now, where
                // before it eased round the furniture beside it).
                const float sl = std::max(std::hypot(px, pz), 1e-3f);
                if (sCane.atEdge && sCane.haveEdgeDir && std::abs((px * sCane.edgeX + pz * sCane.edgeZ) / sl) < 0.7f) sCane.cornerBump = true;
                sCane.bumpX = sCane.x;
                sCane.bumpZ = sCane.z;
                const float bx = sCane.x + px * 8.0f - sCane.view.luigi[0], bz = sCane.z + pz * 8.0f - sCane.view.luigi[2];
                const float pan = canePan(bx, bz);
                if (ahead == 1) caneThump(caneDir(bx, bz), 1.0f);
                else caneBorder(caneDir(bx, bz));
                if (set.navRumble) {
                    if (ahead == 1) controls::accessEffect(int(haptics::Effect::Thump), 1.0f, pan, 1.0f, 1.0f, 110);
                    else controls::accessEffect(int(haptics::Effect::Tap), 0.7f, pan, 0.5f, 0.5f, 50);
                }
                log("[access] cane bumps %s at %.0f,%.0f", ahead == 1 ? "a wall" : sCane.hallway ? "the edge of the view" : "the edge of the room", sCane.x, sCane.z);
            }
            if (ahead == 0) {
                sCane.x += px;
                sCane.z += pz;
            } else if (std::abs(px) > 0.01f && fits(sCane.x + px, sCane.z, y)) {
                sCane.x += px;
                mz = 0.0f;
            } else if (std::abs(pz) > 0.01f && fits(sCane.x, sCane.z + pz, y)) {
                sCane.z += pz;
                mx = 0.0f;
            } else {
                break;
            }
            sCane.y = y;
            moved = true;
            left -= step;
            if (std::hypot(mx, mz) < 0.01f) break;
        }
    }
    const float lx = sCane.view.luigi[0], lz = sCane.view.luigi[2];
    const float slid = moved ? std::hypot(sCane.x - startX, sCane.z - startZ) : 0.0f;
    // Off the wall again (away from where it bumped, and no longer at an edge): the next bump thumps
    // again. Sliding along the wall it bumped is not a new bump (the scrape covers it).
    if (sCane.bumped && !sCane.atEdge && std::hypot(sCane.x - sCane.bumpX, sCane.z - sCane.bumpZ) > kCaneBumpAgain) sCane.bumped = false;
    if (moved) {
        sCane.movedAt = now;
        sCane.restSaid = false;
    }
    // A flick of the left stick: the landmarks that way.
    {
        float fx = 0, fy = 0;
        controls::leftStick(fx, fy);
        const float m = std::hypot(fx, fy);
        if (m < 0.3f) sCane.flickArmed = true;
        else if (m > 0.8f && sCane.flickArmed) {
            sCane.flickArmed = false;
            caneFlick(fx / m, fy / m);
        }
    }
    // The floor's edge round the cursor: which way the wall lies (the open floor stops there).
    bool edge = false;
    float ex = 0, ez = 0;
    {
        for (int k = 0; k < 8; k++) {
            const float a = float(k) * 0.785398f, dx = std::cos(a), dz = std::sin(a);
            const float px = sCane.x + dx * kCaneEdgeProbe, pz = sCane.z + dz * kCaneEdgeProbe;
            float y;
            const int o = caneOpen(px, pz, y);
            if (o == 1 || o == 2) {
                edge = true;
                ex += dx;
                ez += dz;
            }
        }
        const float el = std::hypot(ex, ez);
        if (el > 1e-3f) {
            ex /= el;
            ez /= el;
        } else {
            edge = false;  // closed all round (or open all round): no one way
        }
    }
    bool tap = sCane.cornerBump;
    sCane.cornerBump = false;
    if (edge) {
        if (!sCane.haveEdgeDir) {
            sCane.haveEdgeDir = true;
            sCane.edgeX = ex;
            sCane.edgeZ = ez;
            sCane.edgeTurnFrames = 0;
        } else if (sCane.edgeX * ex + sCane.edgeZ * ez < kCaneCornerCos) {
            // A corner: the wall turned about 37 degrees or more (an inside corner swings it 45 as the
            // probes reach the new wall) while the cursor slid along it. Moving
            // straight away from a wall changes what the probes touch, and is not a corner.
            const bool along = moved && slid > 0.1f &&
                               std::abs((sCane.x - startX) * sCane.edgeX + (sCane.z - startZ) * sCane.edgeZ) / slid < 0.7f;
            if (moved && !along) {
                sCane.edgeX = ex;
                sCane.edgeZ = ez;
                sCane.edgeTurnFrames = 0;
            } else if ((along || sCane.edgeTurnFrames > 0) && ++sCane.edgeTurnFrames >= 2) {  // stopped in the corner still counts
                tap = true;
                sCane.edgeX = ex;
                sCane.edgeZ = ez;
                sCane.edgeTurnFrames = 0;
            }
        } else {
            sCane.edgeTurnFrames = 0;
        }
        if (moved) {
            sCane.scraped += slid;
            if (sCane.scraped >= kCaneScrapeEvery) {
                sCane.scraped = 0;
                caneScrape(caneDir(sCane.x - lx, sCane.z - lz));
            }
        }
    } else if (sCane.atEdge && moved && sCane.haveEdgeDir && slid > 0.1f &&
               std::abs((sCane.x - startX) * sCane.edgeX + (sCane.z - startZ) * sCane.edgeZ) / slid < 0.5f) {
        tap = true;  // the wall ended while the cursor slid along it
        sCane.haveEdgeDir = false;
    } else if (!edge) {
        sCane.haveEdgeDir = false;
    }
    sCane.atEdge = edge;
    if (tap) {
        sCane.tapAt = now;
        caneTick(caneDir(sCane.x - lx, sCane.z - lz), 0.4f);  // a low knock
        log("[access] cane edge turns at %.0f,%.0f", sCane.x, sCane.z);
    }
    // Vibration on the guide's controllers: steady along an edge, the double tap at a corner or an end.
    if (controls::hapticPad() && set.navRumble) {
        const float edgePan = canePan(sCane.x + ex * 40.0f - lx, sCane.z + ez * 40.0f - lz);
        if (controls::accessHaptics()) {  // DualSense haptics: a grain along the wall, two taps at a corner
            if (tap) {
                haptics::stop();
                controls::accessEffect(int(haptics::Effect::DoubleTap), 1.0f, edgePan, 0, 0, 0);
            } else if (edge && (!sCane.tapAt || now - sCane.tapAt >= kCaneTapMs)) {
                controls::accessFeel(int(haptics::Texture::Edge), moved ? 0.8f : 0.45f, 60, edgePan, 0.6f, 0.6f);
            }
        } else if (sCane.tapAt && now - sCane.tapAt < kCaneTapMs) {
            const u64 p = now - sCane.tapAt;
            const bool on = p < 50 || (p >= 110 && p < 160);
            controls::accessRumble(on ? 1.0f : 0.0f, on ? 1.0f : 0.0f, 35);
        } else if (edge) {
            controls::accessRumble(0.6f, 0.6f, 60);
        }
    }
    // Touching something: the nearest within reach (furniture by its edge).
    int touch = -1;
    float bestD = 1e30f;
    for (size_t i = 0; i < sCane.view.things.size(); i++) {
        const nav::CaneThing& t = sCane.view.things[i];
        if (std::abs(t.y - sCane.y) > 250.0f) continue;  // another floor
        const float ex = std::max(std::abs(t.x - sCane.x) - t.halfX, 0.0f), ez = std::max(std::abs(t.z - sCane.z) - t.halfZ, 0.0f);
        const float d = std::hypot(ex, ez);
        // A door stands in the wall, and the cursor stops short of walls (the floor's edge, about 65
        // from a wall): doors are touched from farther.
        // Solid furniture stops the cursor short of it too (the layout closes the cells within Luigi's
        // body radius of it): it is touched from its edge's reach.
        const float reach = t.category == nav::Category::Doors ? kCaneDoorTouch : t.halfX > 0.0f ? kCaneFurnitureTouch : kCaneTouch;
        // Several in reach: the one the cursor is closest to for its own reach (a wide poster on the wall
        // must not hide the door beside it).
        // A door close by goes before furniture the finger is over: in the Foyer the stair front's
        // poster runs past the door beside it.
        const float score = t.category == nav::Category::Doors && d < kCaneDoorFirst ? -1.0f + d / reach : d / reach;
        if (d < reach && score < bestD) {
            bestD = score;
            touch = int(i);
        }
    }
    const std::string label = touch >= 0 ? sCane.view.things[touch].label : std::string();
    // The grid: a new tile under the finger.
    const int tileX = int(std::floor(sCane.x / kCaneTile)), tileZ = int(std::floor(sCane.z / kCaneTile));
    const bool newTile = tileX != sCane.tileX || tileZ != sCane.tileZ;
    sCane.tileX = tileX;
    sCane.tileZ = tileZ;
    if (touch >= 0 && (label != sCane.touchLabel || newTile)) {
        // Something new: its name, and furniture's size in tiles. The same thing on another tile: its
        // sound and its name again (the user's design).
        const nav::CaneThing& t = sCane.view.things[touch];
        const bool first = label != sCane.touchLabel;
        const std::string size = first ? caneSize(t) : std::string();
        // Things the nozzle works on: which way to tilt it from where Luigi stands (the user, 2026-12-02).
        const std::string tilt = first && !t.tilt.empty() ? ", " + t.tilt : std::string();
        say((size.empty() ? label : label + ", " + size) + tilt);
        Kind k;
        const float pan = canePan(t.x - lx, t.z - lz);
        const binaural::Dir dir = caneDir(t.x - lx, t.z - lz);
        if (caneKind(t.category, k)) playTone(sCaneThing, k, dir, 1.0f);
        else caneTick(dir, 0.5f);
        if (set.navRumble) controls::accessEffect(int(haptics::Effect::Knock), 0.7f, pan, 0, 0, 0);
        sCane.restSaid = true;  // the thing's name says where it is
        if (first) log("[access] cane touches %s at %.0f,%.0f%s%s", label.c_str(), t.x, t.z, size.empty() ? "" : ", ", size.c_str());
        else log("[access] cane on another tile of %s", label.c_str());
    }
    sCane.touchLabel = label;
    if (std::getenv("LM_ACCESS_WORLD_LOG")) {  // where the cursor is, once a second
        static u64 sAt = 0;
        if (now - sAt >= 1000) {
            sAt = now;
            log("[access] cane at %.0f,%.0f,%.0f, edge %d, touching %s", sCane.x, sCane.y, sCane.z, int(edge), label.empty() ? "nothing" : label.c_str());
        }
    }
    if (sCane.atEdge) {  // along an edge the scrape sounds instead of the floor tick
        sCane.tickX = sCane.x;
        sCane.tickZ = sCane.z;
    }
    {
        float y;
        const bool space = caneOpen(sCane.x, sCane.z, y) == 3;
        if (space != sCane.overSpace) log("[access] cane %s at %.0f,%.0f", space ? "over open space" : "back over the floor", sCane.x, sCane.z);
        sCane.overSpace = space;
    }
    if (touch < 0 && newTile && sCane.overSpace) {  // open space: a breath for each tile
        sCane.tickX = sCane.x;
        sCane.tickZ = sCane.z;
        caneSpace(caneDir(sCane.x - lx, sCane.z - lz));
        if (set.navRumble) controls::accessEffect(int(haptics::Effect::Tick), 0.3f, canePan(sCane.x - lx, sCane.z - lz), 0, 0, 0);
    } else if (touch < 0 && newTile && !sCane.atEdge) {  // bare floor: a tick for each tile
        sCane.tickX = sCane.x;
        sCane.tickZ = sCane.z;
        const float dist = std::hypot(sCane.x - lx, sCane.z - lz);
        const float pan = canePan(sCane.x - lx, sCane.z - lz);
        caneTick(caneDir(sCane.x - lx, sCane.z - lz), 0.8f + std::min(dist / 1500.0f, 1.0f) * 0.8f);
        if (set.navRumble) controls::accessEffect(int(haptics::Effect::Tick), 0.8f, pan, 0, 0, 0);
    }
    if (touch < 0 && !sCane.restSaid && now - sCane.movedAt >= kCaneRestMs) {
        sCane.restSaid = true;
        const std::string where = sCane.overSpace ? "Open space, a drop below. " + caneWhere() : caneWhere();
        say(where);
        log("[access] cane rests at %.0f,%.0f: %s", sCane.x, sCane.z, where.c_str());
    }
}

}  // namespace recomp::access
