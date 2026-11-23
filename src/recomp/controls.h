#pragma once
// Controller configuration (F1 > Controls, docs/CONTROLS.md): which device drives each
// GameCube port, per-device binding profiles for every GameCube input, stick/trigger
// shaping and rumble. Saved in settings.ini; applied to Aurora's PAD live.
#include <dolphin/types.h>

#include <string>

union SDL_Event;
struct PADStatus;

namespace recomp::controls {

// F1 menu tab (host thread). Returns true when a setting changed (the menu saves on close).
bool drawTab();
void selectSubTab(const char* name);  // "Ports", "Bindings", "Analog" or "DSU": selected on the next drawTab() (test aids)
// Host event loop, before the menu's own hotkeys. True: the event belongs to a "press a
// button to bind" capture and must not reach F1/Esc or other hotkeys.
bool handleEvent(const SDL_Event& ev);

// hle_pad.cpp, around Aurora's PADRead: beforeRead assigns devices to ports (hot-plug)
// and pushes changed bindings to Aurora; afterRead applies dead zones / sensitivity and
// records the values for the menu's input test.
void beforeRead();
void afterRead(PADStatus* status);
// PADControlMotor with the port's rumble setting applied.
void controlMotor(u32 chan, u32 cmd);
// A short buzz on port 1's gamepad, for accessibility cues, over the game's own rumble.
void accessPulse(u32 ms);
// Port 1's two motors for the accessibility layer (0..1 each) for ms, over the game's own rumble.
void accessRumble(float low, float high, u32 ms);
// The gamepad button (SDL_GamepadButton) bound to the GameCube A (b false) or B button on port 1's
// gamepad, so the accessibility menus confirm and close with the same buttons as the game: Nintendo
// pads have A on the right, other pads by position. -1: no gamepad, or not bound to a button.
int menuButton(bool b);
// What the player's controller calls the button bound to the GameCube A, B, X or Y ('A'...'Y') on port
// 1: "B" on an Xbox pad for the game's X, "Circle" on a PlayStation pad. The letter itself with no gamepad.
std::string faceButtonName(char gc);

}  // namespace recomp::controls
