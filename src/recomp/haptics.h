#pragma once
// DualSense audio haptics (the user's request, 2026-12-01: real haptics, not buzzes). A DualSense on
// USB is also a sound device with four outputs: the first two its speaker and headset, the last two its
// left and right voice-coil actuators. Waveforms written there are felt as the controller's real
// haptics (textures, knocks, taps), where SDL's rumble only gives the emulated two-motor buzz.
// Everything here runs on its own SDL audio stream; with no such device (Bluetooth, another pad, the
// tests' dummy audio driver) available() is false and callers fall back to rumble.
#include <cstdint>
#include <string>

namespace recomp::haptics {

// A steady feel, held for ms and renewed by calling again (the latest call wins).
enum class Texture {
    Rumble,   // the old two-motor mix: low is a deep 55 Hz, high a smooth 170 Hz
    Wall,     // rough and grainy: pressed against a wall
    Use,      // a fine fast tingle: something to use is at hand
    Edge,     // a light grain: the scanner sliding along a wall
    Vacuum,   // a whoosh: the vacuum guide, stronger as the thing ahead is nearer
    Pull,     // tension: a ghost on the vacuum
};
// One-shot effects, mixed over the steady feel.
enum class Effect {
    Thump,      // a heavy low knock: bumping into a wall
    Tap,        // a crisp tap
    DoubleTap,  // two taps: a corner, a wall ending
    Knock,      // a short wooden knock: furniture under the scanner
    Tick,       // a faint tick: the scanner stepping onto a new tile of bare floor
    Hook,       // a strong falling surge: the vacuum hooked a ghost
    Pulse,      // a soft rounded pulse: a doorway
    Lock,       // a crisp rising double click: the pull has just lined up with the way away from the ghost
};

// True when the DualSense's sound device is open with its four outputs and the setting is on.
bool available();
// Looks for the device now and then (call often; cheap). Opens or closes it as it comes and goes.
void poll();
// pan -1 (left actuator) to 1 (right); level 0..1.
void texture(Texture t, float level, std::uint32_t ms, float pan = 0.0f);
void rumble(float low, float high, std::uint32_t ms);  // Texture::Rumble with both motors' levels
void play(Effect e, float gain = 1.0f, float pan = 0.0f);
void playAt(Effect e, float gain, float pan, std::uint32_t delayMs);  // the same, delayMs from now (menu samples)
void stop();  // the steady feel ends now
// The pull guide while a ghost is on the vacuum: lined 0 (pulling straight at the ghost) to 1 (straight
// away from it). The better the angle, the stronger, higher and smoother: a faint slow rough throb far
// off, a strong smooth hum lined up.
void pull(float lined, float pan, std::uint32_t ms);
float pullLevel(float lined);  // its strength, 0..1, for the rumble fallback too
// Samples for the vibration key in the menu: a steady feel for ms, or the pull swept from badly off to lined up.
void demoPull();
// The device's name and state, for the log and the settings page.
std::string status();

}  // namespace recomp::haptics
