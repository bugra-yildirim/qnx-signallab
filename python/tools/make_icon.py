"""Draws the SignalLab Studio icon (apps/studio/resources/signallab.ico and .png).

A vibration trace with bearing-defect bursts on the dark instrument background, an alarm
LED in the corner and a row of header pins: the three things the tool is about.
Usage: python python/tools/make_icon.py   (needs Pillow)
"""
import math
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "apps" / "studio" / "resources"
S = 1024  # drawn large, scaled down for each icon size

BG = (16, 22, 26)
EDGE = (60, 195, 189)
TRACE = (60, 195, 189)
LED = (255, 107, 61)
PIN = (90, 104, 112)


def draw() -> Image.Image:
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    pad = 40
    d.rounded_rectangle([pad, pad, S - pad, S - pad], radius=180, fill=BG, outline=EDGE, width=28)
    # vibration trace: a 1x sine with decaying bursts (bearing impulses)
    x0, x1, yc, amp = 150, S - 150, 520, 140
    pts = []
    for i in range(0, 2000):
        t = i / 1999
        x = x0 + t * (x1 - x0)
        y = 0.5 * math.sin(2 * math.pi * 1.5 * t)
        for c in (0.12, 0.45, 0.78):
            age = t - c
            if 0 <= age < 0.14:
                y += 0.9 * math.exp(-age / 0.035) * math.sin(2 * math.pi * age / 0.04)
        pts.append((x, yc - amp * y))
    d.line(pts, fill=TRACE, width=22, joint="curve")
    # alarm LED with a glow
    cx, cy, r = S - 215, 215, 56
    for k, a in ((2.2, 40), (1.6, 80)):
        d.ellipse([cx - r * k, cy - r * k, cx + r * k, cy + r * k], fill=LED + (a,))
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=LED)
    # a row of header pins
    for i in range(6):
        px = 230 + i * 113
        d.ellipse([px - 34, 760 - 34, px + 34, 760 + 34], outline=PIN, width=14)
    d.ellipse([230 + 2 * 113 - 34, 726, 230 + 2 * 113 + 34, 794], fill=LED)
    return img


def main() -> None:
    OUT.mkdir(parents=True, exist_ok=True)
    big = draw()
    big.resize((256, 256), Image.LANCZOS).save(OUT / "signallab.png")
    big.resize((256, 256), Image.LANCZOS).save(
        OUT / "signallab.ico", sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
    print("wrote", OUT / "signallab.ico", "and", OUT / "signallab.png")


if __name__ == "__main__":
    main()
