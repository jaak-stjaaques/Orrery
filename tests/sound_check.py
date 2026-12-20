#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""TELLURION's sound check: the firmware on the computer (the host build), driven through the FM-1's panel.

  python3 tests/sound_check.py

  RHYTHM    one planet with an orbit of one beat, at 100 BPM: it rings every 0.6 s, on time
  POLY      3 AGAINST 4, two planets: they ring on beats 0 3 4 6 8 9 12 of the sky, nothing else
  LINE UP   CLOCKWORK, three planets: the first overtakes the third behind the sun after 1.5 beats; with LINE UP both
            ring there, with LINE UP off nothing does. Holding SEL: every planet back to its start, ringing at once
  STILL     power-on: silence (the sky still, the sun quiet) until SEL; SEL: it turns, the sun fades in; SEL: the sky
            stands still (silence once the notes have rung out); SEL again: it turns, the planets ring
  RINGS     a planet a plain sine (WAVE SAW, DCW 0), the scale and PURE off: rings 16 11 6 1 sound C3 A#3 G#4 F#5;
            the scale on (MAJOR PENT) and PURE: rings 16 14 13 12 sound C3, E3 14 cents flat, G3 2 sharp, A3 16 flat
  COMET     every key, the comet a plain sine, the sky still, the scale and PURE off: the pitch against the key
  SOUNDS    every factory sound, the sky turning, a phrase on the comet: LEVEL (RMS while it plays), PEAK, DC
  WORST     everything up: five planets ringing long and heavy, LINE UP, the sun glowing, the comet with an arp,
            the space, the echo, the LFO
  LATCH     hold ARP: the arpeggio goes on once the keys are let go
  TRANSPOSE a key pressed on the GLO page moves the KEY, and the SEQ with it
A scenario FAILS when PEAK > 17500 (the soft ceiling sits at 16000), the DC > 300, a pitch is off by more than 4 cents,
a strike is more than 15 ms off its beat, a sound is silent, or something above does not happen. The WAVs: build/host/check/."""
import array
import math
import subprocess
import sys
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "build/host/check"
BIN = OUT / "dinghy"
FS = 44100

OCT_DN, OCT_UP, FX, SEL, ENV, LFO, EDIT, GLO, HOME, SAVE, ARP, SEQ, PLAY, REC = range(14)
E_SEL, E_ALG, K1, K2, K3, K4, E_PRE = range(7)
FACTORY = ["FIRST LIGHT", "LAPLACE", "FIBONACCI SKY", "PRIME NUMBERS", "KEPLER'S DREAM", "GREAT YEAR", "OFFBEAT MOONS",
           "COMET NIGHT"]
BEAT = 0.6                                       # 100 BPM
fails = []


def build():
    OUT.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cc", "-O2", "-Wall", "-Wno-unused-function", "-DDINGHY_HOST", '-DAPP_VER="check"',
                    "-Ifirmware/hal", "-Ifirmware/src", "-Ifirmware/gen", "-o", str(BIN), "firmware/src/dinghy.c"],
                   cwd=ROOT, check=True)


def run(name, lines, end):
    script = OUT / f"{name}.txt"
    script.write_text("\n".join(lines + [f"{end} end"]) + "\n")
    subprocess.run([str(BIN), str(OUT / name), str(script)], cwd=ROOT, check=True, capture_output=True, text=True)
    with wave.open(str(OUT / f"{name}.wav")) as w:
        a = array.array("h", w.readframes(w.getnframes()))
    return a[0::2]


def rms(x):
    return math.sqrt(sum(v * v for v in x) / len(x)) if x else 0.0


def seg(a, t0, t1):
    return a[int(t0 * FS):int(t1 * FS)]


def hf(x):
    """the RMS of the first difference: how much top there is"""
    d = [x[i] - x[i - 1] for i in range(1, len(x))]
    return rms(d)


def freq(x):
    """The frequency of a clean tone: upward zero crossings, interpolated."""
    c = []
    for i in range(1, len(x)):
        if x[i - 1] < 0 <= x[i]:
            c.append(i - 1 + (-x[i - 1]) / (x[i] - x[i - 1]))
    return (len(c) - 1) * FS / (c[-1] - c[0]) if len(c) > 2 else 0.0


def cents(f, midi):
    return 1200 * math.log2(f / (440 * 2 ** ((midi - 69) / 12))) if f > 0 else 9999.0


def check(ok, what):
    print(("  ok    " if ok else "  FAIL  ") + what)
    if not ok:
        fails.append(what)



def onsets(a, t0, t1, ratio=1.8, floor=150):
    """Where something starts to sound: the RMS of 5 ms windows jumping up (a strike), in seconds."""
    w = int(FS * 0.005)
    env = [rms(a[i:i + w]) for i in range(int(t0 * FS), int(t1 * FS), w)]
    out = []
    for k in range(2, len(env)):
        if env[k] > floor and env[k] > ratio * max(env[k - 1], env[k - 2], 1.0):
            t = t0 + k * 0.005
            if not out or t - out[-1] > 0.08:
                out.append(t)
    return out


# DRY: no sun, no reverb, no echo; the scale and PURE as they are
DRY = [f"100 enc {E_SEL} 5", f"150 enc {K1} -50",          # EDIT SUN: LEVEL 0
       "200 btn 2", f"220 enc {K2} -50", f"240 enc {K4} -50",   # FX: REVERB 0, ECHO 0
       "300 btn 8", f"320 enc {K4} -50"]                    # HOME: LINE UP off
PLAIN_OFF = ["400 btn 7", f"420 enc {K3} -1", f"440 enc {K4} -1", "460 btn 8"]   # GLO: SCALE OFF, PURE OFF
# the comet a plain sine: TAIL 0, BRIGHT 0, GLIDE 0, WAVE SAW (with no bend, a sine)
COMET_SINE = [f"500 enc {E_SEL} 1", f"520 enc {K2} -50", f"540 enc {K3} -50", f"560 enc {K4} -50", f"580 enc {E_ALG} -10",
              "600 btn 8"]
# the comet alone: the sky still (as at power-on), the comet a sine, the scale and PURE off
PLAIN = DRY + PLAIN_OFF + COMET_SINE
GO = ["350 btn 3"]                                   # SEL: the sky starts to turn (it stands still at power-on)


def rhythm():
    print("RHYTHM")
    a = run("rhythm", DRY + [f"340 enc {K2} -10", "1000 btndown 3", "1800 btnup 3"], 8000)
    on = [t for t in onsets(a, 1.5, 7.9)]
    gaps = [b - a_ for a_, b in zip(on, on[1:])]
    worst = max((abs(g - BEAT) for g in gaps), default=9)
    check(len(on) >= 9 and worst <= 0.015,
          f"one planet, an orbit of one beat: {len(on)} strikes, every {sum(gaps) / max(1, len(gaps)):.3f} s (want {BEAT}), worst {worst * 1000:.0f} ms off")


def poly():
    print("POLY")
    a = run("poly", DRY + [f"340 enc {K2} -1", f"360 enc {K1} 4", "1000 btndown 3", "1800 btnup 3"], 10000)
    on = onsets(a, 1.6, 9.9)
    want = [0, 3, 4, 6, 8, 9, 12]
    if on:
        rel = [round((t - on[0]) / BEAT, 2) for t in on]
        ok = len(rel) == len(want) and all(abs(r - w) <= 0.03 for r, w in zip(rel, want))
    else:
        rel, ok = [], False
    check(ok, f"3 AGAINST 4: strikes on beats {rel} (want {want})")


def lineup():
    print("LINE UP")
    res = []
    for name, lu in (("lineup_on", 50), ("lineup_off", 0)):
        a = run(name, DRY + [f"340 enc {K4} {lu}", "1000 btndown 3", "1800 btnup 3"], 4500)
        on = onsets(a, 1.6, 4.4)
        t0 = on[0] if on else 0
        rel = [round((t - t0) / BEAT, 2) for t in on]
        res.append((t0, rel))
    (t_on, r_on), (t_off, r_off) = res
    hit = any(abs(r - 1.5) < 0.05 for r in r_on)
    none = not any(abs(r - 1.5) < 0.05 for r in r_off)
    check(hit and none, f"CLOCKWORK, 3 planets: LINE UP on: strikes on beats {r_on}; off: {r_off} (want 1.5 only with LINE UP)")
    check(abs(t_on - 1.7) < 0.03, f"hold SEL: back to the start, the planets ring at once ({t_on:.3f} s, held from 1.0 s)")


def still():
    print("STILL")
    a = run("wake", ["2000 btn 3"], 5000)            # the first factory sound as it is: the sun, the space
    asleep, awake = rms(seg(a, 0.2, 1.9)), rms(seg(a, 2.5, 4.9))
    check(asleep < 30 and awake > 300,
          f"power-on: silence until SEL (RMS {asleep:.0f}); SEL: the sky turns, the sun hums (RMS {awake:.0f})")
    a = run("still", DRY + GO + ["1500 btn 3", "6000 btn 3"], 8000)
    on, quiet, again = rms(seg(a, 0.6, 1.5)), rms(seg(a, 4.5, 5.9)), onsets(a, 6.0, 7.9)
    check(on > 300 and quiet < 30 and len(again) >= 2,
          f"turning (RMS {on:.0f}); SEL: the sky stands still, silence (RMS {quiet:.0f}); SEL: it turns again ({len(again)} strikes)")


def rings():
    print("RINGS")
    planet_sine = [f"330 enc {K2} -10",                       # 1 planet
                   "600 btn 4", f"620 enc {K3} -50", f"640 enc {K2} 50",   # ENV: DCW 0, RING long
                   f"700 enc {E_SEL} -10", f"720 enc {E_ALG} -10"]        # EDIT PLANET 1: WAVE SAW
    for name, pre, moves, want in (
            ("rings_off", PLAIN_OFF, [13, -5, -5, -5], [(48, 0), (58, 0), (68, 0), (78, 0)]),
            ("rings_scale", [], [13, -2, -1, -1], [(48, 0), (52, -14), (55, 2), (57, -16)])):
        lines, t = DRY + GO + pre + planet_sine, 1500
        for m in moves:
            lines.append(f"{t} enc {K2} {m}")
            t += 1000
        a = run(name, lines, t + 200)
        worst, got = 0.0, []
        for k, (note, c_want) in enumerate(want):
            t0 = 1.5 + k
            c = cents(freq(seg(a, t0 + 0.25, t0 + 0.95)), note) - c_want
            got.append(f"{c + c_want:+.0f}")
            worst = max(worst, abs(c))
        check(worst <= 4, f"{name}: notes {[n for n, _ in want]} at {', '.join(got)} cents (want {[c for _, c in want]})")


def comet():
    print("COMET")
    lines, t = list(PLAIN), 1500
    for k in range(27):
        lines += [f"{t} keys {1 << k}", f"{t + 400} keys 0"]
        t += 500
    a = run("comet", lines, t + 200)
    worst = 0.0
    for k in range(27):
        t0 = 1.5 + k * 0.5
        c = cents(freq(seg(a, t0 + 0.12, t0 + 0.38)), 53 + k)
        worst = max(worst, abs(c))
        if abs(c) > 4:
            print(f"    key {k}: {c:+.1f} cents")
    check(worst <= 4, f"27 keys F3..G5 within {worst:.1f} cents of the piano (scale off, PURE off)")


def measure(name, a, t0, t1):
    s = seg(a, t0, t1)
    lev, peak, dc = rms(s), max(abs(v) for v in a), sum(s) / max(1, len(s))
    ok = peak <= 17500 and abs(dc) <= 300 and lev > 300
    check(ok, f"{name:14s} LEVEL {lev:6.0f}  PEAK {peak:6d}  DC {dc:+5.0f}")


def sounds():
    print("SOUNDS")
    phrase = [0x80, 0x800, 0x4000, 0x80000, 0x4000, 0x200, 0x80]
    for i, name in enumerate(FACTORY):
        lines = ([f"100 enc {E_PRE} {i}"] if i else []) + GO
        t = 2500
        for k in phrase:
            lines += [f"{t} keys {k}"]
            t += 350
        lines += [f"{t} keys 0"]
        a = run(f"sound{i}", lines, t + 4000)
        measure(name, a, 1.0, t / 1000 + 3)


def worst():
    print("WORST")
    lines = [f"200 enc {K2} 10", f"220 enc {K4} 50", f"240 enc {K3} 10",              # HOME: 5 planets, LINE UP, 4 X
             "300 btn 4", f"320 enc {K2} 50", f"340 enc {K3} 50", f"360 enc {K1} -50",  # ENV: RING, DCW up, ATTACK short
             f"400 enc {E_SEL} 5", f"420 enc {K1} 50", f"440 enc {K2} 50", f"460 enc {K3} 50",   # SUN up
             f"500 enc {E_SEL} 1", f"520 enc {K1} 50", f"540 enc {K3} 50", f"560 enc {K4} 50",   # COMET up
             "600 btn 2", f"620 enc {K1} 50", f"640 enc {K2} 50", f"660 enc {K4} 50",   # FX up
             "700 btn 5", "720 btn 5", f"740 enc {K1} 1", f"760 enc {K3} 50", f"780 enc {K2} 30",   # LFO: TIMBRE
             "800 btn 8"]
    for i in range(NPL):
        lines += [f"{850 + i * 20} enc {E_SEL} {-10 if i == 0 else 1}", f"{855 + i * 20} enc {K3} 50"]   # MASS up
    lines += ["990 btn 8", "995 btn 3", "1000 btn 10", "1050 btn 10", "1500 keys 0x84880"]
    a = run("worst", lines + ["9000 keys 0"], 14000)
    measure("EVERYTHING", a, 2.0, 9.0)


NPL = 5

def peak_hz(x, lo=200, hi=700):
    """The strongest frequency between lo and hi (Goertzel, 1 Hz apart, the peak interpolated; no numpy)."""
    x = list(x)
    n = len(x)
    w = [0.5 - 0.5 * math.cos(2 * math.pi * i / (n - 1)) for i in range(n)]
    x = [v * wi for v, wi in zip(x, w)]

    def power(f):
        c = 2 * math.cos(2 * math.pi * f / FS)
        s1 = s2 = 0.0
        for v in x:
            s1, s2 = v + c * s1 - s2, s1
        return s1 * s1 + s2 * s2 - c * s1 * s2

    best = max(range(lo, hi), key=power)
    y0, y1, y2 = (math.log(power(best + d) + 1e-9) for d in (-1, 0, 1))
    return best + 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2)


def latch():
    print("LATCH")
    base = PLAIN + ["1000 btn 10", "1050 btn 10"]
    on = run("latch", base + ["1100 btndown 10", "1900 btnup 10", f"2000 keys {1 << 12}", "2300 keys 0"], 4500)
    off = run("nolatch", base + [f"2000 keys {1 << 12}", "2300 keys 0"], 4500)
    a, b = rms(seg(on, 3.0, 4.2)), rms(seg(off, 3.0, 4.2))
    check(a > 300 and b < a / 50, f"hold ARP: the ARP plays on after the keys are let go (RMS {a:.0f}; unlatched, only the reverb tail: {b:.0f})")


def transpose():
    print("TRANSPOSE")
    lines = PLAIN + ["900 btn 11", f"950 enc {K2} 10", "1000 btn 13", f"1100 keys {1 << 12}", "1200 keys 0",
                     "1300 btn 13", "1400 btn 12", "3000 btn 7", f"3100 keys {1 << 21}", "3200 keys 0"]
    a = run("transpose", lines, 5200)
    f0, f1 = peak_hz(seg(a, 2.2, 2.6)), peak_hz(seg(a, 4.2, 4.6))
    c = 1200 * math.log2(f1 / f0)
    check(abs(c - 200) < 10, f"a key on GLO (D, the key was C): the SEQ from {f0:.1f} Hz to {f1:.1f} Hz, {c:+.0f} cents (want +200)")


build()
rhythm()
poly()
lineup()
still()
rings()
comet()
sounds()
worst()
latch()
transpose()
print("\n" + ("ALL PASSED" if not fails else f"{len(fails)} FAILED"))
sys.exit(1 if fails else 0)
