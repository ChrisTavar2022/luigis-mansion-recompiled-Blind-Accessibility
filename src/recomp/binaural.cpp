// Binaural rendering of the accessibility cues: see binaural.h.
#include "recomp/binaural.h"

#include <algorithm>
#include <cmath>

namespace recomp::binaural {
namespace {
constexpr float kPi = 3.14159265f;
constexpr float kHeadRadius = 0.0875f;  // metres, an average head
constexpr float kSound = 343.0f;        // metres a second
constexpr float kHeadDelay = kHeadRadius / kSound * float(kRate);  // a/c in samples, about 12.2

// The far ear's shadow and the near ear's lift, as a first-order filter (Brown and Duda's head model,
// bilinear transform): alpha 1.5 is a 3.5 dB lift of the highs facing the ear (the model's 2, a 6 dB
// lift, made a cue at the side 10 dB louder than ahead), 0.1 a 20 dB cut opposite.
struct Shadow {
    float b0 = 1, b1 = 0, a1 = 0;
    float x1 = 0, y1 = 0;
    void set(float earAngle) {  // radians between the sound and the ear's axis
        // Flat for a sound square to the ear's side (straight ahead or behind, so a cue ahead keeps its
        // level in both ears), rising facing the ear, falling smoothly behind the head.
        const float alpha = earAngle <= kPi * 0.5f ? 1.0f + 0.5f * std::cos(earAngle)
                                                    : 1.0f - 0.9f * std::sin((earAngle - kPi * 0.5f));
        const float w0 = kSound / kHeadRadius, k = 2.0f * float(kRate);
        const float d = 2.0f * w0 + k;
        b0 = (2.0f * w0 + alpha * k) / d;
        b1 = (2.0f * w0 - alpha * k) / d;
        a1 = (2.0f * w0 - k) / d;
    }
    float run(float x) {
        const float y = b0 * x + b1 * x1 - a1 * y1;
        x1 = x;
        y1 = y;
        return y;
    }
};

// The time sound takes round the head to an ear, in samples (Brown and Duda): less facing it.
float earDelay(float earAngle) {
    const float t = earAngle < kPi * 0.5f ? -std::cos(earAngle) : earAngle - kPi * 0.5f;
    return kHeadDelay * (1.0f + t);
}

float tap(const std::vector<float>& x, float at) {  // linear fractional read, zero outside
    if (at < 0.0f) return 0.0f;
    const std::size_t i = std::size_t(at);
    if (i + 1 >= x.size()) return i < x.size() ? x[i] : 0.0f;
    const float f = at - float(i);
    return x[i] * (1.0f - f) + x[i + 1] * f;
}
}  // namespace

Dir fromOffset(float side, float ahead, float up) {
    Dir d;
    const float flat = std::hypot(side, ahead);
    d.azimuth = flat < 1e-4f ? 0.0f : std::atan2(side, ahead);
    d.elevation = std::atan2(up, std::max(flat, 1e-4f));
    return d;
}

Dir fromPan(float pan) {
    Dir d;
    d.azimuth = std::clamp(pan, -1.0f, 1.0f) * kPi * 0.5f;
    return d;
}

void render(const float* mono, std::size_t n, const Dir& d, float gain, std::vector<float>& out) {
    // Direction as a unit vector: x right, y up, z ahead.
    const float ce = std::cos(d.elevation);
    const float x = std::sin(d.azimuth) * ce, y = std::sin(d.elevation), z = std::cos(d.azimuth) * ce;
    const float angleR = std::acos(std::clamp(x, -1.0f, 1.0f)), angleL = std::acos(std::clamp(-x, -1.0f, 1.0f));
    // The outer ear (Brown and Duda's pinna model): five echoes, their delays set by the direction in
    // interaural-polar terms (theta round to the side, phi round the head from the front: 0 ahead, 90
    // overhead, 180 behind). Delays in samples at 44.1 kHz in the model, scaled to ours.
    const float theta = std::asin(std::clamp(x, -1.0f, 1.0f));
    const float phi = std::atan2(y, z);  // -pi..pi: 0 ahead, pi/2 up, pi behind
    static const float kRho[5] = {0.5f, -1.0f, 0.5f, -0.25f, 0.25f};
    static const float kA[5] = {1.0f, 5.0f, 5.0f, 5.0f, 5.0f};
    static const float kB[5] = {2.0f, 4.0f, 7.0f, 11.0f, 13.0f};
    static const float kD[5] = {1.0f, 0.5f, 0.5f, 0.5f, 0.5f};
    float pinnaDelay[5];
    for (int k = 0; k < 5; k++) {
        const float t = kA[k] * std::cos(theta * 0.5f) * std::sin(kD[k] * (kPi * 0.5f - phi)) + kB[k];
        pinnaDelay[k] = std::max(t, 0.5f) * float(kRate) / 44100.0f;
    }
    // The pinna sum, once (both ears hear the same outer-ear colour here; the head does the rest).
    std::vector<float> p(n);
    {
        std::vector<float> src(mono, mono + n);
        for (std::size_t i = 0; i < n; i++) {
            float s = src[i];
            for (int k = 0; k < 5; k++) s += kRho[k] * 0.6f * tap(src, float(i) - pinnaDelay[k]);
            p[i] = s;
        }
    }
    // Behind: the outer ear shades the highs (a 3 kHz low-pass mixed in by how far behind).
    const float behind = std::clamp(-z, 0.0f, 1.0f);
    if (behind > 0.0f) {
        const float c = 1.0f - std::exp(-2.0f * kPi * 3000.0f / float(kRate));
        float lp = 0.0f;
        for (float& s : p) {
            lp += (s - lp) * c;
            s = s - behind * 0.35f * (s - lp);
        }
    }
    const float delayL = earDelay(angleL), delayR = earDelay(angleR);
    Shadow shL, shR;
    shL.set(angleL);
    shR.set(angleR);
    const std::size_t frames = n + kTail;
    out.assign(frames * 2, 0.0f);
    // Two faint early reflections per ear, at different times for each (a small room's first echoes):
    // they move the sound out of the head without a heard echo.
    constexpr float kRefl = 0.11f;
    const float reflL[2] = {float(kRate) * 0.0061f, float(kRate) * 0.0093f};
    const float reflR[2] = {float(kRate) * 0.0072f, float(kRate) * 0.0105f};
    float rlpL = 0.0f, rlpR = 0.0f;
    // Normalising: the model's lift facing an ear adds level; keep a centred sound as loud as before.
    const float norm = gain * 0.5f;
    for (std::size_t i = 0; i < frames; i++) {
        const float l = shL.run(tap(p, float(i) - delayL));
        const float r = shR.run(tap(p, float(i) - delayR));
        // The reflections come from the room round about, so each ear hears them from both sides.
        rlpL += ((tap(p, float(i) - reflL[0]) - tap(p, float(i) - reflL[1]) * 0.7f) - rlpL) * 0.35f;
        rlpR += ((tap(p, float(i) - reflR[0]) - tap(p, float(i) - reflR[1]) * 0.7f) - rlpR) * 0.35f;
        out[i * 2] = (l + rlpL * kRefl) * norm;
        out[i * 2 + 1] = (r + rlpR * kRefl) * norm;
    }
}

}  // namespace recomp::binaural
