#!/usr/bin/env python3
"""Builds src/recomp/access_sounds.inc, the recorded audio cues, from data/access_sounds/.

    uv run --with soundfile --with numpy python tools/access/make_sounds.py

The recordings are Kenney's (CC0, data/access_sounds/Kenney-License.txt: Impact Sounds, RPG Audio,
Interface Sounds, Casino Audio, Digital Audio, Sci-fi Sounds). Each cue is mono, 48 kHz,
16 bit, stored as a C array so the program needs no extra files. The game's direction pitch (higher
ahead, level at the sides, lower behind) is applied when a cue plays, on top of what is done here.
"""
from pathlib import Path

import numpy as np
import soundfile as sf

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "data" / "access_sounds"
OUT = ROOT / "src" / "recomp" / "access_sounds.inc"
RATE = 48000


def load(name: str) -> np.ndarray:
    d, r = sf.read(SRC / name, dtype="float64")
    if d.ndim > 1:
        d = d.mean(axis=1)
    return resample(d, r / RATE)


def resample(d: np.ndarray, step: float) -> np.ndarray:
    """Reads d at step samples per output sample: below 1 slows it down and lowers it."""
    pos = np.arange(0.0, len(d) - 1, step)
    i = pos.astype(int)
    f = pos - i
    return d[i] * (1 - f) + d[i + 1] * f


def fade(d: np.ndarray, ms_in: float, ms_out: float) -> np.ndarray:
    d = d.copy()
    a, b = int(RATE * ms_in / 1000), int(RATE * ms_out / 1000)
    if a:
        d[:a] *= np.linspace(0, 1, a)
    if b:
        d[-b:] *= np.linspace(1, 0, b)
    return d


def trim(d: np.ndarray, floor: float = 0.02) -> np.ndarray:
    loud = np.nonzero(np.abs(d) > floor * np.abs(d).max())[0]
    return d[max(loud[0] - 48, 0):loud[-1] + 1]


def normalize(d: np.ndarray, peak: float = 0.9) -> np.ndarray:
    return d * (peak / max(np.abs(d).max(), 1e-9))


def horse() -> np.ndarray:
    """A creaking door, slowed to a heavy wooden rock: the rocking horse."""
    d = trim(load("creak1.ogg"))
    d = resample(d, 0.7)  # 70 percent speed: slower and lower
    d = d[: int(RATE * 0.8)]
    return normalize(fade(d, 5, 120))


def step() -> np.ndarray:
    """A footstep on wood: stepping on or off a moving floor (played higher for on, lower for off)."""
    return normalize(fade(trim(load("footstep_wood_001.ogg")), 2, 30))


def ride() -> np.ndarray:
    """A soft wooden clack, repeated while a moving floor carries Luigi."""
    return normalize(fade(trim(load("impactWood_light_002.ogg")), 2, 30), 0.6)


def key() -> np.ndarray:
    """A light metal tink: keys."""
    return normalize(fade(trim(load("impactMetal_light_001.ogg")), 2, 40))


def coin() -> np.ndarray:
    """The keys' tink raised a fifth, so coins and bills sound alike but apart."""
    return normalize(fade(trim(resample(load("impactMetal_light_001.ogg"), 1.5)), 2, 30))


def boing() -> np.ndarray:
    """A classic cartoon boing, made here rather than recorded: a twangy spring tone whose pitch springs
    up and wobbles as it dies away (the user asked for one in place of the ball's thump, then for it a
    bit faster and quieter: 0.3 s with a quicker wobble, at 55 percent of full)."""
    n = int(RATE * 0.3)
    t = np.arange(n) / RATE
    base = 160.0 + 140.0 * (1.0 - np.exp(-t / 0.035))          # the spring's pitch rising
    wobble = 1.0 + 0.22 * np.exp(-t / 0.1) * np.sin(2 * np.pi * 20.0 * t)
    phase = 2 * np.pi * np.cumsum(base * wobble) / RATE
    tone = np.sin(phase) + 0.45 * np.sin(2 * phase) + 0.22 * np.sin(3 * phase) + 0.1 * np.sin(4 * phase)
    env = np.minimum(t / 0.004, 1.0) * np.exp(-t / 0.1)
    return normalize(fade(tone * env, 0, 30), 0.55)


def clip(name: str, start_ms: float = 0.0, length_ms: float = 250.0, speed: float = 1.0, peak: float = 0.9,
         fade_ms: float = 40.0) -> np.ndarray:
    """A recording cut for a cue: from start_ms (after its silence is trimmed), at most length_ms long,
    played at speed (below 1 lower and longer), faded out and brought to peak."""
    d = trim(load(name))
    if speed != 1.0:
        d = resample(d, speed)
    a = int(RATE * start_ms / 1000)
    d = d[a:a + int(RATE * length_ms / 1000)]
    return normalize(fade(d, 2, min(fade_ms, length_ms / 3)), peak)


def loudness(d: np.ndarray) -> float:
    """The loudest 50 ms of a sound, in dB below full scale: what the ear takes as its level."""
    w = int(RATE * 0.05)
    e = np.convolve(d * d, np.ones(w) / w, "valid") if len(d) > w else np.array([np.mean(d * d)])
    return 10 * np.log10(e.max() + 1e-12)


def level(d: np.ndarray, target_db: float) -> np.ndarray:
    """Brings a sound to target_db by loudness, not peak, so a click and a rush sit at one level;
    the peaks are rounded off softly below 0.95."""
    for _ in range(4):  # a soft limit on the peaks lowers the level a little: settle it again
        d = d * 10 ** ((target_db - loudness(d)) / 20)
        d = 0.95 * np.tanh(d / 0.95)  # spiky sounds (coins, plucks) reach their level with rounded peaks
    return d


def door_kick() -> np.ndarray:
    """A kick on a wooden door, the user's choice for doors (2026-11-22), and a little quieter than the
    other cues (peak 0.55)."""
    return level(clip("impactWood_heavy_003.ogg", 0, 260, 0.9, 0.9, 120), -15.0)


# The last number is each cue's level in dB (loudness, see level()): about -12 for most, the old
# recordings' range, a little lower for the quiet notices, -11 for the banana warning.
# Cues that were plain tones until 2026-11-22, now Kenney's CC0 recordings. Beacons stay short (about a
# quarter second or less), since a cue that still plays holds back the next beat and the beat's speed is
# the distance. Each is apart from the others in kind: wood, metal, chimes, voices of a machine.
CUES = {
    "ChestLatch": ("metalLatch.ogg", 0, 220, 1.0, -12),           # chest: a metal latch
    "HeartBong": ("bong_001.ogg", 0, 200, 0.8, -12),               # heart: a soft low bong
    "TreasureChips": ("chips-stack-3.ogg", 0, 220, 1.0, -13),      # treasure: clinking riches
    "GhostWobble": ("phaseJump1.ogg", 0, 240, 0.85, -12),          # ghost: an eerie low wobble
    "GhostAimedRise": ("phaserUp1.ogg", 0, 220, 1.1, -12),         # ghost in the light: a rising sweep
    "BananaBuzz": ("error_004.ogg", 0, 120, 1.0, -11),              # banana peel: a short warning buzz
    "ToadChime": ("confirmation_001.ogg", 0, 260, 1.0, -12),        # Toad: a friendly chime
    "NpcQuestion": ("question_002.ogg", 0, 280, 1.0, -12),          # a person to talk to: a questioning call
    "BossBell": ("impactBell_heavy_002.ogg", 0, 320, 0.7, -12),    # a boss: a heavy low bell
    "BooShimmer": ("forceField_000.ogg", 40, 260, 1.2, -13),        # a Boo in furniture: a shimmer
    "SpiritRise": ("powerUp2.ogg", 0, 220, 1.0, -12),              # element spirit
    "MedalTone": ("threeTone1.ogg", 0, 300, 1.2, -12),              # element medal chest
    "MarioPowerUp": ("powerUp5.ogg", 0, 300, 1.0, -12),             # one of Mario's items
    "CandleFlame": ("thrusterFire_000.ogg", 300, 260, 1.0, -13),    # a candle stand that is lit: a flame's rush
    "GhostLitZap": ("zap1.ogg", 0, 170, 1.0, -13),                  # the flashlight is on a ghost
    "GhostHookedZip": ("laserSmall_000.ogg", 0, 230, 0.8, -12),     # the vacuum hooked a ghost
    "HoldingSelect": ("select_003.ogg", 0, 120, 1.0, -12),          # the vacuum locked on an object
    "CanThrowPluck": ("pluck_002.ogg", 0, 110, 1.2, -12),           # throw now
    "GhostHeartGlass": ("glass_003.ogg", 0, 130, 1.0, -12),        # a ghost's heart shows
    "SceneStartOpen": ("maximize_001.ogg", 0, 260, 0.9, -14),       # a scene starts
    "SceneEndClose": ("minimize_001.ogg", 0, 260, 0.9, -14),        # the scene ended
    "DialogueEndPluck": ("pluck_001.ogg", 0, 110, 0.9, -15),        # dialogue over
}


def emit(f, name: str, d: np.ndarray) -> None:
    v = np.clip(np.round(d * 32767), -32768, 32767).astype(np.int16)
    f.write(f"constexpr std::int16_t k{name}[] = {{\n")
    for i in range(0, len(v), 16):
        f.write("    " + ", ".join(str(int(x)) for x in v[i:i + 16]) + ",\n")
    f.write("};\n")


def main() -> None:
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("// Generated by tools/access/make_sounds.py from data/access_sounds/ (Kenney, CC0). Do not edit.\n")
        f.write(f"// Mono, {RATE} Hz, 16 bit.\n")
        emit(f, "HorseCreak", horse())
        emit(f, "DoorKick", door_kick())
        for name, (src, start, length, speed, db) in CUES.items():
            emit(f, name, level(clip(src, start, length, speed), db))
        emit(f, "BallBounce", boing())
        emit(f, "KeyTink", key())
        emit(f, "CoinTink", coin())
        emit(f, "PlatformStep", step())
        emit(f, "PlatformRide", ride())
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
