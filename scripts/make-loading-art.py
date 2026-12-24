"""The picture behind "Loading" on the Switch: a frame of the game itself, drawn at 8x, graded and saved as 1280x720 PNG.

    python scripts/make-loading-art.py <scene.ppm> port/switch/loading_art.png

The scene is the finished 3D picture without the HUD, from the host test (port/switch/PORT-NOTES.md, "The picture and the
tips while loading", has the run). Needs Pillow and numpy.
The committed picture has a chequered badge painted over the maker's on the cars: do that again after this script.
"""
import sys

import numpy as np
from PIL import Image, ImageChops, ImageFilter

WIDTH, HEIGHT = 1280, 720
CROP = (0.045, 0.030, 1.0, 0.985)      # left, top, right, bottom of the scene

source = Image.open(sys.argv[1]).convert("RGB")
w, h = source.size
box = (CROP[0] * w, CROP[1] * h, CROP[2] * w, CROP[3] * h)
picture = source.resize((WIDTH, HEIGHT), Image.LANCZOS, box=box)

# A little light around what is bright, as if photographed.
bright = Image.fromarray(np.uint8(np.clip((np.asarray(picture, np.float32) - 170.0) * 1.6, 0, 255)))
picture = ImageChops.screen(picture, bright.filter(ImageFilter.GaussianBlur(14)).point(lambda v: int(v * 0.35)))

p = np.asarray(picture, np.float32) / 255.0
p = np.clip(p, 0, 1) ** 0.88                                              # the track is dark on a small screen
p = p + 0.10 * (p * p * (3 - 2 * p) - p) * 2                              # contrast
grey = (p @ np.array([0.30, 0.59, 0.11], np.float32))[..., None]
p = grey + (p - grey) * 1.18                                              # colour
y, x = np.mgrid[0:HEIGHT, 0:WIDTH].astype(np.float32)
r = np.hypot((x / WIDTH - 0.5) / 0.75, (y / HEIGHT - 0.5) / 0.75)
p *= (1.0 - 0.32 * np.clip(r - 0.45, 0, 1) ** 1.5)[..., None]             # darker corners
out = Image.fromarray(np.uint8(np.clip(p, 0, 1) * 255 + 0.5)).filter(ImageFilter.UnsharpMask(1.2, 45, 2))
out.save(sys.argv[2], optimize=True)
print(out.size)
