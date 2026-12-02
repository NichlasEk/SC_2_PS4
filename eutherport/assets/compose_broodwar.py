#!/usr/bin/env python3
"""Compose 'Koprulu Overdrive', an original 4-channel PAL ProTracker (.mod) dark sci-fi RTS theme for StarCraft: Brood War PS4 EutherPort."""
from pathlib import Path
import math
import random
import struct

rng = random.Random(1998)


def tone(cycles, wave, decay):
    return [wave(2 * math.pi * i / 32) * math.exp(-decay * i / (32 * cycles)) for i in range(32 * cycles)]


def sample(name, values, volume, loop_start=0, loop_len=1):
    pcm = bytes(round(max(-1.0, min(1.0, x)) * 126) % 256 for x in values)
    if len(pcm) % 2:
        pcm += b"\0"
    hdr = name.encode().ljust(22, b"\0") + struct.pack(">HBBHH", len(pcm) // 2, 0, volume, loop_start, loop_len)
    return hdr, pcm


def terran_guitar(t):
    # Gritty overdriven space-rock guitar lead
    raw = 0.65 * math.sin(t) + 0.48 * math.sin(2 * t) + 0.30 * math.sin(3 * t) + 0.18 * math.sin(5 * t)
    return math.tanh(raw * 2.1)


def zerg_bass(t):
    # Deep resonant acid/sub bass
    fm = math.sin(t + 1.1 * math.sin(t))
    sub = 0.78 * math.sin(t) + 0.35 * math.sin(2 * t)
    return math.tanh((0.55 * sub + 0.45 * fm) * 1.5)


def protoss_pad(t):
    # Shimmering crystalline psionic pad
    return 0.58 * math.sin(t) + 0.28 * math.sin(2 * t) + 0.16 * math.sin(4 * t) + 0.08 * math.sin(6 * t)


samples = [
    sample("Terran Lead", tone(96, terran_guitar, 3.2), 56),
    sample("Zerg Bass", tone(72, zerg_bass, 2.6), 64),
    sample("Psi Pad", tone(84, protoss_pad, 3.0), 42),
    sample("War Kick", [math.tanh(1.9 * math.exp(-i / 380) * math.sin(0.052 * i + 11 * (1 - math.exp(-i / 60)))) for i in range(2000)], 64),
    sample("Steel Snare", [math.tanh(1.6 * ((0.72 * rng.uniform(-1, 1) + 0.38 * math.sin(0.21 * i)) * math.exp(-i / 250))) for i in range(1600)], 54),
    sample("HiHat", [rng.uniform(-1, 1) * math.exp(-i / 60) for i in range(520)], 38),
]

patterns = []


def note(row, channel, inst, pitch, fx=0, param=0):
    period = round(3546895 / (32 * 440 * 2 ** ((pitch - 69) / 12)))
    period = max(113, min(856, period))
    patterns[-1][row * 16 + channel * 4 : row * 16 + channel * 4 + 4] = bytes(
        [period >> 8, period & 255, (inst << 4) | (fx & 0xF), param & 0xFF]
    )


# 8 bars (2 patterns) in brooding E minor (Em - C - D - Bm / Em - G - C - B7)
chords = [
    (40, 52, 55, 59),  # Em
    (36, 48, 52, 55),  # C
    (38, 50, 54, 57),  # D
    (35, 47, 50, 54),  # Bm
    (40, 52, 55, 59),  # Em
    (43, 55, 59, 62),  # G
    (36, 48, 52, 55),  # C
    (35, 47, 51, 57),  # B7
]

lead_bars = [
    [(0, 64), (3, 67), (6, 71), (10, 69), (12, 67), (14, 66)],
    [(0, 67), (4, 64), (6, 67), (10, 72), (14, 71)],
    [(0, 69), (3, 71), (6, 74), (10, 71), (12, 69), (14, 66)],
    [(0, 66), (4, 67), (8, 71), (12, 69), (14, 66)],
    [(0, 76), (3, 74), (6, 71), (10, 67), (12, 71), (14, 74)],
    [(0, 71), (4, 67), (6, 71), (10, 74), (14, 71)],
    [(0, 72), (3, 71), (6, 67), (10, 64), (12, 67), (14, 71)],
    [(0, 71), (4, 66), (8, 63), (12, 66), (14, 71)],
]

for bar in range(8):
    if bar % 4 == 0:
        patterns.append(bytearray(1024))
    start = 16 * (bar % 4)
    bass_root, c0, c1, c2 = chords[bar]
    arp = [c0, c1, c2, c1]

    for beat, pitch in lead_bars[bar]:
        note(start + beat, 0, 1, pitch)

    for beat, offset in [(0, 0), (2, 0), (3, 12), (6, 0), (8, 0), (10, 7), (12, 0), (14, 12)]:
        note(start + beat, 1, 2, bass_root + offset)

    for i, beat in enumerate([0, 2, 4, 6, 8, 10, 12, 14]):
        note(start + beat, 2, 3, arp[(i + bar) % 4] + 12)

    for beat in range(16):
        fx = 0xF if (bar == 0 and beat == 0) else 0
        param = 128 if (bar == 0 and beat == 0) else 0
        if beat in (0, 6, 8, 10):
            note(start + beat, 3, 4, 60, fx, param)
        elif beat in (4, 12):
            note(start + beat, 3, 5, 60, fx, param)
        elif beat % 2 == 0 or beat == 15:
            note(start + beat, 3, 6, 62, fx, param)

header = b"Koprulu Overdrive".ljust(20, b"\0") + b"".join(h for h, _ in samples) + bytes(30 * (31 - len(samples)))
order = bytes([2, 0, 0, 1]) + bytes(126) + b"M.K."
out_mod = Path(__file__).with_name("koprulu-overdrive.mod")
out_mod.write_bytes(header + order + b"".join(patterns) + b"".join(p for _, p in samples))
print(f"Wrote {out_mod} ({out_mod.stat().st_size} bytes)")
