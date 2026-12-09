#pragma once
// 3-D sound for the accessibility cues on headphones (the user's request, 2026-12-01: "premium 3-D
// immersive sound ... everything lines up with good headphones"). Before, a cue was only placed left
// or right (level and the delay between the ears), so a sound behind was the same as one in front.
// This renders a mono cue binaurally with a structural head model (Brown and Duda, 1998: a spherical
// head's delay and shadow for each ear, and outer-ear echoes whose timing changes with direction, which
// carry front, back and height), a little dulling for sounds behind, and two faint early reflections
// so the sound sits outside the head. No measured data files are needed.
#include <cstddef>
#include <vector>

namespace recomp::binaural {

constexpr int kRate = 48000;

// A direction from the listener: azimuth in radians, 0 straight ahead, positive to the right, plus or
// minus pi behind; elevation in radians, positive up.
struct Dir {
    float azimuth = 0.0f;
    float elevation = 0.0f;
};

// Ahead, side and up offsets (any units) to a direction.
Dir fromOffset(float side, float ahead, float up);
// The old left-right pan (-1 left, 1 right, in front) as a direction.
Dir fromPan(float pan);

// The extra frames render adds after the sound (delays and reflections).
constexpr std::size_t kTail = 640;

// Renders n mono samples at kRate into interleaved stereo, gain applied. out is resized to
// (n + kTail) * 2 frames' worth of floats.
void render(const float* mono, std::size_t n, const Dir& d, float gain, std::vector<float>& out);

}  // namespace recomp::binaural
