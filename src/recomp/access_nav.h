// Screen reader support: the Go to menu and Luigi's automatic walking (src/recomp/access_nav.cpp).
#pragma once

#include <cstdint>
#include <array>
#include <string>
#include <vector>

namespace recomp::access::nav {

// What a target is worked with, from where Luigi stands: an element sprayed with the left trigger,
// or the vacuum (right trigger). The walk turns him to it and locks the aim (aimLock).
enum class Aim { None, Fire, Water, Ice, Vacuum };

enum class Category { Bosses, Doors, Money, Hearts, Keys, Chests, Treasure, Toads, People, Thrown, Candles, Elements, Portraits, Instruments, Furniture, Hidden, Count };

constexpr float kNoHeight = -1e9f;  // Object::height not known

struct Object {
    Category category;
    float x, y, z;
    std::uint32_t id;  // actor or door id, 0 for spilled money
    float reach;       // above 0: Luigi stops this far away and presses A
    std::string name;  // empty: the category's word
    bool open = false;  // a boundary with no door: Luigi walks through it
    std::string note;   // said in the menu only: "visited", "searched"
    std::uint32_t row = ~0u;  // furniture: its table row
    std::string arrive;  // said after "Near ..." on arrival: what to do there
    float frontX = 0.0f, frontZ = 0.0f;  // a chest: the way its front faces, 0,0 unknown
    Aim aim = Aim::None;  // worked from a distance: the walk ends turned to it, locked on
    float aimY = 0.0f;    // the height to aim at
    float height = kNoHeight;  // what the nozzle works on (a ghost, yarn, a peel): its height; else aimY with an aim
};

// The target a walk ended at, to aim at while Luigi stays there. serial rises with each new lock.
struct AimLock {
    bool on = false;
    Aim with = Aim::None;
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float standX = 0.0f, standZ = 0.0f;
    std::string name;
    std::uint32_t serial = 0;
    std::uint32_t id = 0;  // the target's actor, if it has one: a spirit moves, and is followed
};
AimLock aimLock();
void clearAim();

// From access_world.cpp each input read, while Luigi is free to move.
// minX..maxZ: Luigi's room. Routes stay inside it. nameIndex: the room's name index, the number the
// furniture table uses.
void publish(const std::vector<Object>& objects, float x, float y, float z, std::uint32_t map, std::uint32_t room, std::uint32_t nameIndex,
             float minX, float minZ, float maxX, float maxZ);
// Steers Luigi while he walks. rightX / rightZ: the camera's right axis. True while walking; the
// player moving the stick stops it.
bool drive(float rightX, float rightZ, std::uint16_t& button, std::int8_t& stickX, std::int8_t& stickY);
// What lies around Luigi on the map's layout (col.mp and the furniture table), for the vibration guide
// and the stairs line. known: the layout is ready and he stands on one of its floors.
struct Feel {
    bool known = false;
    bool wall = false;                 // a wall, a drop or solid furniture within touch
    float wallX = 0, wallZ = 0;        // wall: which way it lies from him on the floor (unit vector)
    bool stairs = false;               // the floor rises one way and falls the other
    float upX = 0, upZ = 0;            // stairs: which way is up on the floor (unit vector)
    float downX = 0, downZ = 0;        // and which way down
    float furnitureEdge = 1e30f;       // the nearest piece of furniture at his height, from its edge
    float furnitureX = 0, furnitureZ = 0;  // and from him to its middle, on the floor
};
Feel feel(float x, float y, float z, std::uint32_t nameIndex);
// The white cane: what the Go to menu lists in Luigi's room (its Hidden items left out), with the names
// the menu gives them, and his room's box.
struct CaneThing {
    float x, y, z;
    std::string label;
    Category category;
    float halfX = 0, halfZ = 0;  // furniture: half its size on the floor
    std::string tilt;  // things the nozzle works on: "vacuum up", "vacuum level" or "vacuum down" from Luigi
};
struct CaneView {
    std::vector<CaneThing> things;
    float luigi[3] = {};
    float room[4] = {};  // min x, min z, max x, max z
    std::uint32_t nameIndex = 0;  // the room's name index (a hallway has no room name)
};
bool caneView(CaneView& out);
// Banana peels in Luigi's room (x, y, z each): Go to routes go round them (a slip stops a walk or a lock).
void setHazards(std::vector<std::array<float, 3>> peels);
// Open floor at x, z on the level nearest nearY (within a step): its height in y.
bool floorAt(float x, float z, float nearY, float& y);
// Floor at x, z on that level that the layout closes (furniture, or the strip along a wall).
bool floorClosed(float x, float z, float nearY);
// No floor at x, z on that level, but floor further down: open space over a drop (a railing, a stairwell).
bool floorBelow(float x, float z, float nearY);
void cancel(const char* reason);  // an event started, or similar
void doorLocked();                // the door Luigi tried is locked: the walk ends
// The Game Boy Horror's search view: the furniture of Luigi's room closest to the middle of the view.
// angle starts as the widest allowed and comes back as how far off centre it is, with its size taken
// off, counted left and right only. height comes back as the angle up to it. Empty: nothing nearer
// the middle than angle.
// The search view's purpose in Luigi's room (cheese, a mouse hole, the telescope, the crystal ball,
// a mirror, a dog house): the nearest, where its middle is, and its word. False when there is none.
bool searchSpot(float out[3], std::string& word);
// The plants in Luigi's room that give treasure when watered (the Courtyard's, the Balcony's).
std::vector<std::array<float, 3>> waterSpots();
std::string aimedFurniture(const float eye[3], const float dir[3], float& angle, float& height, float heightWeight);
// Where a row of the map's furniture table stands. False if the row is not one the mod lists.
bool furnitureRow(std::uint32_t row, float out[3]);
// The player pressed A: says what furniture Luigi is facing, if any.
void pressedA(float x, float z, float facingX, float facingZ, bool roomDark);
void noteVisited(std::uint32_t id);  // Luigi has been to this object: the menu says so
// The furniture table row a Boo hides in now in Luigi's room (watchBoos), ~0u for none: the Go to
// menu marks that piece and lists the Boo under Hidden (the user asked for it, 2026-11-22).
void setBooRow(std::uint32_t row);

// Test aid LM_ACCESS_NAV_AUDIT: plots between the doors of each room and logs the failures.
struct AuditDoor {
    float x, y, z;
    std::uint32_t leadsTo;
};
struct AuditRoom {
    std::uint32_t number;
    float minX, minZ, maxX, maxZ;
    std::vector<AuditDoor> doors;
};
void audit(int map, std::vector<AuditRoom> rooms);

void toggleMenu();
bool menuOpen();
void drawMenu();  // once per frame, inside the ImGui frame

}  // namespace recomp::access::nav
