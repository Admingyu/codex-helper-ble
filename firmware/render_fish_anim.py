#!/usr/bin/env python3
"""Animate the aquarium to preview the fish motion algorithm.

The motion model matches what the firmware will do: each fish steers toward
a waypoint, speed eases in and out of turns, and the sprite switches between
the swim cycle and the turn frames depending on how hard it is turning.

Run: python3 firmware/render_fish_anim.py
Writes firmware/assets/preview/motion.gif
"""

import math
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import render_fish_assets as R  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
PREVIEW = os.path.join(HERE, "assets", "preview")

FPS = 12
SECONDS = 6


def smoothstep(t):
    t = max(0.0, min(1.0, t))
    return t * t * (3.0 - 2.0 * t)


def make_motion(seed):
    """Return a list of per frame fish states.

    Each fish picks a heading, steers toward it, and eases its speed up when
    starting and down when arriving, which is the speed curve the firmware
    will reuse.
    """
    rng = np.random.default_rng(seed)
    fishes = []
    for i, spec in enumerate(R.SPECIES):
        ax, ay, az = spec["anchor"]
        fishes.append({
            "spec": spec,
            "x": ax,
            "y": ay,
            "z": az,
            "heading": 0.0 if i != 1 else math.pi,
            "target": 0.0,
            "speed": 0.0,
            "target_speed": 0.0,
            "phase": rng.random() * 6.28,
            "turn_hold": 0,
        })
    # A few waypoints per fish, so the paths curve instead of running straight.
    for f in fishes:
        f["waypoints"] = []
        for _ in range(3):
            f["waypoints"].append((rng.uniform(-0.34, 0.34), rng.uniform(0.12, 0.60)))
        f["wp"] = 0

    states = []
    dt = 1.0 / FPS
    for frame in range(FPS * SECONDS):
        out = []
        for f in fishes:
            if f["turn_hold"] <= 0:
                wx, wy = f["waypoints"][f["wp"]]
                dx, dy = wx - f["x"], wy - f["y"]
                dist = math.hypot(dx, dy)
                if dist < 0.05:
                    f["wp"] = (f["wp"] + 1) % len(f["waypoints"])
                    wx, wy = f["waypoints"][f["wp"]]
                    dx, dy = wx - f["x"], wy - f["y"]
                    dist = math.hypot(dx, dy) or 1.0
                f["target"] = math.atan2(dy, dx)
                # Ease the speed toward the target as the fish closes in.
                f["target_speed"] = 0.05 + 0.30 * smoothstep(dist / 0.34)
            else:
                f["turn_hold"] -= 1
                f["target_speed"] = 0.04

            # Steer the heading toward the target.
            delta = (f["target"] - f["heading"] + math.pi) % (2 * math.pi) - math.pi
            f["heading"] += delta * 0.18
            f["speed"] += (f["target_speed"] - f["speed"]) * 0.16
            f["x"] += math.cos(f["heading"]) * f["speed"] * dt
            f["y"] += math.sin(f["heading"]) * f["speed"] * dt * 0.55
            f["x"] = max(-0.38, min(0.38, f["x"]))
            f["y"] = max(0.10, min(0.58, f["y"]))

            # The tail beats faster the harder the fish swims.
            f["phase"] += 0.34 + f["speed"] * 4.2

            # A sharp heading change plays the turn frames.
            if abs(delta) > 0.35 and f["turn_hold"] <= 0:
                f["turn_hold"] = 3
            out.append(dict(f))
        states.append(out)
    return states


def build_frames():
    backdrop = R.posterise_dither(R.render_backdrop(240, 184), levels=12, saturation=1.14)
    glyphs = R.load_glyphs()

    # Cache the sprites; only the frame index changes over time.
    sprite_cache = {}
    for si, spec in enumerate(R.SPECIES):
        for pose, nframes in (("swim", 4), ("turn", 3)):
            for fno in range(nframes):
                for flip in (False, True):
                    col, alpha = R.render_fish(spec, pose, fno, nframes, flip=flip)
                    rgb = R.posterise_dither(col, levels=10, saturation=1.20)
                    sprite_cache[(si, pose, fno, flip)] = (rgb, alpha)

    plants = []
    for anchor, seed in (((-0.40, 0.0, 0.04), 3), ((0.40, 0.0, 0.04), 9)):
        col, alpha = R.render_plant(24, 58, seed=seed, anchor=anchor)
        rgb = R.posterise_dither(col, levels=10, saturation=1.14)
        sxp, syp = R.project(np.array(anchor), 240, 240, R.focal(240))
        plants.append((rgb, alpha, int(round(float(sxp) - 24 / 2)),
                       int(round(float(syp))) - 58))

    states = make_motion(4)
    frames = []
    for state in states:
        layers = list(plants)
        for f in state:
            si = R.SPECIES.index(f["spec"])
            pose = "turn" if f["turn_hold"] > 0 else "swim"
            nframes = 3 if pose == "turn" else 4
            fno = int(f["phase"] / 6.283 * nframes) % nframes
            flip = f["heading"] > math.pi / 2 or f["heading"] < -math.pi / 2
            rgb, alpha = sprite_cache[(si, pose, fno, bool(flip))]
            sxp, syp = R.project(np.array([f["x"], f["y"], f["z"]]), 240, 240, R.focal(240))
            layers.append((rgb, alpha, int(round(float(sxp) - rgb.shape[1] / 2)),
                           int(round(float(syp) - rgb.shape[0] / 2))))
        screen = R.compose_screen(backdrop, layers, glyphs)
        frames.append((np.clip(screen, 0, 1) * 255 + 0.5).astype(np.uint8))
    return frames


def main():
    os.makedirs(PREVIEW, exist_ok=True)
    frames = build_frames()
    imgs = [Image.fromarray(f).convert("P", palette=Image.ADAPTIVE, colors=128) for f in frames]
    imgs[0].save(os.path.join(PREVIEW, "motion.gif"), save_all=True,
                 append_images=imgs[1:], duration=int(1000 / FPS), loop=0)
    # A larger, slower copy for easy viewing.
    big = [im.convert("RGB").resize((im.width * 2, im.height * 2), Image.NEAREST) for im in imgs]
    big[0].save(os.path.join(PREVIEW, "motion_x2.gif"), save_all=True,
                append_images=big[1:], duration=int(1000 / FPS), loop=0)
    print("wrote motion.gif (%d frames)" % len(frames))


if __name__ == "__main__":
    main()
