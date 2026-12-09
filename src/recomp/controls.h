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
// Both return what happened, for the log: "ok", or why nothing was sent.
std::string accessPulse(u32 ms);
// Port 1's gamepad is a DualSense, a Switch Pro or a Switch 2 Pro controller: the vibration guides for
// walls and doors and for the vacuum are for these (the user's choice, for their finer motors).
bool hapticPad();
// Port 1's right stick, -1 to 1 each way, y up positive (the white cane reads it while the game is
// held). False with no gamepad on port 1.
bool rightStick(float& x, float& y);
bool leftStick(float& x, float& y);  // the same for the left stick
// Port 1's two motors for the accessibility layer (0..1 each) for ms, over the game's own rumble.
// On a DualSense with its audio haptics open (haptics.h) the same mix plays as haptics.
std::string accessRumble(float low, float high, u32 ms);
// Port 1's DualSense plays real haptics now (USB, its sound device open, rumble on for the pad).
bool accessHaptics();
// A steady feel (haptics::Texture) at level for ms, placed by pan; without haptics the two motors at
// low and high instead.
void accessFeel(int texture, float level, u32 ms, float pan, float low, float high);
// A one-shot (haptics::Effect); without haptics the motors at low and high for ms (0: nothing).
void accessEffect(int effect, float gain, float pan, float low, float high, u32 ms);
void accessPull(float lined, float pan, u32 ms);  // DualSense haptics only: the pull guide by how well lined up (haptics::pull)
// The gamepad button (SDL_GamepadButton) bound to the GameCube A (b false) or B button on port 1's
// gamepad, so the accessibility menus confirm and close with the same buttons as the game: Nintendo
// pads have A on the right, other pads by position. -1: no gamepad, or not bound to a button.
int menuButton(bool b);
// What the player's controller calls the button bound to the GameCube A, B, X or Y ('A'...'Y') on port
// 1: "B" on an Xbox pad for the game's X, "Circle" on a PlayStation pad. The letter itself with no gamepad.
std::string faceButtonName(char gc);

}  // namespace recomp::controls
