"""Freeze UI world position and test whether swimming frames shift the fish's snout.

Run: python3 docs/previews/aquarium-study/check_registration.py
Uses the actual packed PNGs and box0_ui.c's integer centering rule.
"""
from pathlib import Path
from PIL import Image
import numpy as np

root = Path(__file__).resolve().parents[3] / 'firmware/assets/aquarium'
positions = []
for frame in range(4):
    image = Image.open(root / f'fish-0-{frame:02d}.png').convert('RGBA')
    pixels = np.asarray(image)
    # The rightmost opaque pixel in the head band is the snout, excluding tall fins.
    y0, y1 = int(image.height * .35), int(image.height * .70)
    _, xs = np.where(pixels[y0:y1, :, 3] > 127)
    world_x = int(100 - image.width / 2)
    positions.append(world_x + int(xs.max()))
print('Frozen fish center=100; swim-frame snout positions:', positions)
print('Frame-induced horizontal displacement:', max(positions) - min(positions), 'LCD pixels')
assert max(positions) - min(positions) <= 1, 'Swimming frames visibly shift the head with a fixed world position'
