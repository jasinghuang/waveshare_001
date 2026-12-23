#!/usr/bin/env python3
"""Build deterministic, band-limited 48kHz effects; the MCU only streams PCM."""
from array import array
import json
import math
from pathlib import Path
import random
import wave

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build" / "audio"
RATE = 48000
TAU = math.tau
RNG = random.Random(8311)


def silence(duration):
    return [0.0] * round(RATE * duration)


def add(dst, src, start=0):
    offset = round(start * RATE)
    for i, value in enumerate(src[:len(dst) - offset]):
        dst[offset + i] += value


def envelope(t, duration, attack=0.004):
    rise = 0.5 - 0.5 * math.cos(math.pi * min(1, t / attack))
    return rise * math.exp(-5.8 * t / duration)


def tone(freq, duration, gain, shape="sine", end_freq=None, sustained=False):
    samples = []
    phase = 0.0
    for i in range(round(RATE * duration)):
        t = i / RATE
        f = freq if end_freq is None else freq * (end_freq / freq) ** (t / duration)
        phase += TAU * f / RATE
        if shape == "sine":
            value = math.sin(phase)
        else:
            # Only partials below 10kHz enter the stored signal; no folded square/saw harmonics.
            value = 0.0
            for h in range(1, min(25, int(10000 / max(freq, end_freq or freq))) + 1):
                if shape == "triangle" and h % 2:
                    value += (-1) ** ((h - 1) // 2) * math.sin(h * phase) / (h * h)
                elif shape == "square" and h % 2:
                    value += 0.8 * math.sin(h * phase) / h
                elif shape == "saw":
                    value += 0.6 * (-1) ** (h + 1) * math.sin(h * phase) / h
        samples.append(value * gain * (min(1.0, t/0.006, (duration-t)/0.008) if sustained else envelope(t, duration)))
    return samples


def noise(duration, freq, q, gain):
    # Constant-skirt biquad band-pass keeps the air/pop layers out of the harsh wideband range.
    omega = TAU * freq / RATE
    alpha = math.sin(omega) / (2 * q)
    a0 = 1 + alpha
    b0, b2, a1, a2 = alpha / a0, -alpha / a0, -2 * math.cos(omega) / a0, (1 - alpha) / a0
    x1 = x2 = y1 = y2 = 0.0
    samples = []
    for i in range(round(RATE * duration)):
        x = RNG.uniform(-1, 1)
        y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2
        x2, x1, y2, y1 = x1, x, y1, y
        samples.append(y * gain * envelope(i / RATE, duration, 0.006))
    return samples


def upshift(quality):
    clip = silence(0.285)
    add(clip, tone(175 if quality != "late" else 140, 0.062, 0.55, "triangle", 48))
    add(clip, noise(0.028, 2200, 3.2, 0.8))
    add(clip, tone(118, 0.065, 0.45, "triangle", 36), 0.016)
    add(clip, noise(0.050, 1150, 1.6, 0.7), 0.016)
    for i in range(3):
        add(clip, noise(0.075, 3400 - i * 520, 4, 1.2 - i * 0.28), 0.022 + i * 0.056)
    if quality == "perfect":
        add(clip, tone(988, 0.055, 0.18, "triangle"), 0.028)
        add(clip, tone(1480, 0.110, 0.18, "triangle"), 0.076)
    elif quality == "early":
        add(clip, tone(320, 0.075, 0.20), 0.030)
    elif quality == "late":
        add(clip, tone(88, 0.065, 0.32, "triangle", 36), 0.072)
        add(clip, tone(220, 0.110, 0.15, "saw"), 0.040)
    return clip


def downshift():
    clip = silence(0.320)
    add(clip, tone(135, 0.065, 0.50, "triangle", 42))
    add(clip, tone(110, 0.190, 0.32, "saw", 230), 0.012)
    add(clip, tone(166, 0.190, 0.13, "saw", 346), 0.012)
    for i, start in enumerate([0.105, 0.168, 0.232]):
        add(clip, tone(95, 0.060, 0.30 - i * 0.06, "triangle", 40), start)
        add(clip, noise(0.045, 1050, 1.6, 0.55 - i * 0.12), start)
    return clip


def chime(notes, duration):
    clip = silence(duration)
    for start, freq, length, gain in notes:
        add(clip, tone(freq, length, gain, "triangle"), start)
    return clip


clips = {
    "tap": tone(760, 0.035, 0.32),
    "ok": chime([(0, 880, 0.055, 0.36), (0.050, 1320, 0.090, 0.36)], 0.150),
    "back": chime([(0, 640, 0.050, 0.30), (0.055, 420, 0.080, 0.30)], 0.145),
    "shift_up": upshift("normal"),
    "shift_perfect": upshift("perfect"),
    "shift_early": upshift("early"),
    "shift_late": upshift("late"),
    "shift_down": downshift(),
    "f1_light": tone(440, 0.110, 0.34, "square"),
    "f1_go": chime([(0, 880, 0.160, 0.40), (0.045, 1320, 0.220, 0.34)], 0.280),
    "finish": chime([(0, 784, 0.070, 0.34), (0.080, 1046, 0.070, 0.34), (0.160, 1568, 0.180, 0.38)], 0.350),
    "warn": chime([(0, 540, 0.060, 0.36), (0.055, 240, 0.110, 0.36)], 0.180),
    "sos_dot": tone(2680, 0.220, 0.65, "square", sustained=True),
    "sos_dash": tone(2680, 0.660, 0.65, "square", sustained=True),
}
OUT.mkdir(parents=True, exist_ok=True)
stats = {}
for name, samples in clips.items():
    peak = max(abs(x) for x in samples)
    scale = min(1, 0.82 / peak)
    fade = round(0.004 * RATE)
    # Every clip meets digital silence smoothly; effect/noise bursts cannot end with a DC step.
    for i in range(len(samples)):
        ramp = min(1, i / fade, (len(samples) - 1 - i) / fade)
        samples[i] *= scale * (0.5 - 0.5 * math.cos(math.pi * ramp))
    clips[name] = pcm = array('h', (round(x * 32767) for x in samples))
    assert pcm[0] == pcm[-1] == 0 and max(abs(x) for x in pcm) < 30000
    stats[name] = {"samples": len(pcm), "peak": max(abs(x) for x in pcm),
                   "dc": sum(pcm) / len(pcm), "milliseconds": len(pcm) * 1000 / RATE}
    with wave.open(str(OUT / (name + '.wav')), 'wb') as wav:
        wav.setparams((1, 2, RATE, 0, 'NONE', 'not compressed')); wav.writeframes(pcm.tobytes())

header = '''#pragma once
#include <stdint.h>
static constexpr uint32_t AUDIO_SAMPLE_RATE = 48000;
struct AudioClip { const int16_t *samples; uint32_t count; };
static constexpr unsigned AUDIO_CLIP_COUNT = 14;
extern const AudioClip kAudioClips[AUDIO_CLIP_COUNT];
'''
(ROOT / 'audio_assets.h').write_text(header)
lines = ['// Generated by tools/gen_audio.py; deterministic original synthesis, no sampled game audio.',
         '#include "audio_assets.h"', 'namespace {']
for name, pcm in clips.items():
    lines.append('const int16_t pcm_' + name + '[] = {')
    lines.extend('  ' + ','.join(map(str, pcm[i:i+24])) + ',' for i in range(0, len(pcm), 24))
    lines.append('};')
lines.extend(['}', 'const AudioClip kAudioClips[AUDIO_CLIP_COUNT] = {'])
lines.extend('  {pcm_' + name + ', sizeof(pcm_' + name + ')/sizeof(int16_t)},' for name in clips)
lines.append('};')
(ROOT / 'audio_assets.cpp').write_text('\n'.join(lines) + '\n')
(OUT / 'analysis.json').write_text(json.dumps(stats, indent=2) + '\n')
with wave.open(str(OUT / 'shift-preview.wav'), 'wb') as wav:
    wav.setparams((1, 2, RATE, 0, 'NONE', 'not compressed'))
    for name in ['shift_up', 'shift_down', 'shift_perfect', 'f1_light', 'f1_go', 'finish']:
        wav.writeframes(clips[name].tobytes()); wav.writeframes(bytes(RATE // 4 * 2))
print('Generated', sum(len(pcm) * 2 for pcm in clips.values()), 'bytes of 48kHz flash PCM')
