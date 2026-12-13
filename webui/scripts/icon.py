#!/usr/bin/env python3
"""Draw the Evapo home-screen icon (180x180 PNG, iOS rounds the corners itself).

python3 scripts/icon.py  ->  assets/apple-touch-icon.png  (needs Pillow; the PNG is committed)
"""
import math
from PIL import Image, ImageDraw

S, SS = 180, 4                      # final size, supersampling
N = S * SS
A, B = (0x0F, 0x76, 0x6E), (0x14, 0xB8, 0xA6)   # --accent, --accent-2

img = Image.new('RGB', (N, N))
px = img.load()
for y in range(N):
    for x in range(N):
        k = (x + y) / (2 * N - 2)   # 135deg gradient
        px[x, y] = tuple(round(a + (b - a) * k) for a, b in zip(A, B))

d = ImageDraw.Draw(img)
# Water drop: circle at the bottom, tangent lines up to a point.
cx, cy, r = N / 2, N * 0.60, N * 0.22
tip = N * 0.16
h = cy - tip
phi = math.acos(r / h)              # tangent points seen from the centre
t1, t2 = -math.pi / 2 + phi, 1.5 * math.pi - phi
pts = [(cx, tip)]
for i in range(0, 181):             # sweep around the bottom (y points down)
    t = t1 + (t2 - t1) * i / 180
    pts.append((cx + r * math.cos(t), cy + r * math.sin(t)))
d.polygon(pts, fill='white')
# Highlight
hr = r * 0.42
d.arc((cx - hr, cy - hr, cx + hr, cy + hr), 100, 170, fill=B, width=int(N * 0.028))

img = img.resize((S, S), Image.LANCZOS).quantize(colors=48, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
img.save('assets/apple-touch-icon.png', optimize=True)
