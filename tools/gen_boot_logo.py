#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Draw ORRERY's boot logo and pack it into a small RGB565 run-length bitmap: assets/orrery-boot.png
(240 x 240), assets/logo.png (480 x 480) and firmware/gen/orrery_boot_logo.h (what the firmware draws).

The logo: a brass orrery seen a little from above. A golden sun, five rings round it (squashed: you look at them
from the side), a planet on each, two of them lined up with the sun (a conjunction), the brass arm that carries
the outer one, and the dotted line from the sun down to you, where a planet rings."""

import math
from itertools import groupby
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFont

root = Path(__file__).resolve().parent.parent
S = 4                                   # drawn 4x larger, then shrunk: smooth edges
BG = (17, 21, 29)                       # the firmware's C_BG
INK = (236, 230, 214)                   # C_INK
BRASS = (232, 184, 96)                  # C_BRASS
SUN = (255, 196, 64)                    # C_SUN
PLANETS = [(150, 200, 255), (255, 214, 140), (120, 220, 170), (255, 120, 96), (200, 150, 255)]


def mix(c, a, base=BG):
    return tuple(round(base[i] + (c[i] - base[i]) * a) for i in range(3))


img = Image.new("RGB", (240 * S, 240 * S), BG)
d = ImageDraw.Draw(img)


def P(x, y):
    return (x * S, y * S)


cx, cy = 120, 92
radii = [22, 38, 54, 72, 92]
squash = 0.34
angles = [250, 125, 250, 330, 52]       # degrees; 0 = in front of you (at the bottom)


def at(r, deg):
    a = math.radians(deg)
    return (cx + math.sin(a) * r, cy + math.cos(a) * r * squash)


# the rings (the back halves first, dimmer)
for k, r in enumerate(radii):
    box = [P(cx - r, cy - r * squash), P(cx + r, cy + r * squash)]
    d.arc(box, 180, 360, fill=mix(BRASS, 0.32), width=round(1.4 * S))
# the line of sight: from the sun down to you
for y in range(int(cy + 12), 150, 5):
    d.ellipse([P(cx - 0.9, y - 0.9), P(cx + 0.9, y + 0.9)], fill=mix(BRASS, 0.55))


def planet(k, deg, glow=False):
    x, y = at(radii[k], deg)
    r = 4.2 + k * 0.5
    front = math.cos(math.radians(deg)) >= 0
    c = PLANETS[k] if front else mix(PLANETS[k], 0.7)
    if glow:
        d.ellipse([P(x - r - 3, y - r - 3), P(x + r + 3, y + r + 3)], outline=mix(c, 0.6), width=round(1.2 * S))
    d.ellipse([P(x - r, y - r), P(x + r, y + r)], fill=c)


# planets behind the sun
for k, deg in enumerate(angles):
    if math.cos(math.radians(deg)) < 0:
        planet(k, deg, glow=k in (0, 2))
# the conjunction: planets 1 and 3 lined up with the sun
x0, y0 = at(radii[2] + 3, angles[2])
d.line([P(cx, cy), P(x0, y0)], fill=mix(INK, 0.8), width=round(1.2 * S))
# the brass arm carrying the outer planet
xo, yo = at(radii[4], angles[4])
d.line([P(cx, cy), P(xo, yo)], fill=mix(BRASS, 0.75), width=round(1.6 * S))
# the sun, with its glow
for g, a in ((17, 0.12), (13, 0.25)):
    d.ellipse([P(cx - g, cy - g), P(cx + g, cy + g)], fill=mix(SUN, a))
d.ellipse([P(cx - 9.5, cy - 9.5), P(cx + 9.5, cy + 9.5)], fill=SUN)
# the front halves of the rings over the sun's glow
for k, r in enumerate(radii):
    box = [P(cx - r, cy - r * squash), P(cx + r, cy + r * squash)]
    d.arc(box, 0, 180, fill=mix(BRASS, 0.85), width=round(1.6 * S))
for k, deg in enumerate(angles):
    if math.cos(math.radians(deg)) >= 0:
        planet(k, deg)
# the stand under it
d.line([P(cx, cy + 34), P(cx, cy + 50)], fill=mix(BRASS, 0.7), width=round(2.4 * S))
d.line([P(cx - 22, cy + 52), P(cx + 22, cy + 52)], fill=mix(BRASS, 0.7), width=round(2.4 * S))

# the name, spaced
font = ImageFont.truetype(str(root / "assets/fonts/IBMPlexMono-Medium.ttf"), 24 * S)
text = "ORRERY"
gap = 6 * S
widths = [d.textlength(ch, font=font) for ch in text]
total = sum(widths) + gap * (len(text) - 1)
x = (240 * S - total) / 2
for i, (ch, w) in enumerate(zip(text, widths)):
    d.text((x, 162 * S), ch, font=font, fill=INK)
    x += w + gap
small = ImageFont.truetype(str(root / "assets/fonts/IBMPlexMono-Medium.ttf"), 9 * S)
sub = "THE PLANETS KEEP THE TIME"
d.text(((240 * S - d.textlength(sub, font=small)) / 2, 195 * S), sub, font=small, fill=mix(BRASS, 0.9))

image = img.resize((240, 240), Image.LANCZOS)
image = image.quantize(colors=96, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE).convert("RGB")
image.save(root / "assets/orrery-boot.png")
image.resize((480, 480), Image.NEAREST).save(root / "assets/logo.png")

background = Image.new("RGB", image.size, image.getpixel((0, 0)))
left, top_, right, bottom = ImageChops.difference(image, background).getbbox()


def rgb565(pixel):
    red, green, blue = pixel
    return ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3)


pixels = map(rgb565, image.crop((left, top_, right, bottom)).get_flattened_data())
runs = []
for colour, group in groupby(pixels):
    n = sum(1 for _ in group)
    while n > 65535:
        runs.append((65535, colour))
        n -= 65535
    runs.append((n, colour))
lines = []
for start_ in range(0, len(runs), 6):
    lines.append("    " + ", ".join(f"{count}, 0x{colour:04x}" for count, colour in runs[start_:start_ + 6]) + ",")
header = (
    "/* Generated by tools/gen_boot_logo.py (assets/orrery-boot.png). */\n"
    f"#define BOOT_LOGO_X {left}u\n"
    f"#define BOOT_LOGO_Y {top_}u\n"
    f"#define BOOT_LOGO_WIDTH {right - left}u\n"
    f"#define BOOT_LOGO_HEIGHT {bottom - top_}u\n"
    "static const uint16_t boot_logo_runs[] = {\n"
    + "\n".join(lines) + "\n};\n"
)
(root / "firmware/gen/orrery_boot_logo.h").write_text(header)
print(f"{len(runs)} runs, box {left},{top_} {right - left}x{bottom - top_}")
