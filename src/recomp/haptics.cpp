// DualSense audio haptics: see haptics.h. The synth runs in the stream's callback on SDL's audio
// thread; callers only change a little shared state under a mutex.
#include "recomp/haptics.h"

#include "port/settings.h"
#include "recomp/access.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace recomp {
void log(const char* fmt, ...);  // runtime.cpp
}

namespace recomp::haptics {
namespace {
constexpr int kRate = 48000;
constexpr int kChannels = 4;  // speaker left, right, then the left and right actuators
constexpr float kTwoPi = 6.2831853f;

struct Bed {
    Texture tex = Texture::Rumble;
    float level = 0.0f, low = 0.0f, high = 0.0f, pan = 0.0f;
    std::uint64_t until = 0;  // SDL ticks
};
struct Voice {
    Effect e;
    float gain, pan;
    int sample = 0;
    std::uint64_t startAt = 0;  // SDL ticks; 0 at once
};

std::mutex sM;
Bed sBed;
std::vector<Voice> sVoices;
SDL_AudioStream* sStream = nullptr;
SDL_AudioDeviceID sDevice = 0;
std::string sName, sWhy = "not looked for yet";
std::atomic<bool> sOpen{false};
std::atomic<std::uint64_t> sDemoPullAt{0};  // the vibration key's pull sample, when it started
}  // namespace
float pullLevel(float lined);
namespace {
std::uint64_t sLookedAt = 0;

const bool sLog = [] {
    const char* v = std::getenv("LM_HAPTICS_LOG");
    return v && *v && *v != '0';
}();

// Synth state (audio thread only).
float sPhase[4] = {};
float sNoise = 0.0f, sNoiseLp = 0.0f, sNoiseLp2 = 0.0f;
std::uint32_t sSeed = 22222;
// The feel now playing and the one it replaced, fading out under it (a crossfade, not a cut: the user
// asked for fades, 2026-12-02). Each keeps its own level and pan, smoothed per sample.
struct Slot {
    Bed bed;
    float level = 0.0f, pan = 0.0f;
    float phase[3] = {};
};
Slot sNow, sOld;

// How fast each feel comes in and dies away, in ms: the wall is felt at once, things to use and the
// vacuum guide swell in, so each has its own shape as well as its own texture.
float attackMs(Texture t) {
    switch (t) {
    case Texture::Rumble: return 8.0f;
    case Texture::Wall: return 20.0f;
    case Texture::Use: return 140.0f;
    case Texture::Edge: return 40.0f;
    case Texture::Vacuum: return 110.0f;
    case Texture::Pull: return 60.0f;
    }
    return 20.0f;
}
float releaseMs(Texture t) {
    switch (t) {
    case Texture::Rumble: return 25.0f;
    case Texture::Wall: return 50.0f;
    case Texture::Use: return 220.0f;
    case Texture::Edge: return 90.0f;
    case Texture::Vacuum: return 260.0f;
    case Texture::Pull: return 160.0f;
    }
    return 60.0f;
}
float coef(float ms) { return 1.0f - std::exp(-1.0f / (std::max(ms, 1.0f) * 0.001f * float(kRate) / 4.6f)); }  // ~99% in ms

float noise() {
    sSeed = sSeed * 1664525u + 1013904223u;
    return float(std::int32_t(sSeed)) / 2147483648.0f;
}

int effectLength(Effect e) {
    switch (e) {
    case Effect::Thump: return kRate * 110 / 1000;
    case Effect::Tap: return kRate * 30 / 1000;
    case Effect::DoubleTap: return kRate * 140 / 1000;
    case Effect::Knock: return kRate * 45 / 1000;
    case Effect::Tick: return kRate * 14 / 1000;
    case Effect::Hook: return kRate * 420 / 1000;
    case Effect::Pulse: return kRate * 120 / 1000;
    case Effect::Lock: return kRate * 110 / 1000;
    }
    return 0;
}

// One sample of a one-shot at time t seconds from its start (n: its own sample counter).
float effectSample(Effect e, int n) {
    const float t = float(n) / float(kRate);
    switch (e) {
    case Effect::Thump: {  // a 25 ms click on the attack, under a deep decaying 58 Hz body
        const float body = std::sin(kTwoPi * 58.0f * t) * std::exp(-t * 28.0f) * std::min(t * 600.0f, 1.0f);
        const float click = t < 0.025f ? std::sin(kTwoPi * 180.0f * t) * (1.0f - t / 0.025f) : 0.0f;
        return body * 1.0f + click * 0.6f;
    }
    case Effect::Tap: {  // a crisp 200 Hz half-sine burst
        const float env = std::sin(3.14159265f * std::min(t / 0.030f, 1.0f));
        return std::sin(kTwoPi * 200.0f * t) * env;
    }
    case Effect::DoubleTap: {  // 30 on, 70 off, 30 on, 10 off
        const float a = t < 0.030f ? t : (t >= 0.100f && t < 0.130f ? t - 0.100f : -1.0f);
        if (a < 0.0f) return 0.0f;
        return std::sin(kTwoPi * 210.0f * a) * std::sin(3.14159265f * a / 0.030f);
    }
    case Effect::Knock: {  // wooden: 95 Hz with a quick decay
        return std::sin(kTwoPi * 95.0f * t) * std::exp(-t * 70.0f) * std::min(t * 800.0f, 1.0f);
    }
    case Effect::Tick: {  // faint and high
        return std::sin(kTwoPi * 320.0f * t) * std::sin(3.14159265f * t / 0.014f) * 0.45f;
    }
    case Effect::Hook: {  // a surge falling from 160 to 60 Hz, strong then fading
        const float f = 160.0f - 100.0f * std::min(t / 0.42f, 1.0f);
        sPhase[3] += kTwoPi * f / float(kRate);
        const float env = std::min(t * 120.0f, 1.0f) * (1.0f - t / 0.42f);
        return std::sin(sPhase[3]) * env;
    }
    case Effect::Pulse: {  // rounded, 120 Hz
        return std::sin(kTwoPi * 120.0f * t) * std::sin(3.14159265f * t / 0.120f) * 0.85f;
    }
    case Effect::Lock: {  // two crisp clicks, the second higher: 0-35 ms at 180 Hz, 60-95 ms at 260 Hz
        if (t < 0.035f) return std::sin(kTwoPi * 180.0f * t) * std::sin(3.14159265f * t / 0.035f);
        if (t >= 0.060f && t < 0.095f) return std::sin(kTwoPi * 260.0f * (t - 0.060f)) * std::sin(3.14159265f * (t - 0.060f) / 0.035f);
        return 0.0f;
    }
    }
    return 0.0f;
}

// The noise sources, stepped once per sample for both slots.
void stepNoise() {
    sNoise = noise();
    sNoiseLp += (sNoise - sNoiseLp) * 0.02f;     // slow wander, for roughness
    sNoiseLp2 += (sNoise - sNoiseLp2) * 0.2f;    // grit
}

// The steady feel's sample (mono) at the bed's level. b.low/b.high carry the strength asked for
// (the level fades separately), which sets the vacuum's pitch and the pull's throb rate.
float bedSample(const Bed& b, float* sPhase) {
    const float dt = 1.0f / float(kRate);
    switch (b.tex) {
    case Texture::Rumble: {
        sPhase[0] += kTwoPi * 55.0f * dt;
        sPhase[1] += kTwoPi * 170.0f * dt;
        return std::sin(sPhase[0]) * b.low * 0.9f + std::sin(sPhase[1]) * b.high * 0.6f;
    }
    case Texture::Wall: {  // 70 Hz, its strength wandering, with grit on top
        sPhase[0] += kTwoPi * 70.0f * dt;
        const float rough = 0.55f + 0.45f * std::clamp(sNoiseLp * 8.0f, -1.0f, 1.0f);
        return (std::sin(sPhase[0]) * rough * 0.85f + sNoiseLp2 * 0.35f) * b.level;
    }
    case Texture::Use: {  // a high, clean 240 Hz "purr": two quick buzzes, then a rest, 4 times a second
        sPhase[0] += kTwoPi * 240.0f * dt;
        sPhase[1] += 4.0f * dt;
        if (sPhase[1] >= 1.0f) sPhase[1] -= 1.0f;
        const float p = sPhase[1];  // 0..1 of a 250 ms bar: on 0-0.16, off, on 0.28-0.44, rest
        const float on = p < 0.16f ? std::sin(3.14159265f * p / 0.16f) : (p >= 0.28f && p < 0.44f) ? std::sin(3.14159265f * (p - 0.28f) / 0.16f) : 0.0f;
        return std::sin(sPhase[0]) * on * 0.75f * b.level;
    }
    case Texture::Edge: {  // a light dry scratch: high grain, little tone, softer than the wall
        sPhase[0] += kTwoPi * 190.0f * dt;
        return (std::sin(sPhase[0]) * 0.2f + (sNoise - sNoiseLp2) * 0.7f) * b.level;
    }
    case Texture::Vacuum: {  // a whoosh over a hum whose pitch rises as the thing ahead nears: 70 to 150 Hz
        const float near = std::clamp((b.low - 0.2f) / 0.8f, 0.0f, 1.0f);  // the guide sends 0.2 to 1
        sPhase[0] += kTwoPi * (70.0f + 80.0f * near) * dt;
        return (sNoiseLp2 * 0.5f + std::sin(sPhase[0]) * 0.5f) * b.level;
    }
    case Texture::Pull: {  // tension: from a low, rough, slow throb when badly off to a high, smooth, solid hum lined up
        const float lined = std::clamp(b.low, 0.0f, 1.0f);  // pull() sends how well lined up, 0..1
        sPhase[0] += kTwoPi * (50.0f + 110.0f * lined * lined) * dt;  // 50 Hz far off, 160 Hz lined up
        sPhase[1] += kTwoPi * 4.0f * dt;
        const float depth = 0.6f * std::clamp((0.95f - lined) / 0.95f, 0.0f, 1.0f);  // no throb within about 10 degrees
        const float grit = sNoiseLp2 * 0.35f * (1.0f - lined);  // rough far off
        return (std::sin(sPhase[0]) * (1.0f - depth + depth * std::sin(sPhase[1])) + grit) * b.level;
    }
    }
    return 0.0f;
}

void SDLCALL feed(void*, SDL_AudioStream* stream, int additional, int) {
    const int frames = additional / int(sizeof(float) * kChannels);
    if (frames <= 0) return;
    std::vector<float> out(size_t(frames) * kChannels, 0.0f);
    Bed bed;
    std::vector<Voice> voices;
    {
        std::lock_guard lk(sM);
        bed = sBed;
        voices.swap(sVoices);
    }
    // The vibration key's pull sample: 2.4 s from pulling straight at the ghost to straight away, held
    // lined up for the last 0.6 s, with the lined-up click as it gets there.
    if (const std::uint64_t at = sDemoPullAt.load(); at && SDL_GetTicks() - at < 3000) {
        const float p = std::min(float(SDL_GetTicks() - at) / 2400.0f, 1.0f);
        bed.tex = Texture::Pull;
        bed.low = bed.high = p;
        bed.level = pullLevel(p);
        bed.pan = 0.0f;
        bed.until = SDL_GetTicks() + 100;
        static std::uint64_t sClickFor = 0;
        if (p > 0.93f && sClickFor != at) {
            sClickFor = at;
            voices.push_back({Effect::Lock, 1.0f, 0.0f});
        }
    }
    const auto& a = port::settings().accessibility;
    const float strength = std::clamp(float(a.hapticStrength) / 100.0f, 0.0f, 2.0f);
    const bool bedOn = SDL_GetTicks() < bed.until;
    // A new texture: the playing one becomes the old slot and fades out under the new one.
    if (bedOn && bed.tex != sNow.bed.tex) {
        if (sNow.level > sOld.level) sOld = sNow;
        sNow = Slot{};
        sNow.pan = bed.pan;
    }
    sNow.bed.tex = bed.tex;
    sNow.bed.low = bed.low;
    sNow.bed.high = bed.high;
    const float target = bedOn ? (bed.tex == Texture::Rumble ? 1.0f : bed.level) : 0.0f;
    const float up = coef(attackMs(bed.tex)), down = coef(releaseMs(bed.tex)), oldDown = coef(releaseMs(sOld.bed.tex));
    const float panStep = coef(40.0f);  // a source moving round glides from side to side
    for (int i = 0; i < frames; i++) {
        stepNoise();
        float l = 0.0f, r = 0.0f;
        sNow.level += (target - sNow.level) * (target > sNow.level ? up : down);
        sNow.pan += (bed.pan - sNow.pan) * panStep;
        sOld.level -= sOld.level * oldDown;
        for (Slot* sl : {&sNow, &sOld}) {
            if (sl->level < 1e-4f) continue;
            Bed b = sl->bed;
            if (b.tex == Texture::Rumble) {
                b.low *= sl->level;
                b.high *= sl->level;
            } else {
                b.level = sl->level;
            }
            const float smp = bedSample(b, sl->phase);
            // Equal-power pan: full on one side at +-1, both at 0.71 in the middle, so a side is clearly
            // stronger as soon as the source moves off centre.
            const float ang = (std::clamp(sl->pan, -1.0f, 1.0f) + 1.0f) * 0.7853982f;
            l += smp * std::cos(ang) * 1.41f;
            r += smp * std::sin(ang) * 1.41f;
        }
        for (Voice& v : voices) {
            const int len = effectLength(v.e);
            if (v.sample >= len || (v.startAt && SDL_GetTicks() < v.startAt)) continue;
            const float s = effectSample(v.e, v.sample++) * v.gain;
            const float ang = (v.pan + 1.0f) * 0.7853982f;  // equal power, as the steady feel
            l += s * std::cos(ang) * 1.41f;
            r += s * std::sin(ang) * 1.41f;
        }
        out[size_t(i) * kChannels + 2] = std::clamp(l * strength, -1.0f, 1.0f);
        out[size_t(i) * kChannels + 3] = std::clamp(r * strength, -1.0f, 1.0f);
    }
    // Voices still sounding go back (new ones may have come meanwhile).
    {
        std::lock_guard lk(sM);
        for (const Voice& v : voices)
            if (v.sample < effectLength(v.e)) sVoices.push_back(v);
    }
    SDL_PutAudioStreamData(stream, out.data(), int(out.size() * sizeof(float)));
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void closeDevice(const char* why) {
    if (sStream) SDL_DestroyAudioStream(sStream);
    sStream = nullptr;
    sDevice = 0;
    sOpen = false;
    sWhy = why;
    log("[haptics] closed: %s", why);
}
}  // namespace

void poll() {
    const auto& a = port::settings().accessibility;
    const std::uint64_t now = SDL_GetTicks();
    if (!a.audioHaptics) {
        if (sOpen) closeDevice("turned off in the settings");
        sWhy = "turned off in the settings";
        return;
    }
    if (now - sLookedAt < 2000) return;
    sLookedAt = now;
    if (!(SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO)) {
        sWhy = "no audio";
        return;
    }
    int n = 0;
    SDL_AudioDeviceID* ids = SDL_GetAudioPlaybackDevices(&n);
    SDL_AudioDeviceID found = 0;
    std::string name;
    int channels = 0;
    for (int i = 0; ids && i < n; i++) {
        const char* nm = SDL_GetAudioDeviceName(ids[i]);
        const std::string l = lower(nm ? nm : "");
        if (l.find("dualsense") == std::string::npos && l.find("wireless controller") == std::string::npos) continue;
        SDL_AudioSpec spec{};
        int frames = 0;
        SDL_GetAudioDeviceFormat(ids[i], &spec, &frames);
        found = ids[i];
        name = nm;
        channels = spec.channels;
        break;
    }
    SDL_free(ids);
    if (sOpen) {
        if (found != sDevice) closeDevice("the DualSense's sound device went away");
        return;
    }
    if (!found) {
        sWhy = "no DualSense sound device (it needs a USB cable)";
        return;
    }
    if (channels < kChannels) {
        static std::string sSaid;
        sWhy = "the DualSense's sound device has " + std::to_string(channels) + " channels; haptics need 4 (Windows Sound settings, Configure: Quadraphonic)";
        if (sSaid != sWhy) log("[haptics] %s: %s", name.c_str(), sWhy.c_str());
        sSaid = sWhy;
        return;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_F32, kChannels, kRate};
    sStream = SDL_OpenAudioDeviceStream(found, &spec, feed, nullptr);
    if (!sStream) {
        sWhy = std::string("could not open '") + name + "': " + SDL_GetError();
        log("[haptics] %s", sWhy.c_str());
        return;
    }
    SDL_ResumeAudioStreamDevice(sStream);
    sDevice = found;
    sName = name;
    sOpen = true;
    sWhy = "on";
    log("[haptics] DualSense audio haptics on '%s' (%d channels)", name.c_str(), channels);
    // Said once a run, so the player knows without looking for it in the menu.
    static bool sSaid = false;
    if (!sSaid && access::active()) {
        sSaid = true;
        access::say("DualSense haptics on", false);
    }
}

bool available() { return sOpen.load() && port::settings().accessibility.audioHaptics; }

void texture(Texture t, float level, std::uint32_t ms, float pan) {
    if (sLog) {
        static Texture sLast = Texture::Pull;
        static std::uint64_t sAt = 0;
        if (t != sLast || SDL_GetTicks() - sAt > 1000) log("[haptics] texture %d level %.2f for %u ms%s", int(t), level, ms, available() ? "" : " (no device)");
        sLast = t;
        sAt = SDL_GetTicks();
    }
    std::lock_guard lk(sM);
    sBed.tex = t;
    sBed.level = std::clamp(level, 0.0f, 1.0f);
    sBed.low = sBed.high = sBed.level;  // the strength asked for, apart from the fading level
    sBed.pan = std::clamp(pan, -1.0f, 1.0f);
    sBed.until = SDL_GetTicks() + ms;
}

void rumble(float low, float high, std::uint32_t ms) {
    std::lock_guard lk(sM);
    sBed.tex = Texture::Rumble;
    sBed.low = std::clamp(low, 0.0f, 1.0f);
    sBed.high = std::clamp(high, 0.0f, 1.0f);
    sBed.level = std::max(sBed.low, sBed.high);
    sBed.pan = 0.0f;
    sBed.until = SDL_GetTicks() + ms;
}

void play(Effect e, float gain, float pan) {
    if (sLog) log("[haptics] effect %d gain %.2f pan %.2f%s", int(e), gain, pan, available() ? "" : " (no device)");
    std::lock_guard lk(sM);
    if (sVoices.size() < 16) sVoices.push_back({e, std::clamp(gain, 0.0f, 1.5f), std::clamp(pan, -1.0f, 1.0f)});
}

void playAt(Effect e, float gain, float pan, std::uint32_t delayMs) {
    std::lock_guard lk(sM);
    if (sVoices.size() < 16) sVoices.push_back({e, std::clamp(gain, 0.0f, 1.5f), std::clamp(pan, -1.0f, 1.0f), 0, SDL_GetTicks() + delayMs});
}

void stop() {
    std::lock_guard lk(sM);
    sBed.until = 0;
}

float pullLevel(float lined) {
    lined = std::clamp(lined, 0.0f, 1.0f);
    return 0.06f + 0.94f * lined * lined * lined;  // about 0.85 at 10 degrees off, 0.6 at 30, 0.17 at 90
}

void pull(float lined, float pan, std::uint32_t ms) {
    if (sLog) {
        static std::uint64_t sAt = 0;
        if (SDL_GetTicks() - sAt > 500) log("[haptics] pull lined %.2f level %.2f pan %.2f%s", lined, pullLevel(lined), pan, available() ? "" : " (no device)");
        sAt = SDL_GetTicks();
    }
    std::lock_guard lk(sM);
    sBed.tex = Texture::Pull;
    sBed.level = pullLevel(lined);
    sBed.low = sBed.high = std::clamp(lined, 0.0f, 1.0f);
    sBed.pan = std::clamp(pan, -1.0f, 1.0f);
    sBed.until = SDL_GetTicks() + ms;
}

void demoPull() { sDemoPullAt = SDL_GetTicks(); }

std::string status() {
    if (sOpen) return "On, through '" + sName + "'";
    return "Not in use: " + sWhy;
}

}  // namespace recomp::haptics
